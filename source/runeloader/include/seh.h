/* Structured exception handling and the MSVC (VS2008 / msvcr90) C++
 * exception runtime for runeloader (src/seh.c, src/seh_asm.S, src/crt_eh.c,
 * src/crt_eh_asm.S).
 *
 * The dispatch, unwind and C++ handler logic follows Wine
 * (dlls/ntdll/signal_i386.c, dlls/msvcrt/except_i386.c, except.c,
 * cppexcept.h), which runeloader may reuse under the LGPL. */
#pragma once

#include "rl.h"

/* ---- NTSTATUS values used by the dispatcher/unwinder ---- */
#define STATUS_UNWIND                     0xC0000027u
#define STATUS_NONCONTINUABLE_EXCEPTION   0xC0000025u
#define STATUS_INVALID_DISPOSITION        0xC0000026u
#define STATUS_BAD_STACK                  0xC0000028u
#define STATUS_INVALID_UNWIND_TARGET      0xC0000029u

/* Exception codes win32.h does not declare, for the signal bridge. */
#define EXCEPTION_GUARD_PAGE              0x80000001u
#define EXCEPTION_DATATYPE_MISALIGNMENT   0x80000002u
#define EXCEPTION_SINGLE_STEP             0x80000004u
#define EXCEPTION_IN_PAGE_ERROR           0xC0000006u
#define EXCEPTION_INVALID_HANDLE          0xC0000008u
#define EXCEPTION_FLT_DENORMAL_OPERAND    0xC000008Du
#define EXCEPTION_FLT_DIVIDE_BY_ZERO      0xC000008Eu
#define EXCEPTION_FLT_INEXACT_RESULT      0xC000008Fu
#define EXCEPTION_FLT_INVALID_OPERATION   0xC0000090u
#define EXCEPTION_FLT_OVERFLOW            0xC0000091u
#define EXCEPTION_FLT_STACK_CHECK         0xC0000092u
#define EXCEPTION_FLT_UNDERFLOW           0xC0000093u
#define EXCEPTION_INT_OVERFLOW            0xC0000095u
#define EXCEPTION_PRIV_INSTRUCTION        0xC0000096u

/* The MSVC C++ exception marker ('msc' | 0xE0000000); win32.h has it too. */
#ifndef CXX_EXCEPTION
#define CXX_EXCEPTION CXX_EXCEPTION_CODE
#endif

/* ---- MSVC C++ exception data (what the compiler emits) ---- */
#define CXX_FRAME_MAGIC_VC6 0x19930520u
#define CXX_FRAME_MAGIC_VC7 0x19930521u
#define CXX_FRAME_MAGIC_VC8 0x19930522u
#define FUNC_DESCR_SYNCHRONOUS 1        /* /EHs: only C++ exceptions reach catch(...) */

/* HandlerType adjectives / ThrowInfo attributes */
#define TYPE_FLAG_CONST      1
#define TYPE_FLAG_VOLATILE   2
#define TYPE_FLAG_UNALIGNED  4
#define TYPE_FLAG_REFERENCE  8
/* CatchableType properties */
#define CLASS_IS_SIMPLE_TYPE         1
#define CLASS_BY_REFERENCE_ONLY      2
#define CLASS_HAS_VIRTUAL_BASE_CLASS 4

typedef struct {
    const void *vtable;
    char *name;              /* demangled name, allocated by type_info::name */
    char mangled[];          /* ".H", ".?AVFoo@@", ... */
} rl_type_info;

typedef struct {
    int this_offset;         /* mdisp */
    int vbase_descr;         /* pdisp, -1 if no virtual base */
    int vbase_offset;        /* vdisp */
} rl_this_ptr_offsets;

typedef struct {             /* CatchableType */
    UINT flags;
    const rl_type_info *type_info;
    rl_this_ptr_offsets offsets;
    unsigned int size;
    void *copy_ctor;
} rl_cxx_type_info;

typedef struct {             /* CatchableTypeArray */
    UINT count;
    const rl_cxx_type_info *info[];
} rl_cxx_type_info_table;

typedef struct {             /* ThrowInfo */
    UINT flags;
    void *destructor;        /* thiscall */
    void *custom_handler;
    const rl_cxx_type_info_table *type_info_table;
} rl_cxx_exception_type;

typedef struct {             /* UnwindMapEntry */
    int prev;
    void *handler;
} rl_unwind_info;

typedef struct {             /* HandlerType */
    UINT flags;
    const rl_type_info *type_info;
    int offset;              /* catch object, relative to the frame's EBP */
    void *handler;           /* catch funclet; returns the continuation */
} rl_catchblock_info;

typedef struct {             /* TryBlockMapEntry */
    int start_level;
    int end_level;
    int catch_level;
    UINT catchblock_count;
    const rl_catchblock_info *catchblock;
} rl_tryblock_info;

typedef struct {             /* FuncInfo */
    UINT magic;
    UINT unwind_count;
    const rl_unwind_info *unwind_table;
    UINT tryblock_count;
    const rl_tryblock_info *tryblock;
    UINT ipmap_count;
    const void *ipmap;
    const void *expect_list; /* VC7+ */
    UINT flags;              /* VC8+ */
} rl_cxx_function_descr;

