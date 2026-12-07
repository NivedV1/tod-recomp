// Smoke test for the native OpenGL backend: opens a GL window, clears it with
// an animated colour and exits on quit/Escape/Q.
#include "GfxInternal_OGL.h"
#include "MeshBuffer_OGL.h"
#include "Texture_OGL.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdio>
#include <cstdlib>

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

    // Cheap env-gated post-process check: TOD_BRIGHTNESS / TOD_SATURATION draw
    // the overlay once per frame and the first frame logs the restored state.
    const char* brightnessEnv = std::getenv("TOD_BRIGHTNESS");
    const char* saturationEnv = std::getenv("TOD_SATURATION");
    const float brightness = brightnessEnv ? std::strtof(brightnessEnv, nullptr) : 1.0f;
    const float saturation = saturationEnv ? std::strtof(saturationEnv, nullptr) : 1.0f;
    bool overlayLogged = false;

    // 4x2 checkerboard uploaded as an OpenGL texture.
    static const unsigned char checker[32] = {
        255, 255, 255, 255,  40, 40, 40, 255,  255, 255, 255, 255,  40, 40, 40, 255,
         40,  40,  40, 255, 255, 255, 255, 255,   40,  40,  40, 255, 255, 255, 255, 255,
    };
    Texture_OGL texture;
    texture.Create(4, 2, checker);

    // Exercise the render-target path once: draw into an offscreen texture,
    // then restore the display framebuffer/viewport.
    Texture_OGL renderTarget;
    renderTarget.Create(64, 64, nullptr);
    if (renderTarget.BindAsRenderTarget())
    {
        glViewport(0, 0, 64, 64);
        glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        renderTarget.UnbindRenderTarget();
        std::fprintf(stderr, "[gfx_smoke] FBO ok (handle=%u, colour=%u)\n",
                     renderTarget.FramebufferHandle(), renderTarget.Handle());
    }
    else
    {
        std::fprintf(stderr, "[gfx_smoke] FBO unavailable\n");
    }
    glViewport(0, 0, static_cast<GLsizei>(resolution.x),
               static_cast<GLsizei>(resolution.y));

    // Interleaved pos(3)+UV(2) quad, drawn through the VBO wrapper.
    static const float vertices[] = {
        -0.6f, -0.4f, 0.0f, 0.0f, 0.0f,
         0.6f, -0.4f, 0.0f, 4.0f, 0.0f,
         0.6f,  0.4f, 0.0f, 4.0f, 2.0f,
        -0.6f,  0.4f, 0.0f, 0.0f, 2.0f,
    };
    static const unsigned short indices[] = { 0, 1, 2, 0, 2, 3 };
    MeshBuffer_OGL mesh;
    mesh.Upload(vertices, sizeof(vertices), indices, 6);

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

        gfx.BeginScene();
        gfx.EnableZTest(false);
        gfx.EnableAlphaTest(false);
        gfx.EnableFog(false);
        gfx.SetZBias(0);
        gfx.Clear(3, ColorRGB(0.1f + 0.05f * t, 0.2f, 0.3f, 1.0f));
        glLoadIdentity();

        texture.Bind();
        mesh.Draw();
        gfx.DrawTestTriangle();

        const ColorRGB lineColor(1.0f, 1.0f, 0.2f, 1.0f);
        gfx.RenderLine2D(Vector2f(-0.9f, -0.9f), Vector2f(0.9f, -0.9f), lineColor);
        gfx.RenderTriangle2D(Vector2f(0.0f, 0.6f), Vector2f(-0.2f, 0.3f),
                             Vector2f(0.2f, 0.3f), lineColor);
        gfx.RenderQuad(Vector3f(-0.1f, -0.2f, 0.0f), Vector3f(-0.1f, -0.3f, 0.0f),
                       Vector3f(0.1f, -0.2f, 0.0f), Vector3f(0.1f, -0.3f, 0.0f), lineColor);

        if (brightness != 1.0f)
            gfx.DrawBrightness(brightness);
        if (saturation != 1.0f)
            gfx.DrawSaturation(saturation);

        if (!overlayLogged && (brightness != 1.0f || saturation != 1.0f))
        {
            GLint equation = 0, src = 0, dst = 0;
            glGetIntegerv(GL_BLEND_EQUATION, &equation);
            glGetIntegerv(GL_BLEND_SRC, &src);
            glGetIntegerv(GL_BLEND_DST, &dst);
            std::fprintf(stderr,
                         "[gfx_smoke] overlay brightness=%.2f saturation=%.2f; "
                         "restored blend=%d equation=%d src=%d dst=%d\n",
                         brightness, saturation, glIsEnabled(GL_BLEND) ? 1 : 0,
                         equation, src, dst);
            overlayLogged = true;
        }

        gfx.Present();
        t += 0.05f;
        SDL_Delay(16);
    }

    return 0;
}
