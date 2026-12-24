#include "com_shims.h"
#include "audio_mixer.h"
#include "game_trace.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace
{
    constexpr int32_t S_OK = 0;
    constexpr int32_t E_NOINTERFACE = static_cast<int32_t>(0x80004002u);
    constexpr int32_t E_POINTER = static_cast<int32_t>(0x80004003u);
    constexpr int32_t E_INVALIDARG = static_cast<int32_t>(0x80070057u);
    constexpr int32_t E_OUTOFMEMORY = static_cast<int32_t>(0x8007000Eu);

    uint64_t MonotonicNanoseconds()
    {
        struct timespec ts = {};
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull +
               static_cast<uint64_t>(ts.tv_nsec);
    }

    constexpr uint32_t DSBCAPS_PRIMARYBUFFER = 0x00000001u;
    constexpr uint32_t DSBLOCK_FROMWRITECURSOR = 0x00000001u;
    constexpr uint32_t DSBLOCK_ENTIREBUFFER = 0x00000002u;
    constexpr uint32_t DSBPLAY_LOOPING = 0x00000001u;

    // IID_IUnknown: {00000000-0000-0000-C000-000000000046}.
    const uint8_t kIidUnknown[16] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46,
    };

    // IID_IDirectSound: {279AFA83-4981-11CE-A521-0020AF0BE560}.
    const uint8_t kIidDirectSound[16] = {
        0x83, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11,
        0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60,
    };

    // IID_IDirectSound8: {C50A7E93-F395-4834-9EF6-7FA99DE50966}.
    const uint8_t kIidDirectSound8[16] = {
        0x93, 0x7E, 0x0A, 0xC5, 0x95, 0xF3, 0x34, 0x48,
        0x9E, 0xF6, 0x7F, 0xA9, 0x9D, 0xE5, 0x09, 0x66,
    };

    // IID_IDirectSoundBuffer: {279AFA85-4981-11CE-A521-0020AF0BE560}.
    const uint8_t kIidDirectSoundBuffer[16] = {
        0x85, 0xFA, 0x9A, 0x27, 0x81, 0x49, 0xCE, 0x11,
        0xA5, 0x21, 0x00, 0x20, 0xAF, 0x0B, 0xE5, 0x60,
    };

    // IID_IDirectSoundBuffer8: {6825A449-7524-4D82-9200-0EC6252E2E7A}.
    const uint8_t kIidDirectSoundBuffer8[16] = {
        0x49, 0xA4, 0x25, 0x68, 0x24, 0x75, 0x82, 0x4D,
        0x92, 0x00, 0x0E, 0xC6, 0x25, 0x2E, 0x2E, 0x7A,
    };

    bool GuidEquals(const void* a, const uint8_t* b)
    {
        return a && std::memcmp(a, b, 16) == 0;
    }

    struct DirectSound8
    {
        void* vtable;
        uint32_t refCount;
        uint32_t cooperativeHwnd;
        uint32_t cooperativeFlags;
        uint32_t speakerConfig;
    };

    struct DirectSoundBuffer8
    {
        void* vtable;
        uint32_t refCount;
        uint32_t flags;
        uint32_t formatTag;
        uint32_t lockDepth;
        bool isPrimary;
        CompatAudioBuffer audio;
    };

    const void* DirectSoundBufferVtable();

    void ApplyBufferFormat(DirectSoundBuffer8* const buffer,
                            const uint16_t formatTag,
                            const uint16_t channels,
                            const uint32_t sampleRate,
                            const uint16_t bitsPerSample)
    {
        const uint32_t previousRate =
            buffer->audio.sampleRate ? buffer->audio.sampleRate : 44100u;
        buffer->formatTag = formatTag ? formatTag : 1u;
        buffer->audio.channels = channels ? channels : 2u;
        buffer->audio.sampleRate = sampleRate ? sampleRate : 44100u;
        buffer->audio.bitsPerSample = bitsPerSample ? bitsPerSample : 16u;
        if (!buffer->audio.frequency ||
            buffer->audio.frequency == previousRate)
            buffer->audio.frequency = buffer->audio.sampleRate;
    }

    // ----- IDirectSound8 methods -------------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_QueryInterface(
        DirectSound8* self, const void* riid, void** out)
    {
        if (!out)
            return E_POINTER;
        if (GuidEquals(riid, kIidUnknown) || GuidEquals(riid, kIidDirectSound) ||
            GuidEquals(riid, kIidDirectSound8))
        {
            *out = self;
            ++self->refCount;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DS_AddRef(DirectSound8* self)
    {
        return ++self->refCount;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DS_Release(DirectSound8* self)
    {
        if (--self->refCount == 0)
        {
            delete self;
            return 0;
        }
        return self->refCount;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_CreateSoundBuffer(
        DirectSound8*, const uint32_t* desc, void** out, const uint32_t)
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!desc)
            return E_INVALIDARG;

        DirectSoundBuffer8* const buffer = new DirectSoundBuffer8();
        buffer->vtable = nullptr;
        buffer->refCount = 1;
        buffer->flags = desc[1];
        buffer->formatTag = 1;
        buffer->lockDepth = 0;
        buffer->isPrimary = (desc[1] & DSBCAPS_PRIMARYBUFFER) != 0;

        uint16_t tag = 1, channels = 2, bits = 16;
        uint32_t rate = 44100;
        if (desc[4])
        {
            const uint8_t* const format =
                reinterpret_cast<const uint8_t*>(
                    static_cast<uintptr_t>(desc[4]));
            std::memcpy(&tag, format + 0, 2);
            std::memcpy(&channels, format + 2, 2);
            std::memcpy(&rate, format + 4, 4);
            std::memcpy(&bits, format + 14, 2);
        }
        buffer->formatTag = tag ? tag : 1u;
        buffer->audio.sampleRate = rate ? rate : 44100u;
        buffer->audio.channels = channels ? channels : 2u;
        buffer->audio.bitsPerSample = bits ? bits : 16u;
        buffer->audio.frequency = buffer->audio.sampleRate;
        buffer->audio.volume = 0;
        buffer->audio.pan = 0;
        buffer->audio.status = 0;
        buffer->audio.position = 0.0;

        const uint32_t bufferBytes = buffer->isPrimary ? 0u : desc[2];
        if (!buffer->isPrimary && bufferBytes)
        {
            uint8_t* const data = static_cast<uint8_t*>(
                std::calloc(bufferBytes, 1));
            if (!data)
            {
                delete buffer;
                return E_OUTOFMEMORY;
            }
            buffer->audio.data = data;
            buffer->audio.byteLength = bufferBytes;
        }
        buffer->vtable = const_cast<void*>(DirectSoundBufferVtable());
        if (!buffer->isPrimary && buffer->audio.byteLength)
            CompatAudioMixerRegister(&buffer->audio);

        *out = buffer;
        std::fprintf(stderr, "dsound: CreateSoundBuffer -> %p (%u bytes, %u Hz)\n",
                     static_cast<void*>(buffer), buffer->audio.byteLength,
                     buffer->audio.sampleRate);
        std::fflush(stderr);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_GetCaps(DirectSound8*, uint32_t* caps)
    {
        if (!caps)
            return E_POINTER;
        const uint32_t size = caps[0];
        if (size < 0x60)
            return E_INVALIDARG;
        std::memset(caps, 0, size);
        caps[0] = size;
        caps[1] = 0x00000003u; // DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO
        caps[2] = 8000;        // dwMinSecondarySampleRate
        caps[3] = 96000;       // dwMaxSecondarySampleRate
        caps[4] = 1;           // dwPrimaryBuffers
        caps[5] = 16;          // dwMaxHwMixingAllBuffers
        caps[6] = 16;
        caps[7] = 16;
        caps[8] = 16;
        caps[9] = 16;
        caps[10] = 16;
        caps[11] = 16;
        caps[12] = 16;
        caps[13] = 16;
        caps[14] = 16;
        caps[15] = 16;
        caps[16] = 16;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_DuplicateSoundBuffer(
        DirectSound8*, DirectSoundBuffer8*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_SetCooperativeLevel(
        DirectSound8* self, uint32_t hwnd, uint32_t flags)
    {
        self->cooperativeHwnd = hwnd;
        self->cooperativeFlags = flags;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_Compact(DirectSound8*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_GetSpeakerConfig(
        DirectSound8* self, uint32_t* config)
    {
        if (!config)
            return E_POINTER;
        *config = self->speakerConfig;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_SetSpeakerConfig(
        DirectSound8* self, uint32_t config)
    {
        self->speakerConfig = config;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_Initialize(
        DirectSound8*, const void*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DS_VerifyCertification(
        DirectSound8*, uint32_t* certified)
    {
        if (certified)
            *certified = 1;
        return S_OK;
    }

    struct IDirectSound8Vtable
    {
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *QueryInterface)(DirectSound8*, const void*, void**);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *AddRef)(DirectSound8*);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *Release)(DirectSound8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *CreateSoundBuffer)(DirectSound8*, const uint32_t*, void**, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetCaps)(DirectSound8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *DuplicateSoundBuffer)(DirectSound8*, DirectSoundBuffer8*, void**);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetCooperativeLevel)(DirectSound8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Compact)(DirectSound8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetSpeakerConfig)(DirectSound8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetSpeakerConfig)(DirectSound8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Initialize)(DirectSound8*, const void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *VerifyCertification)(DirectSound8*, uint32_t*);
    };

    const IDirectSound8Vtable g_DirectSound8Vtable = {
        &DS_QueryInterface,
        &DS_AddRef,
        &DS_Release,
        &DS_CreateSoundBuffer,
        &DS_GetCaps,
        &DS_DuplicateSoundBuffer,
        &DS_SetCooperativeLevel,
        &DS_Compact,
        &DS_GetSpeakerConfig,
        &DS_SetSpeakerConfig,
        &DS_Initialize,
        &DS_VerifyCertification,
    };

    // ----- IDirectSoundBuffer8 methods -------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_QueryInterface(
        DirectSoundBuffer8* self, const void* riid, void** out)
    {
        if (!out)
            return E_POINTER;
        if (GuidEquals(riid, kIidUnknown) ||
            GuidEquals(riid, kIidDirectSoundBuffer) ||
            GuidEquals(riid, kIidDirectSoundBuffer8))
        {
            *out = self;
            ++self->refCount;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_AddRef(DirectSoundBuffer8* self)
    {
        return ++self->refCount;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Release(DirectSoundBuffer8* self)
    {
        if (--self->refCount == 0)
        {
            if (self->audio.registered)
                CompatAudioMixerUnregister(&self->audio);
            if (self->audio.data)
                std::free(self->audio.data);
            self->audio.data = nullptr;
            self->audio.byteLength = 0;
            delete self;
            return 0;
        }
        return self->refCount;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetCaps(
        DirectSoundBuffer8*, uint32_t* caps)
    {
        if (!caps)
            return E_POINTER;
        const uint32_t size = caps[0];
        if (size < 20)
            return E_INVALIDARG;
        std::memset(caps, 0, size);
        caps[0] = size;
        caps[1] = 0x000000C0u; // DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetCurrentPosition(
        DirectSoundBuffer8* self, uint32_t* play, uint32_t* write)
    {
        uint32_t position = 0;
        uint32_t writePosition = 0;
        if (self && self->audio.byteLength)
        {
            CompatAudioMixerLock();
            const uint32_t length = self->audio.byteLength;
            CompatAudioBuffer& audio = self->audio;
            // The mixer updates the position once per audio callback. The
            // game polls faster than that and compares consecutive cursor
            // values, so interpolate smoothly from the last callback.
            position = CompatAudioPlayPositionAt(&audio, MonotonicNanoseconds());
            writePosition = position;
            if (audio.status & kCompatDsbStatusPlaying)
            {
                const uint32_t bytesPerSecond =
                    audio.sampleRate * audio.channels *
                    (audio.bitsPerSample / 8u);
                uint32_t latency = bytesPerSecond / 64u; // ~15 ms
                if (latency == 0)
                    latency = audio.channels *
                              (audio.bitsPerSample / 8u);
                writePosition = (position + latency) % length;
            }
            CompatAudioMixerUnlock();
        }
        if (play)
            *play = position;
        if (write)
            *write = writePosition;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetFormat(
        DirectSoundBuffer8* self, uint32_t* format, uint32_t size,
        uint32_t* written)
    {
        if (!format)
            return E_POINTER;
        if (size < 18)
            return E_INVALIDARG;
        std::memset(format, 0, size);
        const uint16_t tag = static_cast<uint16_t>(self->formatTag);
        const uint16_t channels = static_cast<uint16_t>(self->audio.channels);
        const uint16_t bits =
            static_cast<uint16_t>(self->audio.bitsPerSample);
        const uint16_t blockAlign = static_cast<uint16_t>(
            channels * (bits / 8u));
        const uint32_t rate = self->audio.sampleRate;
        const uint32_t avg = rate * blockAlign;
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 0, &tag, 2);
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 2, &channels, 2);
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 4, &rate, 4);
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 8, &avg, 4);
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 12, &blockAlign, 2);
        std::memcpy(reinterpret_cast<uint8_t*>(format) + 14, &bits, 2);
        if (written)
            *written = 18;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetVolume(
        DirectSoundBuffer8* self, int32_t* volume)
    {
        CompatAudioMixerLock();
        const int32_t value = self->audio.volume;
        CompatAudioMixerUnlock();
        if (volume)
            *volume = value;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetPan(
        DirectSoundBuffer8* self, int32_t* pan)
    {
        CompatAudioMixerLock();
        const int32_t value = self->audio.pan;
        CompatAudioMixerUnlock();
        if (pan)
            *pan = value;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetFrequency(
        DirectSoundBuffer8* self, uint32_t* frequency)
    {
        CompatAudioMixerLock();
        const uint32_t value = self->audio.frequency
            ? self->audio.frequency
            : self->audio.sampleRate;
        CompatAudioMixerUnlock();
        if (frequency)
            *frequency = value;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetStatus(
        DirectSoundBuffer8* self, uint32_t* status)
    {
        CompatAudioMixerLock();
        const uint32_t value = self->audio.status;
        CompatAudioMixerUnlock();
        if (status)
            *status = value;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Initialize(
        DirectSoundBuffer8*, DirectSound8*, const uint32_t*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Lock(
        DirectSoundBuffer8* self, uint32_t offset, uint32_t bytes,
        void** audio1, uint32_t* bytes1, void** audio2, uint32_t* bytes2,
        uint32_t flags)
    {
        if (!audio1 || !bytes1)
            return E_POINTER;
        *audio1 = nullptr;
        *bytes1 = 0;
        if (audio2)
            *audio2 = nullptr;
        if (bytes2)
            *bytes2 = 0;
        if (!self || !self->audio.data || self->audio.byteLength == 0)
            return E_INVALIDARG;

        const uint32_t length = self->audio.byteLength;
        if (flags & DSBLOCK_ENTIREBUFFER)
        {
            offset = 0;
            bytes = length;
        }
        else
        {
            if (flags & DSBLOCK_FROMWRITECURSOR)
                offset = static_cast<uint32_t>(self->audio.position) % length;
            if (offset >= length)
                return E_INVALIDARG;
            if (bytes == 0 || bytes > length - offset)
                bytes = length - offset;
        }
        ++self->lockDepth;
        *audio1 = self->audio.data + offset;
        *bytes1 = bytes;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Play(
        DirectSoundBuffer8* self, uint32_t reserved, uint32_t priority,
        uint32_t flags)
    {
        if (!self)
            return E_INVALIDARG;
        if (!self->isPrimary)
            CompatAudioMixerStart();
        CompatAudioMixerLock();
        if (!self->isPrimary)
        {
            if (self->audio.byteLength &&
                self->audio.position >=
                    static_cast<double>(self->audio.byteLength))
                self->audio.position = 0.0;
            const bool wasLooping = (self->audio.status & kCompatDsbStatusLooping) != 0;
            const bool willLoop = (flags & DSBPLAY_LOOPING) != 0;
            if ((self->audio.status & kCompatDsbStatusPlaying) == 0 || wasLooping != willLoop)
            {
                self->audio.lastMixTimestampNs = MonotonicNanoseconds();
                self->audio.loopedBytes = 0.0;
                self->audio.hasReportedPosition = false;
            }
            self->audio.status |= kCompatDsbStatusPlaying;
            if (flags & DSBPLAY_LOOPING)
                self->audio.status |= kCompatDsbStatusLooping;
            else
                self->audio.status &= ~kCompatDsbStatusLooping;
        }
        uint32_t bufferBytes = 0, sampleRate = 0, channels = 0, bits = 0;
        if (!self->isPrimary)
        {
            bufferBytes = self->audio.byteLength;
            sampleRate = self->audio.sampleRate;
            channels = self->audio.channels;
            bits = self->audio.bitsPerSample;
        }
        CompatAudioMixerUnlock();
        if (!self->isPrimary && CompatGameTraceEnabled())
        {
            struct timespec ts = {};
            clock_gettime(CLOCK_REALTIME, &ts);
            const double now = static_cast<double>(ts.tv_sec) +
                                static_cast<double>(ts.tv_nsec) / 1e9;
            std::fprintf(stderr,
                         "dsound: [%.3f] Play self=%p bytes=%u rate=%u ch=%u "
                         "bits=%u flags=0x%X priority=%u reserved=0x%X\n",
                         now, static_cast<void*>(self), bufferBytes,
                         sampleRate, channels, bits, flags, priority,
                         reserved);
            std::fflush(stderr);
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetCurrentPosition(
        DirectSoundBuffer8* self, uint32_t position)
    {
        if (!self)
            return E_INVALIDARG;
        CompatAudioMixerLock();
        if (self->audio.byteLength && position > self->audio.byteLength)
            position = self->audio.byteLength;
        self->audio.position = static_cast<double>(position);
        self->audio.loopedBytes = 0.0;
        self->audio.lastMixTimestampNs = MonotonicNanoseconds();
        self->audio.hasReportedPosition = false;
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetFormat(
        DirectSoundBuffer8* self, const uint32_t* format)
    {
        if (!format || !self)
            return E_POINTER;
        const uint8_t* const bytes = reinterpret_cast<const uint8_t*>(format);
        uint16_t tag = 0, channels = 0, bits = 0;
        uint32_t rate = 0;
        std::memcpy(&tag, bytes + 0, 2);
        std::memcpy(&channels, bytes + 2, 2);
        std::memcpy(&rate, bytes + 4, 4);
        std::memcpy(&bits, bytes + 14, 2);
        CompatAudioMixerLock();
        ApplyBufferFormat(self, tag, channels, rate, bits);
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetVolume(
        DirectSoundBuffer8* self, int32_t volume)
    {
        if (!self)
            return E_INVALIDARG;
        CompatAudioMixerLock();
        self->audio.volume = volume;
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetPan(
        DirectSoundBuffer8* self, int32_t pan)
    {
        if (!self)
            return E_INVALIDARG;
        CompatAudioMixerLock();
        self->audio.pan = pan;
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetFrequency(
        DirectSoundBuffer8* self, uint32_t frequency)
    {
        if (!self)
            return E_INVALIDARG;
        CompatAudioMixerLock();
        self->audio.frequency = frequency;
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Stop(DirectSoundBuffer8* self)
    {
        if (!self)
            return E_INVALIDARG;
        CompatAudioMixerLock();
        self->audio.status &=
            ~(kCompatDsbStatusPlaying | kCompatDsbStatusLooping);
        self->audio.hasReportedPosition = false;
        CompatAudioMixerUnlock();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Unlock(
        DirectSoundBuffer8* self, void* audio1, uint32_t, void*, uint32_t)
    {
        (void)audio1;
        if (self && self->lockDepth > 0)
            --self->lockDepth;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_Restore(DirectSoundBuffer8*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_SetFX(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_AcquireResources(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetObject(DirectSoundBuffer8*, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetSystemFx(DirectSoundBuffer8*, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DSB_GetObjectInPath(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    struct IDirectSoundBuffer8Vtable
    {
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *QueryInterface)(DirectSoundBuffer8*, const void*, void**);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *AddRef)(DirectSoundBuffer8*);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *Release)(DirectSoundBuffer8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetCaps)(DirectSoundBuffer8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetCurrentPosition)(DirectSoundBuffer8*, uint32_t*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetFormat)(DirectSoundBuffer8*, uint32_t*, uint32_t, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetVolume)(DirectSoundBuffer8*, int32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetPan)(DirectSoundBuffer8*, int32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetFrequency)(DirectSoundBuffer8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetStatus)(DirectSoundBuffer8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Initialize)(DirectSoundBuffer8*, DirectSound8*, const uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Lock)(DirectSoundBuffer8*, uint32_t, uint32_t, void**, uint32_t*, void**, uint32_t*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Play)(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetCurrentPosition)(DirectSoundBuffer8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetFormat)(DirectSoundBuffer8*, const uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetVolume)(DirectSoundBuffer8*, int32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetPan)(DirectSoundBuffer8*, int32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetFrequency)(DirectSoundBuffer8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Stop)(DirectSoundBuffer8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Unlock)(DirectSoundBuffer8*, void*, uint32_t, void*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Restore)(DirectSoundBuffer8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetFX)(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *AcquireResources)(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetObject)(DirectSoundBuffer8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetSystemFx)(DirectSoundBuffer8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetObjectInPath)(DirectSoundBuffer8*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    };

    const IDirectSoundBuffer8Vtable g_DirectSoundBuffer8Vtable = {
        &DSB_QueryInterface,
        &DSB_AddRef,
        &DSB_Release,
        &DSB_GetCaps,
        &DSB_GetCurrentPosition,
        &DSB_GetFormat,
        &DSB_GetVolume,
        &DSB_GetPan,
        &DSB_GetFrequency,
        &DSB_GetStatus,
        &DSB_Initialize,
        &DSB_Lock,
        &DSB_Play,
        &DSB_SetCurrentPosition,
        &DSB_SetFormat,
        &DSB_SetVolume,
        &DSB_SetPan,
        &DSB_SetFrequency,
        &DSB_Stop,
        &DSB_Unlock,
        &DSB_Restore,
        &DSB_SetFX,
        &DSB_AcquireResources,
        &DSB_GetObject,
        &DSB_GetSystemFx,
        &DSB_GetObjectInPath,
    };

    const void* DirectSoundBufferVtable()
    {
        return &g_DirectSoundBuffer8Vtable;
    }

    // HRESULT WINAPI DirectSoundCreate(LPGUID lpGuid, LPDIRECTSOUND *ppDS,
    //                                   LPUNKNOWN pUnkOuter).
    // Exported by DSOUND.dll as ordinal 1.
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DirectSoundCreate(
        const void* guid, void** out, const uint32_t)
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        (void)guid;
        DirectSound8* const object = new DirectSound8();
        std::memset(object, 0, sizeof(*object));
        object->vtable = const_cast<IDirectSound8Vtable*>(&g_DirectSound8Vtable);
        object->refCount = 1;
        object->speakerConfig = 3; // DSSPEAKER_STEREO
        *out = object;
        std::fprintf(stderr, "dsound: DirectSoundCreate -> %p\n",
                     static_cast<void*>(object));
        std::fflush(stderr);
        return S_OK;
    }

    // BOOL CALLBACK DSEnumCallbackA(LPGUID, LPCSTR, LPCSTR, LPVOID).
    using DSEnumCallbackA = int32_t (__attribute__((stdcall, force_align_arg_pointer)) *)(
        const void*, const char*, const char*, void*);
    using DSEnumCallbackW = int32_t (__attribute__((stdcall, force_align_arg_pointer)) *)(
        const void*, const uint16_t*, const uint16_t*, void*);

    // HRESULT WINAPI DirectSoundEnumerateA(LPDSENUMCALLBACKA, LPVOID).
    // DSOUND.dll ordinal 2.
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DirectSoundEnumerateA(
        DSEnumCallbackA callback, void* context)
    {
        if (!callback)
            return E_INVALIDARG;
        // The primary device is reported with a NULL GUID, as on Windows.
        static const char kDescription[] = "Primary Sound Driver";
        static const char kModule[] = "dsound.dll";
        callback(nullptr, kDescription, kModule, context);
        return S_OK;
    }

    // HRESULT WINAPI DirectSoundEnumerateW(LPDSENUMCALLBACKW, LPVOID).
    // DSOUND.dll ordinal 3.
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DirectSoundEnumerateW(
        DSEnumCallbackW callback, void* context)
    {
        if (!callback)
            return E_INVALIDARG;
        static const uint16_t kDescription[] = {
            'P','r','i','m','a','r','y',' ','S','o','u','n','d',' ',
            'D','r','i','v','e','r', 0 };
        static const uint16_t kModule[] = {
            'd','s','o','u','n','d','.','d','l','l', 0 };
        callback(nullptr, kDescription, kModule, context);
        return S_OK;
    }
}

void AddDirectSoundShims(std::vector<Win32Shim>& shims)
{
    // Ordinals match DSOUND.dll's export table.
    shims.push_back({ "DSOUND.dll", "DirectSoundCreate",
                       reinterpret_cast<void*>(&Shim_DirectSoundCreate), 1 });
    shims.push_back({ "DSOUND.dll", "DirectSoundEnumerateA",
                       reinterpret_cast<void*>(&Shim_DirectSoundEnumerateA), 2 });
    shims.push_back({ "DSOUND.dll", "DirectSoundEnumerateW",
                       reinterpret_cast<void*>(&Shim_DirectSoundEnumerateW), 3 });
    shims.push_back({ "DSOUND.dll", "DirectSoundCreate8",
                       reinterpret_cast<void*>(&Shim_DirectSoundCreate), 10 });
}
