#include "audio_mixer.h"
#include "host_fs.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <vector>

namespace
{
    pthread_mutex_t g_Mutex;
    pthread_once_t g_MutexOnce = PTHREAD_ONCE_INIT;

    void InitMutex()
    {
        pthread_mutexattr_t attributes;
        pthread_mutexattr_init(&attributes);
        pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&g_Mutex, &attributes);
        pthread_mutexattr_destroy(&attributes);
    }

    std::vector<CompatAudioBuffer*> g_Buffers;
    SDL_AudioDeviceID g_Device = 0;
    uint32_t g_DeviceRate = 44100;
    bool g_StartFailed = false;

    // Silent fallback clock: when no audio device can be opened, a background
    // thread mixes into a scratch buffer at the normal callback rate so buffer
    // positions, loop wraps and end-of-stream flags still advance.  The game
    // keeps running silently instead of stalling streamed music and effects.
    pthread_t g_SilentThread = 0;
    bool g_SilentThreadRunning = false;
    uint32_t g_SilentRate = 44100;

    // Optional driver override / callback timing trace, configured by
    // CompatAudioMixerSetDriver() and CompatAudioMixerSetTrace() before Start.
    char g_RequestedDriver[32] = {};
    bool g_AudioTraceEnabled = false;
    uint64_t g_TraceCallbacks = 0;
    uint64_t g_TraceFirstNs = 0;
    uint64_t g_TraceLastNs = 0;
    uint64_t g_TraceMinNs = 0;
    uint64_t g_TraceMaxNs = 0;

    uint64_t MonotonicNanoseconds()
    {
        struct timespec ts = {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull +
               static_cast<uint64_t>(ts.tv_nsec);
    }

    float ReadSample(const uint8_t* const data, const uint32_t frame,
                      const uint16_t channels, const uint16_t bitsPerSample,
                      const uint32_t channel)
    {
        const uint32_t bytesPerSample = bitsPerSample / 8u;
        const size_t index =
            (static_cast<size_t>(frame) * channels + channel) * bytesPerSample;
        const uint8_t* const p = data + index;
        if (bitsPerSample == 16)
        {
            int16_t value = 0;
            std::memcpy(&value, p, sizeof(value));
            return static_cast<float>(value);
        }
        // 8-bit PCM is unsigned with 128 as the center value.
        return (static_cast<float>(p[0]) - 128.0f) * 256.0f;
    }

    void MixBufferLocked(CompatAudioBuffer* const buffer,
                          std::vector<int32_t>& accum,
                          const uint32_t frames, const uint32_t deviceRate)
    {
        const uint32_t bytesPerSample = buffer->bitsPerSample / 8u;
        const uint32_t frameBytes = buffer->channels * bytesPerSample;
        const uint32_t totalFrames = buffer->byteLength / frameBytes;
        const double rate = buffer->frequency
            ? static_cast<double>(buffer->frequency)
            : static_cast<double>(buffer->sampleRate);
        const double step = rate / static_cast<double>(deviceRate);

        const float volumeGain = CompatAudioVolumeToGain(buffer->volume);
        float leftGain = 1.0f;
        float rightGain = 1.0f;
        CompatAudioPanToGains(buffer->pan, &leftGain, &rightGain);
        leftGain *= volumeGain;
        rightGain *= volumeGain;

        const bool looping =
            (buffer->status & kCompatDsbStatusLooping) != 0;
        const double total = static_cast<double>(totalFrames);

        double framePosition =
            buffer->position / static_cast<double>(frameBytes);
        if (framePosition < 0.0)
            framePosition = 0.0;
        if (framePosition >= total)
        {
            if (looping)
            {
                const double wrapped = std::fmod(framePosition, total);
                buffer->loopedBytes += (framePosition - wrapped) * frameBytes;
                framePosition = wrapped;
            }
            else
            {
                buffer->position = static_cast<double>(buffer->byteLength);
                buffer->status &= ~kCompatDsbStatusPlaying;
                return;
            }
        }

        for (uint32_t i = 0; i < frames; ++i)
        {
            if (framePosition >= total)
            {
                if (!looping)
                {
                    buffer->position =
                        static_cast<double>(buffer->byteLength);
                    buffer->status &= ~kCompatDsbStatusPlaying;
                    break;
                }
                const double wrapped = std::fmod(framePosition, total);
                buffer->loopedBytes += (framePosition - wrapped) * frameBytes;
                framePosition = wrapped;
            }

            const uint32_t frame0 = static_cast<uint32_t>(framePosition);
            const double frac = framePosition - static_cast<double>(frame0);
            uint32_t frame1 = frame0 + 1u;
            if (frame1 >= totalFrames)
                frame1 = looping ? 0u : frame0;

            const float left0 = ReadSample(buffer->data, frame0,
                                            buffer->channels,
                                            buffer->bitsPerSample, 0);
            const float right0 = buffer->channels > 1
                ? ReadSample(buffer->data, frame0, buffer->channels,
                              buffer->bitsPerSample, 1)
                : left0;
            float left = left0;
            float right = right0;
            if (frac > 0.0 && frame1 != frame0)
            {
                const float left1 = ReadSample(buffer->data, frame1,
                                                buffer->channels,
                                                buffer->bitsPerSample, 0);
                const float right1 = buffer->channels > 1
                    ? ReadSample(buffer->data, frame1, buffer->channels,
                                  buffer->bitsPerSample, 1)
                    : left1;
                left = static_cast<float>(left0 + (left1 - left0) * frac);
                right = static_cast<float>(right0 + (right1 - right0) * frac);
            }

            accum[i * 2u] +=
                static_cast<int32_t>(std::lround(left * leftGain));
            accum[i * 2u + 1u] +=
                static_cast<int32_t>(std::lround(right * rightGain));

            framePosition += step;
            if (looping && framePosition >= total)
            {
                const double wrapped = std::fmod(framePosition, total);
                buffer->loopedBytes += (framePosition - wrapped) * frameBytes;
                framePosition = wrapped;
            }
        }

        if (!looping && framePosition >= total)
        {
            framePosition = total;
            buffer->status &= ~kCompatDsbStatusPlaying;
        }
        buffer->position = framePosition * static_cast<double>(frameBytes);
    }

    void MixBuffer(CompatAudioBuffer* const buffer,
                    std::vector<int32_t>& accum, const uint32_t frames,
                    const uint32_t deviceRate)
    {
        if (!buffer->data || buffer->byteLength == 0)
            return;
        if (buffer->channels != 1 && buffer->channels != 2)
            return;
        if (buffer->bitsPerSample != 8 && buffer->bitsPerSample != 16)
            return;
        if (buffer->sampleRate == 0)
            return;
        const uint32_t frameBytes =
            buffer->channels * (buffer->bitsPerSample / 8u);
        if (frameBytes == 0 || buffer->byteLength / frameBytes == 0)
            return;
        const double rate = buffer->frequency
            ? static_cast<double>(buffer->frequency)
            : static_cast<double>(buffer->sampleRate);
        if (rate <= 0.0)
            return;

        MixBufferLocked(buffer, accum, frames, deviceRate);
        buffer->lastMixTimestampNs = MonotonicNanoseconds();
    }

    void RecordAudioTrace(const uint64_t nowNs)
    {
        if (!g_AudioTraceEnabled)
            return;
        ++g_TraceCallbacks;
        if (g_TraceFirstNs == 0)
        {
            g_TraceFirstNs = nowNs;
            g_TraceLastNs = nowNs;
            return;
        }
        const uint64_t interval = nowNs - g_TraceLastNs;
        g_TraceLastNs = nowNs;
        if (g_TraceCallbacks == 1 || g_TraceMinNs == 0 || interval < g_TraceMinNs)
            g_TraceMinNs = interval;
        if (interval > g_TraceMaxNs)
            g_TraceMaxNs = interval;
        if (g_TraceCallbacks <= 40 || (g_TraceCallbacks % 100) == 0)
        {
            const double elapsedMs =
                static_cast<double>(nowNs - g_TraceFirstNs) / 1e6;
            const double averageMs =
                g_TraceCallbacks > 1
                    ? elapsedMs / static_cast<double>(g_TraceCallbacks - 1)
                    : 0.0;
            std::fprintf(stderr,
                         "audio: callback n=%llu interval=%.2fms min=%.2fms "
                         "max=%.2fms avg=%.2fms\n",
                         static_cast<unsigned long long>(g_TraceCallbacks),
                         static_cast<double>(interval) / 1e6,
                         static_cast<double>(g_TraceMinNs) / 1e6,
                         static_cast<double>(g_TraceMaxNs) / 1e6, averageMs);
            std::fflush(stderr);
        }
    }

    void MixOutput(const uint32_t frames, const uint32_t rate)
    {
        static thread_local std::vector<int16_t> scratch;
        if (scratch.size() < static_cast<size_t>(frames) * 2u)
            scratch.resize(static_cast<size_t>(frames) * 2u);
        const uint64_t nowNs = MonotonicNanoseconds();
        CompatAudioMixerMix(scratch.data(), frames, rate);
        RecordAudioTrace(nowNs);
    }

    void SDLCALL AudioCallback(void*, Uint8* stream, int length)
    {
        if (!stream || length <= 0)
            return;
        const uint32_t frames =
            static_cast<uint32_t>(length) / (2u * sizeof(int16_t));
        if (!frames)
            return;
        const uint64_t nowNs = MonotonicNanoseconds();
        CompatAudioMixerMix(reinterpret_cast<int16_t*>(stream), frames,
                             g_DeviceRate);
        RecordAudioTrace(nowNs);
    }

    void* SilentAudioThread(void*)
    {
        const uint32_t frames = 1024u;
        const uint32_t rate = g_SilentRate ? g_SilentRate : 44100u;
        const uint64_t periodNs =
            (static_cast<uint64_t>(frames) * 1000000000ull) / rate;
        struct timespec next = {};
        clock_gettime(CLOCK_MONOTONIC, &next);
        uint64_t nextNs =
            static_cast<uint64_t>(next.tv_sec) * 1000000000ull +
            static_cast<uint64_t>(next.tv_nsec);
        while (true)
        {
            CompatAudioMixerLock();
            const bool running = g_SilentThreadRunning;
            CompatAudioMixerUnlock();
            if (!running)
                break;

            nextNs += periodNs;
            struct timespec deadline = {};
            deadline.tv_sec = static_cast<time_t>(nextNs / 1000000000ull);
            deadline.tv_nsec = static_cast<long>(nextNs % 1000000000ull);
            if (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline,
                                nullptr) != 0)
                break;
            // Reset the schedule after a long stall (device suspended, debugger)
            // instead of bursting to catch up.
            struct timespec now = {};
            clock_gettime(CLOCK_MONOTONIC, &now);
            const uint64_t nowNs =
                static_cast<uint64_t>(now.tv_sec) * 1000000000ull +
                static_cast<uint64_t>(now.tv_nsec);
            if (nowNs > nextNs + periodNs * 4ull)
                nextNs = nowNs;

            CompatAudioMixerLock();
            const bool stillRunning = g_SilentThreadRunning;
            CompatAudioMixerUnlock();
            if (!stillRunning)
                break;
            MixOutput(frames, rate);
        }
        return nullptr;
    }

    // Starts the silent clock once (caller holds the mixer lock).
    bool StartSilentFallbackLocked(const char* const reason)
    {
        if (g_SilentThreadRunning)
            return true;
        g_SilentThreadRunning = true;
        if (pthread_create(&g_SilentThread, nullptr, &SilentAudioThread,
                           nullptr) != 0)
        {
            g_SilentThreadRunning = false;
            std::fprintf(stderr, "audio: silent mixer clock thread failed\n");
            std::fflush(stderr);
            return false;
        }
        std::fprintf(stderr,
                     "audio: %s; using silent mixer clock (1024 frames at "
                     "%u Hz)\n",
                     reason ? reason : "no audio device", g_SilentRate);
        std::fflush(stderr);
        return true;
    }
}

