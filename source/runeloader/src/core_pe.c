/* PE32 image loader: maps the game's .exe and .dll files, applies base
 * relocations, binds imports to other PE modules or to runeloader's
 * built-in DLLs, and runs DllMain. Imports runeloader does not implement
 * are bound to stubs that report the missing function when called. */
#include "rl.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

typedef struct {
    WORD e_magic;
    BYTE pad[0x3a];
    LONG e_lfanew;
} IMAGE_DOS_HEADER;

typedef struct {
    WORD Machine, NumberOfSections;
    DWORD TimeDateStamp, PointerToSymbolTable, NumberOfSymbols;
    WORD SizeOfOptionalHeader, Characteristics;
} IMAGE_FILE_HEADER;

typedef struct { DWORD VirtualAddress, Size; } IMAGE_DATA_DIRECTORY;

typedef struct {
    WORD Magic;
    BYTE MajorLinkerVersion, MinorLinkerVersion;
    DWORD SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData;
    DWORD AddressOfEntryPoint, BaseOfCode, BaseOfData, ImageBase;
    DWORD SectionAlignment, FileAlignment;
    WORD MajorOperatingSystemVersion, MinorOperatingSystemVersion;
    WORD MajorImageVersion, MinorImageVersion;
    WORD MajorSubsystemVersion, MinorSubsystemVersion;
    DWORD Win32VersionValue, SizeOfImage, SizeOfHeaders, CheckSum;
    WORD Subsystem, DllCharacteristics;
    DWORD SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit;
    DWORD LoaderFlags, NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[16];
} IMAGE_OPTIONAL_HEADER32;

typedef struct {
    DWORD Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER32 OptionalHeader;
} IMAGE_NT_HEADERS32;

typedef struct {
    BYTE Name[8];
    DWORD VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData;
    DWORD PointerToRelocations, PointerToLinenumbers;
    WORD NumberOfRelocations, NumberOfLinenumbers;
    DWORD Characteristics;
} IMAGE_SECTION_HEADER;

typedef struct {
    DWORD OriginalFirstThunk, TimeDateStamp, ForwarderChain, Name, FirstThunk;
} IMAGE_IMPORT_DESCRIPTOR;

typedef struct {
    DWORD Characteristics, TimeDateStamp;
    WORD MajorVersion, MinorVersion;
    DWORD Name, Base, NumberOfFunctions, NumberOfNames;
    DWORD AddressOfFunctions, AddressOfNames, AddressOfNameOrdinals;
} IMAGE_EXPORT_DIRECTORY;

typedef struct { DWORD VirtualAddress, SizeOfBlock; } IMAGE_BASE_RELOCATION;

#define DIR_EXPORT 0
#define DIR_IMPORT 1
#define DIR_BASERELOC 5
#define DIR_TLS 9
#define SCN_MEM_EXECUTE 0x20000000u
#define SCN_MEM_READ 0x40000000u
#define SCN_MEM_WRITE 0x80000000u
#define FILE_DLL 0x2000

rl_module *rl_exe_module;
static rl_module *modules;
static pthread_mutex_t loader_lock = PTHREAD_MUTEX_INITIALIZER;   /* recursive, see init */
static int loader_lock_ready;

static void lock_loader(void)
{
    if (!loader_lock_ready) {
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&loader_lock, &a);
        loader_lock_ready = 1;
    }
    pthread_mutex_lock(&loader_lock);
}

static void unlock_loader(void) { pthread_mutex_unlock(&loader_lock); }

static IMAGE_NT_HEADERS32 *nt_headers(uint8_t *base)
{
    return (IMAGE_NT_HEADERS32 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
}

static void lower_basename(const char *path, char *out, size_t size)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/')
            b = p + 1;
    size_t i = 0;
    for (; b[i] && i + 1 < size; i++)
        out[i] = (b[i] >= 'A' && b[i] <= 'Z') ? b[i] + 32 : b[i];
    out[i] = 0;
}

