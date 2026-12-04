#include "Texture_OGL.h"
#include "GfxInternal_OGL.h"

Texture_OGL::Texture_OGL() : m_Texture(0), m_Width(0), m_Height(0) {}

Texture_OGL::~Texture_OGL()
{
    Destroy();
}

bool Texture_OGL::Create(unsigned int width, unsigned int height, const void* rgba)
{
    if (!width || !height)
        return false;

    Destroy();
    glGenTextures(1, &m_Texture);
    glBindTexture(GL_TEXTURE_2D, m_Texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);

    m_Width = width;
    m_Height = height;
    return true;
}

bool Texture_OGL::UpdateRGBA(unsigned int width, unsigned int height, const void* rgba)
{
    if (!width || !height || !rgba)
        return false;

    if (m_Texture && m_Width == width && m_Height == height)
    {
        glBindTexture(GL_TEXTURE_2D, m_Texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        return true;
    }
    return Create(width, height, rgba);
}

void Texture_OGL::Bind(unsigned int stage) const
{
    if (!m_Texture || stage >= 8)
        return;
    glActiveTexture(GL_TEXTURE0 + stage);
    glBindTexture(GL_TEXTURE_2D, m_Texture);
    if (g_GfxInternal_OGL)
        g_GfxInternal_OGL->ApplyTextureStageState(stage);
}

void Texture_OGL::Destroy()
{
    if (m_Texture)
        glDeleteTextures(1, &m_Texture);
    m_Texture = 0;
    m_Width = m_Height = 0;
}