float CompatAudioVolumeToGain(const int32_t volume)
{
    if (volume >= 0)
        return 1.0f;
    if (volume <= -10000)
        return 0.0f;
    return std::pow(10.0f, static_cast<float>(volume) / 2000.0f);
}

void CompatAudioPanToGains(const int32_t pan, float* left, float* right)
{
    float value = 0.0f;
    if (pan <= -10000)
        value = -1.0f;
    else if (pan >= 10000)
        value = 1.0f;
    else
        value = static_cast<float>(pan) / 10000.0f;

    if (left)
        *left = value > 0.0f ? 1.0f - value : 1.0f;
    if (right)
        *right = value < 0.0f ? 1.0f + value : 1.0f;
}

void CompatAudioMixerLock()
{
    pthread_once(&g_MutexOnce, InitMutex);
    pthread_mutex_lock(&g_Mutex);
}

void CompatAudioMixerUnlock()
{
    pthread_mutex_unlock(&g_Mutex);
}

bool CompatAudioMixerRegister(CompatAudioBuffer* const buffer)
{
    if (!buffer)
        return false;
    CompatAudioMixerLock();
    if (!buffer->registered)
    {
        g_Buffers.push_back(buffer);
        buffer->registered = true;
    }
    CompatAudioMixerUnlock();
    return true;
}

