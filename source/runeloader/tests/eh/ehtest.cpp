// MSVC-ABI (Visual C++ 2008) C++ exception test module for the runeloader
// "eh" package. Built with clang --target=i686-pc-windows-msvc so it emits the
// same FuncInfo/ThrowInfo tables (magic 0x19930522) and _CxxThrowException /
// __CxxFrameHandler3 / _except_handler3 calls that Rune's own modules do.
// The runeloader test driver (tests/test_eh.c) loads it with rl_module_load
// and calls these exported functions.

#define WIN32_LEAN
typedef unsigned int DWORD;

extern "C" {
// Win32 import, resolved by runeloader's kernel32.
__declspec(dllimport) void __stdcall RaiseException(DWORD, DWORD, DWORD, const unsigned long *);
}

// --- minimal std::exception matching msvcr90's layout (ctors/dtor/what are
//     runeloader exports, so declared but not defined here) ---
namespace std {
class exception {
public:
    exception() throw();
    exception(char const *const &) throw();
    exception(exception const &) throw();
    virtual ~exception() throw();
    virtual char const *what() const throw();

private:
    char const *_m_what;
    int _m_doFree;
};
}

// ---- Instrumentation: object lifetime counters ----
static int g_ctor, g_copy, g_dtor;

extern "C" __declspec(dllexport) void eh_reset_counts(void) { g_ctor = g_copy = g_dtor = 0; }
extern "C" __declspec(dllexport) void eh_get_counts(int *ctor, int *copy, int *dtor)
{
    if (ctor) *ctor = g_ctor;
    if (copy) *copy = g_copy;
    if (dtor) *dtor = g_dtor;
}

// A class with a non-trivial copy constructor and destructor.
struct Tracked {
    int val;
    explicit Tracked(int v) : val(v) { g_ctor++; }
    Tracked(const Tracked &o) : val(o.val) { g_copy++; }
    ~Tracked() { g_dtor++; }
};

// 1. throw int / catch(int)
extern "C" __declspec(dllexport) int eh_throw_catch_int(void)
{
    try { throw 7; }
    catch (int v) { return v; }
    return -1;
}

// 2a. class thrown, caught by value (copy ctor runs, both destroyed)
extern "C" __declspec(dllexport) int eh_throw_byvalue(void)
{
    try { throw Tracked(11); }
    catch (Tracked t) { return t.val; }
    return -1;
}

// 2b. class thrown, caught by const reference (no copy)
extern "C" __declspec(dllexport) int eh_throw_byref(void)
{
    try { throw Tracked(22); }
    catch (const Tracked &t) { return t.val; }
    return -1;
}

// 3. catch(...)
extern "C" __declspec(dllexport) int eh_catch_ellipsis(void)
{
    try { throw 3.5; }
    catch (...) { return 99; }
    return -1;
}

// 4. rethrow (throw;) through three frames, each with a local whose destructor
//    must run during unwinding, in order.
static int g_unwind_order[8];
static int g_unwind_n;
struct Marker {
    int id;
    explicit Marker(int i) : id(i) {}
    ~Marker() { if (g_unwind_n < 8) g_unwind_order[g_unwind_n++] = id; }
};

/* noinline so each level is its own stack frame with its own EH registration,
 * as the game's per-function guard/unguard wrappers are (not collapsed into
 * one frame by the optimizer). */
#define NOINLINE __declspec(noinline)
static NOINLINE void level3(void)
{
    Marker m(3);
    throw 500;
}
static NOINLINE void level2(void)
{
    Marker m(2);
    try { level3(); }
    catch (...) { throw; }    // rethrow
}
static NOINLINE void level1(void)
{
    Marker m(1);
    try { level2(); }
    catch (...) { throw; }    // rethrow
}

extern "C" __declspec(dllexport) int eh_rethrow(int *order, int *count)
{
    g_unwind_n = 0;
    int caught = -1;
    try { level1(); }
    catch (int v) { caught = v; }
    if (count) *count = g_unwind_n;
    for (int i = 0; order && i < g_unwind_n; i++) order[i] = g_unwind_order[i];
    return caught;
}

// 5. nested try/catch inside a catch block
extern "C" __declspec(dllexport) int eh_nested(void)
{
    int result = 0;
    try {
        throw 1;
    } catch (int outer) {
        result += outer * 100;
        try {
            throw 2;
        } catch (int inner) {
            result += inner * 10;
        }
        result += 3;
    }
    return result;   // expect 100 + 20 + 3 = 123
}

// 6. thrown by type in a callee, caught by that type in the caller
struct MyExc {
    int code;
    explicit MyExc(int c) : code(c) {}
};
static void raise_myexc(int c) { throw MyExc(c); }

