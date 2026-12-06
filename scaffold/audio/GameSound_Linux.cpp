#include "GameSound_Linux.h"
#include "ArchiveInput_Linux.h"
#include "AudioStream_Linux.h"
#include "Audio_Linux.h"
#include "StreamedSoundBuffer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <limits>
#include <string>
#include <vector>

namespace
{
    using Clock = std::chrono::steady_clock;

    Audio_Linux mixer;
    Vector4f listener(0, 0, 0, 0);
    Vector4f listenerVel(0, 0, 0, 0);
    bool hasListenerPos = false;
    Clock::time_point listenerTime{};
    Vector4f right(1, 0, 0, 0);
    std::map<std::string, std::weak_ptr<const std::vector<uint8_t>>> effects;
    bool globalPause = false;
    class Buffer;
    std::vector<Buffer*> buffers;

    float ComputeDt(Clock::time_point& last, bool& initialized)
    {
        const auto now = Clock::now();
        if (!initialized)
        {
            initialized = true;
            last = now;
            return 0.0f;
        }
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        return dt;
    }

    class Buffer final : public StreamedSoundBuffer
    {
        AudioStream_Linux stream;
        bool spatial;
        bool cutAtMax;
        float pan = 0;
        float occlusion = 0.0f;
        Vector4f velocity = Vector4f(0, 0, 0, 0);
        bool hasPos = false;
        Clock::time_point lastPosTime{};

