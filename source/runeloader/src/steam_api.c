/* steam_api: a stand-in for the Steamworks client the game was built
 * against (steam_api.dll of SDK ~1.2x: SteamClient012, SteamUtils005,
 * SteamUser016, STEAMAPPS_INTERFACE_VERSION005,
 * STEAMUSERSTATS_INTERFACE_VERSION010).
 *
 * Steam always "runs", the user owns the game and its DLC (Halls of
 * Valhalla; the player bought it on Steam), stats and achievements are
 * accepted and kept in memory, and callbacks are registered but never
 * fire. The flat functions are __cdecl; the interfaces are C++ objects
 * whose virtual methods use MSVC thiscall (this in ECX, the callee pops
 * its stack arguments; a method returning a class such as CSteamID takes
 * a hidden result pointer as its first stack argument and returns it).
 * Overloaded virtuals appear in the vtable in reverse declaration order
 * (MSVC), hence GetStat(float) before GetStat(int32).
 *
 * Call sites in the game (module+offset of the call, from objdump):
 *
 *   Rune.exe+0x10ed  SteamAPI_RestartAppIfNecessary(210950)  (skipped with -server)
 *   Rune.exe+0x10fa  SteamAPI_Init()   false -> "Steam must be running..." and exit
 *   Rune.exe+0x112d  SteamClient()
 *   Rune.exe+0x113f    ISteamClient  slot 21 (+0x54) SetWarningMessageHook(Rune.exe+0x100f)
 *   Rune.exe+0x1141  SteamUtils()
 *   Rune.exe+0x1150    ISteamUtils   slot 10 (+0x28) SetOverlayNotificationPosition(1)
 *   Rune.exe+0x12df  SteamAPI_Shutdown()
 *   Rune.exe+0x13a5  SteamAPI_SetMiniDumpComment(str)       (crash handler)
 *   Rune.exe+0x13b7  SteamAPI_WriteMiniDump(code, info, 0)
 *   Core.dll+0x3a01c SteamAPI_IsSteamRunning()   if false, keep the ini language
 *   Core.dll+0x3a030 SteamApps()                 if NULL, likewise
 *   Core.dll+0x3a043   ISteamApps    slot 4 (+0x10) GetCurrentGameLanguage()
 *                      german/french/italian/russian/spanish pick det/frt/itt/rut/est,
 *                      anything else int
 *   Engine.dll (the stats/achievements object, constructor at +0x445d0):
 *   +0x44421/+0x44471/+0x444c1  SteamAPI_RegisterCallback(cb, 1101/1102/1103)
 *                      UserStatsReceived/UserStatsStored/UserAchievementStored;
 *                      unregistered only if cb->m_nCallbackFlags & 1 (+0x442d0 ...)
 *   +0x43e91 ...     SteamAPI_UnregisterCallback(cb)  (also unregistered callbacks)
 *   +0x446a6         SteamUtils()
 *   +0x446b3           ISteamUtils   slot 9 (+0x24) GetAppID() -> this game's CGameID
 *   +0x44702         SteamUser()      stored, only tested for NULL (+0x440a7)
 *   +0x4470e         SteamUserStats() stored at this+0xf4, then:
 *   +0x440b4           slot 0  (+0x00) RequestCurrentStats()          bool, logged
 *   +0x43d89           slot 1  (+0x04) GetStat(name, float *)
 *   +0x43ba3/+0x43d89  slot 2  (+0x08) GetStat(name, int32 *)
 *   +0x43bc9           slot 3  (+0x0c) SetStat(name, float)
 *   +0x43be7           slot 4  (+0x10) SetStat(name, int32)
 *   +0x43d29           slot 6  (+0x18) GetAchievement(name, bool *)
 *   +0x43af3           slot 7  (+0x1c) SetAchievement(name)
 *   +0x43bfd           slot 10 (+0x28) StoreStats()                   bool
 *   +0x43f8f           slot 13 (+0x34) IndicateAchievementProgress(name, cur, max)
 *                    The stats paths run only after UserStatsReceived, which never
 *                    arrives, so the game keeps its stats to itself.
 *   +0x75f95         SteamAPI_RunCallbacks()  every tick
 *
 * Slots the game does not call and whose signature is not certain abort
 * with the interface and slot named, so a gap is obvious. */
