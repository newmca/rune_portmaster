/* The MSVC (Visual C++ 2008 / msvcr90) C++ exception runtime:
 * __CxxFrameHandler3 and the per-function C++ EH table walk, _CxxThrowException,
 * the __try/__except handlers (_except_handler3, _except_handler4_common),
 * std::exception, type_info cleanup, terminate/_purecall and the
 * _set_se_translator path.
 *
 * Ported from Wine (dlls/msvcrt/except_i386.c, except.c, cpp.c, cppexcept.h),
 * which runeloader reuses under the LGPL-2.1-or-later. The asm helpers live in
 * src/crt_eh_asm.S; the lower-level SEH dispatcher and RtlUnwind are in
 * src/seh.c / src/seh_asm.S. */
#define _GNU_SOURCE
#include "seh.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MSVCR "msvcr90.dll"
#define TRYLEVEL_END (-1)

/* ---- Asm helpers (src/crt_eh_asm.S) ---- */
/* The compiler-generated handler does "mov eax, FuncInfo; jmp __CxxFrameHandler3".
 * These asm entries take the descriptor in EAX and the four handler arguments
 * on the stack, and call rl_cxx_frame_handler_c. */
DWORD rl_cxx_frame_handler3(void);
DWORD rl_cxx_frame_handler2(void);
DWORD rl_cxx_frame_handler(void);
/* Run a copy constructor (thiscall) with the right argument shape. */
void rl_call_copy_ctor(void *func, void *obj, void *src, int has_vbase);
/* Restore the frame's esp/ebp and jump to the catch continuation. */
RL_NORETURN void rl_continue_after_catch(rl_cxx_exception_frame *frame, void *addr);
/* Jump into a __finally block with the owning frame's ebp (never returns). */
RL_NORETURN void rl_call_finally_block(void *code, void *base_ptr);
/* Call an __except filter with the owning frame's ebp. */
int rl_call_filter(int (*func)(EXCEPTION_POINTERS *), void *arg, void *ebp);
/* Call a catch funclet / unwind funclet with the owning frame's ebp. */
void *rl_call_handler(void *(*func)(void), void *ebp);

/* ---- Per-thread state (seh.h) ---- */
#define data_of() rl_seh_tls()

static inline void push_seh_frame(EXCEPTION_REGISTRATION_RECORD *f)
{
    f->Next = rl_teb()->ExceptionList;
    rl_teb()->ExceptionList = f;
}
static inline void pop_seh_frame(EXCEPTION_REGISTRATION_RECORD *f)
{
    rl_teb()->ExceptionList = f->Next;
}

/* ---- type_info / this-pointer adjustment ---- */
static void *get_this_pointer(const rl_this_ptr_offsets *off, void *object)
{
    if (!object)
        return NULL;
    if (off->vbase_descr >= 0) {
        char *obj = (char *)object + off->vbase_descr;
        int *offset_ptr = (int *)(*(char **)obj + off->vbase_offset);
        object = obj + *offset_ptr;   /* NB: Wine adds to the vbase-adjusted ptr */
    }
    return (char *)object + off->this_offset;
}

/* ---- frame_info list: exception objects still owned by a running catch ---- */
static rl_eh_frame_info *create_frame_info(rl_eh_frame_info *fi, void *obj)
{
    struct rl_seh_tls *data = data_of();
    fi->next = data->frame_info_head;
    data->frame_info_head = fi;
    fi->object = obj;
    return fi;
}

static void find_and_unlink_frame(rl_eh_frame_info *fi)
{
    struct rl_seh_tls *data = data_of();
    rl_eh_frame_info *cur = data->frame_info_head;

    if (cur == fi) {
        data->frame_info_head = cur->next;
        return;
    }
    for (; cur && cur->next; cur = cur->next) {
        if (cur->next == fi) {
            cur->next = fi->next;
            return;
        }
    }
    ERR("eh: frame_info %p not found on unwind", (void *)fi);
}

static int is_exception_object_live(const void *obj)
{
    for (rl_eh_frame_info *cur = data_of()->frame_info_head; cur; cur = cur->next)
        if (cur->object == obj)
            return 1;
    return 0;
}

/* ---- Run the destructor of a thrown C++ object ---- */
static void destruct_exception_object(EXCEPTION_RECORD *rec)
{
    const rl_cxx_exception_type *info = (const rl_cxx_exception_type *)rec->ExceptionInformation[2];
    void *object = (void *)rec->ExceptionInformation[1];

    if (rec->ExceptionCode != CXX_EXCEPTION || rec->NumberParameters != 3)
        return;
    if (rec->ExceptionInformation[0] < CXX_FRAME_MAGIC_VC6 ||
        rec->ExceptionInformation[0] > CXX_FRAME_MAGIC_VC8)
        return;
    if (!info || !info->destructor)
        return;
    /* thiscall destructor: this in ECX, no stack args. */
    __asm__ __volatile__("call *%0" :: "r"(info->destructor), "c"(object)
                         : "eax", "edx", "memory");
}

