// Smoke test for the native OpenGL backend: opens a GL window, clears it with
// an animated colour and exits on quit/Escape/Q.
#include "GfxInternal_OGL.h"

#include <cstdio>

int main()
{
    ScreenResolution resolution;
    resolution.x = 640;
    resolution.y = 480;

    GfxInternal_OGL gfx(resolution, 0, 0, 0, 0);
    if (!gfx.Context())
    {
        std::fprintf(stderr, "Failed to create OpenGL context: %s\n", SDL_GetError());
        return 1;
    }

    bool running = true;
    float t = 0.0f;
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_QUIT ||
                (event.type == SDL_KEYDOWN &&
                 (event.key.keysym.sym == SDLK_ESCAPE || event.key.keysym.sym == SDLK_q)))
                running = false;
        }

        gfx.Clear(0.1f + 0.05f * t, 0.2f, 0.3f, 1.0f);
        gfx.SwapBuffers();
        t += 0.05f;
        SDL_Delay(16);
    }

    return 0;
}