void CompatAudioMixerUnregister(CompatAudioBuffer* const buffer)
{
    if (!buffer)
        return;
    CompatAudioMixerLock();
    const auto it = std::find(g_Buffers.begin(), g_Buffers.end(), buffer);
    if (it != g_Buffers.end())
        g_Buffers.erase(it);
    buffer->registered = false;
    CompatAudioMixerUnlock();
}

uint32_t CompatAudioPlayPositionAt(CompatAudioBuffer* const buffer,
                                    const uint64_t nowNs)
{
    if (!buffer || buffer->byteLength == 0)
        return 0;
    const uint32_t length = buffer->byteLength;
    const bool playing = (buffer->status & kCompatDsbStatusPlaying) != 0;
    const bool looping = (buffer->status & kCompatDsbStatusLooping) != 0;
    double effective = buffer->position + (looping ? buffer->loopedBytes : 0.0);
    if (playing && buffer->lastMixTimestampNs != 0 && nowNs > buffer->lastMixTimestampNs)
    {
        const double elapsed = std::min(0.25,
            static_cast<double>(nowNs - buffer->lastMixTimestampNs) / 1e9);
        const uint32_t frameBytes = buffer->channels * (buffer->bitsPerSample / 8u);
        const double rate = buffer->frequency ? buffer->frequency : buffer->sampleRate;
        effective += elapsed * rate * frameBytes;
    }
    effective = std::max(0.0, effective);
    if (!looping)
        effective = std::min(effective, static_cast<double>(length - 1u));

    uint64_t absolute = static_cast<uint64_t>(effective);
    if (buffer->hasReportedPosition)
    {
        // DieselPower treats an equal *write* cursor as a wrap. Avoid both a
        // backward step and a repeated value while a looping stream is playing.
        // One byte on a jitter hold is negligible relative to one PCM callback.
        const uint64_t minimum = buffer->lastReportedAbsolute +
            (playing && looping && nowNs > buffer->lastReportedTimestampNs ? 1 : 0);
        absolute = std::max(absolute, minimum);
    }
    buffer->lastReportedAbsolute = absolute;
    buffer->lastReportedTimestampNs = nowNs;
    buffer->hasReportedPosition = true;
    return looping ? static_cast<uint32_t>(absolute % length) :
                     static_cast<uint32_t>(std::min<uint64_t>(absolute, length - 1u));
}