/* ---- Find the catchable type that a catch block accepts ---- */
static const rl_cxx_type_info *find_caught_type(const rl_cxx_exception_type *exc_type,
                                                const rl_type_info *catch_ti, UINT catch_flags)
{
    for (UINT i = 0; i < exc_type->type_info_table->count; i++) {
        const rl_cxx_type_info *type = exc_type->type_info_table->info[i];

        if (!catch_ti)
            return type;                       /* catch(...) */
        if (catch_ti != type->type_info &&
            strcmp(catch_ti->mangled, type->type_info->mangled))
            continue;
        if ((exc_type->flags & TYPE_FLAG_CONST) && !(catch_flags & TYPE_FLAG_CONST))
            continue;
        if ((exc_type->flags & TYPE_FLAG_VOLATILE) && !(catch_flags & TYPE_FLAG_VOLATILE))
            continue;
        return type;
    }
    return NULL;
}

/* ---- Copy the thrown object into the catch block's object slot ---- */
static void copy_exception(void *object, rl_cxx_exception_frame *frame,
                           const rl_catchblock_info *catchblock, const rl_cxx_type_info *type)
{
    void **dest_ptr;

    if (!catchblock->type_info || !catchblock->type_info->mangled[0])
        return;
    if (!catchblock->offset)
        return;
    dest_ptr = (void **)((char *)&frame->ebp + catchblock->offset);

    if (catchblock->flags & TYPE_FLAG_REFERENCE) {
        *dest_ptr = get_this_pointer(&type->offsets, object);
    } else if (type->flags & CLASS_IS_SIMPLE_TYPE) {
        memmove(dest_ptr, object, type->size);
        if (type->size == sizeof(void *))     /* a pointer: adjust it */
            *dest_ptr = get_this_pointer(&type->offsets, *dest_ptr);
    } else if (type->copy_ctor) {
        rl_call_copy_ctor(type->copy_ctor, dest_ptr, get_this_pointer(&type->offsets, object),
                          (type->flags & CLASS_HAS_VIRTUAL_BASE_CLASS));
    } else {
        memmove(dest_ptr, get_this_pointer(&type->offsets, object), type->size);
    }
}

/* ---- Local unwind: run the unwind funclets from the current trylevel down ---- */
static void cxx_local_unwind(rl_cxx_exception_frame *frame,
                             const rl_cxx_function_descr *descr, int last_level)
{
    int trylevel = frame->trylevel;

    while (trylevel != last_level) {
        if (trylevel < 0 || trylevel >= (int)descr->unwind_count) {
            ERR("eh: invalid trylevel %d (unwind_count %u)", trylevel, descr->unwind_count);
            rl_seh_terminate("invalid trylevel during local unwind");
        }
        void *handler = descr->unwind_table[trylevel].handler;
        if (handler) {
            struct rl_seh_tls *data = data_of();
            data->unwinding++;    /* a throw from here (a destructor) -> terminate */
            rl_call_handler((void *(*)(void))handler, &frame->ebp);
            data->unwinding--;
        }
        trylevel = descr->unwind_table[trylevel].prev;
    }
    frame->trylevel = last_level;
}

/* ---- Nested handling while a catch funclet runs (rethrow detection) ---- */
typedef struct {
    EXCEPTION_REGISTRATION_RECORD frame;
    rl_cxx_exception_frame       *cxx_frame;
    const rl_cxx_function_descr  *descr;
    int                           trylevel;
    rl_cxx_frame_info             frame_info;
} catch_func_nested_frame;

static DWORD cxx_frame_handler(EXCEPTION_RECORD *rec, rl_cxx_exception_frame *frame,
                               CONTEXT *context, EXCEPTION_REGISTRATION_RECORD **dispatch,
                               const rl_cxx_function_descr *descr,
                               catch_func_nested_frame *nested_frame);

static void cxx_unregister_exception_object(rl_cxx_frame_info *fi, int in_use)
{
    struct rl_seh_tls *data = data_of();

    if (fi->rec == (void *)-1)
        return;
    find_and_unlink_frame(&fi->frame_info);
    if (data->exc_record && data->exc_record->ExceptionCode == CXX_EXCEPTION && !in_use &&
        !is_exception_object_live((void *)data->exc_record->ExceptionInformation[1]))
        destruct_exception_object(data->exc_record);
    data->exc_record = fi->rec;
    data->ctx_record = fi->context;
}

static EXCEPTION_DISPOSITION CDECL catch_function_nested_handler(
    EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame, CONTEXT *context, void *dispatch)
{
    catch_func_nested_frame *nested = (catch_func_nested_frame *)frame;
    (void)dispatch;

    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        cxx_unregister_exception_object(&nested->frame_info, 0);
        return ExceptionContinueSearch;
    }

    if (rec->ExceptionCode == CXX_EXCEPTION) {
        EXCEPTION_RECORD *prev = data_of()->exc_record;
        if ((rec->ExceptionInformation[1] == 0 && rec->ExceptionInformation[2] == 0) ||
            (prev && prev->ExceptionCode == CXX_EXCEPTION &&
             rec->ExceptionInformation[1] == prev->ExceptionInformation[1] &&
             rec->ExceptionInformation[2] == prev->ExceptionInformation[2])) {
            /* rethrow (throw;) of the exception currently being handled */
            *rec = *prev;
            rec->ExceptionFlags &= ~EXCEPTION_UNWINDING;
        }
    }
    return cxx_frame_handler(rec, nested->cxx_frame, context, NULL, nested->descr, nested);
}

