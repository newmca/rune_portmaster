/* ole32: COM initialisation, GUIDs, task memory and CoCreateInstance.
 *
 * Who calls what: D3DDrv.dll calls CoInitialize/CoUninitialize around its
 * DirectDraw use but creates DirectDraw with DirectDrawCreateEx from a
 * LoadLibrary'd ddraw.dll, not through COM (it imports no
 * CoCreateInstance). Core.dll's appCreateGuid calls CoCreateGuid. Only the
 * game's own OpenAL32.dll, which runeloader replaces, calls
 * CoCreateInstance. DirectDraw is still creatable through COM, by
 * forwarding to ddraw.dll's DirectDrawCreateEx; other classes are not
 * registered. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

/* ---- Apartments ---- */

static __thread int com_init_count;
static __thread DWORD com_model;

static HRESULT WINAPI ole_CoInitializeEx(LPVOID reserved, DWORD model)
{
    model &= COINIT_APARTMENTTHREADED;
    if (com_init_count) {
        if (model != com_model)
            return RPC_E_CHANGED_MODE;
        com_init_count++;
        return S_FALSE;
    }
    com_model = model;
    com_init_count = 1;
    return S_OK;
}
RL_EXPORT("ole32.dll", "CoInitializeEx", ole_CoInitializeEx);

static HRESULT WINAPI ole_CoInitialize(LPVOID reserved)
{
    return ole_CoInitializeEx(reserved, COINIT_APARTMENTTHREADED);
}
RL_EXPORT("ole32.dll", "CoInitialize", ole_CoInitialize);

static void WINAPI ole_CoUninitialize(void)
{
    if (com_init_count > 0)
        com_init_count--;
}
RL_EXPORT("ole32.dll", "CoUninitialize", ole_CoUninitialize);

static HRESULT WINAPI ole_OleInitialize(LPVOID reserved)
{
    return ole_CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
}
RL_EXPORT("ole32.dll", "OleInitialize", ole_OleInitialize);

static void WINAPI ole_OleUninitialize(void)
{
    ole_CoUninitialize();
}
RL_EXPORT("ole32.dll", "OleUninitialize", ole_OleUninitialize);

static void WINAPI ole_CoFreeUnusedLibraries(void)
{
}
RL_EXPORT("ole32.dll", "CoFreeUnusedLibraries", ole_CoFreeUnusedLibraries);

/* ---- Task memory ---- */

static LPVOID WINAPI ole_CoTaskMemAlloc(SIZE_T size)
{
    return malloc(size ? size : 1);
}
RL_EXPORT("ole32.dll", "CoTaskMemAlloc", ole_CoTaskMemAlloc);

static LPVOID WINAPI ole_CoTaskMemRealloc(LPVOID p, SIZE_T size)
{
    if (!size) {
        free(p);
        return NULL;
    }
    return realloc(p, size);
}
RL_EXPORT("ole32.dll", "CoTaskMemRealloc", ole_CoTaskMemRealloc);

static void WINAPI ole_CoTaskMemFree(LPVOID p)
{
    free(p);
}
RL_EXPORT("ole32.dll", "CoTaskMemFree", ole_CoTaskMemFree);

/* ---- GUIDs ---- */

static HRESULT WINAPI ole_CoCreateGuid(GUID *guid)
{
    if (!guid)
        return E_INVALIDARG;
    BYTE *p = (BYTE *)guid;
    size_t done = 0;
    while (done < sizeof *guid) {
        ssize_t n = getrandom(p + done, sizeof *guid - done, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return E_FAIL;
        done += (size_t)n;
    }
    /* A version 4 (random) UUID of the RFC 4122 variant, as UuidCreate makes. */
    guid->Data3 = (WORD)((guid->Data3 & 0x0fff) | 0x4000);
    guid->Data4[0] = (BYTE)((guid->Data4[0] & 0x3f) | 0x80);
    return S_OK;
}
RL_EXPORT("ole32.dll", "CoCreateGuid", ole_CoCreateGuid);

static void guid_to_str(const GUID *g, char out[39])
{
    snprintf(out, 39, "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", (unsigned)g->Data1,
             g->Data2, g->Data3, g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4],
             g->Data4[5], g->Data4[6], g->Data4[7]);
}

static INT WINAPI ole_StringFromGUID2(REFGUID guid, LPWSTR str, INT cmax)
{
    char tmp[39];
    if (!guid || !str || cmax < 39)
        return 0;
    guid_to_str(guid, tmp);
    rl_utf82w(tmp, str, 39);
    return 39;
}
RL_EXPORT("ole32.dll", "StringFromGUID2", ole_StringFromGUID2);

static HRESULT WINAPI ole_StringFromCLSID(REFCLSID clsid, LPWSTR *str)
{
    if (!str)
        return E_INVALIDARG;
    *str = ole_CoTaskMemAlloc(39 * sizeof(WCHAR));
    if (!*str)
        return E_OUTOFMEMORY;
    ole_StringFromGUID2(clsid, *str, 39);
    return S_OK;
}
RL_EXPORT("ole32.dll", "StringFromCLSID", ole_StringFromCLSID);
RL_EXPORT("ole32.dll", "StringFromIID", ole_StringFromCLSID);

