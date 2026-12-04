#pragma once

#include <GL/gl.h>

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

    unsigned int Width() const { return m_Width; }
    unsigned int Height() const { return m_Height; }
    GLuint Handle() const { return m_Texture; }

private:
    GLuint       m_Texture;
    unsigned int m_Width;
    unsigned int m_Height;
};