/* ---- Find and run the matching catch block (does not return if one matches) ---- */
static void call_catch_block(EXCEPTION_RECORD *rec, CONTEXT *context,
                             rl_cxx_exception_frame *frame, const rl_cxx_function_descr *descr,
                             catch_func_nested_frame *catch_frame, const rl_cxx_exception_type *info)
{
    void *addr, *object = (void *)rec->ExceptionInformation[1];
    catch_func_nested_frame nested;
    int trylevel = frame->trylevel;
    DWORD save_esp = ((DWORD *)frame)[-1];
    struct rl_seh_tls *data = data_of();

    data->processing_throw++;
    for (UINT i = 0; i < descr->tryblock_count; i++) {
        const rl_tryblock_info *tryblock = &descr->tryblock[i];

        if (catch_frame && catch_frame->trylevel > tryblock->start_level)
            continue;                                  /* try block outside current catch */
        if (trylevel < tryblock->start_level || trylevel > tryblock->end_level)
            continue;

        for (UINT j = 0; j < tryblock->catchblock_count; j++) {
            const rl_catchblock_info *catchblock = &tryblock->catchblock[j];
            if (info) {
                const rl_cxx_type_info *type =
                    find_caught_type(info, catchblock->type_info, catchblock->flags);
                if (!type)
                    continue;
                copy_exception(object, frame, catchblock, type);
            } else {
                if (catchblock->type_info)   /* non-C++ exception: only catch(...) */
                    continue;
            }

            /* Keep the object alive across the RtlUnwind below. */
            create_frame_info(&nested.frame_info.frame_info, object);

            /* Global unwind of all frames above us, then local unwind to the try. */
            rl_RtlUnwind(catch_frame ? &catch_frame->frame : &frame->frame, NULL, rec, NULL);
            cxx_local_unwind(frame, descr, tryblock->start_level);
            frame->trylevel = tryblock->end_level + 1;

            nested.frame_info.rec = data->exc_record;
            nested.frame_info.context = data->ctx_record;
            data->exc_record = rec;
            data->ctx_record = context;
            data->processing_throw--;

            /* A frame to catch exceptions thrown inside the catch funclet. */
            nested.frame.Handler = (PEXCEPTION_ROUTINE)catch_function_nested_handler;
            nested.cxx_frame = frame;
            nested.descr = descr;
            nested.trylevel = tryblock->end_level + 1;

            push_seh_frame(&nested.frame);
            addr = rl_call_handler((void *(*)(void))catchblock->handler, &frame->ebp);
            pop_seh_frame(&nested.frame);

            ((DWORD *)frame)[-1] = save_esp;
            cxx_unregister_exception_object(&nested.frame_info, 0);
            rl_continue_after_catch(frame, addr);        /* never returns */
        }
    }
    data->processing_throw--;
}

/* ---- _set_se_translator: run the translator inside a C++ try/catch ---- */
typedef struct {
    EXCEPTION_REGISTRATION_RECORD frame;
    rl_cxx_exception_frame       *cxx_frame;
    const rl_cxx_function_descr  *descr;
    catch_func_nested_frame      *nested_frame;
    CONTEXT                      *context;
} se_xlat_frame;

static EXCEPTION_DISPOSITION CDECL se_translation_handler(
    EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame, CONTEXT *context, void *dispatch)
{
    se_xlat_frame *xf = (se_xlat_frame *)frame;
    (void)dispatch;

    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND))
        return ExceptionContinueSearch;
    if (rec->ExceptionCode != CXX_EXCEPTION) {
        ERR("eh: non-C++ exception %08x thrown from SE translator", rec->ExceptionCode);
        rl_seh_terminate("non-C++ exception thrown from _set_se_translator handler");
    }
    call_catch_block(rec, context, xf->cxx_frame, xf->descr, xf->nested_frame,
                     (const rl_cxx_exception_type *)rec->ExceptionInformation[2]);
    /* No catch in this function took it: destroy the object and keep searching. */
    destruct_exception_object(rec);
    return ExceptionContinueSearch;
}

