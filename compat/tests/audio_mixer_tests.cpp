#include "audio_mixer.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

    if (failures == 0)
        std::printf("all audio mixer tests passed\n");
    else
        std::printf("%d audio mixer test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