/* ---- Thunks for unimplemented imports and call tracing ---- */

struct api_name { const char *dll, *name; void *target; };
static struct api_name *api_names;
static int api_count, api_cap;
int rl_trace_calls;   /* RL_TRACE=1: log every call into runeloader */

static uint8_t *thunk_mem;
static size_t thunk_used, thunk_size;

extern void rl_unimpl_hook(void);
extern void rl_trace_hook(void);

static uint8_t *thunk_alloc(size_t n)
{
    if (!thunk_mem || thunk_used + n > thunk_size) {
        thunk_size = 1 << 20;
        thunk_mem = mmap(NULL, thunk_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (thunk_mem == MAP_FAILED)
            rl_fatal("cannot allocate thunk memory");
        thunk_used = 0;
    }
    uint8_t *p = thunk_mem + thunk_used;
    thunk_used += (n + 15) & ~(size_t)15;
    return p;
}

static int api_register(const char *dll, const char *name, void *target)
{
    if (api_count == api_cap) {
        api_cap = api_cap ? api_cap * 2 : 1024;
        api_names = realloc(api_names, api_cap * sizeof *api_names);
    }
    api_names[api_count].dll = strdup(dll);
    api_names[api_count].name = strdup(name);
    api_names[api_count].target = target;
    return api_count++;
}

/* push imm32; call hook  (the hook finds the index at [esp+4]) */
static uint8_t *emit_push_call(uint8_t *p, int index, void *hook)
{
    p[0] = 0x68;
    memcpy(p + 1, &index, 4);
    p[5] = 0xe8;
    int32_t rel = (int32_t)((uintptr_t)hook - (uintptr_t)(p + 10));
    memcpy(p + 6, &rel, 4);
    return p + 10;
}

static void *make_unimpl_stub(const char *dll, const char *name)
{
    int idx = api_register(dll, name, NULL);
    uint8_t *p = thunk_alloc(16);
    emit_push_call(p, idx, (void *)rl_unimpl_hook);
    return p;
}

static void *make_trace_thunk(const char *dll, const char *name, void *target)
{
    int idx = api_register(dll, name, target);
    uint8_t *p = thunk_alloc(24);
    uint8_t *q = emit_push_call(p, idx, (void *)rl_trace_hook);
    /* jmp dword ptr [slot]; slot follows */
    uint32_t slot = (uint32_t)(uintptr_t)(q + 6);
    q[0] = 0xff;
    q[1] = 0x25;
    memcpy(q + 2, &slot, 4);
    memcpy(q + 6, &target, 4);
    return p;
}

void rl_unimplemented(int index, void *caller)
{
    char where[128];
    const char *dll = index >= 0 && index < api_count ? api_names[index].dll : "?";
    const char *name = index >= 0 && index < api_count ? api_names[index].name : "?";
    rl_fatal("unimplemented function %s!%s called from %s", dll, name,
             rl_addr_desc(caller, where, sizeof where));
}

#define TRACE_RING 64
static struct { int idx; void *caller; DWORD tid; } trace_ring[TRACE_RING];
static unsigned trace_pos;

void rl_trace_call(int index, void *caller, DWORD *args)
{
    unsigned slot = __atomic_fetch_add(&trace_pos, 1, __ATOMIC_RELAXED) % TRACE_RING;
    trace_ring[slot].idx = index;
    trace_ring[slot].caller = caller;
    if (rl_log_level >= RL_LOG_TRACE) {
        char where[128];
        rl_log(RL_LOG_TRACE, "call %s!%s(%08x %08x %08x %08x) from %s",
               api_names[index].dll, api_names[index].name, args[0], args[1], args[2], args[3],
               rl_addr_desc(caller, where, sizeof where));
    }
}

void rl_dump_recent_calls(void)
{
    if (!rl_trace_calls)
        return;
    ERR("last calls into runeloader (oldest first):");
    for (unsigned i = 0; i < TRACE_RING; i++) {
        unsigned s = (trace_pos + i) % TRACE_RING;
        if (!trace_ring[s].caller)
            continue;
        char where[128];
        ERR("  %s!%s from %s", api_names[trace_ring[s].idx].dll, api_names[trace_ring[s].idx].name,
            rl_addr_desc(trace_ring[s].caller, where, sizeof where));
    }
}

/* Address of a built-in export as the game should see it. */
static void *builtin_address(const char *dll, const struct rl_export *e, const char *name)
{
    if (rl_trace_calls && !(e->flags & RL_EXPORT_F_DATA))
        return make_trace_thunk(dll, name, e->addr);
    return e->addr;
}

/* ---- Module list ---- */

static rl_module *find_loaded(const char *lname)
{
    for (rl_module *m = modules; m; m = m->next)
        if (!strcmp(m->name, lname))
            return m;
    return NULL;
}

rl_module *rl_module_by_name(const char *name)
{
    char lname[64];
    lower_basename(name, lname, sizeof lname);
    if (!strchr(lname, '.') && strlen(lname) + 4 < sizeof lname)
        strcat(lname, ".dll");
    lock_loader();
    rl_module *m = find_loaded(lname);
    unlock_loader();
    return m;
}

rl_module *rl_module_by_handle(HMODULE h)
{
    if (!h)
        return rl_exe_module;
    for (rl_module *m = modules; m; m = m->next)
        if (m->base == (uint8_t *)h)
            return m;
    return NULL;
}

rl_module *rl_module_by_addr(const void *addr)
{
    const uint8_t *a = addr;
    for (rl_module *m = modules; m; m = m->next)
        if (a >= m->base && a < m->base + m->size)
            return m;
    return NULL;
}

const char *rl_addr_desc(const void *addr, char *buf, size_t size)
{
    rl_module *m = rl_module_by_addr(addr);
    if (m)
        snprintf(buf, size, "%s+0x%x", m->name, (unsigned)((const uint8_t *)addr - m->base));
    else
        snprintf(buf, size, "%p", addr);
    return buf;
}

static rl_module *new_module(const char *lname)
{
    rl_module *m = calloc(1, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", lname);
    m->refcount = 1;
    m->next = modules;
    modules = m;
    return m;
}

/* Built-in DLLs get a page with a minimal PE header so code that inspects
 * module headers finds something sane. */
static rl_module *load_builtin(const char *lname)
{
    rl_module *m = new_module(lname);
    m->builtin = 1;
    m->size = 0x1000;
    m->base = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)m->base;
    dos->e_magic = 0x5a4d;
    dos->e_lfanew = 0x40;
    IMAGE_NT_HEADERS32 *nt = nt_headers(m->base);
    nt->Signature = 0x4550;
    nt->FileHeader.Machine = 0x14c;
    nt->FileHeader.Characteristics = FILE_DLL | 0x0102;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER32);
    nt->OptionalHeader.Magic = 0x10b;
    nt->OptionalHeader.ImageBase = (DWORD)(uintptr_t)m->base;
    nt->OptionalHeader.SizeOfImage = 0x1000;
    nt->OptionalHeader.SizeOfHeaders = 0x1000;
    nt->OptionalHeader.NumberOfRvaAndSizes = 16;
    mprotect(m->base, 0x1000, PROT_READ);
    char sys[64];
    snprintf(sys, sizeof sys, "C:\\Windows\\System32\\%s", lname);
    rl_utf82w(sys, m->wpath, MAX_PATH);
    m->attached = 1;
    return m;
}