#define _GNU_SOURCE
#include "rl.h"
#include "misc_win.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef unsigned char sbool;   /* C++ bool: one byte, returned in AL */
typedef uint32_t HSteamPipe, HSteamUser, AppId_t;
typedef uint64_t SteamAPICall_t;

#define STEAM_ID 0x0110000100000001ull   /* public universe, individual, desktop, account 1 */
#define NUM_SLOTS 48

#define DLL "steam_api.dll"

/* ---- Fake interface objects ---- */

struct steam_object {
    void **vtbl;
};

static void *client_vtbl[NUM_SLOTS], *utils_vtbl[NUM_SLOTS], *apps_vtbl[NUM_SLOTS],
            *user_vtbl[NUM_SLOTS], *stats_vtbl[NUM_SLOTS];
static struct steam_object steam_client = { client_vtbl }, steam_utils = { utils_vtbl },
                           steam_apps = { apps_vtbl }, steam_user = { user_vtbl },
                           steam_stats = { stats_vtbl };

RL_NORETURN static void slot_missing(const char *iface, int slot)
{
    rl_fatal("steam_api: %s vtable slot %d (+0x%x) is not implemented", iface, slot, slot * 4);
}

#define FOR_SLOTS(X, i)                                                               \
    X(i, 0) X(i, 1) X(i, 2) X(i, 3) X(i, 4) X(i, 5) X(i, 6) X(i, 7) X(i, 8) X(i, 9)   \
    X(i, 10) X(i, 11) X(i, 12) X(i, 13) X(i, 14) X(i, 15) X(i, 16) X(i, 17) X(i, 18)  \
    X(i, 19) X(i, 20) X(i, 21) X(i, 22) X(i, 23) X(i, 24) X(i, 25) X(i, 26) X(i, 27)  \
    X(i, 28) X(i, 29) X(i, 30) X(i, 31) X(i, 32) X(i, 33) X(i, 34) X(i, 35) X(i, 36)  \
    X(i, 37) X(i, 38) X(i, 39) X(i, 40) X(i, 41) X(i, 42) X(i, 43) X(i, 44) X(i, 45)  \
    X(i, 46) X(i, 47)
/* A stub cannot know how many arguments to pop, so it never returns. */
#define DEF_STUB(i, n) \
    static void THISCALL i##_missing_##n(void *self) { slot_missing(#i, n); }
#define REF_STUB(i, n) (void *)i##_missing_##n,

FOR_SLOTS(DEF_STUB, ISteamClient)
FOR_SLOTS(DEF_STUB, ISteamUtils)
FOR_SLOTS(DEF_STUB, ISteamApps)
FOR_SLOTS(DEF_STUB, ISteamUser)
FOR_SLOTS(DEF_STUB, ISteamUserStats)

static void *const client_missing[NUM_SLOTS] = { FOR_SLOTS(REF_STUB, ISteamClient) };
static void *const utils_missing[NUM_SLOTS] = { FOR_SLOTS(REF_STUB, ISteamUtils) };
static void *const apps_missing[NUM_SLOTS] = { FOR_SLOTS(REF_STUB, ISteamApps) };
static void *const user_missing[NUM_SLOTS] = { FOR_SLOTS(REF_STUB, ISteamUser) };
static void *const stats_missing[NUM_SLOTS] = { FOR_SLOTS(REF_STUB, ISteamUserStats) };

static pthread_mutex_t steam_lock = PTHREAD_MUTEX_INITIALIZER;
static void (CDECL *warning_hook)(int, const char *);
static time_t start_time;

/* ---- ISteamClient012 ---- */