void CompatAudioMixerMix(int16_t* const out, const uint32_t frames,
                          const uint32_t deviceRate)
{
    if (!out || !frames)
        return;
    const uint32_t rate = deviceRate ? deviceRate : 44100u;

    CompatAudioMixerLock();
    static thread_local std::vector<int32_t> accum;
    accum.assign(static_cast<size_t>(frames) * 2u, 0);
    for (CompatAudioBuffer* const buffer : g_Buffers)
    {
        if (!buffer || !(buffer->status & kCompatDsbStatusPlaying))
            continue;
        MixBuffer(buffer, accum, frames, rate);
    }
    CompatAudioMixerUnlock();

    for (size_t i = 0; i < accum.size(); ++i)
    {
        const int32_t value =
            std::max<int32_t>(-32768, std::min<int32_t>(32767, accum[i]));
        out[i] = static_cast<int16_t>(value);
    }
}

bool CompatAudioMixerStart()
{
    [[maybe_unused]] CompatHostFsScope hostFs;
    CompatAudioMixerLock();
    if (g_Device || g_SilentThreadRunning)
    {
        CompatAudioMixerUnlock();
        return true;
    }
    if (g_StartFailed)
    {
        CompatAudioMixerUnlock();
        return false;
    }
    // Environment fallbacks for the CLI diagnostics: TOD_COMPAT_AUDIO_TRACE=1
    // (callback jitter trace) and TOD_COMPAT_AUDIO_DRIVER=<name> (force an
    // SDL audio backend). Values set through the setters take precedence.
    if (const char* const trace = std::getenv("TOD_COMPAT_AUDIO_TRACE"))
        g_AudioTraceEnabled =
            *trace && std::strcmp(trace, "0") != 0;
    if (g_RequestedDriver[0] == '\0')
    {
        if (const char* const driver = std::getenv("TOD_COMPAT_AUDIO_DRIVER"))
        {
            if (*driver)
            {
                size_t length = std::strlen(driver);
                if (length >= sizeof(g_RequestedDriver))
                    length = sizeof(g_RequestedDriver) - 1;
                std::memcpy(g_RequestedDriver, driver, length);
                g_RequestedDriver[length] = '\0';
            }
        }
    }
    if (g_RequestedDriver[0] != '\0')
    {
        // --audio-driver / TOD_COMPAT_AUDIO_DRIVER: force a specific SDL
        // audio backend (e.g. "dummy" or a nonexistent name to exercise the
        // silent fallback path on device).
        SDL_SetHint(SDL_HINT_AUDIODRIVER, g_RequestedDriver);
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
    {
        std::fprintf(stderr, "audio: SDL_InitSubSystem(SDL_INIT_AUDIO) "
                              "failed: %s\n",
                     SDL_GetError());
        std::fflush(stderr);
        g_StartFailed = true;
        StartSilentFallbackLocked("SDL audio init failed");
        CompatAudioMixerUnlock();
        return true;
    }

    SDL_AudioSpec want;
    std::memset(&want, 0, sizeof(want));
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = &AudioCallback;
    want.userdata = nullptr;

    SDL_AudioSpec have;
    std::memset(&have, 0, sizeof(have));
    SDL_AudioDeviceID device =
        SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!device)
    {
        SDL_AudioSpec haveAllowed;
        std::memset(&haveAllowed, 0, sizeof(haveAllowed));
        device = SDL_OpenAudioDevice(nullptr, 0, &want, &haveAllowed,
                                      SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        if (device)
            have = haveAllowed;
    }
    if (!device)
    {
        std::fprintf(stderr, "audio: SDL_OpenAudioDevice failed: %s\n",
                     SDL_GetError());
        std::fflush(stderr);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_StartFailed = true;
        StartSilentFallbackLocked("no audio device");
        CompatAudioMixerUnlock();
        return true;
    }
    if (have.format != AUDIO_S16SYS || have.channels != 2)
    {
        std::fprintf(stderr,
                     "audio: SDL audio device returned unsupported format "
                     "(format=0x%X channels=%u)\n",
                     static_cast<unsigned>(have.format),
                     static_cast<unsigned>(have.channels));
        std::fflush(stderr);
        SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        g_StartFailed = true;
        StartSilentFallbackLocked("unsupported audio device format");
        CompatAudioMixerUnlock();
        return true;
    }

    g_Device = device;
    g_DeviceRate = have.freq ? have.freq : 44100u;
    g_SilentRate = g_DeviceRate;
    const char* const driver = SDL_GetCurrentAudioDriver();
    std::fprintf(stderr, "audio: SDL2 device opened (%s, %u Hz, %u ch, "
                          "%u samples)\n",
                 driver ? driver : "unknown", g_DeviceRate,
                 static_cast<unsigned>(have.channels),
                 static_cast<unsigned>(have.samples));
    std::fflush(stderr);
    SDL_PauseAudioDevice(g_Device, 0);
    CompatAudioMixerUnlock();
    return true;
}

void CompatAudioMixerStop()
{
    [[maybe_unused]] CompatHostFsScope hostFs;
    CompatAudioMixerLock();
    const SDL_AudioDeviceID device = g_Device;
    g_Device = 0;
    g_StartFailed = false;
    const bool stopSilent = g_SilentThreadRunning && g_SilentThread != 0;
    g_SilentThreadRunning = false;
    CompatAudioMixerUnlock();

    if (stopSilent)
    {
        pthread_join(g_SilentThread, nullptr);
        g_SilentThread = 0;
    }

    if (device)
    {
        SDL_PauseAudioDevice(device, 1);
        SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void CompatAudioMixerSetDriver(const char* const driver)
{
    CompatAudioMixerLock();
    if (driver && *driver)
    {
        size_t length = std::strlen(driver);
        if (length >= sizeof(g_RequestedDriver))
            length = sizeof(g_RequestedDriver) - 1;
        std::memcpy(g_RequestedDriver, driver, length);
        g_RequestedDriver[length] = '\0';
    }
    else
    {
        g_RequestedDriver[0] = '\0';
    }
    CompatAudioMixerUnlock();
}

void CompatAudioMixerSetTrace(const bool enabled)
{
    CompatAudioMixerLock();
    g_AudioTraceEnabled = enabled;
    CompatAudioMixerUnlock();
}

bool CompatAudioMixerIsRunning()
{
    CompatAudioMixerLock();
    const bool running = g_Device != 0 || g_SilentThreadRunning;
    CompatAudioMixerUnlock();
    return running;
}

bool CompatAudioMixerUsingSilentFallback()
{
    CompatAudioMixerLock();
    const bool silent = g_SilentThreadRunning;
    CompatAudioMixerUnlock();
    return silent;
}

uint32_t CompatAudioMixerDeviceRate()
{
    CompatAudioMixerLock();
    const uint32_t rate = g_DeviceRate;
    CompatAudioMixerUnlock();
    return rate;
}