static int hexval(WCHAR c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}". */
static int parse_guid(LPCWSTR s, GUID *g)
{
    static const char shape[] = "{xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}";
    BYTE b[16];
    int nb = 0, half = -1;
    for (int i = 0; shape[i]; i++) {
        if (shape[i] != 'x') {
            if (s[i] != shape[i])
                return -1;
            continue;
        }
        int v = hexval(s[i]);
        if (v < 0)
            return -1;
        if (half < 0) {
            half = v;
        } else {
            b[nb++] = (BYTE)(half << 4 | v);
            half = -1;
        }
    }
    if (s[sizeof shape - 1])
        return -1;
    g->Data1 = (DWORD)b[0] << 24 | (DWORD)b[1] << 16 | (DWORD)b[2] << 8 | b[3];
    g->Data2 = (WORD)(b[4] << 8 | b[5]);
    g->Data3 = (WORD)(b[6] << 8 | b[7]);
    memcpy(g->Data4, b + 8, 8);
    return 0;
}

static HRESULT WINAPI ole_CLSIDFromString(LPCWSTR str, CLSID *clsid)
{
    if (!clsid)
        return E_INVALIDARG;
    if (!str) {
        memset(clsid, 0, sizeof *clsid);
        return S_OK;
    }
    if (parse_guid(str, clsid)) {
        /* ProgIDs would be looked up in HKCR; none are registered. */
        memset(clsid, 0, sizeof *clsid);
        return CO_E_CLASSSTRING;
    }
    return S_OK;
}
RL_EXPORT("ole32.dll", "CLSIDFromString", ole_CLSIDFromString);

static HRESULT WINAPI ole_IIDFromString(LPCWSTR str, IID *iid)
{
    if (!iid)
        return E_INVALIDARG;
    if (!str) {
        memset(iid, 0, sizeof *iid);
        return S_OK;
    }
    return parse_guid(str, iid) ? E_INVALIDARG : S_OK;
}
RL_EXPORT("ole32.dll", "IIDFromString", ole_IIDFromString);

/* ---- CoCreateInstance ---- */

static const CLSID CLSID_DirectDraw = { 0xd7b70ee0, 0x4340, 0x11cf, { 0xb0, 0x63, 0x00, 0x20, 0xaf, 0xc2, 0xcd, 0x35 } };
static const CLSID CLSID_DirectDraw7 = { 0x3c305196, 0x50db, 0x11d3, { 0x9c, 0xfe, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5 } };
static const IID IID_IDirectDraw7 = { 0x15e65ec0, 0x3b9c, 0x11d2, { 0xb9, 0x2f, 0x00, 0x60, 0x97, 0x97, 0xea, 0x5b } };

typedef HRESULT (WINAPI *DirectDrawCreateEx_fn)(GUID *, void **, REFIID, IUnknown *);

static HRESULT WINAPI ole_CoCreateInstance(REFCLSID clsid, IUnknown *outer, DWORD context, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!clsid || !iid)
        return E_INVALIDARG;
    if (!com_init_count)
        return CO_E_NOTINITIALIZED;
    char cs[39], is[39];
    guid_to_str(clsid, cs);
    guid_to_str(iid, is);

    if (!memcmp(clsid, &CLSID_DirectDraw, sizeof *clsid) || !memcmp(clsid, &CLSID_DirectDraw7, sizeof *clsid)) {
        if (outer)
            return CLASS_E_NOAGGREGATION;
        const struct rl_export *e = rl_builtin_lookup("ddraw.dll", "DirectDrawCreateEx", 0);
        if (!e) {
            WARN("CoCreateInstance(DirectDraw %s): ddraw.dll has no DirectDrawCreateEx", cs);
            return REGDB_E_CLASSNOTREG;
        }
        /* DirectDrawCreateEx only hands out IDirectDraw7; the caller's
         * interface comes from QueryInterface on it. */
        IUnknown *dd = NULL;
        HRESULT hr = ((DirectDrawCreateEx_fn)e->addr)(NULL, (void **)&dd, &IID_IDirectDraw7, NULL);
        if (FAILED(hr) || !dd) {
            WARN("CoCreateInstance(DirectDraw): DirectDrawCreateEx failed 0x%08x", (unsigned)hr);
            return FAILED(hr) ? hr : E_FAIL;
        }
        hr = dd->lpVtbl->QueryInterface(dd, iid, out);
        dd->lpVtbl->Release(dd);
        INFO("CoCreateInstance(DirectDraw %s, %s) = 0x%08x", cs, is, (unsigned)hr);
        return hr;
    }
    WARN("CoCreateInstance(%s, %s): class not registered", cs, is);
    return REGDB_E_CLASSNOTREG;
}
RL_EXPORT("ole32.dll", "CoCreateInstance", ole_CoCreateInstance);