/* ---- Exports of PE modules ---- */

static void *pe_export(rl_module *m, const char *name, int depth);

static void *resolve_forwarder(const char *fwd, int depth)
{
    char dll[96], func[160];
    const char *dot = strrchr(fwd, '.');
    if (!dot || dot - fwd >= (int)sizeof dll - 5 || depth > 8)
        return NULL;
    memcpy(dll, fwd, dot - fwd);
    dll[dot - fwd] = 0;
    strcat(dll, ".dll");
    snprintf(func, sizeof func, "%s", dot + 1);
    rl_module *t = rl_module_load(dll);
    if (!t)
        return NULL;
    if (func[0] == '#')
        return rl_module_proc(t, (const char *)(uintptr_t)atoi(func + 1));
    return t->builtin ? rl_module_proc(t, func) : pe_export(t, func, depth + 1);
}

static void *pe_export(rl_module *m, const char *name, int depth)
{
    IMAGE_NT_HEADERS32 *nt = nt_headers(m->base);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[DIR_EXPORT];
    if (!dd->VirtualAddress)
        return NULL;
    IMAGE_EXPORT_DIRECTORY *ed = (IMAGE_EXPORT_DIRECTORY *)(m->base + dd->VirtualAddress);
    DWORD *funcs = (DWORD *)(m->base + ed->AddressOfFunctions);
    DWORD *names = (DWORD *)(m->base + ed->AddressOfNames);
    WORD *ords = (WORD *)(m->base + ed->AddressOfNameOrdinals);
    DWORD index;
    if (IS_INTRESOURCE(name)) {
        index = (DWORD)(uintptr_t)name - ed->Base;
        if (index >= ed->NumberOfFunctions)
            return NULL;
    } else {
        int lo = 0, hi = (int)ed->NumberOfNames - 1, found = -1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            int c = strcmp((const char *)(m->base + names[mid]), name);
            if (!c) { found = mid; break; }
            if (c < 0) lo = mid + 1; else hi = mid - 1;
        }
        if (found < 0) {   /* names should be sorted, but be lenient */
            for (DWORD i = 0; i < ed->NumberOfNames; i++)
                if (!strcmp((const char *)(m->base + names[i]), name)) { found = (int)i; break; }
            if (found < 0)
                return NULL;
        }
        index = ords[found];
    }
    DWORD rva = funcs[index];
    if (!rva)
        return NULL;
    if (rva >= dd->VirtualAddress && rva < dd->VirtualAddress + dd->Size)
        return resolve_forwarder((const char *)(m->base + rva), depth);
    return m->base + rva;
}

