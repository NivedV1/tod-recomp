// Smoke test for the SDL2 audio device: opens the device, plays a short tone,
// then closes cleanly.
#include "Audio_Linux.h"

#include <cstdio>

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
    audio.Close();
    SDL_Quit();
    return 0;
}