static HSteamPipe THISCALL client_CreateSteamPipe(void *self) { return 1; }
static sbool THISCALL client_BReleaseSteamPipe(void *self, HSteamPipe p) { return 1; }
static HSteamUser THISCALL client_ConnectToGlobalUser(void *self, HSteamPipe p) { return 1; }
static HSteamUser THISCALL client_CreateLocalUser(void *self, HSteamPipe *p, int type)
{
    if (p)
        *p = 1;
    return 1;
}
static void THISCALL client_ReleaseUser(void *self, HSteamPipe p, HSteamUser u) {}
static void *THISCALL client_GetISteamUser(void *self, HSteamUser u, HSteamPipe p, const char *v) { return &steam_user; }
static void *THISCALL client_GetNull3(void *self, HSteamUser u, HSteamPipe p, const char *v) { return NULL; }
static void THISCALL client_SetLocalIPBinding(void *self, uint32_t ip, uint16_t port) {}
static void *THISCALL client_GetISteamUtils(void *self, HSteamPipe p, const char *v) { return &steam_utils; }
static void *THISCALL client_GetISteamUserStats(void *self, HSteamUser u, HSteamPipe p, const char *v) { return &steam_stats; }
static void *THISCALL client_GetISteamApps(void *self, HSteamUser u, HSteamPipe p, const char *v) { return &steam_apps; }
static void *THISCALL client_GetISteamGenericInterface(void *self, HSteamUser u, HSteamPipe p, const char *v)
{
    if (!v)
        return NULL;
    if (!strncmp(v, "SteamClient", 11))
        return &steam_client;
    if (!strncmp(v, "SteamUtils", 10))
        return &steam_utils;
    if (!strncmp(v, "SteamUser0", 10))
        return &steam_user;
    if (!strncmp(v, "STEAMUSERSTATS_", 15))
        return &steam_stats;
    if (!strncmp(v, "STEAMAPPS_", 10))
        return &steam_apps;
    WARN("steam_api: interface %s not provided", v);
    return NULL;
}
static void THISCALL client_RunFrame(void *self) {}
static uint32_t THISCALL client_GetIPCCallCount(void *self) { return 0; }
static void THISCALL client_SetWarningMessageHook(void *self, void (CDECL *fn)(int, const char *))
{
    warning_hook = fn;
}
static sbool THISCALL client_BShutdownIfAllPipesClosed(void *self) { return 0; }

/* ---- ISteamUtils005 ---- */

static uint32_t THISCALL utils_GetSecondsSinceAppActive(void *self) { return (uint32_t)(time(NULL) - start_time); }
static uint32_t THISCALL utils_GetSecondsSinceComputerActive(void *self) { return 0; }
static int THISCALL utils_GetConnectedUniverse(void *self) { return 1; /* k_EUniversePublic */ }
static uint32_t THISCALL utils_GetServerRealTime(void *self) { return (uint32_t)time(NULL); }
static const char *THISCALL utils_GetIPCountry(void *self) { return "US"; }
static sbool THISCALL utils_GetImageSize(void *self, int image, uint32_t *w, uint32_t *h) { return 0; }
static sbool THISCALL utils_GetImageRGBA(void *self, int image, uint8_t *dest, int size) { return 0; }
static sbool THISCALL utils_GetCSERIPPort(void *self, uint32_t *ip, uint16_t *port) { return 0; }
static uint8_t THISCALL utils_GetCurrentBatteryPower(void *self) { return 255; /* on AC power */ }
static uint32_t THISCALL utils_GetAppID(void *self) { return RUNE_STEAM_APPID; }
static void THISCALL utils_SetOverlayNotificationPosition(void *self, int pos) {}
static sbool THISCALL utils_IsAPICallCompleted(void *self, SteamAPICall_t call, sbool *failed)
{
    if (failed)
        *failed = 1;
    return 0;
}
static int THISCALL utils_GetAPICallFailureReason(void *self, SteamAPICall_t call)
{
    return 2;   /* k_ESteamAPICallFailureInvalidHandle */
}
static sbool THISCALL utils_GetAPICallResult(void *self, SteamAPICall_t call, void *cb, int size, int expected, sbool *failed)
{
    if (failed)
        *failed = 1;
    return 0;
}
static void THISCALL utils_RunFrame(void *self) {}
static uint32_t THISCALL utils_GetIPCCallCount(void *self) { return 0; }
static void THISCALL utils_SetWarningMessageHook(void *self, void (CDECL *fn)(int, const char *))
{
    warning_hook = fn;
}
static sbool THISCALL utils_IsOverlayEnabled(void *self) { return 0; }
static sbool THISCALL utils_BOverlayNeedsPresent(void *self) { return 0; }