void *rl_module_proc(rl_module *m, const char *name)
{
    if (!m)
        return NULL;
    if (m->builtin) {
        int ord = IS_INTRESOURCE(name) ? (int)(uintptr_t)name : 0;
        const struct rl_export *e = rl_builtin_lookup(m->name, ord ? NULL : name, ord);
        if (!e) {
            DEBUG("GetProcAddress: %s!%s not implemented", m->name,
                  ord ? "(ordinal)" : name);
            return NULL;
        }
        return builtin_address(m->name, e, ord ? (e->name ? e->name : "#") : name);
    }
    return pe_export(m, name, 0);
}

/* ---- Loading PE images ---- */

static int read_file(const char *path, uint8_t **data, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *data = malloc((size_t)n);
    if (!*data || fread(*data, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(*data);
        return -1;
    }
    fclose(f);
    *size = (size_t)n;
    return 0;
}

static int relocate(uint8_t *base, IMAGE_NT_HEADERS32 *nt, int32_t delta)
{
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[DIR_BASERELOC];
    if (!dd->VirtualAddress || !dd->Size)
        return -1;
    uint8_t *p = base + dd->VirtualAddress, *end = p + dd->Size;
    while (p < end) {
        IMAGE_BASE_RELOCATION *br = (IMAGE_BASE_RELOCATION *)p;
        if (br->SizeOfBlock < sizeof *br)
            break;
        WORD *e = (WORD *)(br + 1);
        int n = (int)((br->SizeOfBlock - sizeof *br) / 2);
        for (int i = 0; i < n; i++) {
            int type = e[i] >> 12, off = e[i] & 0xfff;
            if (type == 3) {          /* IMAGE_REL_BASED_HIGHLOW */
                uint32_t *t = (uint32_t *)(base + br->VirtualAddress + off);
                *t += (uint32_t)delta;
            } else if (type != 0) {   /* 0 = padding */
                ERR("unsupported relocation type %d", type);
                return -1;
            }
        }
        p += br->SizeOfBlock;
    }
    return 0;
}

static int bind_imports(rl_module *m, IMAGE_NT_HEADERS32 *nt)
{
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[DIR_IMPORT];
    if (!dd->VirtualAddress)
        return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *id = (IMAGE_IMPORT_DESCRIPTOR *)(m->base + dd->VirtualAddress);
         id->Name; id++) {
        const char *dllname = (const char *)(m->base + id->Name);
        rl_module *dep = rl_module_load(dllname);
        char ldll[64];
        lower_basename(dllname, ldll, sizeof ldll);
        if (!dep) {
            ERR("%s: cannot load %s, needed by %s", m->name, dllname, m->name);
            return -1;
        }
        DWORD *names = (DWORD *)(m->base + (id->OriginalFirstThunk ? id->OriginalFirstThunk : id->FirstThunk));
        DWORD *iat = (DWORD *)(m->base + id->FirstThunk);
        for (int i = 0; names[i]; i++) {
            void *addr;
            char label[192];
            if (names[i] & 0x80000000u) {
                int ord = (int)(names[i] & 0xffff);
                snprintf(label, sizeof label, "#%d", ord);
                if (dep->builtin) {
                    const struct rl_export *e = rl_builtin_lookup(ldll, NULL, ord);
                    if (e && e->name)
                        snprintf(label, sizeof label, "%s", e->name);
                    addr = e ? builtin_address(ldll, e, label) : make_unimpl_stub(ldll, label);
                } else {
                    addr = pe_export(dep, (const char *)(uintptr_t)ord, 0);
                }
            } else {
                const char *fname = (const char *)(m->base + names[i] + 2);
                snprintf(label, sizeof label, "%s", fname);
                if (dep->builtin) {
                    const struct rl_export *e = rl_builtin_lookup(ldll, fname, 0);
                    addr = e ? builtin_address(ldll, e, fname) : make_unimpl_stub(ldll, fname);
                } else {
                    addr = pe_export(dep, fname, 0);
                }
            }
            if (!addr) {
                ERR("%s: %s does not export %s", m->name, dllname, label);
                return -1;
            }
            iat[i] = (DWORD)(uintptr_t)addr;
        }
    }
    return 0;
}

