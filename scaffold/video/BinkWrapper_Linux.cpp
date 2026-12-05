// Native Linux replacement for binkw32.dll.
//
// The game opens movie files through FileBuffer (they normally live inside the
// .naz archives), so this backend feeds FFmpeg through an AVIOContext layered on
// FileBuffer::Read/Seek. Frames are decoded to RGBA and uploaded to a
// Texture_OGL stored in Texture::m_Texture.
#include "BinkWrapper.h"

#include "File.h"
#include "Texture_OGL.h"
#include "Video_Linux.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <thread>
#include <vector>

extern "C" {
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

namespace
{
    uint64_t NowMicroseconds()
    {
        using namespace std::chrono;
        return static_cast<uint64_t>(
            duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    }

    class ArchiveInput
    {
    public:
        explicit ArchiveInput(FileBuffer* file) : m_File(file) {}

        ~ArchiveInput()
        {
            if (m_Input)
            {
                av_freep(&m_Input->buffer);
                avio_context_free(&m_Input);
            }
        }

        ArchiveInput(const ArchiveInput&) = delete;
        ArchiveInput& operator=(const ArchiveInput&) = delete;

        bool Open()
        {
            if (!m_File || !m_File->IsFileOpen())
                return false;

            m_Size = static_cast<int64_t>(m_File->GetSize());
            constexpr int kBufferSize = 32 * 1024;
            auto* buffer = static_cast<uint8_t*>(av_malloc(kBufferSize));
            if (!buffer)
                return false;

            m_Input = avio_alloc_context(buffer, kBufferSize, 0, this, Read, nullptr, Seek);
            if (!m_Input)
            {
                av_free(buffer);
                return false;
            }
            return true;
        }

        AVIOContext* Context() const { return m_Input; }

    private:
        static int Read(void* opaque, uint8_t* buffer, int size)
        {
            auto& input = *static_cast<ArchiveInput*>(opaque);
            const int count = input.m_File->Read(buffer, static_cast<unsigned int>(size));
            if (count > 0)
                return count;
            return count == 0 ? AVERROR_EOF : AVERROR(EIO);
        }

        static int64_t Seek(void* opaque, int64_t offset, int origin)
        {
            auto& input = *static_cast<ArchiveInput*>(opaque);
            origin &= ~AVSEEK_FORCE;

            if (origin == AVSEEK_SIZE)
                return input.m_Size;

            int64_t base = 0;
            switch (origin)
            {
            case SEEK_SET: break;
            case SEEK_CUR: base = input.m_File->GetPosition(); break;
            case SEEK_END: base = input.m_Size; break;
            default: return AVERROR(EINVAL);
            }

            if (offset < -base || offset > input.m_Size - base)
                return AVERROR(EINVAL);

            const int result = input.m_File->Seek(static_cast<int>(base + offset));
            return result >= 0 ? result : AVERROR(EIO);
        }

        FileBuffer*  m_File;
        int64_t      m_Size = 0;
        AVIOContext* m_Input = nullptr;
    };

    struct BinkState
    {
        ArchiveInput         m_Input;
        Video_Linux          m_Video;
        std::vector<uint8_t> m_RGBA;
        double               m_FrameRate = 30.0;
        bool                 m_Decoded = false;
        bool                 m_Failed = false;
        bool                 m_Ended = false;
        bool                 m_Started = false;
        uint64_t             m_StartUs = 0;
        uint64_t             m_DeadlineUs = 0;

        explicit BinkState(FileBuffer* file) : m_Input(file) {}
    };

    std::map<BINKPTR, BinkState*> g_BinkStates;

    BinkState* FindState(BINKPTR handle)
    {
        const auto found = g_BinkStates.find(handle);
        return found == g_BinkStates.end() ? nullptr : found->second;
    }
}

BINKPTR BinkWrapper::BinkOpen(FileBuffer* file, const int binkOpenFlags)
{
    (void)binkOpenFlags;

    auto* state = new BinkState(file);
    if (!state->m_Input.Open() || !state->m_Video.Open(*state->m_Input.Context()))
    {
        delete state;
        return nullptr;
    }

    state->m_FrameRate = state->m_Video.FrameRate();
    if (state->m_FrameRate <= 0.0)
        state->m_FrameRate = 30.0;

    BINKPTR wrapper = new BinkWrapper();
    wrapper->Width = static_cast<uint32_t>(state->m_Video.Width());
    wrapper->Height = static_cast<uint32_t>(state->m_Video.Height());
    wrapper->Frames = 0x7FFFFFFFu; // FFmpeg does not always expose the frame count.
    wrapper->FrameNum = 0;
    wrapper->LastFrameNum = 0;
    wrapper->FrameRate = static_cast<uint32_t>(state->m_FrameRate + 0.5);
    wrapper->FrameRateDiv = 1;

    g_BinkStates[wrapper] = state;
    return wrapper;
}

int32_t BinkWrapper::BinkGetError()
{
    return 0;
}

void BinkWrapper::BinkClose(BINKPTR binkInterfacePtr)
{
    const auto found = g_BinkStates.find(binkInterfacePtr);
    if (found == g_BinkStates.end())
        return;

    delete found->second;
    g_BinkStates.erase(found);
    delete binkInterfacePtr;
}

void BinkWrapper::BinkDoFrame(BINKPTR binkInterfacePtr)
{
    BinkState* state = FindState(binkInterfacePtr);
    if (!state || state->m_Ended || state->m_Decoded)
        return;

    if (!state->m_Video.NextFrame() || !state->m_Video.ToRGBA(state->m_RGBA))
    {
        // End of stream (or an unrecoverable decode error): expose the current
        // frame as the last one so MoviePlayer's FrameNum == Frames test ends
        // playback cleanly instead of spinning on a failed decode.
        state->m_Ended = true;
        state->m_Decoded = false;
        binkInterfacePtr->Frames = binkInterfacePtr->FrameNum;
        return;
    }

    state->m_Decoded = true;
    if (!state->m_Started)
    {
        state->m_Started = true;
        state->m_StartUs = NowMicroseconds();
        state->m_DeadlineUs = state->m_StartUs;
    }
}

void BinkWrapper::BinkCopyToBuffer(BINKPTR binkInterfacePtr, void* destinationBuffer,
                                   const int32_t destinationPitch,
                                   const uint32_t destinationHeight,
                                   const uint32_t destinationX,
                                   const uint32_t destinationY,
                                   const uint32_t flags)
{
    BinkState* state = FindState(binkInterfacePtr);
    if (!state || !state->m_Decoded || !destinationBuffer)
        return;

    const unsigned int width = static_cast<unsigned int>(state->m_Video.Width());
    const unsigned int height = static_cast<unsigned int>(state->m_Video.Height());
    const bool bgrx = (flags & 3u) == 3u;

    for (unsigned int y = 0; y < height && y + destinationY < destinationHeight; ++y)
    {
        const uint8_t* source =
            state->m_RGBA.data() + static_cast<std::size_t>(y) * width * 4;
        uint8_t* destination = static_cast<uint8_t*>(destinationBuffer) +
            static_cast<std::size_t>(y + destinationY) * destinationPitch +
            static_cast<std::size_t>(destinationX) * 4;

        for (unsigned int x = 0; x < width; ++x)
        {
            if (bgrx)
            {
                destination[x * 4 + 0] = source[x * 4 + 2];
                destination[x * 4 + 1] = source[x * 4 + 1];
                destination[x * 4 + 2] = source[x * 4 + 0];
                destination[x * 4 + 3] = 0xFF;
            }
            else
            {
                std::memcpy(destination + x * 4, source + x * 4, 4);
            }
        }
    }
}

void BinkWrapper::BinkNextFrame(BINKPTR binkInterfacePtr)
{
    BinkState* state = FindState(binkInterfacePtr);
    if (!state)
        return;

    state->m_Decoded = false;
    ++binkInterfacePtr->FrameNum;
    if (state->m_Started)
    {
        state->m_DeadlineUs = state->m_StartUs +
            static_cast<uint64_t>(binkInterfacePtr->FrameNum * 1000000.0 / state->m_FrameRate);
    }
}

bool BinkWrapper::BinkWait(BINKPTR binkInterfacePtr)
{
    BinkState* state = FindState(binkInterfacePtr);
    if (!state || !state->m_Started)
        return false;

    const uint64_t now = NowMicroseconds();
    if (now >= state->m_DeadlineUs)
        return false;

    uint64_t remaining = state->m_DeadlineUs - now;
    if (remaining > 10000)
        remaining = 10000;
    std::this_thread::sleep_for(std::chrono::microseconds(remaining));
    return true;
}

bool BinkWrapper::BinkUpdateTexture(BINKPTR binkInterfacePtr, void** textureObject)
{
    BinkState* state = FindState(binkInterfacePtr);
    if (!state || !textureObject)
        return false;

    // After the final frame has been shown, keep reporting success once so that
    // FrameInfo::ProcessFrame reaches its FrameNum == Frames stop condition.
    if (state->m_Ended)
        return true;

    if (!state->m_Decoded)
        return false;

    auto* texture = static_cast<Texture_OGL*>(*textureObject);
    if (!texture)
    {
        texture = new Texture_OGL();
        *textureObject = texture;
    }

    return texture->UpdateRGBA(static_cast<unsigned int>(state->m_Video.Width()),
                               static_cast<unsigned int>(state->m_Video.Height()),
                               state->m_RGBA.data());
}

void DestroyPlatformTexture(void* texture)
{
    delete static_cast<Texture_OGL*>(texture);
}

void BinkWrapper::BinkDestroyTexture(void* textureObject)
{
    DestroyPlatformTexture(textureObject);
}
