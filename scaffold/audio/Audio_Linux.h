#pragma once

#include <SDL2/SDL.h>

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

private:
    SDL_AudioDeviceID m_Device;
    SDL_AudioSpec     m_Spec;
    float             m_Volume;
    float             m_Hertz;
    double            m_Phase;

    static void Callback(void* userdata, Uint8* stream, int length);
};