    public:
        Buffer(bool isSpatial, bool cutoff)
            : StreamedSoundBuffer(), stream(mixer), spatial(isSpatial), cutAtMax(cutoff)
        {
            Volume = Frequency = RollOff = MinDistance = 1;
            MaxDistance = 100;
            DopplerFactor = 0.0f;
            Position = listener;
            buffers.push_back(this);
        }
        ~Buffer() override
        {
            buffers.erase(std::find(buffers.begin(), buffers.end(), this));
        }
        bool Open(const std::string& path, bool effect)
        {
            if (effect)
            {
                const auto found = effects.find(path);
                if (found != effects.end())
                    if (auto samples = found->second.lock())
                    {
                        stream.Open(std::move(samples));
                        Flags.PreLoaded = true;
                        return true;
                    }
            }
            ArchiveInput input(path.c_str());
            Flags.PreLoaded = input.Context() && stream.Open(*input.Context());
            if (effect && Flags.PreLoaded) effects[path] = stream.SharedPCM();
            return Flags.PreLoaded;
        }
        void OpenPCM(AudioStream_Linux::Samples samples)
        {
            stream.Open(std::move(samples));
            Flags.PreLoaded = true;
        }
        void Refresh()
        {
            float gain = Volume;
            float balance = pan;
            float rate = Frequency;
            float activeOcclusion = 0.0f;
            if (spatial)
            {
                const float x = Position.x - listener.x, y = Position.y - listener.y, z = Position.z - listener.z;
                const float distance = std::sqrt(x*x + y*y + z*z);
                const float near = std::max(0.01f, MinDistance);
                const float far = std::max(near, MaxDistance);
                gain *= near / (near + std::max(0.f, RollOff) * (std::clamp(distance, near, far) - near));
                if (cutAtMax && distance > far) gain = 0;
                activeOcclusion = std::clamp(occlusion, 0.0f, 1.0f);
                gain *= (1.0f - 0.65f * activeOcclusion);
                if (distance > 0.001f)
                {
                    balance += (x*right.x + y*right.y + z*right.z) / distance;
                    if (DopplerFactor > 0.0f)
                    {
                        constexpr float kSpeedOfSound = 343.3f;
                        const float invDist = 1.0f / distance;
                        const float ux = x * invDist, uy = y * invDist, uz = z * invDist;
                        const float vSource = velocity.x * ux + velocity.y * uy + velocity.z * uz;
                        const float vListener = listenerVel.x * ux + listenerVel.y * uy + listenerVel.z * uz;
                        const float num = std::max(0.1f, kSpeedOfSound + vListener * DopplerFactor);
                        const float den = std::max(0.1f, kSpeedOfSound + vSource * DopplerFactor);
                        rate *= std::clamp(num / den, 0.25f, 4.0f);
                    }
                }
            }
            stream.SetVolume(gain);
            stream.SetPan(balance);
            stream.SetFrequency(rate);
            stream.SetOcclusion(activeOcclusion);
        }
        bool IsCreated() const override { return Flags.PreLoaded && mixer.IsReady(); }
        bool Is3DSound(uint32_t) const override { return spatial; }
        int Play(uint32_t, bool loop, int) override
        {
            Flags.Looped = loop;
            Flags.Paused = false;
            Refresh();
            if (!IsCreated() || !stream.Play(loop)) return -1;
            stream.Pause(globalPause);
            return 0;
        }
        void Stop(uint32_t) override { stream.Stop(); Flags.Paused = false; }
        bool IsPlaying(uint32_t) const override { return stream.IsPlaying(); }
        bool IsPaused(uint32_t) const override { return Flags.Paused || globalPause; }
        void SyncPause() { stream.Pause(IsPaused(0)); }
        void SetPause(uint32_t, bool) override { Flags.Paused = true; SyncPause(); }
        void UnPause(uint32_t, bool) override { Flags.Paused = false; SyncPause(); }
        void SetVolume(uint32_t, float v) override { Volume = v; Refresh(); }
        float GetVolume(uint32_t) const override { return Volume; }
        void SetFrequency(uint32_t, float rate) override { Frequency = rate; Refresh(); }
        float GetFrequency(uint32_t) const override { return Frequency; }
        void SetPan(uint32_t, float p) override { pan = p; Refresh(); }
        float GetPan(uint32_t) override { return pan; }
        void SetSoundPosition(uint32_t, const Vector4f& p) override
        {
            const float dt = ComputeDt(lastPosTime, hasPos);
            if (dt >= 0.001f && dt <= 0.5f)
            {
                const float invDt = 1.0f / dt;
                velocity = Vector4f((p.x - Position.x) * invDt,
                                    (p.y - Position.y) * invDt,
                                    (p.z - Position.z) * invDt, 0.0f);
            }
            else if (dt > 0.5f)
            {
                velocity = Vector4f(0, 0, 0, 0);
            }
            Position = p;
            Refresh();
        }
        void GetPosition(Vector4f& out, uint32_t) const override { out = Position; }
        void SetDopplerFactor(uint32_t, float factor) override
        {
            DopplerFactor = std::max(0.0f, factor);
            Refresh();
        }
        float GetDopplerFactor(uint32_t) const override { return DopplerFactor; }
        void SetOcclusion(uint32_t, float occ) override
        {
            occlusion = std::clamp(occ, 0.0f, 1.0f);
            Refresh();
        }
        float GetOcclusion(uint32_t) const override { return occlusion; }
        void SetVelocity(const Vector4f& v)
        {
            velocity = v;
            Refresh();
        }
        void DecayVelocity()
        {
            if (velocity.x != 0.0f || velocity.y != 0.0f || velocity.z != 0.0f)
            {
                velocity = Vector4f(0, 0, 0, 0);
                Refresh();
            }
        }
        void SetSoundProperties(uint32_t, float min, float max, float roll) override
        { MinDistance = min; MaxDistance = max; RollOff = roll; Refresh(); }
    };
}

