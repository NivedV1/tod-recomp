#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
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
    bool IsPlaying() const;
    void Pause(bool paused);

    void SetVolume(float volume);
    void SetPan(float pan);
    void SetFrequency(float rate);
    void SetOcclusion(float occlusion);

    using Samples = std::shared_ptr<const std::vector<uint8_t>>;
    const std::vector<uint8_t>& PCM() const { return *m_PCM; }
    Samples SharedPCM() const { return m_PCM; }
    void Open(Samples pcm);

private:
    Audio_Linux&         m_Device;
    Samples m_PCM = std::make_shared<const std::vector<uint8_t>>();
    int                  m_Voice;
    float                m_Volume;
    float                m_Pan;
    float                m_Rate = 1.0f;
    float                m_Occlusion = 0.0f;
};