/* ---- ISteamApps005 ---- */

static const char *steam_language(void)
{
    const char *l = getenv("RL_STEAM_LANGUAGE");
    return l && *l ? l : "english";
}

static sbool THISCALL apps_BIsSubscribed(void *self) { return 1; }
static sbool THISCALL apps_BIsLowViolence(void *self) { return 0; }
static sbool THISCALL apps_BIsCybercafe(void *self) { return 0; }
static sbool THISCALL apps_BIsVACBanned(void *self) { return 0; }
static const char *THISCALL apps_GetCurrentGameLanguage(void *self) { return steam_language(); }
static const char *THISCALL apps_GetAvailableGameLanguages(void *self) { return steam_language(); }
static sbool THISCALL apps_BIsSubscribedApp(void *self, AppId_t app)
{
    DEBUG("steam_api: BIsSubscribedApp(%u) = true", app);
    return 1;
}
static sbool THISCALL apps_BIsDlcInstalled(void *self, AppId_t app)
{
    DEBUG("steam_api: BIsDlcInstalled(%u) = true", app);
    return 1;
}
static uint32_t THISCALL apps_GetEarliestPurchaseUnixTime(void *self, AppId_t app) { return 1388534400u; /* 2014-01-01 */ }
static sbool THISCALL apps_BIsSubscribedFromFreeWeekend(void *self) { return 0; }
static int THISCALL apps_GetDLCCount(void *self) { return 0; }
static sbool THISCALL apps_BGetDLCDataByIndex(void *self, int i, AppId_t *app, sbool *avail, char *name, int size) { return 0; }
static void THISCALL apps_InstallDLC(void *self, AppId_t app) {}
static void THISCALL apps_UninstallDLC(void *self, AppId_t app) {}

/* ---- ISteamUser016 ---- */

static HSteamUser THISCALL user_GetHSteamUser(void *self) { return 1; }
static sbool THISCALL user_BLoggedOn(void *self) { return 1; }
/* CSteamID is a class: returned through the hidden pointer. */
static uint64_t *THISCALL user_GetSteamID(void *self, uint64_t *ret)
{
    *ret = STEAM_ID;
    return ret;
}

/* ---- ISteamUserStats010 ---- */

struct stat_entry {
    struct stat_entry *next;
    char *name;
    int is_float;
    union { int32_t i; float f; } v;
};
static struct stat_entry *stats;

struct ach_entry {
    struct ach_entry *next;
    char *name;
    uint32_t unlock_time;
};
static struct ach_entry *achievements;

static struct stat_entry *stat_find(const char *name, int create)
{
    for (struct stat_entry *s = stats; s; s = s->next)
        if (!strcmp(s->name, name))
            return s;
    if (!create)
        return NULL;
    struct stat_entry *s = calloc(1, sizeof *s);
    s->name = strdup(name);
    s->next = stats;
    stats = s;
    return s;
}

static struct ach_entry *ach_find(const char *name)
{
    for (struct ach_entry *a = achievements; a; a = a->next)
        if (!strcmp(a->name, name))
            return a;
    return NULL;
}

static sbool THISCALL stats_RequestCurrentStats(void *self) { return 1; }

