/* msvcp90: the std::basic_string<char> members the game links against
 * (Visual C++ 2008 release ABI, _SECURE_SCL on, no iterator debugging).
 *
 * Layout, confirmed in Engine.dll (cmp [eax+0x18], 0x10 ; jb inline ;
 * mov eax, [eax+4]) and Theora.dll: 28 bytes,
 *    +0  allocator (empty, unused)
 *    +4  union { char _Buf[16]; char *_Ptr; }
 *    +20 _Mysize   +24 _Myres (capacity; inline buffer while < 16)
 * Members are thiscall (this in ECX, callee pops). A std::string returned by
 * value comes back through a hidden pointer: first stack argument of a
 * cdecl function, or the first stack argument after `this` for a member,
 * and the pointer is returned in EAX. These are spelled out as ordinary
 * parameters rather than as struct returns, whose ABI differs in GCC.
 *
 * Errors the C++ library reports by throwing (std::out_of_range) are fatal
 * here: there is no C++ exception to throw from this side. */
#include "crt_internal.h"

#include <stdlib.h>
#include <string.h>

#define MSVCP "msvcp90.dll"

typedef struct {
    uint32_t alloc;
    union {
        char buf[16];
        char *ptr;
    } bx;
    uint32_t size;
    uint32_t res;
} msvc_string;

_Static_assert(sizeof(msvc_string) == 28, "std::string is 28 bytes");
_Static_assert(offsetof(msvc_string, bx) == 4, "_Bx");
_Static_assert(offsetof(msvc_string, size) == 20, "_Mysize");
_Static_assert(offsetof(msvc_string, res) == 24, "_Myres");

#define NPOS ((size_t)-1)
#define SSO_CAP 15
#define MAX_SIZE 0x7ffffffeu

static inline char *str_data(msvc_string *s) { return s->res > SSO_CAP ? s->bx.ptr : s->bx.buf; }
static inline const char *str_cdata(const msvc_string *s) { return s->res > SSO_CAP ? s->bx.ptr : s->bx.buf; }

static void str_init(msvc_string *s)
{
    s->alloc = 0;
    s->size = 0;
    s->res = SSO_CAP;
    s->bx.buf[0] = 0;
}

static void str_free(msvc_string *s)
{
    if (s->res > SSO_CAP)
        free(s->bx.ptr);
    str_init(s);
}

/* Makes room for n characters, keeping the contents. The new capacity
 * follows the library's _Copy: round up to a multiple of 16 minus one, but
 * grow by at least half the old capacity. */
static void str_reserve(msvc_string *s, size_t n)
{
    if (n <= s->res)
        return;
    if (n > MAX_SIZE)
        rl_fatal("msvcp90: std::length_error (string too long)");
    size_t newres = n | 15;
    if (newres / 3 < s->res / 2)
        newres = s->res + s->res / 2;
    if (newres > MAX_SIZE)
        newres = n;
    char *p = crt_alloc(newres + 1);
    memcpy(p, str_cdata(s), s->size);
    p[s->size] = 0;
    if (s->res > SSO_CAP)
        free(s->bx.ptr);
    s->bx.ptr = p;
    s->res = (uint32_t)newres;
}

/* The source may point into the string itself (s.append(s.c_str())): keep
 * it as an offset while the buffer may move. */
static int points_inside(const msvc_string *s, const char *p)
{
    const char *d = str_cdata(s);
    return p >= d && p < d + s->size + 1;
}

static void str_assign(msvc_string *s, const char *p, size_t n)
{
    size_t off = 0;
    int inside = points_inside(s, p);
    if (inside)
        off = (size_t)(p - str_cdata(s));
    str_reserve(s, n);
    char *d = str_data(s);
    memmove(d, inside ? d + off : p, n);
    s->size = (uint32_t)n;
    d[n] = 0;
}

static void str_append(msvc_string *s, const char *p, size_t n)
{
    size_t off = 0;
    int inside = points_inside(s, p);
    if (inside)
        off = (size_t)(p - str_cdata(s));
    if (n > MAX_SIZE - s->size)
        rl_fatal("msvcp90: std::length_error (string too long)");
    str_reserve(s, s->size + n);
    char *d = str_data(s);
    memmove(d + s->size, inside ? d + off : p, n);
    s->size += (uint32_t)n;
    d[s->size] = 0;
}

/* ---- Members (thiscall) ---- */

