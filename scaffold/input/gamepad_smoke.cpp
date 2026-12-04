// Verify the SDL2 gamepad wrapper opens no device cleanly on a headless host.
#include "InputGamepad_Linux.h"

#include <cstdio>

int main()
{
    if (SDL_Init(SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0)
    {
        std::fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 1;
    }

    InputGamepad_Linux gamepad;
    const int count = InputGamepad_Linux::ConnectedCount();
    const bool opened = gamepad.Open(0);
    gamepad.Process();
    std::printf("Gamepads: %d, opened: %s\n", count, opened ? "yes" : "no");

    gamepad.Close();
    SDL_Quit();
    return 0;
}
