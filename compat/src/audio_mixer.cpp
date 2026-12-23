#include "audio_mixer.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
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
                framePosition = std::fmod(framePosition, total);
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
                framePosition = std::fmod(framePosition, total);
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
                framePosition = std::fmod(framePosition, total);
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

    void SDLCALL AudioCallback(void*, Uint8* stream, int length)
    {
        if (!stream || length <= 0)
            return;
        const uint32_t frames =
            static_cast<uint32_t>(length) / (2u * sizeof(int16_t));
        if (frames)
            CompatAudioMixerMix(reinterpret_cast<int16_t*>(stream), frames,
                                 g_DeviceRate);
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
    double effective = buffer->position;
    if ((buffer->status & kCompatDsbStatusPlaying) != 0 &&
        buffer->lastMixTimestampNs != 0 &&
        nowNs > buffer->lastMixTimestampNs)
    {
        double elapsed =
            static_cast<double>(nowNs - buffer->lastMixTimestampNs) / 1e9;
        if (elapsed > 0.25)
            elapsed = 0.25;
        const uint32_t frameBytes =
            buffer->channels * (buffer->bitsPerSample / 8u);
        const double rate = buffer->frequency
            ? static_cast<double>(buffer->frequency)
            : static_cast<double>(buffer->sampleRate);
        effective += elapsed * rate * frameBytes;
    }
    if (effective < 0.0)
        effective = 0.0;
    if (effective >= static_cast<double>(length))
    {
        if (buffer->status & kCompatDsbStatusLooping)
            effective = std::fmod(effective, static_cast<double>(length));
        else
            effective = static_cast<double>(length - 1u);
    }
    uint32_t position = static_cast<uint32_t>(effective) % length;
    if (buffer->hasReportedPosition && position < buffer->lastReportedPosition)
    {
        // Only accept a decrease when the elapsed wall time shows that the
        // buffer must have wrapped; otherwise this is callback jitter and we
        // hold the previous cursor so the consumer never sees it move back.
        const uint32_t frameBytes =
            buffer->channels * (buffer->bitsPerSample / 8u);
        const double rate = buffer->frequency
            ? static_cast<double>(buffer->frequency)
            : static_cast<double>(buffer->sampleRate);
        double advance = 0.0;
        if ((buffer->status & kCompatDsbStatusPlaying) != 0 &&
            nowNs > buffer->lastReportedTimestampNs)
            advance =
                static_cast<double>(nowNs - buffer->lastReportedTimestampNs) /
                1e9 * rate * frameBytes;
        if (static_cast<double>(buffer->lastReportedPosition) + advance <
            static_cast<double>(length))
            position = buffer->lastReportedPosition;
    }
    buffer->lastReportedPosition = position;
    buffer->lastReportedTimestampNs = nowNs;
    buffer->hasReportedPosition = true;
    return position;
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
    CompatAudioMixerLock();
    if (g_Device)
    {
        CompatAudioMixerUnlock();
        return true;
    }
    if (g_StartFailed)
    {
        CompatAudioMixerUnlock();
        return false;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
    {
        g_StartFailed = true;
        std::fprintf(stderr, "audio: SDL_InitSubSystem(SDL_INIT_AUDIO) "
                              "failed: %s\n",
                     SDL_GetError());
        std::fflush(stderr);
        CompatAudioMixerUnlock();
        return false;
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
        g_StartFailed = true;
        std::fprintf(stderr, "audio: SDL_OpenAudioDevice failed: %s\n",
                     SDL_GetError());
        std::fflush(stderr);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        CompatAudioMixerUnlock();
        return false;
    }
    if (have.format != AUDIO_S16SYS || have.channels != 2)
    {
        g_StartFailed = true;
        std::fprintf(stderr,
                     "audio: SDL audio device returned unsupported format "
                     "(format=0x%X channels=%u)\n",
                     static_cast<unsigned>(have.format),
                     static_cast<unsigned>(have.channels));
        std::fflush(stderr);
        SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        CompatAudioMixerUnlock();
        return false;
    }

    g_Device = device;
    g_DeviceRate = have.freq ? have.freq : 44100u;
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
    CompatAudioMixerLock();
    const SDL_AudioDeviceID device = g_Device;
    g_Device = 0;
    g_StartFailed = false;
    CompatAudioMixerUnlock();

    if (device)
    {
        SDL_PauseAudioDevice(device, 1);
        SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

bool CompatAudioMixerIsRunning()
{
    CompatAudioMixerLock();
    const bool running = g_Device != 0;
    CompatAudioMixerUnlock();
    return running;
}

uint32_t CompatAudioMixerDeviceRate()
{
    CompatAudioMixerLock();
    const uint32_t rate = g_DeviceRate;
    CompatAudioMixerUnlock();
    return rate;
}