/* ---- __CxxFrameHandler3 body ---- */
static DWORD cxx_frame_handler(EXCEPTION_RECORD *rec, rl_cxx_exception_frame *frame,
                               CONTEXT *context, EXCEPTION_REGISTRATION_RECORD **dispatch,
                               const rl_cxx_function_descr *descr,
                               catch_func_nested_frame *nested_frame)
{
    const rl_cxx_exception_type *exc_type;
    (void)dispatch;

    if (descr->magic < CXX_FRAME_MAGIC_VC6 || descr->magic > CXX_FRAME_MAGIC_VC8) {
        ERR("eh: invalid FuncInfo magic %08x", descr->magic);
        return ExceptionContinueSearch;
    }
    /* /EHs code only wants C++ exceptions to reach its catch(...). */
    if (descr->magic >= CXX_FRAME_MAGIC_VC8 && (descr->flags & FUNC_DESCR_SYNCHRONOUS) &&
        rec->ExceptionCode != CXX_EXCEPTION)
        return ExceptionContinueSearch;

    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        if (descr->unwind_count && !nested_frame)
            cxx_local_unwind(frame, descr, TRYLEVEL_END);
        return ExceptionContinueSearch;
    }
    if (!descr->tryblock_count)
        return ExceptionContinueSearch;

    /* Rethrow (throw;): _CxxThrowException(NULL,NULL) re-raises the current one. */
    if (rec->ExceptionCode == CXX_EXCEPTION &&
        rec->ExceptionInformation[1] == 0 && rec->ExceptionInformation[2] == 0) {
        if (!data_of()->exc_record) {
            ERR("eh: rethrow with no exception being handled");
            rl_seh_terminate("rethrow outside of a catch block");
        }
        *rec = *data_of()->exc_record;
        rec->ExceptionFlags &= ~EXCEPTION_UNWINDING;
    }

    if (rec->ExceptionCode == CXX_EXCEPTION) {
        exc_type = (const rl_cxx_exception_type *)rec->ExceptionInformation[2];
        if (rec->ExceptionInformation[0] > CXX_FRAME_MAGIC_VC8 && exc_type->custom_handler) {
            typedef DWORD (CDECL *custom_fn)(EXCEPTION_RECORD *, rl_cxx_exception_frame *,
                CONTEXT *, EXCEPTION_REGISTRATION_RECORD **, const rl_cxx_function_descr *,
                int, EXCEPTION_REGISTRATION_RECORD *, DWORD);
            return ((custom_fn)exc_type->custom_handler)(rec, frame, context, dispatch, descr,
                nested_frame ? nested_frame->trylevel : 0,
                nested_frame ? &nested_frame->frame : NULL, 0);
        }
    } else {
        struct rl_seh_tls *data = data_of();
        exc_type = NULL;
        if (data->se_translator) {
            se_xlat_frame xf;
            EXCEPTION_POINTERS ptrs = { rec, context };
            xf.frame.Handler = (PEXCEPTION_ROUTINE)se_translation_handler;
            xf.cxx_frame = frame;
            xf.descr = descr;
            xf.nested_frame = nested_frame;
            xf.context = context;
            push_seh_frame(&xf.frame);
            data->se_translator(rec->ExceptionCode, &ptrs);
            pop_seh_frame(&xf.frame);
        }
    }

    call_catch_block(rec, context, frame, descr, nested_frame, exc_type);
    return ExceptionContinueSearch;
}

/* The asm entries call this (args: rec, frame, ctx, dispatch, descr, nested). */
DWORD CDECL rl_cxx_frame_handler_c(EXCEPTION_RECORD *rec, rl_cxx_exception_frame *frame,
                                   CONTEXT *context, EXCEPTION_REGISTRATION_RECORD **dispatch,
                                   const rl_cxx_function_descr *descr,
                                   catch_func_nested_frame *nested_frame)
{
    return cxx_frame_handler(rec, frame, context, dispatch, descr, nested_frame);
}

RL_EXPORT(MSVCR, "__CxxFrameHandler3", rl_cxx_frame_handler3);
RL_EXPORT(MSVCR, "__CxxFrameHandler2", rl_cxx_frame_handler2);
RL_EXPORT(MSVCR, "__CxxFrameHandler", rl_cxx_frame_handler);

/* ---- _CxxThrowException ---- */
void WINAPI rl_cxx_throw(void *object, const rl_cxx_exception_type *type)
{
    ULONG_PTR args[3];
    if (data_of()->unwinding > 0) {
        /* An exception escaped a destructor (or __finally) during unwinding:
         * MSVC calls std::terminate here. */
        rl_seh_terminate("exception thrown while unwinding (destructor threw)");
    }
    data_of()->throw_addr = __builtin_return_address(0);
    args[0] = CXX_FRAME_MAGIC_VC6;   /* MSVC always stamps VC6 here */
    args[1] = (ULONG_PTR)object;
    args[2] = (ULONG_PTR)type;
    rl_RaiseException(CXX_EXCEPTION, EXCEPTION_NONCONTINUABLE, 3, args);
}
RL_EXPORT(MSVCR, "_CxxThrowException", rl_cxx_throw);

