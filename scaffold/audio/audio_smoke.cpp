// Smoke test for the SDL2 audio device: opens the device, plays a short tone,
// then closes cleanly.
#include "Audio_Linux.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
    double ComputeRMS(const std::vector<Uint8>& buf)
    {
        const auto* samples = reinterpret_cast<const Sint16*>(buf.data());
        const std::size_t count = buf.size() / sizeof(Sint16);
        double sum = 0.0;
        for (std::size_t i = 0; i < count; ++i)
        {
            const double v = static_cast<double>(samples[i]);
            sum += v * v;
        }
        return std::sqrt(sum / static_cast<double>(count));
    }
}

int main()
{
    Audio_Linux audio;
    if (!audio.Init())
    {
        std::fprintf(stderr, "Audio init failed: %s\n", SDL_GetError());
        return 1;
    }

    audio.SetTone(660.0f);
    audio.SetVolume(0.2f);
    std::printf("Audio device ready: %d Hz, %d channels\n",
                audio.Spec().freq, audio.Spec().channels);
    SDL_Delay(200);

    // Verify occlusion low-pass attenuation and Doppler rate scaling via RenderFrames.
    audio.SetTone(0.0f);
    audio.SetVolume(1.0f);
    constexpr int kFrames = 1024;
    std::vector<Sint16> sine(kFrames * 2);
    for (int i = 0; i < kFrames; ++i)
    {
        const double s = std::sin(6.283185307179586 * 6000.0 * i / 44100.0) * 16000.0;
        sine[i * 2] = static_cast<Sint16>(s);
        sine[i * 2 + 1] = static_cast<Sint16>(s);
    }

    const int clearVoice = audio.AddVoice(sine.data(), sine.size() * sizeof(Sint16), 1.0f, 0.0f, true);
    std::vector<Uint8> clearOut(kFrames * 4);
    audio.RenderFrames(clearOut.data(), static_cast<int>(clearOut.size()));
    const double clearRms = ComputeRMS(clearOut);

    audio.SetVoiceOcclusion(clearVoice, 1.0f);
    std::vector<Uint8> occludedOut(kFrames * 4);
    audio.RenderFrames(occludedOut.data(), static_cast<int>(occludedOut.size()));
    const double occludedRms = ComputeRMS(occludedOut);
    audio.RemoveVoice(clearVoice);

    if (occludedRms >= clearRms * 0.35)
    {
        std::fprintf(stderr, "Occlusion filter did not attenuate 6kHz tone: clear=%.1f occluded=%.1f\n",
                     clearRms, occludedRms);
        return 1;
    }

    const int rateVoice = audio.AddVoice(sine.data(), sine.size() * sizeof(Sint16), 1.0f, 0.0f, false);
    audio.SetVoiceRate(rateVoice, 1.5f);
    std::vector<Uint8> rateOut(700 * 4);
    audio.RenderFrames(rateOut.data(), static_cast<int>(rateOut.size()));
    if (audio.VoicePlaying(rateVoice))
    {
        std::fprintf(stderr, "Rate=1.5x voice should have completed within 700 frames\n");
        return 1;
    }
    audio.RemoveVoice(rateVoice);

    std::printf("Audio DSP verified: clear_rms=%.1f occluded_rms=%.1f\n", clearRms, occludedRms);
    audio.Close();
    SDL_Quit();
    return 0;
}