static void protect_sections(rl_module *m, IMAGE_NT_HEADERS32 *nt)
{
    IMAGE_SECTION_HEADER *sec = (IMAGE_SECTION_HEADER *)((uint8_t *)&nt->OptionalHeader +
                                                         nt->FileHeader.SizeOfOptionalHeader);
    int nsec = nt->FileHeader.NumberOfSections;
    DWORD align = nt->OptionalHeader.SectionAlignment;
    mprotect(m->base, 0x1000, PROT_READ);
    for (int i = 0; i < nsec; i++) {
        DWORD c = sec[i].Characteristics;
        int prot = 0;
        if (c & SCN_MEM_READ) prot |= PROT_READ;
        if (c & SCN_MEM_WRITE) prot |= PROT_WRITE;
        if (c & SCN_MEM_EXECUTE) prot |= PROT_EXEC | PROT_READ;
        DWORD vsize = sec[i].VirtualSize ? sec[i].VirtualSize : sec[i].SizeOfRawData;
        vsize = (vsize + align - 1) & ~(align - 1);
        if (vsize && (sec[i].VirtualAddress % 0x1000) == 0)
            mprotect(m->base + sec[i].VirtualAddress, vsize, prot ? prot : PROT_READ);
    }
}

static int attach(rl_module *m)
{
    if (m->attached || m->builtin || m->is_exe)
        return 1;
    m->attached = 1;
    if (!m->entry)
        return 1;
    typedef BOOL (WINAPI *dllmain_t)(HINSTANCE, DWORD, LPVOID);
    DEBUG("%s: DllMain(PROCESS_ATTACH)", m->name);
    BOOL ok = ((dllmain_t)m->entry)((HINSTANCE)m->base, DLL_PROCESS_ATTACH, NULL);
    if (!ok) {
        ERR("%s: DllMain failed", m->name);
        return 0;
    }
    return 1;
}

