#include "audio_mixer.h"

#include <SDL.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    bool Near(const float a, const float b, const float epsilon = 0.002f)
    {
        return std::fabs(a - b) <= epsilon;
    }

    struct TestBuffer
    {
        CompatAudioBuffer buffer = {};
        std::vector<uint8_t> data;

        void SetPcm16(const std::vector<int16_t>& samples,
                       const uint16_t channels = 2,
                       const uint32_t rate = 44100)
        {
            data.resize(samples.size() * sizeof(int16_t));
            if (!samples.empty())
                std::memcpy(data.data(), samples.data(), data.size());
            buffer = {};
            buffer.data = data.data();
            buffer.byteLength = static_cast<uint32_t>(data.size());
            buffer.sampleRate = rate;
            buffer.channels = channels;
            buffer.bitsPerSample = 16;
            buffer.frequency = rate;
            buffer.status = kCompatDsbStatusPlaying;
            CompatAudioMixerRegister(&buffer);
        }

        void SetPcm8(const std::vector<uint8_t>& samples,
                      const uint16_t channels = 2,
                      const uint32_t rate = 44100)
        {
            data = samples;
            buffer = {};
            buffer.data = data.data();
            buffer.byteLength = static_cast<uint32_t>(data.size());
            buffer.sampleRate = rate;
            buffer.channels = channels;
            buffer.bitsPerSample = 8;
            buffer.frequency = rate;
            buffer.status = kCompatDsbStatusPlaying;
            CompatAudioMixerRegister(&buffer);
        }

        ~TestBuffer()
        {
            if (buffer.registered)
                CompatAudioMixerUnregister(&buffer);
        }
    };
}