extern "C" __declspec(dllexport) int eh_cross_frame(void)
{
    try { raise_myexc(0x5151); }
    catch (const MyExc &e) { return e.code; }
    catch (...) { return -1; }
    return -2;
}

// 7. std::exception-derived class caught as std::exception&
struct DerivedExc : public std::exception {
    DerivedExc() throw() {}
    virtual char const *what() const throw() { return "derived-what"; }
};

extern "C" __declspec(dllexport) int eh_std_exception(void)
{
    try { throw DerivedExc(); }
    catch (const std::exception &e) {
        const char *w = e.what();
        // return 1 if what() resolved to the derived override
        return (w[0] == 'd' && w[1] == 'e' && w[2] == 'r') ? 1 : 0;
    }
    catch (...) { return -1; }
    return -2;
}

// std::exception thrown and caught by value, using the (const char*) ctor
extern "C" __declspec(dllexport) int eh_std_what(void)
{
    try { throw std::exception("boom"); }
    catch (const std::exception &e) {
        const char *w = e.what();
        return (w[0] == 'b' && w[1] == 'o' && w[2] == 'o' && w[3] == 'm') ? 1 : 0;
    }
    return -1;
}

// 8. catch(const char*)
extern "C" __declspec(dllexport) int eh_catch_cstr(void)
{
    try { throw "hello"; }
    catch (const char *s) { return s[0]; }   // 'h' == 104
    return -1;
}

// 9. an uncaught throw (for the child-process unhandled-path test)
extern "C" __declspec(dllexport) void eh_uncaught(void)
{
    throw 0xBADBAD;
}

// Destructor that throws during unwinding -> std::terminate (child process)
extern "C" int eh_dtor_should_throw(void);
struct BadDtor {
    ~BadDtor() { if (eh_dtor_should_throw()) throw 2; }
};
extern "C" __declspec(dllexport) void eh_throw_in_dtor(void)
{
    try {
        BadDtor b;
        throw 1;     // unwinding runs ~BadDtor, which throws again -> terminate
    } catch (...) {
    }
}

// 10. __try/__except with a RaiseException (clang emits _except_handler3)
extern "C" __declspec(dllexport) int eh_seh_except(unsigned code)
{
    __try {
        RaiseException(code, 0, 0, 0);
        return -1;
    } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
        return 0x1234;
    }
}

// __except filter that inspects the code and only handles one value
extern "C" __declspec(dllexport) int eh_seh_filter(unsigned code, unsigned want)
{
    __try {
        RaiseException(code, 0, 0, 0);
        return -1;
    } __except (code == want ? 1 /*EXECUTE_HANDLER*/ : 0 /*CONTINUE_SEARCH*/) {
        return 0x77;
    }
}

// 11. __finally runs while an exception unwinds through it
static void seh_finally_inner(int *finally_ran)
{
    __try {
        RaiseException(0xABCD, 0, 0, 0);
    } __finally {
        *finally_ran = 1;
    }
}
extern "C" __declspec(dllexport) int eh_seh_finally(int *finally_ran)
{
    *finally_ran = 0;
    __try {
        seh_finally_inner(finally_ran);
        return -1;
    } __except (1) {
        return 0x55;
    }
}

// 12. _set_se_translator: a hardware fault becomes a C++ exception.
// The driver installs eh_translator via runeloader's _set_se_translator before
// calling eh_se_translate, whose body is a pure try/catch (so clang emits the
// classic x86 C++ EH frame). _set_se_translator is consulted only for
// functions whose FuncInfo is NOT FUNC_DESCR_SYNCHRONOUS, as in the game
// (Rune.exe's WinMain is /EHa); clang 14 cannot emit async FuncInfo, so
// run_eh.sh clears the synchronous bit on this one function after linking.
extern "C" __declspec(dllexport) void __cdecl eh_translator(unsigned int code, void *)
{
    throw code;   // turn the SEH code into a C++ int exception
}
// p is passed by the driver as NULL. eh_sink (another TU) is an opaque call the
// compiler cannot prove never throws, so under /EHs it keeps the try's EH frame
// active across the store that follows; the store then faults inside the
// protected region and reaches __CxxFrameHandler3 (and the translator).
extern "C" void eh_sink(volatile int *p);
extern "C" __declspec(dllexport) int eh_se_translate(volatile int *p)
{
    try {
        eh_sink(p);
        *p = 1;       // access violation -> translator -> throw 0xC0000005
    } catch (unsigned c) {
        return (c == 0xC0000005u) ? 1 : 0;
    } catch (...) {
        return 2;
    }
    return -1;
}