static msvc_string *THISCALL str_ctor_default(msvc_string *s)
{
    str_init(s);
    return s;
}
RL_EXPORT(MSVCP, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@XZ", str_ctor_default);

static msvc_string *THISCALL str_ctor_cstr(msvc_string *s, const char *p)
{
    str_init(s);
    str_assign(s, p, strlen(p));
    return s;
}
RL_EXPORT(MSVCP, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@PBD@Z", str_ctor_cstr);

static msvc_string *THISCALL str_ctor_copy(msvc_string *s, const msvc_string *rhs)
{
    str_init(s);
    str_assign(s, str_cdata(rhs), rhs->size);
    return s;
}
RL_EXPORT(MSVCP, "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@ABV01@@Z", str_ctor_copy);

static void THISCALL str_dtor(msvc_string *s) { str_free(s); }
RL_EXPORT(MSVCP, "??1?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@XZ", str_dtor);

static msvc_string *THISCALL str_assign_op(msvc_string *s, const msvc_string *rhs)
{
    if (s != rhs)
        str_assign(s, str_cdata(rhs), rhs->size);
    return s;
}
RL_EXPORT(MSVCP, "??4?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV01@ABV01@@Z", str_assign_op);

static msvc_string *THISCALL str_plus_eq_str(msvc_string *s, const msvc_string *rhs)
{
    str_append(s, str_cdata(rhs), rhs->size);
    return s;
}
RL_EXPORT(MSVCP, "??Y?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV01@ABV01@@Z", str_plus_eq_str);

static msvc_string *THISCALL str_plus_eq_cstr(msvc_string *s, const char *p)
{
    str_append(s, p, strlen(p));
    return s;
}
RL_EXPORT(MSVCP, "??Y?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV01@PBD@Z", str_plus_eq_cstr);
RL_EXPORT(MSVCP, "?append@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV12@PBD@Z", str_plus_eq_cstr);

/* size_type find(const char *ptr, size_type off = 0) const */
static size_t THISCALL str_find_cstr(const msvc_string *s, const char *p, size_t off)
{
    size_t count = strlen(p);
    if (count == 0 && off <= s->size)
        return off;
    if (off < s->size) {
        size_t room = s->size - off;
        if (count <= room) {
            const char *d = str_cdata(s);
            for (size_t i = off; i + count <= s->size; i++)
                if (d[i] == p[0] && !memcmp(d + i, p, count))
                    return i;
        }
    }
    return NPOS;
}
RL_EXPORT(MSVCP, "?find@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBEIPBDI@Z", str_find_cstr);

/* string substr(size_type pos = 0, size_type n = npos) const; hidden result pointer first. */
static msvc_string *THISCALL str_substr(const msvc_string *s, msvc_string *ret, size_t pos, size_t n)
{
    if (pos > s->size)
        rl_fatal("msvcp90: std::out_of_range (invalid string position)");
    size_t count = s->size - pos < n ? s->size - pos : n;
    str_init(ret);
    str_assign(ret, str_cdata(s) + pos, count);
    return ret;
}
RL_EXPORT(MSVCP, "?substr@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QBE?AV12@II@Z", str_substr);

/* ---- Free functions (cdecl) ---- */

static int str_equals(const msvc_string *a, const char *b, size_t blen)
{
    return a->size == blen && !memcmp(str_cdata(a), b, blen);
}

static uint8_t CDECL str_op_eq_str(const msvc_string *a, const msvc_string *b)
{
    return str_equals(a, str_cdata(b), b->size);
}
RL_EXPORT(MSVCP, "??$?8DU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA_NABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@0@Z", str_op_eq_str);

static uint8_t CDECL str_op_ne_cstr(const msvc_string *a, const char *b)
{
    return !str_equals(a, b, strlen(b));
}
RL_EXPORT(MSVCP, "??$?9DU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA_NABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@PBD@Z", str_op_ne_cstr);

/* operator+: reserve the total once, then append both parts. */
static msvc_string *concat(msvc_string *ret, const char *a, size_t alen, const char *b, size_t blen)
{
    str_init(ret);
    if (alen > MAX_SIZE - blen)
        rl_fatal("msvcp90: std::length_error (string too long)");
    str_reserve(ret, alen + blen);
    str_append(ret, a, alen);
    str_append(ret, b, blen);
    return ret;
}

static msvc_string *CDECL str_plus_str_str(msvc_string *ret, const msvc_string *a, const msvc_string *b)
{
    return concat(ret, str_cdata(a), a->size, str_cdata(b), b->size);
}
RL_EXPORT(MSVCP, "??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@ABV10@0@Z", str_plus_str_str);

static msvc_string *CDECL str_plus_str_cstr(msvc_string *ret, const msvc_string *a, const char *b)
{
    return concat(ret, str_cdata(a), a->size, b, strlen(b));
}
RL_EXPORT(MSVCP, "??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@ABV10@PBD@Z", str_plus_str_cstr);

static msvc_string *CDECL str_plus_cstr_str(msvc_string *ret, const char *a, const msvc_string *b)
{
    return concat(ret, a, strlen(a), str_cdata(b), b->size);
}
RL_EXPORT(MSVCP, "??$?HDU?$char_traits@D@std@@V?$allocator@D@1@@std@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@0@PBDABV10@@Z", str_plus_cstr_str);
