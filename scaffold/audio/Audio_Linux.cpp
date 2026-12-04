#include "Audio_Linux.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace
{
    float Clamp(float value, float low, float high)
    {
        return value < low ? low : (value > high ? high : value);
    }

    Sint16 ClampS16(double value)
    {
        if (value > 32767.0) return 32767;
        if (value < -32768.0) return -32768;
        return static_cast<Sint16>(value);
    }
}

Audio_Linux::Audio_Linux()
    : m_Device(0), m_Volume(1.0f), m_Hertz(440.0f), m_Phase(0.0),
      m_NextVoiceId(1), m_PCMVoice(-1)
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
    m_Voices.clear();
    m_PCMVoice = -1;
}

void Audio_Linux::SetVolume(float volume)
{
    m_Volume = Clamp(volume, 0.0f, 1.0f);
}

void Audio_Linux::SetTone(float hertz)
{
    m_Hertz = hertz;
}

bool Audio_Linux::LoadPCM(const void* data, std::size_t bytes, bool loop)
{
    ClearPCM();
    m_PCMVoice = AddVoice(data, bytes, 1.0f, 0.0f, loop);
    return m_PCMVoice >= 0;
}

void Audio_Linux::ClearPCM()
{
    if (m_PCMVoice >= 0)
    {
        RemoveVoice(m_PCMVoice);
        m_PCMVoice = -1;
    }
}

int Audio_Linux::AddVoice(const void* data, std::size_t bytes,
                          float volume, float pan, bool loop)
{
    if (!data || !bytes)
        return -1;

    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    Voice voice;
    const Uint8* begin = static_cast<const Uint8*>(data);
    voice.data.assign(begin, begin + bytes);
    voice.position = 0;
    voice.volume = Clamp(volume, 0.0f, 1.0f);
    voice.pan = Clamp(pan, -1.0f, 1.0f);
    voice.loop = loop;
    voice.active = true;
    const int id = m_NextVoiceId++;
    m_Voices[id] = voice;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return id;
}

bool Audio_Linux::RemoveVoice(int id)
{
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    const bool removed = m_Voices.erase(id) != 0;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return removed;
}

bool Audio_Linux::SetVoiceVolume(int id, float volume)
{
    auto it = m_Voices.find(id);
    if (it == m_Voices.end())
        return false;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    it->second.volume = Clamp(volume, 0.0f, 1.0f);
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

bool Audio_Linux::SetVoicePan(int id, float pan)
{
    auto it = m_Voices.find(id);
    if (it == m_Voices.end())
        return false;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    it->second.pan = Clamp(pan, -1.0f, 1.0f);
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

bool Audio_Linux::StartVoice(int id)
{
    auto it = m_Voices.find(id);
    if (it == m_Voices.end())
        return false;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    it->second.position = 0;
    it->second.active = true;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

bool Audio_Linux::StopVoice(int id)
{
    auto it = m_Voices.find(id);
    if (it == m_Voices.end())
        return false;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 1);
    it->second.active = false;
    if (m_Device)
        SDL_PauseAudioDevice(m_Device, 0);
    return true;
}

void Audio_Linux::Callback(void* userdata, Uint8* stream, int length)
{
    Audio_Linux* self = static_cast<Audio_Linux*>(userdata);
    if (!self)
        return;

    const int frames = length / static_cast<int>(2 * sizeof(Sint16));
    Sint16* output = reinterpret_cast<Sint16*>(stream);
    bool anyVoice = false;

    for (int frame = 0; frame < frames; ++frame)
    {
        double left = 0.0;
        double right = 0.0;
        for (auto& entry : self->m_Voices)
        {
            Voice& voice = entry.second;
            if (!voice.active || voice.data.empty())
                continue;
            if (voice.position + 4 > voice.data.size())
            {
                if (voice.loop)
                    voice.position = 0;
                else
                {
                    voice.active = false;
                    continue;
                }
            }
            if (voice.position + 4 > voice.data.size())
                continue;

            Sint16 sampleLeft = 0;
            Sint16 sampleRight = 0;
            std::memcpy(&sampleLeft, voice.data.data() + voice.position, sizeof(Sint16));
            std::memcpy(&sampleRight, voice.data.data() + voice.position + 2, sizeof(Sint16));
            voice.position += 4;
            anyVoice = true;

            const float leftGain = voice.volume * (voice.pan <= 0.0f ? 1.0f : 1.0f - voice.pan);
            const float rightGain = voice.volume * (voice.pan >= 0.0f ? 1.0f : 1.0f + voice.pan);
            left += sampleLeft * leftGain;
            right += sampleRight * rightGain;
        }

        if (!anyVoice)
        {
            const Sint16 tone = static_cast<Sint16>(
                std::sin(self->m_Phase) * 12000.0 * self->m_Volume);
            left = right = tone;
            const double step = 6.283185307179586 * self->m_Hertz / self->m_Spec.freq;
            self->m_Phase += step;
            if (self->m_Phase > 6.283185307179586)
                self->m_Phase -= 6.283185307179586;
        }

        output[frame * 2] = ClampS16(left * self->m_Volume);
        output[frame * 2 + 1] = ClampS16(right * self->m_Volume);
    }

    if (static_cast<std::size_t>(length) > static_cast<std::size_t>(frames) * 4)
        std::memset(output + frames * 2, 0,
                    static_cast<std::size_t>(length) - static_cast<std::size_t>(frames) * 4);
}
