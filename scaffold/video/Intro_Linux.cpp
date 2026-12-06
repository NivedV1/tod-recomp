#include "Intro_Linux.h"

#include "AudioStream_Linux.h"
#include "ArchiveInput_Linux.h"
#include "Audio_Linux.h"
#include "File.h"
#include "GfxInternal_OGL.h"
#include "MeshBuffer_OGL.h"
#include "MoviePlayer_Linux.h"
#include "Texture_OGL.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>

namespace
{
    constexpr char IntroVideo[] =
        "data/cutsequences/cutsequence_final/intro_vignette/intro_vignette_pc_lores.bik";
    constexpr char IntroMusic[] =
        "data/cutsequences/cutsequence_final/intro_vignette/intro_vignette_music.ogg";

    bool WaitForFrame(Uint64 deadline, double frequency)
    {
        while (true)
        {
            SDL_Event event;
            while (SDL_PollEvent(&event))
                if (event.type == SDL_QUIT ||
                    (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE))
                    return false;

            const Uint64 now = SDL_GetPerformanceCounter();
            if (now >= deadline)
                return true;
            const double milliseconds = (deadline - now) * 1000.0 / frequency;
            SDL_Delay(static_cast<Uint32>(std::clamp(milliseconds, 1.0, 10.0)));
        }
    }

    void DrawFrame(GfxInternal_OGL& gfx, const MeshBuffer_OGL& quad,
                   const Texture_OGL& texture)
    {
        int width, height;
        SDL_GL_GetDrawableSize(gfx.Window(), &width, &height);
        if (width <= 0 || height <= 0)
            return;

        const double aspect = double(texture.Width()) / texture.Height();
        const int pictureWidth = std::min(width, static_cast<int>(height * aspect));
        const int pictureHeight = std::min(height, static_cast<int>(width / aspect));
        gfx.Clear(0.0f, 0.0f, 0.0f, 1.0f);
        gfx.SetViewport((width - pictureWidth) / 2, (height - pictureHeight) / 2,
                        pictureWidth, pictureHeight);
        texture.Bind();
        quad.Draw();
        gfx.Present();
    }
}

int PlayIntro()
{
    ArchiveInput videoInput(IntroVideo);
    MoviePlayer_Linux player;
    if (!videoInput.Context() || !player.Open(*videoInput.Context()) || player.FrameRate() <= 0)
    {
        std::fprintf(stderr, "[intro] could not open intro video: %s\n", IntroVideo);
        return 1;
    }

    const ScreenResolution size(static_cast<unsigned>(player.Width()),
                                static_cast<unsigned>(player.Height()));
    GfxInternal_OGL gfx(size, 0, 0, 0, 0);
    if (!gfx.Context())
        return 1;
    SDL_SetWindowTitle(gfx.Window(), "Total Overdose – Intro");
    SDL_SetWindowResizable(gfx.Window(), SDL_TRUE);
    glEnable(GL_TEXTURE_2D);

    constexpr float vertices[] = {
        -1.0f, -1.0f, 0.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 0.0f, 1.0f, 1.0f,
         1.0f,  1.0f, 0.0f, 1.0f, 0.0f,
        -1.0f,  1.0f, 0.0f, 0.0f, 0.0f,
    };
    constexpr unsigned short indices[] = {0, 1, 2, 0, 2, 3};
    MeshBuffer_OGL quad;
    quad.Upload(vertices, sizeof(vertices), indices, 6);
    Texture_OGL texture;
    if (!player.NextFrame(texture))
    {
        std::fprintf(stderr, "[intro] could not decode the first frame\n");
        return 1;
    }

    ArchiveInput musicInput(IntroMusic);
    Audio_Linux audio;
    audio.SetTone(0.0f);
    AudioStream_Linux music(audio);
    const bool sound = musicInput.Context() && music.Open(*musicInput.Context()) &&
                       audio.Init() && music.Play();
    if (!sound)
        std::fprintf(stderr, "[intro] soundtrack unavailable, playing video only\n");

    std::fprintf(stderr, "[intro] playing %dx%d at %.3f fps%s\n",
                 player.Width(), player.Height(), player.FrameRate(),
                 sound ? " with soundtrack" : "");
    const double frequency = SDL_GetPerformanceFrequency();
    const double ticksPerFrame = frequency / player.FrameRate();
    const Uint64 start = SDL_GetPerformanceCounter();
    do
    {
        DrawFrame(gfx, quad, texture);
        const Uint64 deadline = start + static_cast<Uint64>(player.FramesDecoded() * ticksPerFrame);
        if (!WaitForFrame(deadline, frequency))
            return 0;
    } while (player.NextFrame(texture));

    if (player.Failed())
    {
        std::fprintf(stderr, "[intro] decoding stopped after %lu frames\n", player.FramesDecoded());
        return 1;
    }
    std::fprintf(stderr, "[intro] finished %lu frames\n", player.FramesDecoded());
    return 0;
}