bool GameSound::Init() { return mixer.IsReady() || mixer.Init(); }
void GameSound::Close()
{
    for (auto* buffer : buffers) buffer->Stop(0);
    mixer.Close();
    effects.clear();
    globalPause = false;
}
static StreamedSoundBuffer* OpenSound(const char* name, bool spatial, bool cutAtMax, bool effect)
{
    if (!name || !*name || !mixer.IsReady()) return nullptr;
    std::string path(name);
    std::replace(path.begin(), path.end(), '\\', '/');
    auto buffer = std::make_unique<Buffer>(spatial, cutAtMax);
    const auto tryPath = [&](std::string candidate) {
        if (buffer->Open(candidate, effect)) return true;
        const auto dot = candidate.find_last_of('.');
        if (dot == std::string::npos || strcasecmp(candidate.c_str() + dot, ".wav"))
            return false;
        candidate.replace(dot, std::string::npos, ".ogg");
        return buffer->Open(candidate, effect);
    };
    if (tryPath(path)) return buffer.release();
    const size_t first = path.find_first_not_of('/');
    if (first != std::string::npos && strncasecmp(path.c_str() + first, "data/", 5) &&
        tryPath("/data/" + path.substr(first)))
        return buffer.release();
    return nullptr;
}
StreamedSoundBuffer* GameSound::Open(const char* path, bool spatial, bool cutAtMax)
{
    return OpenSound(path, spatial, cutAtMax, false);
}

StreamedSoundBuffer* GameSound::OpenEffect(const char* path, bool spatial, bool cutAtMax)
{
    return OpenSound(path, spatial, cutAtMax, true);
}

StreamedSoundBuffer* GameSound::OpenPCM(const void* samples, size_t bytes, int rate, int channels,
                                        bool spatial, bool cutAtMax)
{
    if (!mixer.IsReady() || !samples || !bytes)
        return nullptr;

    SDL_AudioCVT converter{};
    if (SDL_BuildAudioCVT(&converter, AUDIO_S16LSB, channels, rate,
                          AUDIO_S16SYS, 2, mixer.Spec().freq) < 0 ||
        converter.len_mult <= 0 || bytes > size_t(std::numeric_limits<int>::max()) / converter.len_mult)
        return nullptr;

    auto pcm = std::make_shared<std::vector<uint8_t>>(bytes * converter.len_mult);
    converter.buf = pcm->data();
    converter.len = static_cast<int>(bytes);
    std::memcpy(converter.buf, samples, bytes);
    if (SDL_ConvertAudio(&converter) < 0 || converter.len_cvt <= 0)
        return nullptr;

    pcm->resize(converter.len_cvt);
    auto buffer = std::make_unique<Buffer>(spatial, cutAtMax);
    buffer->OpenPCM(std::move(pcm));
    return buffer.release();
}

void GameSound::Listener(float x, float y, float z)
{
    const float dt = ComputeDt(listenerTime, hasListenerPos);
    if (dt >= 0.001f && dt <= 0.5f)
    {
        const float invDt = 1.0f / dt;
        listenerVel = Vector4f((x - listener.x) * invDt,
                               (y - listener.y) * invDt,
                               (z - listener.z) * invDt, 0.0f);
    }
    else if (dt > 0.5f)
    {
        listenerVel = Vector4f(0, 0, 0, 0);
    }
    if (listener.x == x && listener.y == y && listener.z == z &&
        listenerVel.x == 0.0f && listenerVel.y == 0.0f && listenerVel.z == 0.0f)
        return;
    listener = Vector4f(x, y, z, 0);
    for (auto* buffer : buffers) buffer->Refresh();
}
void GameSound::GetListener(float& x, float& y, float& z)
{
    x = listener.x;
    y = listener.y;
    z = listener.z;
}
void GameSound::Step(float dtSeconds)
{
    if (dtSeconds <= 0.0f) return;
    listenerVel = Vector4f(0, 0, 0, 0);
    for (auto* buffer : buffers) buffer->DecayVelocity();
}
void GameSound::Orientation(float w, float x, float y, float z)
{
    const Vector4f axis(1 - 2*(y*y + z*z), 2*(x*y + w*z), 2*(x*z - w*y), 0);
    if (right.x == axis.x && right.y == axis.y && right.z == axis.z) return;
    right = axis;
    for (auto* buffer : buffers) buffer->Refresh();
}
void GameSound::Update(bool muted, bool paused)
{
    mixer.SetVolume(muted ? 0.f : 1.f);
    if (globalPause == paused) return;
    globalPause = paused;
    for (auto* buffer : buffers) buffer->SyncPause();
}
