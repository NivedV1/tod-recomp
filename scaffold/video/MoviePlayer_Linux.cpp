#include "MoviePlayer_Linux.h"
#include "Texture_OGL.h"

MoviePlayer_Linux::MoviePlayer_Linux() : m_Frames(0) {}

MoviePlayer_Linux::~MoviePlayer_Linux()
{
    Close();
}

bool MoviePlayer_Linux::Open(const char* path)
{
    Close();
    if (!m_Video.Open(path))
        return false;
    m_Frames = 0;
    return true;
}

bool MoviePlayer_Linux::NextFrame(Texture_OGL& texture)
{
    if (!m_Video.NextFrame())
        return false;
    if (!m_Video.ToRGBA(m_RGBA))
        return false;
    if (!texture.UpdateRGBA(static_cast<unsigned int>(m_Video.Width()),
                            static_cast<unsigned int>(m_Video.Height()),
                            m_RGBA.data()))
        return false;
    ++m_Frames;
    return true;
}

void MoviePlayer_Linux::Close()
{
    m_Video.Close();
    m_RGBA.clear();
    m_Frames = 0;
}
