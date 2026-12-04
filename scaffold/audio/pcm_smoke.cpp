// Load a WAV file with SDL and play its PCM data through Audio_Linux.
// Usage: pcm_smoke <file.wav>
#include "Audio_Linux.h"

#include <cstdio>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <wav>\n", argv[0]);
        return 2;
    }

    SDL_AudioSpec wavSpec;
    Uint8* buffer = nullptr;
    Uint32 length = 0;
    if (!SDL_LoadWAV(argv[1], &wavSpec, &buffer, &length))
    {
        std::fprintf(stderr, "Failed to load %s: %s\n", argv[1], SDL_GetError());
        return 1;
    }

    Audio_Linux audio;
    if (!audio.Init(wavSpec.freq, wavSpec.channels))
    {
        std::fprintf(stderr, "Audio init failed: %s\n", SDL_GetError());
        SDL_FreeWAV(buffer);
        return 1;
    }

    if (!audio.LoadPCM(buffer, length))
    {
        SDL_FreeWAV(buffer);
        return 1;
    }

    std::printf("Playing %u bytes of PCM at %d Hz, %d channels\n",
                length, wavSpec.freq, wavSpec.channels);
    SDL_Delay(200);

    audio.Close();
    SDL_FreeWAV(buffer);
    SDL_Quit();
    return 0;
}