/* ---- __Cxx* helpers used by some MSVC code paths ---- */
int CDECL rl_cxx_exception_filter(EXCEPTION_POINTERS *ptrs, const rl_type_info *ti,
                                  int flags, void **copy)
{
    const rl_cxx_type_info *type;
    EXCEPTION_RECORD *rec;

    if (!ptrs)
        return EXCEPTION_CONTINUE_SEARCH;
    if (!ti)
        return EXCEPTION_EXECUTE_HANDLER;        /* catch(...) */
    rec = ptrs->ExceptionRecord;
    if (rec->ExceptionCode != CXX_EXCEPTION || rec->NumberParameters != 3 ||
        rec->ExceptionInformation[0] < CXX_FRAME_MAGIC_VC6 ||
        rec->ExceptionInformation[0] > CXX_FRAME_MAGIC_VC8)
        return EXCEPTION_CONTINUE_SEARCH;
    if (rec->ExceptionInformation[1] == 0 && rec->ExceptionInformation[2] == 0) {
        rec = data_of()->exc_record;
        if (!rec)
            return EXCEPTION_CONTINUE_SEARCH;
    }
    type = find_caught_type((const rl_cxx_exception_type *)rec->ExceptionInformation[2], ti, flags);
    if (!type)
        return EXCEPTION_CONTINUE_SEARCH;
    if (copy) {
        void *object = (void *)rec->ExceptionInformation[1];
        if (flags & TYPE_FLAG_REFERENCE)
            *copy = get_this_pointer(&type->offsets, object);
        else if (type->flags & CLASS_IS_SIMPLE_TYPE) {
            memmove(copy, object, type->size);
            if (type->size == sizeof(void *))
                *copy = get_this_pointer(&type->offsets, *copy);
        } else if (type->copy_ctor)
            rl_call_copy_ctor(type->copy_ctor, copy, get_this_pointer(&type->offsets, object),
                              (type->flags & CLASS_HAS_VIRTUAL_BASE_CLASS));
        else
            memmove(copy, get_this_pointer(&type->offsets, object), type->size);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
RL_EXPORT(MSVCR, "__CxxExceptionFilter", rl_cxx_exception_filter);

BOOL CDECL rl_cxx_detect_rethrow(EXCEPTION_POINTERS *ptrs)
{
    EXCEPTION_RECORD *rec;
    if (!ptrs)
        return FALSE;
    rec = ptrs->ExceptionRecord;
    if (rec->ExceptionCode == CXX_EXCEPTION && rec->NumberParameters == 3 &&
        rec->ExceptionInformation[0] == CXX_FRAME_MAGIC_VC6 && rec->ExceptionInformation[2]) {
        ptrs->ExceptionRecord = data_of()->exc_record;
        return TRUE;
    }
    return data_of()->exc_record == rec;
}
RL_EXPORT(MSVCR, "__CxxDetectRethrow", rl_cxx_detect_rethrow);

unsigned int CDECL rl_cxx_query_exception_size(void)
{
    return sizeof(rl_cxx_exception_type);
}
RL_EXPORT(MSVCR, "__CxxQueryExceptionSize", rl_cxx_query_exception_size);

BOOL CDECL rl_cxx_register_exception_object(EXCEPTION_POINTERS *ep, rl_cxx_frame_info *fi)
{
    struct rl_seh_tls *data = data_of();
    if (!ep || !ep->ExceptionRecord) {
        fi->rec = (void *)-1;
        fi->context = (void *)-1;
        return TRUE;
    }
    fi->rec = data->exc_record;
    fi->context = data->ctx_record;
    data->exc_record = ep->ExceptionRecord;
    data->ctx_record = ep->ContextRecord;
    create_frame_info(&fi->frame_info, (void *)ep->ExceptionRecord->ExceptionInformation[1]);
    return TRUE;
}
RL_EXPORT(MSVCR, "__CxxRegisterExceptionObject", rl_cxx_register_exception_object);

void CDECL rl_cxx_unregister_exception_object(rl_cxx_frame_info *fi, BOOL in_use)
{
    cxx_unregister_exception_object(fi, in_use);
}
RL_EXPORT(MSVCR, "__CxxUnregisterExceptionObject", rl_cxx_unregister_exception_object);

void CDECL rl_destruct_exception_object(EXCEPTION_RECORD *rec) { destruct_exception_object(rec); }
RL_EXPORT(MSVCR, "__DestructExceptionObject", rl_destruct_exception_object);

rl_eh_frame_info *CDECL rl_create_frame_info(rl_eh_frame_info *fi, void *obj)
{
    return create_frame_info(fi, obj);
}
RL_EXPORT(MSVCR, "_CreateFrameInfo", rl_create_frame_info);

void CDECL rl_find_and_unlink_frame(rl_eh_frame_info *fi) { find_and_unlink_frame(fi); }
RL_EXPORT(MSVCR, "_FindAndUnlinkFrame", rl_find_and_unlink_frame);

/* ---- SEH3 / SEH4 (__try/__except, __finally) ---- */

static DWORD CDECL seh_nested_handler(EXCEPTION_RECORD *rec, EXCEPTION_REGISTRATION_RECORD *frame,
                                      CONTEXT *context, EXCEPTION_REGISTRATION_RECORD **dispatch)
{
    (void)context;
    if (!(rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)))
        return ExceptionContinueSearch;
    *dispatch = frame;
    return ExceptionCollidedUnwind;
}

/* SEH3 scopetable: run __finally blocks (no filter) from the current trylevel
 * down to stop_level. */
static void local_unwind3(rl_seh_frame *frame, const rl_scopetable_entry *table,
                          int stop_level, void *ebp)
{
    EXCEPTION_REGISTRATION_RECORD reg;
    reg.Handler = (PEXCEPTION_ROUTINE)seh_nested_handler;
    push_seh_frame(&reg);
    while (frame->trylevel != TRYLEVEL_END && frame->trylevel != stop_level) {
        int level = frame->trylevel;
        frame->trylevel = table[level].previousTryLevel;
        if (!table[level].lpfnFilter) {
            data_of()->unwinding++;
            rl_call_handler((void *(*)(void))table[level].lpfnHandler, ebp);
            data_of()->unwinding--;
        }
    }
    pop_seh_frame(&reg);
}

static const rl_eh4_scopetable *scopetable_v4(rl_seh_frame *frame, ULONG cookie)
{
    return (const rl_eh4_scopetable *)((ULONG_PTR)frame->scopetable ^ cookie);
}

static void local_unwind4(ULONG *cookie, rl_seh_frame *frame, int stop_level, void *ebp)
{
    EXCEPTION_REGISTRATION_RECORD reg;
    const rl_eh4_scopetable *scope = scopetable_v4(frame, *cookie);
    reg.Handler = (PEXCEPTION_ROUTINE)seh_nested_handler;
    push_seh_frame(&reg);
    while (frame->trylevel != -2 && frame->trylevel != stop_level) {
        int level = frame->trylevel;
        frame->trylevel = scope->entries[level].previousTryLevel;
        if (!scope->entries[level].lpfnFilter) {
            data_of()->unwinding++;
            rl_call_handler((void *(*)(void))scope->entries[level].lpfnHandler, ebp);
            data_of()->unwinding--;
        }
    }
    pop_seh_frame(&reg);
}

void CDECL rl_local_unwind2(rl_seh_frame *frame, int trylevel)
{
    local_unwind3(frame, frame->scopetable, trylevel, &frame->_ebp);
}
RL_EXPORT(MSVCR, "_local_unwind2", rl_local_unwind2);

void CDECL rl_local_unwind4(ULONG *cookie, rl_seh_frame *frame, int trylevel)
{
    local_unwind4(cookie, frame, trylevel, &frame->_ebp);
}
RL_EXPORT(MSVCR, "_local_unwind4", rl_local_unwind4);

void CDECL rl_global_unwind2(EXCEPTION_REGISTRATION_RECORD *frame)
{
    rl_RtlUnwind(frame, NULL, NULL, NULL);
}
RL_EXPORT(MSVCR, "_global_unwind2", rl_global_unwind2);

int CDECL rl_abnormal_termination(void) { return 0; }
RL_EXPORT(MSVCR, "_abnormal_termination", rl_abnormal_termination);

int CDECL rl_except_handler3(EXCEPTION_RECORD *rec, rl_seh_frame *frame,
                             CONTEXT *context, void *dispatch)
{
    EXCEPTION_POINTERS ptrs;
    const rl_scopetable_entry *table;
    int trylevel;
    (void)dispatch;

    __asm__ __volatile__("cld");

    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        local_unwind3(frame, frame->scopetable, TRYLEVEL_END, &frame->_ebp);
        return ExceptionContinueSearch;
    }

    ptrs.ExceptionRecord = rec;
    ptrs.ContextRecord = context;
    ((DWORD *)frame)[-1] = (DWORD)(uintptr_t)&ptrs;   /* EXCEPTION_POINTERS slot */
    table = frame->scopetable;
    trylevel = frame->trylevel;

    while (trylevel != TRYLEVEL_END) {
        if (table[trylevel].lpfnFilter) {
            int ret = rl_call_filter((int (*)(EXCEPTION_POINTERS *))table[trylevel].lpfnFilter,
                                     &ptrs, &frame->_ebp);
            if (ret == EXCEPTION_CONTINUE_EXECUTION)
                return ExceptionContinueExecution;
            if (ret == EXCEPTION_EXECUTE_HANDLER) {
                rl_global_unwind2(&frame->frame);
                local_unwind3(frame, table, trylevel, &frame->_ebp);
                frame->trylevel = table[trylevel].previousTryLevel;
                rl_call_finally_block(table[trylevel].lpfnHandler, &frame->_ebp);  /* no return */
            }
        }
        trylevel = table[trylevel].previousTryLevel;
    }
    return ExceptionContinueSearch;
}
RL_EXPORT(MSVCR, "_except_handler3", rl_except_handler3);

