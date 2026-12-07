#pragma once

#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glext.h>

// Framebuffer-object helper for a render-target texture. The colour texture
// is supplied by the owning Texture_OGL; the depth renderbuffer and the
// framebuffer object are created lazily on the first Bind and recreated when
// the size or the colour attachment changes.
class RenderTarget_OGL
{
public:
    RenderTarget_OGL();
    ~RenderTarget_OGL();

    bool Bind(unsigned int width, unsigned int height, GLuint colorTexture);
    void Unbind() const;
    GLuint Handle() const { return m_Framebuffer; }
    void Destroy();

private:
    GLuint       m_Framebuffer;
    GLuint       m_DepthRenderbuffer;
    GLuint       m_ColorTexture;
    unsigned int m_Width;
    unsigned int m_Height;
};

// Minimal OpenGL texture wrapper. The game-facing Texture class will be
// mapped onto this once the D3D9 texture path is decompiled far enough.
class Texture_OGL
{
public:
    Texture_OGL();
    ~Texture_OGL();

    bool Create(unsigned int width, unsigned int height, const void* rgba);
    // Upload a decoded video frame: reuses the texture when the size matches.
    bool UpdateRGBA(unsigned int width, unsigned int height, const void* rgba);
    void Bind(unsigned int stage = 0) const;
    void Destroy();

    // Render-target support: the colour attachment is this texture.
    bool BindAsRenderTarget();
    void UnbindRenderTarget();
    GLuint FramebufferHandle() const { return m_RenderTarget.Handle(); }

    unsigned int Width() const { return m_Width; }
    unsigned int Height() const { return m_Height; }
    GLuint Handle() const { return m_Texture; }

private:
    GLuint           m_Texture;
    unsigned int     m_Width;
    unsigned int     m_Height;
    RenderTarget_OGL m_RenderTarget;
};
