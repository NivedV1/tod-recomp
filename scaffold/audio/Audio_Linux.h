#pragma once

#include <SDL2/SDL.h>

#include <cstddef>
#include <vector>

// First native replacement for DSound. The game's StreamedSoundBuffer classes
// will be mapped onto this device interface in later steps.
class Audio_Linux
{
public:
    Audio_Linux();
    ~Audio_Linux();

    bool Init(int frequency = 44100, int channels = 2);
    void Close();
    bool IsReady() const { return m_Device != 0; }
    const SDL_AudioSpec& Spec() const { return m_Spec; }

    void SetVolume(float volume);
    void SetTone(float hertz);

    // Play back raw PCM matching the opened device format (16-bit signed,
    // device sample rate/channels). This is the device-level replacement for
    // streamed sound buffers; WAV/OGG loading is done by the caller.
    bool LoadPCM(const void* data, std::size_t bytes);
    void SetLoop(bool loop) { m_Loop = loop; }
    void ClearPCM();

private:
    std::vector<Uint8> m_PCM;
    std::size_t        m_PCMPos;
    bool               m_Loop;
    SDL_AudioDeviceID m_Device;
    SDL_AudioSpec     m_Spec;
    float             m_Volume;
    float             m_Hertz;
    double            m_Phase;

    static void Callback(void* userdata, Uint8* stream, int length);
};
