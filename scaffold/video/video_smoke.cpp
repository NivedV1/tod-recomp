// Smoke test: decode every frame from a video into RGBA and report the count.
// Usage: video_smoke <path-to-video>
#include "Video_Linux.h"

#include <cstdio>
#include <vector>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <video>\n", argv[0]);
        return 2;
    }

    Video_Linux video;
    if (!video.Open(argv[1]))
    {
        std::fprintf(stderr, "Failed to open %s\n", argv[1]);
        return 1;
    }

    std::printf("Video: %dx%d\n", video.Width(), video.Height());
    std::vector<uint8_t> rgba;
    int frames = 0;
    while (video.NextFrame())
    {
        if (!video.ToRGBA(rgba))
            break;
        ++frames;
    }

    std::printf("Decoded frames: %d (RGBA bytes: %zu)\n", frames, rgba.size());
    video.Close();
    return frames > 0 ? 0 : 1;
}