static sbool THISCALL stats_GetStatFloat(void *self, const char *name, float *out)
{
    if (!name || !out)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct stat_entry *s = stat_find(name, 0);
    *out = s ? (s->is_float ? s->v.f : (float)s->v.i) : 0.0f;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_GetStatInt(void *self, const char *name, int32_t *out)
{
    if (!name || !out)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct stat_entry *s = stat_find(name, 0);
    *out = s ? (s->is_float ? (int32_t)s->v.f : s->v.i) : 0;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_SetStatFloat(void *self, const char *name, float v)
{
    if (!name)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct stat_entry *s = stat_find(name, 1);
    s->is_float = 1;
    s->v.f = v;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_SetStatInt(void *self, const char *name, int32_t v)
{
    if (!name)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct stat_entry *s = stat_find(name, 1);
    s->is_float = 0;
    s->v.i = v;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_UpdateAvgRateStat(void *self, const char *name, float count, double session)
{
    if (!name)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct stat_entry *s = stat_find(name, 1);
    s->is_float = 1;
    s->v.f = session > 0 ? (float)(count / session) : 0.0f;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_GetAchievement(void *self, const char *name, sbool *achieved)
{
    if (!name || !achieved)
        return 0;
    pthread_mutex_lock(&steam_lock);
    *achieved = ach_find(name) != NULL;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_SetAchievement(void *self, const char *name)
{
    if (!name)
        return 0;
    pthread_mutex_lock(&steam_lock);
    if (!ach_find(name)) {
        struct ach_entry *a = calloc(1, sizeof *a);
        a->name = strdup(name);
        a->unlock_time = (uint32_t)time(NULL);
        a->next = achievements;
        achievements = a;
        INFO("steam_api: achievement %s unlocked", name);
    }
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_ClearAchievement(void *self, const char *name)
{
    if (!name)
        return 0;
    pthread_mutex_lock(&steam_lock);
    for (struct ach_entry **pp = &achievements; *pp; pp = &(*pp)->next) {
        if (!strcmp((*pp)->name, name)) {
            struct ach_entry *a = *pp;
            *pp = a->next;
            free(a->name);
            free(a);
            break;
        }
    }
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_GetAchievementAndUnlockTime(void *self, const char *name, sbool *achieved, uint32_t *t)
{
    if (!name || !achieved)
        return 0;
    pthread_mutex_lock(&steam_lock);
    struct ach_entry *a = ach_find(name);
    *achieved = a != NULL;
    if (t)
        *t = a ? a->unlock_time : 0;
    pthread_mutex_unlock(&steam_lock);
    return 1;
}

static sbool THISCALL stats_StoreStats(void *self) { return 1; }
static int THISCALL stats_GetAchievementIcon(void *self, const char *name) { return 0; }
static const char *THISCALL stats_GetAchievementDisplayAttribute(void *self, const char *name, const char *key) { return ""; }
static sbool THISCALL stats_IndicateAchievementProgress(void *self, const char *name, uint32_t cur, uint32_t max)
{
    DEBUG("steam_api: achievement %s progress %u/%u", name ? name : "?", cur, max);
    return 1;
}

/* ---- Vtables ---- */

static void build_vtables(void)
{
    memcpy(client_vtbl, client_missing, sizeof client_vtbl);
    memcpy(utils_vtbl, utils_missing, sizeof utils_vtbl);
    memcpy(apps_vtbl, apps_missing, sizeof apps_vtbl);
    memcpy(user_vtbl, user_missing, sizeof user_vtbl);
    memcpy(stats_vtbl, stats_missing, sizeof stats_vtbl);

    void **c = client_vtbl;
    c[0] = (void *)client_CreateSteamPipe;
    c[1] = (void *)client_BReleaseSteamPipe;
    c[2] = (void *)client_ConnectToGlobalUser;
    c[3] = (void *)client_CreateLocalUser;
    c[4] = (void *)client_ReleaseUser;
    c[5] = (void *)client_GetISteamUser;
    c[6] = (void *)client_GetNull3;              /* GetISteamGameServer */
    c[7] = (void *)client_SetLocalIPBinding;
    c[8] = (void *)client_GetNull3;              /* GetISteamFriends */
    c[9] = (void *)client_GetISteamUtils;
    c[10] = (void *)client_GetNull3;             /* GetISteamMatchmaking */
    c[11] = (void *)client_GetNull3;             /* GetISteamMatchmakingServers */
    c[12] = (void *)client_GetISteamGenericInterface;
    c[13] = (void *)client_GetISteamUserStats;
    c[14] = (void *)client_GetNull3;             /* GetISteamGameServerStats */
    c[15] = (void *)client_GetISteamApps;
    c[16] = (void *)client_GetNull3;             /* GetISteamNetworking */
    c[17] = (void *)client_GetNull3;             /* GetISteamRemoteStorage */
    c[18] = (void *)client_GetNull3;             /* GetISteamScreenshots */
    c[19] = (void *)client_RunFrame;
    c[20] = (void *)client_GetIPCCallCount;
    c[21] = (void *)client_SetWarningMessageHook;
    c[22] = (void *)client_BShutdownIfAllPipesClosed;
    c[23] = (void *)client_GetNull3;             /* GetISteamHTTP */

    void **u = utils_vtbl;
    u[0] = (void *)utils_GetSecondsSinceAppActive;
    u[1] = (void *)utils_GetSecondsSinceComputerActive;
    u[2] = (void *)utils_GetConnectedUniverse;
    u[3] = (void *)utils_GetServerRealTime;
    u[4] = (void *)utils_GetIPCountry;
    u[5] = (void *)utils_GetImageSize;
    u[6] = (void *)utils_GetImageRGBA;
    u[7] = (void *)utils_GetCSERIPPort;
    u[8] = (void *)utils_GetCurrentBatteryPower;
    u[9] = (void *)utils_GetAppID;
    u[10] = (void *)utils_SetOverlayNotificationPosition;
    u[11] = (void *)utils_IsAPICallCompleted;
    u[12] = (void *)utils_GetAPICallFailureReason;
    u[13] = (void *)utils_GetAPICallResult;
    u[14] = (void *)utils_RunFrame;
    u[15] = (void *)utils_GetIPCCallCount;
    u[16] = (void *)utils_SetWarningMessageHook;
    u[17] = (void *)utils_IsOverlayEnabled;
    u[18] = (void *)utils_BOverlayNeedsPresent;

    void **a = apps_vtbl;
    a[0] = (void *)apps_BIsSubscribed;
    a[1] = (void *)apps_BIsLowViolence;
    a[2] = (void *)apps_BIsCybercafe;
    a[3] = (void *)apps_BIsVACBanned;
    a[4] = (void *)apps_GetCurrentGameLanguage;
    a[5] = (void *)apps_GetAvailableGameLanguages;
    a[6] = (void *)apps_BIsSubscribedApp;
    a[7] = (void *)apps_BIsDlcInstalled;
    a[8] = (void *)apps_GetEarliestPurchaseUnixTime;
    a[9] = (void *)apps_BIsSubscribedFromFreeWeekend;
    a[10] = (void *)apps_GetDLCCount;
    a[11] = (void *)apps_BGetDLCDataByIndex;
    a[12] = (void *)apps_InstallDLC;
    a[13] = (void *)apps_UninstallDLC;

    void **us = user_vtbl;
    us[0] = (void *)user_GetHSteamUser;
    us[1] = (void *)user_BLoggedOn;
    us[2] = (void *)user_GetSteamID;

    void **s = stats_vtbl;
    s[0] = (void *)stats_RequestCurrentStats;
    s[1] = (void *)stats_GetStatFloat;
    s[2] = (void *)stats_GetStatInt;
    s[3] = (void *)stats_SetStatFloat;
    s[4] = (void *)stats_SetStatInt;
    s[5] = (void *)stats_UpdateAvgRateStat;
    s[6] = (void *)stats_GetAchievement;
    s[7] = (void *)stats_SetAchievement;
    s[8] = (void *)stats_ClearAchievement;
    s[9] = (void *)stats_GetAchievementAndUnlockTime;
    s[10] = (void *)stats_StoreStats;
    s[11] = (void *)stats_GetAchievementIcon;
    s[12] = (void *)stats_GetAchievementDisplayAttribute;
    s[13] = (void *)stats_IndicateAchievementProgress;

    start_time = time(NULL);
}

static pthread_once_t vtbl_once = PTHREAD_ONCE_INIT;

static void *iface(struct steam_object *o)
{
    pthread_once(&vtbl_once, build_vtables);
    return o;
}

/* ---- Callbacks: registered, never fired ---- */

static steam_CCallbackBase **callbacks;
static int ncallbacks, cap_callbacks;

static void CDECL steam_SteamAPI_RegisterCallback(steam_CCallbackBase *cb, int id)
{
    if (!cb)
        return;
    pthread_mutex_lock(&steam_lock);
    /* steam_api sets the registered flag and the id; the SDK headers rely on it. */
    cb->m_iCallback = id;
    if (!(cb->m_nCallbackFlags & STEAM_CALLBACK_FLAG_REGISTERED)) {
        cb->m_nCallbackFlags |= STEAM_CALLBACK_FLAG_REGISTERED;
        if (ncallbacks == cap_callbacks) {
            cap_callbacks = cap_callbacks ? cap_callbacks * 2 : 16;
            callbacks = realloc(callbacks, (size_t)cap_callbacks * sizeof *callbacks);
        }
        callbacks[ncallbacks++] = cb;
    }
    pthread_mutex_unlock(&steam_lock);
    DEBUG("steam_api: callback %p registered for %d", (void *)cb, id);
}
RL_EXPORT(DLL, "SteamAPI_RegisterCallback", steam_SteamAPI_RegisterCallback);

static void CDECL steam_SteamAPI_UnregisterCallback(steam_CCallbackBase *cb)
{
    if (!cb)
        return;
    pthread_mutex_lock(&steam_lock);
    if (cb->m_nCallbackFlags & STEAM_CALLBACK_FLAG_REGISTERED) {
        cb->m_nCallbackFlags &= (BYTE)~STEAM_CALLBACK_FLAG_REGISTERED;
        for (int i = 0; i < ncallbacks; i++) {
            if (callbacks[i] == cb) {
                callbacks[i] = callbacks[--ncallbacks];
                break;
            }
        }
    }
    pthread_mutex_unlock(&steam_lock);
}
RL_EXPORT(DLL, "SteamAPI_UnregisterCallback", steam_SteamAPI_UnregisterCallback);

static void CDECL steam_SteamAPI_RegisterCallResult(steam_CCallbackBase *cb, SteamAPICall_t call)
{
}
RL_EXPORT(DLL, "SteamAPI_RegisterCallResult", steam_SteamAPI_RegisterCallResult);

static void CDECL steam_SteamAPI_UnregisterCallResult(steam_CCallbackBase *cb, SteamAPICall_t call)
{
}
RL_EXPORT(DLL, "SteamAPI_UnregisterCallResult", steam_SteamAPI_UnregisterCallResult);

static void CDECL steam_SteamAPI_RunCallbacks(void)
{
}
RL_EXPORT(DLL, "SteamAPI_RunCallbacks", steam_SteamAPI_RunCallbacks);
RL_EXPORT(DLL, "Steam_RunCallbacks", steam_SteamAPI_RunCallbacks);

/* ---- Flat API ---- */

static sbool CDECL steam_SteamAPI_Init(void)
{
    iface(&steam_client);
    INFO("steam_api: offline stand-in for app %u (%s)", RUNE_STEAM_APPID, steam_language());
    return 1;
}
RL_EXPORT(DLL, "SteamAPI_Init", steam_SteamAPI_Init);
RL_EXPORT(DLL, "SteamAPI_InitSafe", steam_SteamAPI_Init);

static void CDECL steam_SteamAPI_Shutdown(void)
{
    DEBUG("steam_api: shutdown");
}
RL_EXPORT(DLL, "SteamAPI_Shutdown", steam_SteamAPI_Shutdown);

static sbool CDECL steam_SteamAPI_IsSteamRunning(void)
{
    return 1;
}
RL_EXPORT(DLL, "SteamAPI_IsSteamRunning", steam_SteamAPI_IsSteamRunning);

static sbool CDECL steam_SteamAPI_RestartAppIfNecessary(uint32_t app)
{
    DEBUG("steam_api: RestartAppIfNecessary(%u) = false", app);
    return 0;
}
RL_EXPORT(DLL, "SteamAPI_RestartAppIfNecessary", steam_SteamAPI_RestartAppIfNecessary);

static void CDECL steam_SteamAPI_SetMiniDumpComment(const char *msg)
{
    DEBUG("steam_api: minidump comment: %s", msg ? msg : "");
}
RL_EXPORT(DLL, "SteamAPI_SetMiniDumpComment", steam_SteamAPI_SetMiniDumpComment);

static void CDECL steam_SteamAPI_WriteMiniDump(uint32_t code, void *info, uint32_t build)
{
    WARN("steam_api: the game asked for a minidump (exception 0x%08x); not written", code);
}
RL_EXPORT(DLL, "SteamAPI_WriteMiniDump", steam_SteamAPI_WriteMiniDump);

/* cdecl, so the varying argument lists of these SDK versions do not matter. */
static void CDECL steam_ignore(void)
{
}
RL_EXPORT(DLL, "SteamAPI_SetBreakpadAppID", steam_ignore);
RL_EXPORT(DLL, "SteamAPI_UseBreakpadCrashHandler", steam_ignore);
RL_EXPORT(DLL, "SteamAPI_SetTryCatchCallbacks", steam_ignore);

static HSteamPipe CDECL steam_handle_one(void)
{
    return 1;
}
RL_EXPORT(DLL, "SteamAPI_GetHSteamPipe", steam_handle_one);
RL_EXPORT(DLL, "SteamAPI_GetHSteamUser", steam_handle_one);
RL_EXPORT(DLL, "GetHSteamPipe", steam_handle_one);
RL_EXPORT(DLL, "GetHSteamUser", steam_handle_one);
RL_EXPORT(DLL, "Steam_GetHSteamUserCurrent", steam_handle_one);

static const char *CDECL steam_SteamAPI_GetSteamInstallPath(void)
{
    return "C:\\Program Files\\Steam";
}
RL_EXPORT(DLL, "SteamAPI_GetSteamInstallPath", steam_SteamAPI_GetSteamInstallPath);

static void *CDECL steam_SteamClient(void) { return iface(&steam_client); }
RL_EXPORT(DLL, "SteamClient", steam_SteamClient);
static void *CDECL steam_SteamUtils(void) { return iface(&steam_utils); }
RL_EXPORT(DLL, "SteamUtils", steam_SteamUtils);
static void *CDECL steam_SteamApps(void) { return iface(&steam_apps); }
RL_EXPORT(DLL, "SteamApps", steam_SteamApps);
static void *CDECL steam_SteamUser(void) { return iface(&steam_user); }
RL_EXPORT(DLL, "SteamUser", steam_SteamUser);
static void *CDECL steam_SteamUserStats(void) { return iface(&steam_stats); }
RL_EXPORT(DLL, "SteamUserStats", steam_SteamUserStats);

/* Interfaces this stand-in does not provide; the game imports none of them. */
static void *CDECL steam_no_interface(void) { return NULL; }
RL_EXPORT(DLL, "SteamFriends", steam_no_interface);
RL_EXPORT(DLL, "SteamMatchmaking", steam_no_interface);
RL_EXPORT(DLL, "SteamMatchmakingServers", steam_no_interface);
RL_EXPORT(DLL, "SteamNetworking", steam_no_interface);
RL_EXPORT(DLL, "SteamRemoteStorage", steam_no_interface);
RL_EXPORT(DLL, "SteamScreenshots", steam_no_interface);
RL_EXPORT(DLL, "SteamHTTP", steam_no_interface);