/* The C++ EH registration: preceded by the function's saved ESP, followed
 * by the function's EBP slot (frame EBP == &frame->ebp). */
typedef struct {
    EXCEPTION_REGISTRATION_RECORD frame;
    int trylevel;
    DWORD ebp;
} rl_cxx_exception_frame;

/* SEH3/SEH4 (__try) registration: [-8] saved ESP, [-4] EXCEPTION_POINTERS*. */
typedef struct {
    int previousTryLevel;
    void *lpfnFilter;        /* NULL for __finally */
    void *lpfnHandler;
} rl_scopetable_entry;

typedef struct {
    int gs_cookie_offset;    /* -2: no GS cookie */
    ULONG gs_cookie_xor_offset;
    int eh_cookie_offset;
    ULONG eh_cookie_xor_offset;
    rl_scopetable_entry entries[];
} rl_eh4_scopetable;

typedef struct {
    EXCEPTION_REGISTRATION_RECORD frame;
    void *scopetable;        /* SEH4: XORed with the module's security cookie */
    int trylevel;
    DWORD _ebp;
} rl_seh_frame;

_Static_assert(sizeof(rl_cxx_type_info) == 28, "CatchableType");
_Static_assert(sizeof(rl_cxx_exception_type) == 16, "ThrowInfo");
_Static_assert(sizeof(rl_catchblock_info) == 16, "HandlerType");
_Static_assert(sizeof(rl_tryblock_info) == 20, "TryBlockMapEntry");
_Static_assert(sizeof(rl_cxx_function_descr) == 36, "FuncInfo");
_Static_assert(offsetof(rl_cxx_exception_frame, ebp) == 12, "cxx frame ebp");
_Static_assert(offsetof(rl_seh_frame, _ebp) == 16, "seh frame ebp");
_Static_assert(offsetof(rl_eh4_scopetable, entries) == 16, "EH4 scopetable");
_Static_assert(offsetof(rl_type_info, mangled) == 8, "type_info name");

/* ---- Per-thread exception state (shared by seh.c and crt_eh.c) ---- */
typedef void (CDECL *rl_terminate_fn)(void);
typedef void (CDECL *rl_se_translator_fn)(unsigned int, EXCEPTION_POINTERS *);

typedef struct rl_eh_frame_info {
    void *object;
    struct rl_eh_frame_info *next;
} rl_eh_frame_info;

/* Wine's cxx_frame_info (__CxxRegisterExceptionObject). */
typedef struct {
    rl_eh_frame_info frame_info;
    EXCEPTION_RECORD *rec;
    CONTEXT *context;
} rl_cxx_frame_info;

struct rl_seh_tls {
    EXCEPTION_RECORD   *exc_record;      /* exception of the innermost running catch */
    CONTEXT            *ctx_record;
    int                 processing_throw;
    rl_eh_frame_info   *frame_info_head; /* exception objects still in use */
    rl_terminate_fn     terminate_handler;
    rl_terminate_fn     unexpected_handler;
    rl_se_translator_fn se_translator;
    void               *throw_addr;      /* last _CxxThrowException caller (diagnostics) */
    int                 in_unhandled;
    int                 unwinding;        /* >0 while running unwind/__finally funclets */
};
struct rl_seh_tls *rl_seh_tls(void);

/* ---- Dispatcher (seh.c, seh_asm.S) ---- */

/* RaiseException (stdcall); captures the caller's context and dispatches. */
void WINAPI rl_RaiseException(DWORD code, DWORD flags, DWORD nargs, const ULONG_PTR *args);
/* RtlUnwind (stdcall): runs the handlers from the chain head down to (not
 * including) end_frame with EXCEPTION_UNWINDING and unlinks them, then
 * returns retval in EAX. end_frame NULL: exit unwind of the whole chain. */
void WINAPI rl_RtlUnwind(void *end_frame, void *target_ip, EXCEPTION_RECORD *rec, void *retval);
/* RtlCaptureContext (stdcall). */
void WINAPI rl_capture_context(CONTEXT *ctx);
/* Loads the integer registers, EFLAGS (and the x87 state when the context
 * has CONTEXT_FLOATING_POINT) and jumps to ctx->Eip on ctx->Esp. */
RL_NORETURN void rl_restore_context(CONTEXT *ctx);

/* Converts a SIGSEGV/SIGBUS/SIGILL/SIGFPE raised by PE code into a Windows
 * exception dispatched on the faulting thread: the ucontext is rewritten so
 * that returning from the signal handler enters the dispatcher on the
 * faulting stack. Returns 1 if it took the fault (the caller must return
 * from its handler), 0 if the fault is not one for SEH (not in PE code, no
 * TEB, stack exhausted, ...) and should be reported as a crash. */
int rl_seh_dispatch_signal(int sig, void *siginfo, void *ucontext);

/* ---- C++ runtime (crt_eh.c) ---- */

/* _CxxThrowException (stdcall). */
void WINAPI rl_cxx_throw(void *object, const rl_cxx_exception_type *type);
/* Name of the thrown type of a C++ exception record ("" if not C++). */
const char *rl_cxx_exception_name(const EXCEPTION_RECORD *rec, char *buf, size_t n);
/* std::terminate: runs the terminate handler, then ends the process. */
RL_NORETURN void rl_seh_terminate(const char *reason);
