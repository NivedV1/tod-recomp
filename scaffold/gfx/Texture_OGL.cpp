#include "Texture_OGL.h"
#include "GfxInternal_OGL.h"

#include <cstdio>

RenderTarget_OGL::RenderTarget_OGL()
    : m_Framebuffer(0), m_DepthRenderbuffer(0), m_ColorTexture(0),
      m_Width(0), m_Height(0) {}

RenderTarget_OGL::~RenderTarget_OGL()
{
    Destroy();
}

bool RenderTarget_OGL::Bind(unsigned int width, unsigned int height, GLuint colorTexture)
{
    if (!width || !height || !colorTexture)
        return false;

    if (!m_Framebuffer || m_Width != width || m_Height != height ||
        m_ColorTexture != colorTexture)
    {
        Destroy();

        glGenFramebuffersEXT(1, &m_Framebuffer);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, m_Framebuffer);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT,
                                 GL_TEXTURE_2D, colorTexture, 0);

        glGenRenderbuffersEXT(1, &m_DepthRenderbuffer);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, m_DepthRenderbuffer);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24, width, height);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT,
                                     GL_RENDERBUFFER_EXT, m_DepthRenderbuffer);

        const GLenum status = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
        if (status != GL_FRAMEBUFFER_COMPLETE_EXT)
        {
            static bool reported = false;
            if (!reported)
            {
                std::fprintf(stderr, "[Texture_OGL] framebuffer incomplete at %ux%u: 0x%x\n",
                             width, height, status);
                reported = true;
            }
            Destroy();
            glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
            return false;
        }

        m_ColorTexture = colorTexture;
        m_Width = width;
        m_Height = height;
    }

    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, m_Framebuffer);
    return true;
}

void RenderTarget_OGL::Unbind() const
{
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
}

void RenderTarget_OGL::Destroy()
{
    if (m_Framebuffer)
    {
        GLint bound = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &bound);
        if (static_cast<GLuint>(bound) == m_Framebuffer)
            glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        glDeleteFramebuffersEXT(1, &m_Framebuffer);
    }
    if (m_DepthRenderbuffer)
        glDeleteRenderbuffersEXT(1, &m_DepthRenderbuffer);

    m_Framebuffer = 0;
    m_DepthRenderbuffer = 0;
    m_ColorTexture = 0;
    m_Width = m_Height = 0;
}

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

bool Texture_OGL::BindAsRenderTarget()
{
    if (!m_Texture)
        return false;
    return m_RenderTarget.Bind(m_Width, m_Height, m_Texture);
}

void Texture_OGL::UnbindRenderTarget()
{
    m_RenderTarget.Unbind();
}

void Texture_OGL::Destroy()
{
    m_RenderTarget.Destroy();
    if (m_Texture)
        glDeleteTextures(1, &m_Texture);
    m_Texture = 0;
    m_Width = m_Height = 0;
}
