// Linux implementation of StreamedSoundBuffers. The original class is a
// DirectSound/DieselPower mixer; until a real audio backend is ported this
// keeps the public API, volume defaults and listener state so game code links
// and runs with silent output.
#include "StreamedSoundBuffers.h"
#include "LogDump.h"
#include "Scene.h"
#include "Timer.h"

#include <chrono>
#include <thread>

StreamedSoundBuffers* g_StreamedSoundBuffers = nullptr;

std::vector<SoundBufferStatus> StreamedSoundBuffers::vSoundBuffers;
float StreamedSoundBuffers::DefaultFxVolume;
float StreamedSoundBuffers::DefaultAmbienceVolume;
float StreamedSoundBuffers::DefaultMusicVolume;
float StreamedSoundBuffers::DefaultSpeaksVolume;
SoundSystemType StreamedSoundBuffers::SoundRendererId;
HANDLE StreamedSoundBuffers::SemaphoreObject;
StreamedSoundBuffer* StreamedSoundBuffers::StaticStreamedSound = nullptr;
SoundBufferStatus SoundBufferStatus::EmptyInstance;

void StreamedSoundBuffers::SetDefaultFxVolume(float vol)
{
    DefaultFxVolume = vol;
}

void StreamedSoundBuffers::SetDefaultAmbienceVolume(float vol)
{
    DefaultAmbienceVolume = vol;
}

void StreamedSoundBuffers::SetDefaultMusicVolume(float vol)
{
    DefaultMusicVolume = vol;
}

void StreamedSoundBuffers::SetDefaultSpeaksVolume(float vol)
{
    DefaultSpeaksVolume = vol;
}

float StreamedSoundBuffers::GetDefaultFxVolume()
{
    return DefaultFxVolume;
}

float StreamedSoundBuffers::GetDefaultAmbienceVolume()
{
    return DefaultAmbienceVolume;
}

float StreamedSoundBuffers::GetDefaultMusicVolume()
{
    return DefaultMusicVolume;
}

float StreamedSoundBuffers::GetDefaultSpeaksVolume()
{
    return DefaultSpeaksVolume;
}

void StreamedSoundBuffers::RememberSoundRenderer(SoundSystemType soundRendererId)
{
    // No registry on Linux; keep the in-process selection only.
    SoundRendererId = soundRendererId;
}

SoundSystemType StreamedSoundBuffers::GetSoundRenderer()
{
    if (!SoundRendererId)
        SoundRendererId = SOUND_SYSTEM_AUTOSELECT;
    return SoundRendererId;
}

SoundBufferStatus& StreamedSoundBuffers::FindSoundBufferInBuffersList(const StreamedSoundBuffer* ssb)
{
    for (unsigned int i = 0; i < vSoundBuffers.size(); ++i)
        if (!vSoundBuffers[i].m_InUse || vSoundBuffers[i].m_StreamBufferPtr == ssb)
            return vSoundBuffers[i];

    return SoundBufferStatus::EmptyInstance;
}

StreamedSoundBuffers::StreamedSoundBuffers(char channels, int sampleRate)
{
    MESSAGE_CLASS_CREATED(StreamedSoundBuffers);

    m_SoundList_1_Ptr = &m_SoundList_1;
    m_SoundList_2_Ptr = &m_SoundList_2;
    m_SoundList_3_Ptr = &m_SoundList_3;
    m_SoundList_4_Ptr = &m_SoundList_4;
    m_SoundList_5_Ptr = &m_SoundList_5;
    m_SoundList_6_Ptr = &m_SoundList_6;
    m_SoundList_7_Ptr = &m_SoundList_7;
    m_SoundList_8_Ptr = &m_SoundList_8;

    field_8 = 0.001f;
    field_C = 1;
    m_MultichannelStreamedSoundsNum = NULL;
    m_PlayingMonoStreamsNumber = NULL;
    m_MonoStreamsNumber = 0;
    m_Sound = true;
    field_14 = NULL;

    SemaphoreObject = nullptr;
    m_MaxConcurrentSounds = STREAMEDSOUNDBUFFERS_MAX_CONCURRENT_SOUNDS;
    m_CurrentlyPlaying = NULL;

    m_DirectSoundBuffer = nullptr;
    m_DirectSoundBuffer_1 = nullptr;
    m_DirectSound3DBuffer = nullptr;
    m_DirectSound = nullptr;
    DieselPower2DStream = nullptr;
    DieselPower3DStream = nullptr;
    m_DieselPower = nullptr;
    m_DieselPower_1 = nullptr;
    field_50 = nullptr;

    m_DirectSoundChannels = channels;
    m_DirectSoundSampleRate = sampleRate;
    m_DirectSoundBits = 16;

    // The speaker configuration cannot be queried without DirectSound; the
    // neutral value is stereo, which is what the mixer assumes anyway.
    m_SpeakerConfig = SPEAKER_CONFIG_STEREO;

    // No DirectSound/DieselPower device is opened on Linux. Mark the backend
    // undefined so device-specific branches stay inert.
    m_SoundSystem = SOUND_SYSTEM_UNDEFINED;
    SoundRendererId = SOUND_SYSTEM_UNDEFINED;

    m_GlobalPauseCalled = false;
    m_GlobalPause = false;
    m_Muted = false;

    LogDump::LogA("streamed sound buffers: no audio backend on Linux, running silent\n");
}

