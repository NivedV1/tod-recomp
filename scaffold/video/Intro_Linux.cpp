#include "Intro_Linux.h"

#include "AudioStream_Linux.h"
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

    class ArchiveInput
    {
    public:
        explicit ArchiveInput(const char* path)
            : m_File(path, FILE_READ_DATA | 0x20, true),
              m_Size(m_File.IsFileOpen() ? m_File.GetSize() : 0)
        {
            constexpr int bufferSize = 32 * 1024;
            if (m_Size == 0)
                return;
            auto* buffer = static_cast<uint8_t*>(av_malloc(bufferSize));
            if (!buffer)
                return;
            m_Input = avio_alloc_context(buffer, bufferSize, 0, this, Read, nullptr, Seek);
            if (!m_Input)
                av_free(buffer);
        }

        ~ArchiveInput()
        {
            if (m_Input)
            {
                av_freep(&m_Input->buffer);
                avio_context_free(&m_Input);
            }
        }

        ArchiveInput(const ArchiveInput&) = delete;
        ArchiveInput& operator=(const ArchiveInput&) = delete;

        AVIOContext* Context() const { return m_Input; }

    private:
        static int Read(void* opaque, uint8_t* buffer, int size)
        {
            auto& input = *static_cast<ArchiveInput*>(opaque);
            const int count = input.m_File.Read(buffer, size);
            return count > 0 ? count : count == 0 ? AVERROR_EOF : AVERROR(EIO);
        }

        static int64_t Seek(void* opaque, int64_t offset, int origin)
        {
            auto& input = *static_cast<ArchiveInput*>(opaque);
            origin &= ~AVSEEK_FORCE;
            if (origin == AVSEEK_SIZE)
                return input.m_Size;

            int64_t base = 0;
            switch (origin)
            {
            case SEEK_SET: break;
            case SEEK_CUR: base = input.m_File.GetPosition(); break;
            case SEEK_END: base = input.m_Size; break;
            default: return AVERROR(EINVAL);
            }
            if (offset < -base || offset > input.m_Size - base)
                return AVERROR(EINVAL);
            const int result = input.m_File.Seek(static_cast<int>(base + offset));
            return result >= 0 ? result : AVERROR(EIO);
        }

        FileBuffer m_File;
        int64_t m_Size;
        AVIOContext* m_Input = nullptr;
    };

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
