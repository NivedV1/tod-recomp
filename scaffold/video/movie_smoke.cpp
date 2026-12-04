// Decode every frame of a video into an OpenGL texture, then draw the last
// frame as a quad. Usage: movie_smoke <video>
#include "GfxInternal_OGL.h"
#include "MeshBuffer_OGL.h"
#include "MoviePlayer_Linux.h"
#include "Texture_OGL.h"

#include <GL/gl.h>
#include <cstdio>

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <video>\n", argv[0]);
        return 2;
    }

    ScreenResolution resolution;
    resolution.x = 640;
    resolution.y = 480;
    GfxInternal_OGL gfx(resolution, 0, 0, 0, 0);
    if (!gfx.Context())
    {
        std::fprintf(stderr, "Failed to create OpenGL context: %s\n", SDL_GetError());
        return 1;
    }

    MoviePlayer_Linux player;
    if (!player.Open(argv[1]))
    {
        std::fprintf(stderr, "Failed to open %s\n", argv[1]);
        return 1;
    }

    Texture_OGL texture;
    while (player.NextFrame(texture))
    {
    }
    std::printf("Video %dx%d: %lu frames uploaded (texture %ux%u)\n",
                player.Width(), player.Height(), player.FramesDecoded(),
                texture.Width(), texture.Height());
    if (!texture.Handle())
        return 1;

    static const float vertices[] = {
        -0.6f, -0.4f, 0.0f, 0.0f, 0.0f,
         0.6f, -0.4f, 0.0f, 1.0f, 0.0f,
         0.6f,  0.4f, 0.0f, 1.0f, 1.0f,
        -0.6f,  0.4f, 0.0f, 0.0f, 1.0f,
    };
    static const unsigned short indices[] = { 0, 1, 2, 0, 2, 3 };
    MeshBuffer_OGL mesh;
    mesh.Upload(vertices, sizeof(vertices), indices, 6);

    gfx.Clear(3, ColorRGB(0.0f, 0.0f, 0.0f, 1.0f));
    glLoadIdentity();
    texture.Bind();
    mesh.Draw();
    gfx.Present();
    SDL_Delay(50);
    return 0;
}