StreamedSoundBuffers::~StreamedSoundBuffers()
{
    MESSAGE_CLASS_DESTROYED(StreamedSoundBuffers);

    for (unsigned int ind = 0; ind < m_DieselPowerSoundBuffers.size(); ++ind)
        delete m_DieselPowerSoundBuffers[ind];
    for (unsigned int ind = 0; ind < m_StreamDataBufferList.size(); ++ind)
        delete m_StreamDataBufferList[ind];
}

float StreamedSoundBuffers::GetDefaultVolumeForType(int type)
{
    switch (type)
    {
    case 0:
        return DefaultFxVolume;
    case 1:
        return DefaultAmbienceVolume;
    case 2:
        return DefaultMusicVolume;
    case 3:
        return DefaultSpeaksVolume;
    default:
        return 0.0f;
    }
}

void StreamedSoundBuffers::SetListener3DPos(const Vector4f& pos)
{
    // No 3D audio device is open; the listener position is not consumed.
    (void)pos;
}

void StreamedSoundBuffers::SetListener3DOrientation(const Orientation& orient)
{
    (void)orient;
}

void StreamedSoundBuffers::GetListener3DOrientation(Orientation& outOrient)
{
    outOrient = Orientation(0.0f, 0.0f, 0.0f, 0.0f);
}

void StreamedSoundBuffers::UpdateSoundBuffers()
{
    // No streaming backend yet; nothing to advance.
}

void StreamedSoundBuffers::WaitForSoftPause()
{
    const int startTime = Timer::GetMilliseconds();

    while (m_GlobalPauseCalled)
    {
        UpdateSoundBuffers();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    const int interval = Timer::GetMilliseconds() - startTime;
    if (interval > 10)
        LogDump::LogA("MeasureWaitForSoftPause slept %dms\n", interval);
}

void StreamedSoundBuffers::_43D200(LPDIRECTSOUNDBUFFER, const float, const int, const int, const int)
{
    // Upstream is empty; kept so StreamedSoundBuffer::Play links.
}

void StreamedSoundBuffers::RemoveSoundBufferFromList(StreamedSoundBuffer* soundbuffer)
{
    bool sndbuffound = false;
    std::vector<StreamedSoundBuffer*> soundbufferstemplist;
    soundbufferstemplist.reserve(m_StreamDataBufferList.size());

    for (unsigned int i = 0; i < m_StreamDataBufferList.size(); ++i)
        if (m_StreamDataBufferList[i] == soundbuffer)
            sndbuffound = true;
        else
            soundbufferstemplist.push_back(m_StreamDataBufferList[i]);

    m_StreamDataBufferList.swap(soundbufferstemplist);

    if (sndbuffound)
    {
        if (soundbuffer->Channels <= 1)
        {
            if (soundbuffer->Channels == 1)
                if (soundbuffer->Flags.Started)
                    m_PlayingMonoStreamsNumber--;
                else
                    m_MonoStreamsNumber--;
        }
        else
            m_MultichannelStreamedSoundsNum--;
    }
}
