/* openal32: the OpenAL 1.1 API, forwarded to the host's libopenal.
 *
 * The game ships its own OpenAL32.dll (a DirectSound/waveOut
 * implementation); runeloader replaces it. ALAudio.dll imports 25 core
 * functions directly and resolves nothing through GetProcAddress,
 * alGetProcAddress or alcGetProcAddress (it has no EAX/EFX support). It
 * opens "DirectSound3D" or "" and creates its context with
 * ALC_FREQUENCY 44100.
 *
 * Every export is a CDECL wrapper built with -mstackrealign: PE code keeps
 * the stack only 4-byte aligned, which host code built for the i386 SysV
 * ABI may not survive, so host function addresses are never handed out
 * (alGetProcAddress returns the wrappers). Extensions that would need
 * entry points we do not export (EAX, EFX, ...) are reported absent. */
#define _GNU_SOURCE
#include "rl.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DLL "openal32.dll"

#define WRAP(ret, name, params, args)                       \
    static ret CDECL oal_##name params { return name args; } \
    RL_EXPORT(DLL, #name, oal_##name)
#define WRAPV(name, params, args)                            \
    static void CDECL oal_##name params { name args; }        \
    RL_EXPORT(DLL, #name, oal_##name)

/* ---- Extensions ---- */

/* Extensions that only add enums or formats, so they work with the
 * functions exported here. */
static const char *const al_ext_ok[] = {
    "AL_EXT_FLOAT32", "AL_EXT_DOUBLE", "AL_EXT_MCFORMATS", "AL_EXT_OFFSET",
    "AL_EXT_LINEAR_DISTANCE", "AL_EXT_EXPONENT_DISTANCE", "AL_EXT_IMA4",
    "AL_EXT_ALAW", "AL_EXT_MULAW", "AL_EXT_MULAW_MCFORMATS",
    "AL_EXT_source_distance_model", "AL_LOKI_quadriphonic",
    "AL_SOFT_loop_points", "AL_SOFT_direct_channels", NULL,
};
static const char *const alc_ext_ok[] = {
    "ALC_ENUMERATION_EXT", "ALC_ENUMERATE_ALL_EXT", "ALC_EXT_CAPTURE",
    "ALC_EXT_disconnect", NULL,
};

static int ext_allowed(const char *const *list, const char *name, size_t len)
{
    for (int i = 0; list[i]; i++)
        if (strlen(list[i]) == len && !strncasecmp(list[i], name, len))
            return 1;
    return 0;
}

/* The host's extension string without the extensions we cannot offer.
 * The buffer stays valid for the process, like the host's string. */
static const char *filter_extensions(const char *host, const char *const *list, char *buf, size_t size,
                                     pthread_mutex_t *lock)
{
    if (!host)
        return NULL;
    pthread_mutex_lock(lock);
    size_t o = 0;
    for (const char *p = host; *p;) {
        while (*p == ' ')
            p++;
        const char *e = p;
        while (*e && *e != ' ')
            e++;
        size_t len = (size_t)(e - p);
        if (len && ext_allowed(list, p, len) && o + len + 2 < size) {
            if (o)
                buf[o++] = ' ';
            memcpy(buf + o, p, len);
            o += len;
        }
        p = e;
    }
    buf[o] = 0;
    pthread_mutex_unlock(lock);
    return buf;
}

static ALboolean CDECL oal_alIsExtensionPresent(const ALchar *name)
{
    if (!name)
        return AL_FALSE;
    if (!ext_allowed(al_ext_ok, name, strlen(name))) {
        DEBUG("alIsExtensionPresent(%s): reported absent", name);
        return AL_FALSE;
    }
    return alIsExtensionPresent(name);
}
RL_EXPORT(DLL, "alIsExtensionPresent", oal_alIsExtensionPresent);

static ALCboolean CDECL oal_alcIsExtensionPresent(ALCdevice *dev, const ALCchar *name)
{
    if (!name)
        return ALC_FALSE;
    if (!ext_allowed(alc_ext_ok, name, strlen(name))) {
        DEBUG("alcIsExtensionPresent(%s): reported absent", name);
        return ALC_FALSE;
    }
    return alcIsExtensionPresent(dev, name);
}
RL_EXPORT(DLL, "alcIsExtensionPresent", oal_alcIsExtensionPresent);

static const ALchar *CDECL oal_alGetString(ALenum param)
{
    static char buf[2048];
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    const ALchar *s = alGetString(param);
    if (param == AL_EXTENSIONS)
        return filter_extensions(s, al_ext_ok, buf, sizeof buf, &lock);
    return s;
}
RL_EXPORT(DLL, "alGetString", oal_alGetString);

static const ALCchar *CDECL oal_alcGetString(ALCdevice *dev, ALCenum param)
{
    static char buf[2048];
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    const ALCchar *s = alcGetString(dev, param);
    if (param == ALC_EXTENSIONS)
        return filter_extensions(s, alc_ext_ok, buf, sizeof buf, &lock);
    return s;
}
RL_EXPORT(DLL, "alcGetString", oal_alcGetString);

/* Our own exports, so callers get wrappers, never host addresses. */
static void *CDECL oal_alGetProcAddress(const ALchar *name)
{
    const struct rl_export *e = name ? rl_builtin_lookup(DLL, name, 0) : NULL;
    if (!e)
        DEBUG("alGetProcAddress(%s): not available", name ? name : "(null)");
    return e ? e->addr : NULL;
}
RL_EXPORT(DLL, "alGetProcAddress", oal_alGetProcAddress);

static void *CDECL oal_alcGetProcAddress(ALCdevice *dev, const ALCchar *name)
{
    return oal_alGetProcAddress(name);
}
RL_EXPORT(DLL, "alcGetProcAddress", oal_alcGetProcAddress);

/* ---- Devices and contexts ----
 * The game names a Windows device ("DirectSound3D"); the host's default
 * device (or RL_AL_DEVICE) is what exists here. */

static ALCdevice *CDECL oal_alcOpenDevice(const ALCchar *name)
{
    const char *dev = getenv("RL_AL_DEVICE");
    if (dev && !*dev)
        dev = NULL;
    INFO("alcOpenDevice(\"%s\"): opening %s%s%s", name ? name : "(null)", dev ? "\"" : "",
         dev ? dev : "the default device", dev ? "\"" : "");
    ALCdevice *d = alcOpenDevice(dev);
    if (!d)
        WARN("alcOpenDevice failed");
    return d;
}
RL_EXPORT(DLL, "alcOpenDevice", oal_alcOpenDevice);

WRAP(ALCboolean, alcCloseDevice, (ALCdevice *d), (d));
WRAP(ALCcontext *, alcCreateContext, (ALCdevice *d, const ALCint *attrs), (d, attrs));
WRAP(ALCboolean, alcMakeContextCurrent, (ALCcontext *c), (c));
WRAPV(alcProcessContext, (ALCcontext *c), (c));
WRAPV(alcSuspendContext, (ALCcontext *c), (c));
WRAPV(alcDestroyContext, (ALCcontext *c), (c));
WRAP(ALCcontext *, alcGetCurrentContext, (void), ());
WRAP(ALCdevice *, alcGetContextsDevice, (ALCcontext *c), (c));
WRAP(ALCenum, alcGetError, (ALCdevice *d), (d));
WRAP(ALCenum, alcGetEnumValue, (ALCdevice *d, const ALCchar *name), (d, name));
WRAPV(alcGetIntegerv, (ALCdevice *d, ALCenum p, ALCsizei n, ALCint *v), (d, p, n, v));
WRAP(ALCdevice *, alcCaptureOpenDevice, (const ALCchar *name, ALCuint freq, ALCenum fmt, ALCsizei size),
     (name, freq, fmt, size));
WRAP(ALCboolean, alcCaptureCloseDevice, (ALCdevice *d), (d));
WRAPV(alcCaptureStart, (ALCdevice *d), (d));
WRAPV(alcCaptureStop, (ALCdevice *d), (d));
WRAPV(alcCaptureSamples, (ALCdevice *d, ALCvoid *buf, ALCsizei n), (d, buf, n));

/* ---- State ---- */

WRAPV(alEnable, (ALenum c), (c));
WRAPV(alDisable, (ALenum c), (c));
WRAP(ALboolean, alIsEnabled, (ALenum c), (c));
WRAPV(alGetBooleanv, (ALenum p, ALboolean *v), (p, v));
WRAPV(alGetIntegerv, (ALenum p, ALint *v), (p, v));
WRAPV(alGetFloatv, (ALenum p, ALfloat *v), (p, v));
WRAPV(alGetDoublev, (ALenum p, ALdouble *v), (p, v));
WRAP(ALboolean, alGetBoolean, (ALenum p), (p));
WRAP(ALint, alGetInteger, (ALenum p), (p));
WRAP(ALfloat, alGetFloat, (ALenum p), (p));
WRAP(ALdouble, alGetDouble, (ALenum p), (p));
WRAP(ALenum, alGetError, (void), ());
WRAP(ALenum, alGetEnumValue, (const ALchar *name), (name));
WRAPV(alDopplerFactor, (ALfloat v), (v));
WRAPV(alDopplerVelocity, (ALfloat v), (v));
WRAPV(alSpeedOfSound, (ALfloat v), (v));
WRAPV(alDistanceModel, (ALenum v), (v));

/* ---- Listener ---- */

WRAPV(alListenerf, (ALenum p, ALfloat v), (p, v));
WRAPV(alListener3f, (ALenum p, ALfloat a, ALfloat b, ALfloat c), (p, a, b, c));
WRAPV(alListenerfv, (ALenum p, const ALfloat *v), (p, v));
WRAPV(alListeneri, (ALenum p, ALint v), (p, v));
WRAPV(alListener3i, (ALenum p, ALint a, ALint b, ALint c), (p, a, b, c));
WRAPV(alListeneriv, (ALenum p, const ALint *v), (p, v));
WRAPV(alGetListenerf, (ALenum p, ALfloat *v), (p, v));
WRAPV(alGetListener3f, (ALenum p, ALfloat *a, ALfloat *b, ALfloat *c), (p, a, b, c));
WRAPV(alGetListenerfv, (ALenum p, ALfloat *v), (p, v));
WRAPV(alGetListeneri, (ALenum p, ALint *v), (p, v));
WRAPV(alGetListener3i, (ALenum p, ALint *a, ALint *b, ALint *c), (p, a, b, c));
WRAPV(alGetListeneriv, (ALenum p, ALint *v), (p, v));

/* ---- Sources ---- */

WRAPV(alGenSources, (ALsizei n, ALuint *s), (n, s));
WRAPV(alDeleteSources, (ALsizei n, const ALuint *s), (n, s));
WRAP(ALboolean, alIsSource, (ALuint s), (s));
WRAPV(alSourcef, (ALuint s, ALenum p, ALfloat v), (s, p, v));
WRAPV(alSource3f, (ALuint s, ALenum p, ALfloat a, ALfloat b, ALfloat c), (s, p, a, b, c));
WRAPV(alSourcefv, (ALuint s, ALenum p, const ALfloat *v), (s, p, v));
WRAPV(alSourcei, (ALuint s, ALenum p, ALint v), (s, p, v));
WRAPV(alSource3i, (ALuint s, ALenum p, ALint a, ALint b, ALint c), (s, p, a, b, c));
WRAPV(alSourceiv, (ALuint s, ALenum p, const ALint *v), (s, p, v));
WRAPV(alGetSourcef, (ALuint s, ALenum p, ALfloat *v), (s, p, v));
WRAPV(alGetSource3f, (ALuint s, ALenum p, ALfloat *a, ALfloat *b, ALfloat *c), (s, p, a, b, c));
WRAPV(alGetSourcefv, (ALuint s, ALenum p, ALfloat *v), (s, p, v));
WRAPV(alGetSourcei, (ALuint s, ALenum p, ALint *v), (s, p, v));
WRAPV(alGetSource3i, (ALuint s, ALenum p, ALint *a, ALint *b, ALint *c), (s, p, a, b, c));
WRAPV(alGetSourceiv, (ALuint s, ALenum p, ALint *v), (s, p, v));
WRAPV(alSourcePlayv, (ALsizei n, const ALuint *s), (n, s));
WRAPV(alSourceStopv, (ALsizei n, const ALuint *s), (n, s));
WRAPV(alSourceRewindv, (ALsizei n, const ALuint *s), (n, s));
WRAPV(alSourcePausev, (ALsizei n, const ALuint *s), (n, s));
WRAPV(alSourcePlay, (ALuint s), (s));
WRAPV(alSourceStop, (ALuint s), (s));
WRAPV(alSourceRewind, (ALuint s), (s));
WRAPV(alSourcePause, (ALuint s), (s));
WRAPV(alSourceQueueBuffers, (ALuint s, ALsizei n, const ALuint *b), (s, n, b));
WRAPV(alSourceUnqueueBuffers, (ALuint s, ALsizei n, ALuint *b), (s, n, b));

/* ---- Buffers ---- */

WRAPV(alGenBuffers, (ALsizei n, ALuint *b), (n, b));
WRAPV(alDeleteBuffers, (ALsizei n, const ALuint *b), (n, b));
WRAP(ALboolean, alIsBuffer, (ALuint b), (b));
WRAPV(alBufferData, (ALuint b, ALenum fmt, const ALvoid *data, ALsizei size, ALsizei freq),
      (b, fmt, data, size, freq));
WRAPV(alBufferf, (ALuint b, ALenum p, ALfloat v), (b, p, v));
WRAPV(alBuffer3f, (ALuint b, ALenum p, ALfloat x, ALfloat y, ALfloat z), (b, p, x, y, z));
WRAPV(alBufferfv, (ALuint b, ALenum p, const ALfloat *v), (b, p, v));
WRAPV(alBufferi, (ALuint b, ALenum p, ALint v), (b, p, v));
WRAPV(alBuffer3i, (ALuint b, ALenum p, ALint x, ALint y, ALint z), (b, p, x, y, z));
WRAPV(alBufferiv, (ALuint b, ALenum p, const ALint *v), (b, p, v));
WRAPV(alGetBufferf, (ALuint b, ALenum p, ALfloat *v), (b, p, v));
WRAPV(alGetBuffer3f, (ALuint b, ALenum p, ALfloat *x, ALfloat *y, ALfloat *z), (b, p, x, y, z));
WRAPV(alGetBufferfv, (ALuint b, ALenum p, ALfloat *v), (b, p, v));
WRAPV(alGetBufferi, (ALuint b, ALenum p, ALint *v), (b, p, v));
WRAPV(alGetBuffer3i, (ALuint b, ALenum p, ALint *x, ALint *y, ALint *z), (b, p, x, y, z));
WRAPV(alGetBufferiv, (ALuint b, ALenum p, ALint *v), (b, p, v));
