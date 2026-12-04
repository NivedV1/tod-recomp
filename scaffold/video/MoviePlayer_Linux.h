#pragma once

#include "Video_Linux.h"

class Texture_OGL;

// Native analogue of the game's MoviePlayer: feeds FFmpeg-decoded RGBA frames
// into an OpenGL texture. The game-facing MoviePlayer class and its audio
// stream are not wired up yet.
class MoviePlayer_Linux
{
public:
    MoviePlayer_Linux();
    ~MoviePlayer_Linux();

    bool Open(const char* path);
    bool NextFrame(Texture_OGL& texture);
    void Close();

    bool IsOpen() const { return m_Video.Width() > 0 && m_Video.Height() > 0; }
    int Width() const { return m_Video.Width(); }
    int Height() const { return m_Video.Height(); }
    unsigned long FramesDecoded() const { return m_Frames; }

private:
    Video_Linux          m_Video;
    std::vector<uint8_t> m_RGBA;
    unsigned long        m_Frames;
};
