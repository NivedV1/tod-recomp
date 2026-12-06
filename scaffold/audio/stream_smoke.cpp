// Decode two game-style audio files with FFmpeg and mix them as panned
// streaming voices through Audio_Linux. Usage: stream_smoke <a> [b]
#include "AudioStream_Linux.h"
#include "Audio_Linux.h"

#include <cstdio>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <audio> [audio2]\n", argv[0]);
        return 2;
    }

    Audio_Linux audio;
    if (!audio.Init())
    {
        std::fprintf(stderr, "Audio init failed: %s\n", SDL_GetError());
        return 1;
    }

    AudioStream_Linux left(audio);
    AudioStream_Linux right(audio);
    if (!left.Open(argv[1]) || !right.Open(argc > 2 ? argv[2] : argv[1]))
    {
        std::fprintf(stderr, "Failed to decode audio files\n");
        return 1;
    }

    left.SetPan(-0.8f);
    left.SetVolume(0.5f);
    right.SetPan(0.8f);
    right.SetVolume(0.5f);
    if (!left.Play(true) || !right.Play(true))
        return 1;

    std::printf("Streaming %zu + %zu PCM bytes as two voices\n",
                left.PCM().size(), right.PCM().size());
    left.Pause(true);
    if (left.IsPlaying() || !right.IsPlaying())
        return 1;
    left.SetFrequency(1.5f);
    left.Pause(false);
    if (!left.IsPlaying())
        return 1;
    SDL_Delay(300);

    left.Stop();
    right.Stop();
    audio.Close();
    SDL_Quit();
    return 0;
}
