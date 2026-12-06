#pragma once

class StreamedSoundBuffer;

// Game-thread interface. SDL owns the mixing callback.
namespace GameSound
{
    bool Init();
    void Close();
    StreamedSoundBuffer* Open(const char* path, bool spatial, bool cutAtMax = false);
    StreamedSoundBuffer* OpenEffect(const char* path, bool spatial, bool cutAtMax);
    void Listener(float x, float y, float z);
    void Orientation(float w, float x, float y, float z);
    void Update(bool muted, bool paused);
}
