#include "Audio_Linux.h"

#include <algorithm>
#include <cmath>
#include <cstring>

Audio_Linux::Audio_Linux()
    : m_Device(0), m_Volume(0.25f), m_Hertz(440.0f), m_Phase(0.0),
      m_PCMPos(0), m_Loop(false)
{
    std::memset(&m_Spec, 0, sizeof(m_Spec));
}

Audio_Linux::~Audio_Linux()
{
    Close();
}

bool Audio_Linux::Init(int frequency, int channels)
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        return false;

    m_Spec.freq = frequency;
    m_Spec.format = AUDIO_S16SYS;
    m_Spec.channels = static_cast<Uint8>(channels);
    m_Spec.samples = 1024;
    m_Spec.callback = &Audio_Linux::Callback;
    m_Spec.userdata = this;

    m_Device = SDL_OpenAudioDevice(nullptr, 0, &m_Spec, nullptr, 0);
    if (!m_Device)
        return false;

    SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

void Audio_Linux::Close()
{
    if (m_Device)
    {
        SDL_CloseAudioDevice(m_Device);
        m_Device = 0;
    }
}

void Audio_Linux::SetVolume(float volume)
{
    m_Volume = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
}

void Audio_Linux::SetTone(float hertz)
{
    m_Hertz = hertz;
}

bool Audio_Linux::LoadPCM(const void* data, std::size_t bytes)
{
    if (!data || !bytes)
        return false;

    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    const Uint8* begin = static_cast<const Uint8*>(data);
    m_PCM.assign(begin, begin + bytes);
    m_PCMPos = 0;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

void Audio_Linux::ClearPCM()
{
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    m_PCM.clear();
    m_PCMPos = 0;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
}

void Audio_Linux::Callback(void* userdata, Uint8* stream, int length)
{
    Audio_Linux* self = static_cast<Audio_Linux*>(userdata);
    if (!self)
        return;

    if (!self->m_PCM.empty())
    {
        const std::size_t remaining = self->m_PCM.size() - self->m_PCMPos;
        const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(length), remaining);
        std::memcpy(stream, self->m_PCM.data() + self->m_PCMPos, count);
        if (count < static_cast<std::size_t>(length))
            std::memset(stream + count, 0, static_cast<std::size_t>(length) - count);
        self->m_PCMPos += count;
        if (self->m_PCMPos >= self->m_PCM.size())
        {
            if (self->m_Loop)
                self->m_PCMPos = 0;
            else
                self->m_PCM.clear();
        }
        return;
    }

    Sint16* out = reinterpret_cast<Sint16*>(stream);
    const int samples = length / static_cast<int>(sizeof(Sint16));
    const double step = 6.283185307179586 * self->m_Hertz / self->m_Spec.freq;

    for (int i = 0; i < samples; ++i)
    {
        const Sint16 value = static_cast<Sint16>(std::sin(self->m_Phase) * 12000.0 * self->m_Volume);
        out[i] = value;
        self->m_Phase += step;
        if (self->m_Phase > 6.283185307179586)
            self->m_Phase -= 6.283185307179586;
    }
}