int CDECL rl_except_handler4_common(ULONG *cookie, void (*check_cookie)(void),
                                    EXCEPTION_RECORD *rec, rl_seh_frame *frame,
                                    CONTEXT *context, void *dispatch)
{
    EXCEPTION_POINTERS ptrs;
    const rl_eh4_scopetable *scope = scopetable_v4(frame, *cookie);
    int trylevel;
    (void)check_cookie;
    (void)dispatch;

    __asm__ __volatile__("cld");

    if (rec->ExceptionFlags & (EXCEPTION_UNWINDING | EXCEPTION_EXIT_UNWIND)) {
        local_unwind4(cookie, frame, -2, &frame->_ebp);
        return ExceptionContinueSearch;
    }

    ptrs.ExceptionRecord = rec;
    ptrs.ContextRecord = context;
    ((DWORD *)frame)[-1] = (DWORD)(uintptr_t)&ptrs;
    trylevel = frame->trylevel;

    while (trylevel != -2) {
        if (scope->entries[trylevel].lpfnFilter) {
            int ret = rl_call_filter(
                (int (*)(EXCEPTION_POINTERS *))scope->entries[trylevel].lpfnFilter,
                &ptrs, &frame->_ebp);
            if (ret == EXCEPTION_CONTINUE_EXECUTION)
                return ExceptionContinueExecution;
            if (ret == EXCEPTION_EXECUTE_HANDLER) {
                destruct_exception_object(rec);
                rl_global_unwind2(&frame->frame);
                local_unwind4(cookie, frame, trylevel, &frame->_ebp);
                frame->trylevel = scope->entries[trylevel].previousTryLevel;
                rl_call_finally_block(scope->entries[trylevel].lpfnHandler, &frame->_ebp);
            }
        }
        trylevel = scope->entries[trylevel].previousTryLevel;
    }
    return ExceptionContinueSearch;
}
RL_EXPORT(MSVCR, "_except_handler4_common", rl_except_handler4_common);

