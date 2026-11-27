/* Step 2b: box64 forwards OpenAL to the aarch64 libopenal.so.1 (the one
 * bundled in the port, found through LD_LIBRARY_PATH). Opens the default
 * device (ALSOFT_DRIVERS=null headless), makes a context, plays a buffer. */
#include <AL/al.h>
#include <AL/alc.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    ALCdevice *dev = alcOpenDevice(NULL);
    if (!dev) {
        printf("alcOpenDevice failed (error %#x)\n", alcGetError(NULL));
        return 1;
    }
    ALCcontext *ctx = alcCreateContext(dev, NULL);
    if (!ctx || !alcMakeContextCurrent(ctx)) {
        printf("no context\n");
        return 1;
    }
    printf("AL_VENDOR: %s\nAL_VERSION: %s\nAL_RENDERER: %s\ndevice: %s\n", alGetString(AL_VENDOR),
           alGetString(AL_VERSION), alGetString(AL_RENDERER), alcGetString(dev, ALC_DEVICE_SPECIFIER));
    short pcm[4410];
    for (int i = 0; i < 4410; i++)
        pcm[i] = (short)((i / 50) % 2 ? 8000 : -8000);
    ALuint buf, src;
    alGenBuffers(1, &buf);
    alBufferData(buf, AL_FORMAT_MONO16, pcm, sizeof pcm, 44100);
    alGenSources(1, &src);
    alSourcei(src, AL_BUFFER, (ALint)buf);
    alSourcePlay(src);
    ALint state = 0;
    alGetSourcei(src, AL_SOURCE_STATE, &state);
    int err = alGetError();
    printf("source state %s, AL error %#x\n", state == AL_PLAYING ? "AL_PLAYING" : "other", err);
    alDeleteSources(1, &src);
    alDeleteBuffers(1, &buf);
    alcMakeContextCurrent(NULL);
    alcDestroyContext(ctx);
    alcCloseDevice(dev);
    int ok = state == AL_PLAYING && !err;
    printf(ok ? "openal: OK\n" : "openal: FAIL\n");
    return !ok;
}
