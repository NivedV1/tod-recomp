#pragma once

#include <SDL2/SDL.h>

#include <cstddef>
#include <map>
#include <memory>
#include <vector>

// Native replacement for the device level of DSound. Voices are 16-bit stereo
// PCM buffers mixed by the SDL callback; game-facing stream classes map onto
// them through AudioStream_Linux.
class Audio_Linux
{
public:
    using Samples = std::shared_ptr<const std::vector<Uint8>>;

    struct Voice
    {
        Samples     data;
        double      frame;
        float       rate;
        bool        paused;
        float       volume;
        float       pan;     // -1 = left, 0 = centre, 1 = right
        float       occlusion; // 0 = clear, 1 = fully occluded
        float       lpLeft;
        float       lpRight;
        bool        loop;
        bool        active;
    };

    Audio_Linux();
    ~Audio_Linux();

    bool Init(int frequency = 44100, int channels = 2);
    void Close();
    bool IsReady() const { return m_Device != 0; }
    const SDL_AudioSpec& Spec() const { return m_Spec; }

    void SetVolume(float volume);
    void SetTone(float hertz);

    // Simple single-buffer playback (kept for compatibility with pcm_smoke).
    bool LoadPCM(const void* data, std::size_t bytes, bool loop = false);
    void ClearPCM();

    // Multi-voice streaming API. Returns a stable voice id or -1.
    int  AddVoice(const void* data, std::size_t bytes,
                  float volume = 1.0f, float pan = 0.0f, bool loop = false);
    int AddVoice(Samples data, float volume, float pan, bool loop);
    bool RemoveVoice(int id);
    bool SetVoiceVolume(int id, float volume);
    bool SetVoicePan(int id, float pan);
    bool SetVoiceRate(int id, float rate);
    bool SetVoiceOcclusion(int id, float occlusion);
    bool PauseVoice(int id, bool paused);
    bool VoicePlaying(int id) const;
    bool StartVoice(int id);
    bool StopVoice(int id);

    // Renders `length` bytes of 16-bit stereo PCM into `stream` (used by SDL callback and tests).
    void RenderFrames(Uint8* stream, int length);

private:
    SDL_AudioDeviceID m_Device;
    SDL_AudioSpec     m_Spec;
    float             m_Volume;
    float             m_Hertz;
    double            m_Phase;
    std::map<int, Voice> m_Voices;
    int               m_NextVoiceId;
    int               m_PCMVoice;

    static void Callback(void* userdata, Uint8* stream, int length);
};
