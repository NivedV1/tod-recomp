// Smoke test for the native platform layer: opens an SDL2/OpenGL window,
// reads a config path, and exits cleanly on quit or Escape.
#include "Platform_Linux.h"

#include <cstdio>
#include <unistd.h>

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    Platform_Linux platform("Total Overdose - native port smoke test", 800, 600);
    if (!platform.CreateWindow())
    {
        std::fprintf(stderr, "Failed to create SDL2 window: %s\n", SDL_GetError());
        return 1;
    }

    std::printf("Config path: %s\n", platform.ConfigPath().c_str());
    std::printf("Window open. Press Escape or close it to quit.\n");

    while (platform.ProcessEvents())
    {
        if (platform.IsKeyPressed(SDL_SCANCODE_Q))
            break;
        platform.SwapBuffers();
        SDL_Delay(16);
    }

    SDL_Quit();
    return 0;
}