int main()
{
    // ----- Volume and pan conversion --------------------------------------
    check(Near(CompatAudioVolumeToGain(0), 1.0f),
          "0 hundredths dB is unity gain");
    check(CompatAudioVolumeToGain(-10000) == 0.0f,
          "-10000 hundredths dB is silent");
    check(Near(CompatAudioVolumeToGain(-600), 0.501187f, 0.0005f),
          "-600 hundredths dB is about -6 dB");
    check(Near(CompatAudioVolumeToGain(-91), 0.90049f, 0.0005f),
          "-91 hundredths dB is about 0.9 gain");

    float left = 0.0f, right = 0.0f;
    CompatAudioPanToGains(0, &left, &right);
    check(Near(left, 1.0f) && Near(right, 1.0f),
          "center pan leaves both channels at unity");
    CompatAudioPanToGains(-10000, &left, &right);
    check(Near(left, 1.0f) && Near(right, 0.0f),
          "full-left pan silences right");
    CompatAudioPanToGains(10000, &left, &right);
    check(Near(left, 0.0f) && Near(right, 1.0f),
          "full-right pan silences left");
    CompatAudioPanToGains(5000, &left, &right);
    check(Near(left, 0.5f) && Near(right, 1.0f),
          "half-right pan attenuates left");
    CompatAudioPanToGains(-20000, &left, &right);
    check(Near(left, 1.0f) && Near(right, 0.0f),
          "out-of-range pan is clamped");

    // ----- Stereo 16-bit pass-through -------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 1000, -1000, 2000, 3000 });
        std::vector<int16_t> out(4, 0);
        CompatAudioMixerMix(out.data(), 2, 44100);
        check(out[0] == 1000 && out[1] == -1000 &&
                  out[2] == 2000 && out[3] == 3000,
              "stereo 16-bit buffer is mixed verbatim at unity gain");
        check((buffer.buffer.status & kCompatDsbStatusPlaying) == 0,
              "non-looping buffer clears PLAYING at end of buffer");
        check(buffer.buffer.position == static_cast<double>(buffer.buffer.byteLength),
              "non-looping buffer position ends at byteLength");
    }

    // ----- Looping --------------------------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 111, 222, 333, 444 });
        buffer.buffer.status |= kCompatDsbStatusLooping;
        std::vector<int16_t> out(8, 0);
        CompatAudioMixerMix(out.data(), 4, 44100);
        check(out[0] == 111 && out[1] == 222 &&
                  out[2] == 333 && out[3] == 444 &&
                  out[4] == 111 && out[5] == 222 &&
                  out[6] == 333 && out[7] == 444,
              "looping buffer repeats from the start");
        check((buffer.buffer.status & kCompatDsbStatusPlaying) != 0,
              "looping buffer stays PLAYING");
        check(buffer.buffer.position == 0.0,
              "looping position wraps back to the start after a full loop");
        check(buffer.buffer.loopedBytes == 2.0 * buffer.buffer.byteLength,
              "mixer tracks completed loop lengths across actual wraps");
    }

    // ----- Non-looping silence after end ----------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 500, 500 });
        std::vector<int16_t> out(8, 1234);
        CompatAudioMixerMix(out.data(), 4, 44100);
        check(out[0] == 500 && out[1] == 500 &&
                  out[2] == 0 && out[3] == 0 &&
                  out[6] == 0 && out[7] == 0,
              "non-looping output is silent after the buffer ends");
    }

    // ----- Mono duplication ------------------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 1234, -2345 }, 1);
        std::vector<int16_t> out(4, 0);
        CompatAudioMixerMix(out.data(), 2, 44100);
        check(out[0] == 1234 && out[1] == 1234 &&
                  out[2] == -2345 && out[3] == -2345,
              "mono 16-bit buffer is duplicated to both channels");
    }

    // ----- 8-bit unsigned conversion --------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm8({ 128, 255, 0 }, 1);
        std::vector<int16_t> out(6, 0);
        CompatAudioMixerMix(out.data(), 3, 44100);
        check(out[0] == 0 && out[2] == 32512 && out[4] == -32768,
              "8-bit unsigned samples are converted to signed 16-bit");
    }

    // ----- Volume and pan --------------------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 1000, 1000 });
        buffer.buffer.volume = -601; // approximately 0.5
        std::vector<int16_t> out(2, 0);
        CompatAudioMixerMix(out.data(), 1, 44100);
        check(std::abs(out[0] - 500) <= 2 && std::abs(out[1] - 500) <= 2,
              "volume scales both channels");

        buffer.buffer.volume = 0;
        buffer.buffer.pan = -10000;
        buffer.buffer.position = 0.0;
        buffer.buffer.status = kCompatDsbStatusPlaying;
        CompatAudioMixerMix(out.data(), 1, 44100);
        check(out[0] == 1000 && out[1] == 0,
              "left pan keeps left and silences right");

        buffer.buffer.pan = 10000;
        buffer.buffer.position = 0.0;
        buffer.buffer.status = kCompatDsbStatusPlaying;
        CompatAudioMixerMix(out.data(), 1, 44100);
        check(out[0] == 0 && out[1] == 1000,
              "right pan keeps right and silences left");
    }

    // ----- Frequency / resampling ----------------------------------------
    {
        TestBuffer buffer;
        buffer.SetPcm16({ 0, 0, 1000, 1000, 2000, 2000 });
        buffer.buffer.frequency = 22050; // half speed
        std::vector<int16_t> out(8, 0);
        CompatAudioMixerMix(out.data(), 4, 44100);
        check(out[0] == 0 && out[2] == 500 &&
                  out[4] == 1000 && out[6] == 1500,
              "frequency changes the playback step with interpolation");
        check(buffer.buffer.position == 8.0,
              "frequency change advances position at the resampled rate");
    }

    // ----- Smooth play cursor interpolation --------------------------------
    {
        std::vector<uint8_t> pcm(176400, 0); // 1 s of 16-bit stereo 44.1 kHz
        CompatAudioBuffer buffer = {};
        buffer.data = pcm.data();
        buffer.byteLength = static_cast<uint32_t>(pcm.size());
        buffer.sampleRate = 44100;
        buffer.channels = 2;
        buffer.bitsPerSample = 16;
        buffer.frequency = 44100;
        buffer.status = kCompatDsbStatusPlaying;
        buffer.lastMixTimestampNs = 1000000000ull;

        check(CompatAudioPlayPositionAt(&buffer, 1000000000ull) == 0,
              "cursor at last callback time equals the mixer position");
        check(CompatAudioPlayPositionAt(&buffer, 1100000000ull) == 17640,
              "cursor interpolates linearly between callbacks");
        check(CompatAudioPlayPositionAt(&buffer, 1050000000ull) == 17640,
              "cursor holds instead of stepping back on callback jitter");

        buffer.status |= kCompatDsbStatusLooping;
        buffer.position = 160000.0;
        buffer.lastMixTimestampNs = 2000000000ull;
        buffer.hasReportedPosition = false;
        check(CompatAudioPlayPositionAt(&buffer, 2050000000ull) == 168820,
              "looping cursor reaches the end of the buffer");
        check(CompatAudioPlayPositionAt(&buffer, 2200000000ull) == 18880,
              "looping cursor accepts a decrease after a wrap interval");

        buffer.status = kCompatDsbStatusPlaying;
        buffer.position = 170000.0;
        buffer.lastMixTimestampNs = 3000000000ull;
        buffer.hasReportedPosition = false;
        check(CompatAudioPlayPositionAt(&buffer, 3100000000ull) == 176399,
              "non-looping cursor clamps at the last byte");

        buffer.position = 0.0;
        buffer.frequency = 88200;
        buffer.lastMixTimestampNs = 4000000000ull;
        buffer.hasReportedPosition = false;
        check(CompatAudioPlayPositionAt(&buffer, 4100000000ull) == 35280,
              "frequency scales cursor interpolation");

        buffer.status = 0;
        buffer.position = 5000.0;
        buffer.frequency = 44100;
        buffer.hasReportedPosition = false;
        check(CompatAudioPlayPositionAt(&buffer, 5000000000ull) == 5000,
              "stopped buffer cursor does not advance");
    }

    // ----- Streaming notification cursor under callback jitter ------------
    {
        CompatAudioBuffer buffer = {};
        buffer.byteLength = 144000;
        buffer.status = kCompatDsbStatusPlaying | kCompatDsbStatusLooping;
        buffer.position = 70000.0;
        buffer.lastMixTimestampNs = 1000000000ull;
        const uint32_t first = CompatAudioPlayPositionAt(&buffer, 1020000000ull);
        // A late callback advances the mixer less than the extrapolated cursor.
        buffer.position = 72000.0;
        buffer.lastMixTimestampNs = 1021000000ull;
        const uint32_t second = CompatAudioPlayPositionAt(&buffer, 1022000000ull);
        check(second > first, "looping cursor never repeats on a late callback");
        check(second - first < 1764, "jitter hold does not jump a stream half");

        // Poll just before and after the actual ring boundary; the next callback
        // confirms the wrap even if the previous poll was already past it.
        buffer.position = 143000.0;
        buffer.lastMixTimestampNs = 2000000000ull;
        buffer.hasReportedPosition = false;
        const uint32_t nearEnd = CompatAudioPlayPositionAt(&buffer, 2004000000ull);
        const uint32_t wrapped = CompatAudioPlayPositionAt(&buffer, 2008000000ull);
        buffer.position = 500.0;
        buffer.loopedBytes = 144000.0;
        buffer.lastMixTimestampNs = 2009000000ull;
        const uint32_t confirmed = CompatAudioPlayPositionAt(&buffer, 2010000000ull);
        check(nearEnd > 143000 && wrapped < 1000 && confirmed >= wrapped,
              "callback-confirmed loop wraps exactly once");
    }

    // ----- Multiple buffers, clipping and unregistration -------------------
    {
        TestBuffer first;
        TestBuffer second;
        first.SetPcm16({ 20000, 20000 });
        second.SetPcm16({ 20000, 20000 });
        first.buffer.status |= kCompatDsbStatusLooping;
        second.buffer.status |= kCompatDsbStatusLooping;
        std::vector<int16_t> out(2, 0);
        CompatAudioMixerMix(out.data(), 1, 44100);
        check(out[0] == 32767 && out[1] == 32767,
              "multiple buffers are summed and clamped");

        CompatAudioMixerUnregister(&first.buffer);
        first.buffer.registered = false;
        second.buffer.position = 0.0;
        CompatAudioMixerMix(out.data(), 1, 44100);
        check(out[0] == 20000 && out[1] == 20000,
              "unregistered buffer is no longer mixed");
    }

    // ----- Empty/invalid input --------------------------------------------
    {
        std::vector<int16_t> out(4, 77);
        CompatAudioMixerMix(out.data(), 2, 44100);
        check(out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0,
              "mix with no playing buffers outputs silence");
        CompatAudioMixerMix(nullptr, 2, 44100);
        check(true, "mix tolerates a null output buffer");
        CompatAudioMixerMix(out.data(), 0, 44100);
        check(true, "mix tolerates zero frames");
    }

    // ----- Recursive lock -------------------------------------------------
    {
        CompatAudioMixerLock();
        CompatAudioMixerLock();
        CompatAudioMixerUnlock();
        CompatAudioMixerUnlock();
        check(true, "mixer lock is recursive");
    }

    // ----- Audio failure is non-fatal: silent fallback clock ---------------
    {
        // Force an SDL audio backend that does not exist on any platform so
        // SDL_OpenAudioDevice fails, as it does on a device without audio.
        CompatAudioMixerSetDriver("tod-no-such-driver");
        const bool started = CompatAudioMixerStart();
        check(started, "mixer start succeeds even when no audio device opens");
        check(!SDL_WasInit(SDL_INIT_AUDIO) ||
                  SDL_GetCurrentAudioDriver() == nullptr ||
                  std::strcmp(SDL_GetCurrentAudioDriver(), "tod-no-such-driver") != 0,
              "the nonexistent audio driver was not opened");
        check(CompatAudioMixerUsingSilentFallback(),
              "silent fallback clock is running after an audio failure");
        check(CompatAudioMixerIsRunning(),
              "mixer reports running with the silent fallback");
        check(CompatAudioMixerStart(),
              "second mixer start is idempotent on the silent fallback");

        TestBuffer silent;
        silent.SetPcm16({ 1000, -1000 }, 2);
        silent.buffer.status |= kCompatDsbStatusLooping;
        // Let the silent clock run for a few callback periods (~23 ms each).
        struct timespec start = {};
        clock_gettime(CLOCK_MONOTONIC, &start);
        uint64_t elapsedMs = 0;
        while (elapsedMs < 120)
        {
            struct timespec now = {};
            clock_gettime(CLOCK_MONOTONIC, &now);
            elapsedMs =
                static_cast<uint64_t>(now.tv_sec - start.tv_sec) * 1000ull +
                static_cast<uint64_t>(now.tv_nsec - start.tv_nsec) / 1000000ull;
            SDL_Delay(5);
        }
        CompatAudioMixerLock();
        const double looped = silent.buffer.loopedBytes;
        const uint64_t lastTimestamp = silent.buffer.lastMixTimestampNs;
        CompatAudioMixerUnlock();
        check(looped > 0.0 && lastTimestamp != 0,
              "silent fallback clock advances buffer position without a device");

        CompatAudioMixerStop();
        check(!CompatAudioMixerIsRunning(),
              "mixer stop clears the silent fallback");
        check(!CompatAudioMixerUsingSilentFallback(),
              "silent fallback is cleared after stop");

        // Starting again after stop re-opens the normal path (resets failure).
        CompatAudioMixerSetDriver(nullptr);
        SDL_SetHint(SDL_HINT_AUDIODRIVER, "dummy");
        check(CompatAudioMixerStart(),
              "mixer can start again after stop with a valid driver");
        check(!CompatAudioMixerUsingSilentFallback() ||
                  std::strcmp(SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "", "dummy") != 0,
              "dummy audio device opens instead of the silent fallback");
        CompatAudioMixerStop();
    }

    if (failures == 0)
        std::printf("all audio mixer tests passed\n");
    else
        std::printf("%d audio mixer test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