static rl_module *load_pe(const char *host_path, const char *lname, int is_exe)
{
    uint8_t *file;
    size_t fsize;
    if (read_file(host_path, &file, &fsize)) {
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        return NULL;
    }
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)file;
    if (fsize < sizeof *dos || dos->e_magic != 0x5a4d || dos->e_lfanew <= 0 ||
        (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > fsize) {
        ERR("%s: not a PE file", host_path);
        free(file);
        rl_set_last_error(ERROR_INVALID_DATA);
        return NULL;
    }
    IMAGE_NT_HEADERS32 *fnt = (IMAGE_NT_HEADERS32 *)(file + dos->e_lfanew);
    if (fnt->Signature != 0x4550 || fnt->FileHeader.Machine != 0x14c || fnt->OptionalHeader.Magic != 0x10b) {
        ERR("%s: not a 32-bit x86 PE image", host_path);
        free(file);
        rl_set_last_error(ERROR_INVALID_DATA);
        return NULL;
    }
    DWORD image_size = fnt->OptionalHeader.SizeOfImage;
    uint8_t *want = (uint8_t *)(uintptr_t)fnt->OptionalHeader.ImageBase;
    uint8_t *base = mmap(want, image_size, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (base != MAP_FAILED && base != want) {
        munmap(base, image_size);
        base = MAP_FAILED;
    }
    if (base == MAP_FAILED) {
        base = mmap(NULL, image_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED) {
            ERR("%s: cannot map %u bytes", host_path, image_size);
            free(file);
            rl_set_last_error(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
    }
    memcpy(base, file, fnt->OptionalHeader.SizeOfHeaders < fsize ? fnt->OptionalHeader.SizeOfHeaders : fsize);
    IMAGE_NT_HEADERS32 *nt = nt_headers(base);
    IMAGE_SECTION_HEADER *sec = (IMAGE_SECTION_HEADER *)((uint8_t *)&nt->OptionalHeader +
                                                         nt->FileHeader.SizeOfOptionalHeader);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        DWORD raw = sec[i].SizeOfRawData;
        if (sec[i].VirtualSize && raw > sec[i].VirtualSize)
            raw = sec[i].VirtualSize;
        if (raw && sec[i].PointerToRawData + raw <= fsize)
            memcpy(base + sec[i].VirtualAddress, file + sec[i].PointerToRawData, raw);
    }
    free(file);

    if (base != want) {
        if (relocate(base, nt, (int32_t)((uintptr_t)base - (uintptr_t)want))) {
            ERR("%s: cannot load at %p (wanted %p) and has no relocations", host_path, base, want);
            munmap(base, image_size);
            rl_set_last_error(ERROR_INVALID_DATA);
            return NULL;
        }
        nt->OptionalHeader.ImageBase = (DWORD)(uintptr_t)base;
        DEBUG("%s relocated to %p", lname, base);
    }
    if (nt->OptionalHeader.DataDirectory[DIR_TLS].VirtualAddress)
        WARN("%s uses implicit TLS, which runeloader does not support", lname);

    rl_module *m = new_module(lname);
    m->base = base;
    m->size = image_size;
    m->is_exe = is_exe;
    if (is_exe)
        rl_exe_module = m;   /* GetModuleHandle(NULL) during DllMain */
    snprintf(m->upath, sizeof m->upath, "%s", host_path);
    rl_path_to_win_w(host_path, m->wpath, MAX_PATH);
    if (nt->OptionalHeader.AddressOfEntryPoint)
        m->entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    INFO("loaded %s at %p", lname, base);

    if (bind_imports(m, nt)) {
        /* Leave it mapped: other modules may already reference it. */
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        m->refcount = 0;
        m->name[0] = 0;
        return NULL;
    }
    protect_sections(m, nt);
    return m;
}

/* Finds the host file for a DLL name: the exe's directory, then the current
 * directory, case-insensitively. */
static int search_dll(const char *name, char *out, size_t size)
{
    struct stat st;
    char win[2048];
    if (strchr(name, '\\') || strchr(name, '/') || strchr(name, ':')) {
        if (!rl_path_to_host_a(name, out, size) && !stat(out, &st))
            return 0;
        return -1;
    }
    if (rl_exe_module) {
        char dir[1024];
        snprintf(dir, sizeof dir, "%s", rl_exe_module->upath);
        char *slash = strrchr(dir, '/');
        if (slash)
            *slash = 0;
        snprintf(win, sizeof win, "Z:%s/%s", dir, name);
        if (!rl_path_to_host_a(win, out, size) && !stat(out, &st))
            return 0;
    }
    if (!rl_path_to_host_a(name, out, size) && !stat(out, &st))
        return 0;
    return -1;
}

rl_module *rl_module_load(const char *name)
{
    char lname[64], fname[512];
    snprintf(fname, sizeof fname, "%s", name);
    lower_basename(fname, lname, sizeof lname);
    size_t ln = strlen(lname);
    if (ln && lname[ln - 1] == '.') {
        lname[ln - 1] = 0;
        fname[strlen(fname) - 1] = 0;
    } else if (!strchr(lname, '.') && ln + 4 < sizeof lname) {
        strcat(lname, ".dll");
        strncat(fname, ".dll", sizeof fname - strlen(fname) - 1);
    }

    lock_loader();
    rl_module *m = find_loaded(lname);
    if (m) {
        m->refcount++;
        unlock_loader();
        return m;
    }
    if (rl_builtin_dll_exists(lname)) {
        m = load_builtin(lname);
        unlock_loader();
        return m;
    }
    char host[1024];
    if (search_dll(fname, host, sizeof host)) {
        unlock_loader();
        DEBUG("LoadLibrary(%s): not found", name);
        rl_set_last_error(ERROR_MOD_NOT_FOUND);
        return NULL;
    }
    m = load_pe(host, lname, 0);
    if (m && !attach(m)) {
        m->name[0] = 0;
        m = NULL;
        rl_set_last_error(ERROR_DLL_INIT_FAILED);
    }
    unlock_loader();
    return m;
}

rl_module *rl_module_load_w(LPCWSTR name)
{
    char tmp[1024];
    rl_w2utf8(name, tmp, sizeof tmp);
    return rl_module_load(tmp);
}

int rl_module_free(rl_module *m)
{
    /* Modules stay mapped: UE1 never needs a DLL to go away, and keeping
     * them avoids dangling function pointers. */
    lock_loader();
    if (m->refcount > 1)
        m->refcount--;
    unlock_loader();
    return 1;
}

void rl_modules_thread_notify(DWORD reason)
{
    typedef BOOL (WINAPI *dllmain_t)(HINSTANCE, DWORD, LPVOID);
    lock_loader();
    for (rl_module *m = modules; m; m = m->next)
        if (!m->builtin && !m->is_exe && m->entry && m->attached && !m->no_thread_calls && m->name[0])
            ((dllmain_t)m->entry)((HINSTANCE)m->base, reason, NULL);
    unlock_loader();
}

/* Loads the game executable. Its DLLs attach before this returns. */
rl_module *rl_load_exe(const char *host_path)
{
    char lname[64];
    lower_basename(host_path, lname, sizeof lname);
    lock_loader();
    /* Registered before its imports load so DLL searches find its directory. */
    rl_module *m = load_pe(host_path, lname, 1);
    unlock_loader();
    return m;
}

void rl_set_exe_path(const char *host_path)
{
    /* search_dll needs the exe directory before the exe module exists. */
    static rl_module pre;
    snprintf(pre.upath, sizeof pre.upath, "%s", host_path);
    if (!rl_exe_module)
        rl_exe_module = &pre;
}