/* ---- _XcptFilter / __CppXcptFilter ---- */
int CDECL rl_xcpt_filter(NTSTATUS code, EXCEPTION_POINTERS *ptrs)
{
    (void)code;
    (void)ptrs;
    /* Wine looks up a signal() action and otherwise keeps searching. We have
     * no signal() actions wired to C++ EH, so always continue the search. */
    return EXCEPTION_CONTINUE_SEARCH;
}
RL_EXPORT(MSVCR, "_XcptFilter", rl_xcpt_filter);

int CDECL rl_cpp_xcpt_filter(NTSTATUS code, EXCEPTION_POINTERS *ptrs)
{
    if ((DWORD)code != CXX_EXCEPTION)
        return EXCEPTION_CONTINUE_SEARCH;
    return rl_xcpt_filter(code, ptrs);
}
RL_EXPORT(MSVCR, "__CppXcptFilter", rl_cpp_xcpt_filter);

/* ---- terminate / set_terminate / _purecall / __uncaught_exception ---- */
RL_NORETURN void rl_seh_terminate(const char *reason)
{
    struct rl_seh_tls *data = data_of();
    char where[96];
    rl_addr_desc(__builtin_return_address(0), where, sizeof where);
    if (data->terminate_handler) {
        ERR("eh: terminate (%s) from %s, calling terminate handler %p",
            reason, where, (void *)data->terminate_handler);
        data->terminate_handler();      /* normally does not return */
    }
    rl_fatal("eh: terminate: %s (from %s)", reason, where);
}

static void CDECL crt_terminate(void)
{
    rl_seh_terminate("terminate() called");
}
RL_EXPORT(MSVCR, "?terminate@@YAXXZ", crt_terminate);

static void CDECL crt_unexpected(void)
{
    struct rl_seh_tls *data = data_of();
    if (data->unexpected_handler)
        data->unexpected_handler();
    rl_seh_terminate("unexpected() called");
}
RL_EXPORT(MSVCR, "?unexpected@@YAXXZ", crt_unexpected);

static rl_terminate_fn CDECL crt_set_terminate(rl_terminate_fn fn)
{
    struct rl_seh_tls *data = data_of();
    rl_terminate_fn prev = data->terminate_handler;
    data->terminate_handler = fn;
    return prev;
}
RL_EXPORT(MSVCR, "?set_terminate@@YAP6AXXZP6AXXZ@Z", crt_set_terminate);

static rl_terminate_fn CDECL crt_get_terminate(void) { return data_of()->terminate_handler; }
RL_EXPORT(MSVCR, "_get_terminate", crt_get_terminate);

static rl_terminate_fn CDECL crt_set_unexpected(rl_terminate_fn fn)
{
    struct rl_seh_tls *data = data_of();
    rl_terminate_fn prev = data->unexpected_handler;
    data->unexpected_handler = fn;
    return prev;
}
RL_EXPORT(MSVCR, "?set_unexpected@@YAP6AXXZP6AXXZ@Z", crt_set_unexpected);

static BOOL CDECL crt_uncaught_exception(void)
{
    return data_of()->processing_throw != 0;
}
RL_EXPORT(MSVCR, "__uncaught_exception", crt_uncaught_exception);

static RL_NORETURN void CDECL crt_purecall(void)
{
    char where[96];
    rl_addr_desc(__builtin_return_address(0), where, sizeof where);
    rl_fatal("eh: pure virtual function call (from %s)", where);
}
RL_EXPORT(MSVCR, "_purecall", crt_purecall);

/* ---- _set_se_translator ---- */
static rl_se_translator_fn CDECL crt_set_se_translator(rl_se_translator_fn fn)
{
    struct rl_seh_tls *data = data_of();
    rl_se_translator_fn prev = data->se_translator;
    data->se_translator = fn;
    return prev;
}
RL_EXPORT(MSVCR, "?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z",
          crt_set_se_translator);

/* ---- type_info ---- */
static void THISCALL type_info_dtor_internal(rl_type_info *ti)
{
    /* Frees the lazily-demangled name. The game never calls type_info::name,
     * so this is normally a free(NULL). */
    free(ti->name);
    ti->name = NULL;
}
RL_EXPORT(MSVCR, "?_type_info_dtor_internal_method@type_info@@QAEXXZ", type_info_dtor_internal);

