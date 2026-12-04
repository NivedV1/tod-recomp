#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class Audio_Linux;
struct AVIOContext;

// Device-level replacement for a streamed sound buffer: decodes a game audio
// file to 44.1 kHz stereo PCM and plays it as an Audio_Linux voice.
class AudioStream_Linux
{
public:
    explicit AudioStream_Linux(Audio_Linux& device);
    ~AudioStream_Linux();

    bool Open(const char* path);
    bool Open(AVIOContext& input);
    bool Play(bool loop = false);
    void Stop();
    bool IsPlaying() const { return m_Voice >= 0; }

    void SetVolume(float volume);
    void SetPan(float pan);

    // Game-facing 3D/pitch controls. Not implemented yet — the native device
    // currently mixes stereo voices only.
    void SetPosition(float, float, float) {}
    void SetFrequency(float) {}

    const std::vector<uint8_t>& PCM() const { return m_PCM; }

private:
    Audio_Linux&         m_Device;
    std::vector<uint8_t> m_PCM;
    int                  m_Voice;
    float                m_Volume;
    float                m_Pan;
};