static void CDECL clean_type_info_names_internal(void *p)
{
    (void)p;   /* per-module demangled-name registry: we never populate it */
}
RL_EXPORT(MSVCR, "__clean_type_info_names_internal", clean_type_info_names_internal);

/* type_info::~type_info scalar deleting destructor, slot [0] of the vftable.
 * Nothing in the game deletes a type_info; the vftable only has to exist so
 * that static type_info objects (and RTTI descriptors) can point at it. */
static void *THISCALL type_info_scalar_dtor(rl_type_info *ti, unsigned flags)
{
    free(ti->name);
    ti->name = NULL;
    if (flags & 1)
        free(ti);
    return ti;
}
const void *const rl_type_info_vtable[] = { (const void *)type_info_scalar_dtor };
RL_EXPORT_DATA(MSVCR, "??_7type_info@@6B@", rl_type_info_vtable);

/* ---- std::exception (VC9 layout: vftable, name, do_free; 12 bytes) ---- */
typedef struct {
    const void *vtable;
    char       *name;
    int         do_free;
} rl_exception;
_Static_assert(sizeof(rl_exception) == 12, "std::exception is 12 bytes");

extern const void *const rl_exception_vtable[];

static rl_exception *exception_ctor_name(rl_exception *self, const char *str)
{
    if (str) {
        size_t len = strlen(str) + 1;
        self->name = malloc(len);
        memcpy(self->name, str, len);
        self->do_free = 1;
    } else {
        self->name = NULL;
        self->do_free = 0;
    }
    self->vtable = rl_exception_vtable;
    return self;
}

/* ??0exception@std@@QAE@ABQBD@Z : exception(const char * const &) -- copies. */
static rl_exception *THISCALL exc_ctor_str(rl_exception *self, const char *const *pstr)
{
    return exception_ctor_name(self, pstr ? *pstr : NULL);
}
RL_EXPORT(MSVCR, "??0exception@std@@QAE@ABQBD@Z", exc_ctor_str);

/* ??0exception@std@@QAE@XZ : exception() */
static rl_exception *THISCALL exc_default_ctor(rl_exception *self)
{
    return exception_ctor_name(self, NULL);
}
RL_EXPORT(MSVCR, "??0exception@std@@QAE@XZ", exc_default_ctor);

/* ??0exception@std@@QAE@ABV01@@Z : exception(const exception &) */
static rl_exception *THISCALL exc_copy_ctor(rl_exception *self, const rl_exception *rhs)
{
    if (rhs->do_free) {
        exception_ctor_name(self, rhs->name);
    } else {
        *self = *rhs;
        self->vtable = rl_exception_vtable;
    }
    return self;
}
RL_EXPORT(MSVCR, "??0exception@std@@QAE@ABV01@@Z", exc_copy_ctor);

/* ??1exception@std@@UAE@XZ : ~exception() */
static void THISCALL exc_dtor(rl_exception *self)
{
    if (self->do_free)
        free(self->name);
    self->name = NULL;
    self->do_free = 0;
}
RL_EXPORT(MSVCR, "??1exception@std@@UAE@XZ", exc_dtor);

/* ?what@exception@std@@UBEPBDXZ : const char *what() const */
static const char *THISCALL exc_what(rl_exception *self)
{
    return self->name ? self->name : "Unknown exception";
}
RL_EXPORT(MSVCR, "?what@exception@std@@UBEPBDXZ", exc_what);

/* vftable: [0] vector deleting destructor, [1] what() -- what the base ctor
 * installs so catch(std::exception&) and virtual what() work. */
static void *THISCALL exc_vector_dtor(rl_exception *self, unsigned flags)
{
    if (flags & 2) {                          /* array: count precedes the objects */
        intptr_t *base = (intptr_t *)self - 1;
        for (intptr_t i = *base - 1; i >= 0; i--)
            exc_dtor(self + i);
        free(base);
    } else {
        exc_dtor(self);
        if (flags & 1)
            free(self);
    }
    return self;
}

const void *const rl_exception_vtable[] = {
    (const void *)exc_vector_dtor,
    (const void *)exc_what,
};

/* ---- C++ exception type name, for the unhandled-exception log (seh.c) ---- */
const char *rl_cxx_exception_name(const EXCEPTION_RECORD *rec, char *buf, size_t n)
{
    if (n)
        buf[0] = 0;
    if (!rec || rec->ExceptionCode != CXX_EXCEPTION || rec->NumberParameters != 3)
        return buf;
    if (rec->ExceptionInformation[0] < CXX_FRAME_MAGIC_VC6 ||
        rec->ExceptionInformation[0] > CXX_FRAME_MAGIC_VC8)
        return buf;
    const rl_cxx_exception_type *type =
        (const rl_cxx_exception_type *)rec->ExceptionInformation[2];
    if (!type || !type->type_info_table || !type->type_info_table->count)
        return buf;
    const rl_cxx_type_info *ti = type->type_info_table->info[0];
    if (ti && ti->type_info && ti->type_info->mangled[0]) {
        /* The mangled name begins with '.'; show it without the leading dot. */
        snprintf(buf, n, "%s", ti->type_info->mangled + 1);
    }
    return buf;
}
