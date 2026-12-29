#include "com_shims.h"
#include "stack_align.h"
#include "bink_timing.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

// Bink Video (binkw32.dll) replacement backed by FFmpeg.
//
// The original game opens .bik streams through FileBuffer. For files stored
// inside a .naz archive, FileBuffer::GetFileHandle opens the archive and seeks
// the underlying Win32 HANDLE to the start of the entry, so BinkOpen receives
// a file HANDLE positioned at the first byte of the Bink header. We bound the
// stream using the Bink header's own file-size field, feed it to FFmpeg through
// a custom AVIOContext over the Win32 file shims, and decode frames into the
// BINK structure that the game reads directly.

namespace
{
    template <typename Function>
    void* FunctionAddress(Function function)
    {
        union
        {
            Function function;
            void* address;
        } value = { function };
        return value.address;
    }

    // Standard BINK layout (see TOD1/BinkWrapper.h). The game reads the
    // leading fields directly through the BINK pointer.
    struct BinkHandle
    {
        uint32_t width;          // +0x00
        uint32_t height;         // +0x04
        uint32_t frames;         // +0x08
        uint32_t frameNum;       // +0x0C
        uint32_t lastFrameNum;   // +0x10
        uint32_t frameRate;      // +0x14
        uint32_t frameRateDiv;   // +0x18
        uint32_t readError;      // +0x1C
        uint32_t openFlags;      // +0x20
        uint32_t binkType;       // +0x24
        uint32_t size;           // +0x28
        uint32_t frameSize;      // +0x2C
        uint32_t soundSize;      // +0x30
        uint32_t frameChangePercent; // +0x34
        uint32_t frameRects;     // +0x38
        uint32_t reserved[0x200];
    };

    static_assert(sizeof(BinkHandle) >= 0x400, "BINK handle padding");

    struct BinkState
    {
        BinkHandle* handle = nullptr;
        uint32_t fileHandle = 0;
        int64_t fileStart = 0;
        int64_t size = 0;
        int64_t position = 0;

        AVIOContext* io = nullptr;
        AVFormatContext* format = nullptr;
        AVCodecContext* codec = nullptr;
        AVFrame* frame = nullptr;
        AVPacket* packet = nullptr;
        SwsContext* sws = nullptr;

        int streamIndex = -1;
        int width = 0;
        int height = 0;
        bool draining = false;
        bool haveFrame = false;
        bool frameReady = false;
        bool ended = false;

        uint64_t startUs = 0;
        uint64_t deadlineUs = 0;
        uint32_t skippedFrames = 0;
        double frameRate = 30.0;

        std::vector<uint8_t> pixels; // BGRX, width * height * 4, top-down
    };

    std::map<uint32_t, BinkState*> g_BinkStates;
    std::string g_LastBinkError;

    uint64_t NowMicroseconds()
    {
        using namespace std::chrono;
        return static_cast<uint64_t>(
            duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
    }

    bool BinkFastMode()
    {
        static const bool fastMode = []() {
            const char* const value = std::getenv("TOD_COMPAT_BINK_FAST");
            return value && value[0] && std::strcmp(value, "0") != 0;
        }();
        return fastMode;
    }

    uint32_t ReadLe32(const uint8_t* data, const int offset)
    {
        return static_cast<uint32_t>(data[offset]) |
               (static_cast<uint32_t>(data[offset + 1]) << 8) |
               (static_cast<uint32_t>(data[offset + 2]) << 16) |
               (static_cast<uint32_t>(data[offset + 3]) << 24);
    }

    int BinkIoRead(void* opaque, uint8_t* buffer, int bufferSize)
    {
        BinkState* const state = static_cast<BinkState*>(opaque);
        if (!state || bufferSize <= 0)
            return 0;
        if (state->position >= state->size)
            return AVERROR_EOF;

        int64_t remaining = state->size - state->position;
        size_t toRead = static_cast<size_t>(bufferSize);
        if (static_cast<int64_t>(toRead) > remaining)
            toRead = static_cast<size_t>(remaining);

        int64_t absolute = 0;
        if (!CompatSeekFileHandle(state->fileHandle,
                                   state->fileStart + state->position,
                                   SEEK_SET, &absolute))
            return AVERROR(EIO);

        size_t got = 0;
        if (!CompatReadFileHandle(state->fileHandle, buffer, toRead, &got))
            return AVERROR(EIO);
        state->position += static_cast<int64_t>(got);
        if (got == 0)
            return AVERROR_EOF;
        return static_cast<int>(got);
    }

    int64_t BinkIoSeek(void* opaque, const int64_t offset, const int origin)
    {
        BinkState* const state = static_cast<BinkState*>(opaque);
        if (!state)
            return AVERROR(EINVAL);

        const int maskedOrigin = origin & ~AVSEEK_FORCE;
        if (maskedOrigin == AVSEEK_SIZE)
            return state->size;

        int64_t target = 0;
        switch (maskedOrigin)
        {
        case SEEK_SET:
            target = offset;
            break;
        case SEEK_CUR:
            target = state->position + offset;
            break;
        case SEEK_END:
            target = state->size + offset;
            break;
        default:
            return AVERROR(EINVAL);
        }

        if (target < 0 || target > state->size)
            return AVERROR(EINVAL);

        int64_t absolute = 0;
        if (!CompatSeekFileHandle(state->fileHandle,
                                   state->fileStart + target,
                                   SEEK_SET, &absolute))
            return AVERROR(EIO);
        state->position = target;
        return target;
    }

    void DestroyState(BinkState* const state)
    {
        if (!state)
            return;
        if (state->sws)
            sws_freeContext(state->sws);
        if (state->packet)
            av_packet_free(&state->packet);
        if (state->frame)
            av_frame_free(&state->frame);
        if (state->codec)
            avcodec_free_context(&state->codec);
        if (state->format)
            avformat_close_input(&state->format);
        if (state->io)
        {
            av_freep(&state->io->buffer);
            avio_context_free(&state->io);
        }
        delete state->handle;
        delete state;
    }

    bool DecodeNextFrame(BinkState* const state)
    {
        if (!state || !state->format || !state->codec || !state->frame ||
            !state->packet)
            return false;

        while (true)
        {
            const int received =
                avcodec_receive_frame(state->codec, state->frame);
            if (received == 0)
                return true;
            if (received == AVERROR_EOF)
                return false;
            if (received != AVERROR(EAGAIN) || state->draining)
                return false;

            const int read = av_read_frame(state->format, state->packet);
            if (read == AVERROR_EOF)
            {
                if (avcodec_send_packet(state->codec, nullptr) < 0)
                    return false;
                state->draining = true;
                continue;
            }
            if (read < 0)
                return false;
            if (state->packet->stream_index != state->streamIndex)
            {
                av_packet_unref(state->packet);
                continue;
            }

            const int sent = avcodec_send_packet(state->codec, state->packet);
            av_packet_unref(state->packet);
            if (sent < 0)
                return false;
        }
    }

    bool ConvertFrameToBgrx(BinkState* const state)
    {
        if (!state->frame || !state->frame->data[0] || state->width <= 0 ||
            state->height <= 0)
            return false;

        state->sws = sws_getCachedContext(
            state->sws, state->width, state->height,
            static_cast<AVPixelFormat>(state->frame->format),
            state->width, state->height, AV_PIX_FMT_BGR0,
            SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!state->sws)
            return false;

        state->pixels.resize(
            static_cast<size_t>(state->width) * state->height * 4u);
        uint8_t* destination[] = { state->pixels.data() };
        int destinationStride[] = { state->width * 4 };
        sws_scale(state->sws, state->frame->data, state->frame->linesize, 0,
                  state->height, destination, destinationStride);
        return true;
    }

    void UpdateDeadline(BinkState* const state)
    {
        if (!state || !state->handle)
            return;
        const double rate = state->frameRate > 0.0 ? state->frameRate : 30.0;
        const double offsetUs =
            static_cast<double>(state->handle->frameNum) * 1000000.0 / rate;
        state->deadlineUs =
            state->startUs + static_cast<uint64_t>(offsetUs + 0.5);
    }

    // BinkGetError: returns a description of the last error, or an empty
    // string when no error has been recorded.
    COMPAT_ALIGNED_STACK uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkGetError()
    {
        if (g_LastBinkError.empty())
        {
            static const char empty[] = "";
            return reinterpret_cast<uint32_t>(&empty[0]);
        }
        std::fprintf(stderr, "bink: error: %s\n", g_LastBinkError.c_str());
        std::fflush(stderr);
        return reinterpret_cast<uint32_t>(g_LastBinkError.c_str());
    }

    COMPAT_ALIGNED_STACK void* __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkOpen(
        const uint32_t fileHandle, const uint32_t flags)
    {
        g_LastBinkError.clear();

        const int64_t startPos = CompatGetFilePositionHandle(fileHandle);
        const int64_t fileSize = CompatGetFileSizeHandle(fileHandle);
        if (startPos < 0 || fileSize <= startPos)
        {
            g_LastBinkError = "BinkOpen: invalid file handle";
            return nullptr;
        }

        uint8_t header[40] = {};
        size_t got = 0;
        if (!CompatReadFileHandle(fileHandle, header, sizeof(header), &got) ||
            got < 36 || std::memcmp(header, "BIK", 3) != 0)
        {
            g_LastBinkError = "BinkOpen: not a Bink stream";
            CompatSeekFileHandle(fileHandle, startPos, SEEK_SET, nullptr);
            return nullptr;
        }

        const uint32_t headerSizeField = ReadLe32(header, 4);
        const uint32_t headerFrames = ReadLe32(header, 8);
        const uint32_t headerLargestFrame = ReadLe32(header, 12);
        const uint32_t headerFps = ReadLe32(header, 28);
        const uint32_t headerFpsDiv = ReadLe32(header, 32);
        const uint32_t headerWidth = ReadLe32(header, 20);
        const uint32_t headerHeight = ReadLe32(header, 24);

        int64_t entrySize = static_cast<int64_t>(headerSizeField) + 8;
        if (entrySize <= 36 || entrySize > fileSize - startPos)
            entrySize = fileSize - startPos;

        if (!CompatSeekFileHandle(fileHandle, startPos, SEEK_SET, nullptr))
        {
            g_LastBinkError = "BinkOpen: cannot rewind stream";
            return nullptr;
        }

        BinkState* const state = new BinkState();
        state->fileHandle = fileHandle;
        state->fileStart = startPos;
        state->size = entrySize;
        state->position = 0;

        constexpr int kIoBuffer = 64 * 1024;
        auto* ioBuffer = static_cast<uint8_t*>(av_malloc(kIoBuffer));
        if (!ioBuffer)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: out of memory";
            return nullptr;
        }
        state->io = avio_alloc_context(ioBuffer, kIoBuffer, 0, state,
                                        &BinkIoRead, nullptr, &BinkIoSeek);
        if (!state->io)
        {
            av_free(ioBuffer);
            DestroyState(state);
            g_LastBinkError = "BinkOpen: cannot allocate AVIO context";
            return nullptr;
        }

        state->format = avformat_alloc_context();
        if (!state->format)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: cannot allocate format context";
            return nullptr;
        }
        state->format->pb = state->io;
        state->format->flags |= AVFMT_FLAG_CUSTOM_IO;

        if (avformat_open_input(&state->format, nullptr, nullptr, nullptr) < 0 ||
            avformat_find_stream_info(state->format, nullptr) < 0)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: FFmpeg could not open the Bink stream";
            return nullptr;
        }

        const AVCodec* codec = nullptr;
        state->streamIndex = av_find_best_stream(
            state->format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (state->streamIndex < 0 || !codec)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: no video stream";
            return nullptr;
        }

        AVStream* const stream = state->format->streams[state->streamIndex];
        state->codec = avcodec_alloc_context3(codec);
        if (!state->codec ||
            avcodec_parameters_to_context(state->codec, stream->codecpar) < 0 ||
            avcodec_open2(state->codec, codec, nullptr) < 0)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: cannot open Bink decoder";
            return nullptr;
        }

        state->frame = av_frame_alloc();
        state->packet = av_packet_alloc();
        if (!state->frame || !state->packet)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: out of memory";
            return nullptr;
        }

        state->width = state->codec->width > 0
                            ? state->codec->width
                            : static_cast<int>(headerWidth);
        state->height = state->codec->height > 0
                             ? state->codec->height
                             : static_cast<int>(headerHeight);
        if (state->width <= 0 || state->height <= 0)
        {
            DestroyState(state);
            g_LastBinkError = "BinkOpen: invalid dimensions";
            return nullptr;
        }

        AVRational rate = av_guess_frame_rate(state->format, stream, nullptr);
        if (rate.num <= 0 || rate.den <= 0)
        {
            rate.num = headerFps ? static_cast<int>(headerFps) : 30;
            rate.den = headerFpsDiv ? static_cast<int>(headerFpsDiv) : 1;
        }
        state->frameRate = static_cast<double>(rate.num) / rate.den;
        if (state->frameRate <= 0.0)
            state->frameRate = 30.0;

        BinkHandle* const bink = new BinkHandle();
        std::memset(bink, 0, sizeof(BinkHandle));
        bink->width = static_cast<uint32_t>(state->width);
        bink->height = static_cast<uint32_t>(state->height);
        bink->frames = headerFrames ? headerFrames
                                     : static_cast<uint32_t>(stream->nb_frames);
        if (bink->frames == 0)
            bink->frames = 0x7FFFFFFFu;
        bink->frameNum = 0;
        bink->lastFrameNum = 0;
        bink->frameRate = static_cast<uint32_t>(rate.num);
        bink->frameRateDiv = static_cast<uint32_t>(rate.den);
        bink->openFlags = flags;
        bink->binkType = static_cast<uint32_t>(
            header[3] == 'i' ? 0x694B4942u : 0x4B4942u);
        bink->size = headerSizeField;
        bink->frameSize = headerLargestFrame;
        state->handle = bink;

        state->startUs = NowMicroseconds();
        state->deadlineUs = state->startUs;

        const uint32_t handleAddress =
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(bink));
        g_BinkStates[handleAddress] = state;

        std::fprintf(stderr,
                     "bink: BinkOpen(handle=0x%08X, flags=0x%08X) -> %dx%d, "
                     "%u frames @ %.3f fps (%zu bytes)\n",
                     fileHandle, flags, state->width, state->height,
                     bink->frames, state->frameRate,
                     static_cast<size_t>(entrySize));
        std::fflush(stderr);
        return bink;
    }

    COMPAT_ALIGNED_STACK void __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkClose(const uint32_t handle)
    {
        const auto found = g_BinkStates.find(handle);
        if (found == g_BinkStates.end())
            return;
        BinkState* const state = found->second;
        g_BinkStates.erase(found);
        std::fprintf(stderr, "bink: BinkClose frame=%u/%u elapsed=%.3fs skipped=%u\n",
                     state->handle->frameNum, state->handle->frames,
                     (NowMicroseconds() - state->startUs) / 1000000.0,
                     state->skippedFrames);
        DestroyState(state);
    }

    COMPAT_ALIGNED_STACK void __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkDoFrame(const uint32_t handle)
    {
        const auto found = g_BinkStates.find(handle);
        if (found == g_BinkStates.end())
            return;
        BinkState* const state = found->second;
        if (state->frameReady)
            return;

        if (state->ended)
        {
            state->handle->frames = state->handle->frameNum;
            return;
        }

        // The game calls DoFrame once per render update, but its separate
        // streamed soundtrack advances in real time. When rendering falls
        // behind, decode intervening frames for codec dependencies without
        // converting/uploading them and expose the actual source frame number.
        const uint32_t due = BinkFastMode() ? state->handle->frameNum :
            CompatBinkDueFrame(state->handle->frameNum, state->handle->frames,
                               NowMicroseconds() - state->startUs,
                               state->frameRate);
        while (state->handle->frameNum < due)
        {
            if (!DecodeNextFrame(state))
            {
                state->ended = true;
                state->handle->frames = state->handle->frameNum;
                return;
            }
            state->handle->lastFrameNum = state->handle->frameNum++;
            ++state->skippedFrames;
        }
        if (!DecodeNextFrame(state))
        {
            state->ended = true;
            state->handle->frames = state->handle->frameNum;
            return;
        }

        if (!ConvertFrameToBgrx(state))
        {
            state->ended = true;
            state->handle->frames = state->handle->frameNum;
            return;
        }

        state->haveFrame = true;
        state->frameReady = true;
    }

    COMPAT_ALIGNED_STACK void __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkCopyToBuffer(
        const uint32_t handle, const uint32_t destination,
        const int32_t pitch, const uint32_t height,
        const uint32_t destinationX, const uint32_t destinationY,
        const uint32_t flags)
    {
        const auto found = g_BinkStates.find(handle);
        if (found == g_BinkStates.end() || !destination)
            return;
        BinkState* const state = found->second;
        if (!state->haveFrame || !state->frameReady)
            return;

        const uint32_t sourceWidth = static_cast<uint32_t>(state->width);
        const uint32_t sourceHeight = static_cast<uint32_t>(state->height);
        if (pitch <= 0)
            return;

        uint32_t copyWidth = sourceWidth;
        const uint32_t pitchWidth = static_cast<uint32_t>(pitch) / 4u;
        if (copyWidth > pitchWidth)
            copyWidth = pitchWidth;
        if (destinationX >= copyWidth)
            return;
        if (destinationX > 0)
            copyWidth -= destinationX;

        uint8_t* const pixels =
            reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(destination));
        for (uint32_t y = 0; y < sourceHeight; ++y)
        {
            const uint32_t destRow = y + destinationY;
            if (destRow >= height)
                break;
            const uint8_t* const source =
                state->pixels.data() +
                static_cast<size_t>(y) * sourceWidth * 4u;
            uint8_t* const out =
                pixels + static_cast<size_t>(destRow) * pitch +
                static_cast<size_t>(destinationX) * 4u;
            std::memcpy(out, source,
                        static_cast<size_t>(copyWidth) * 4u);
            if ((flags & 3u) == 3u)
            {
                for (uint32_t x = 0; x < copyWidth; ++x)
                    out[x * 4u + 3u] = 0xFFu;
            }
        }
    }

    COMPAT_ALIGNED_STACK void __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkNextFrame(const uint32_t handle)
    {
        const auto found = g_BinkStates.find(handle);
        if (found == g_BinkStates.end())
            return;
        BinkState* const state = found->second;
        if (!state->handle)
            return;
        state->handle->lastFrameNum = state->handle->frameNum;
        if (!state->ended)
        {
            ++state->handle->frameNum;
            if (state->handle->frameNum == state->handle->frames)
                std::fprintf(stderr, "bink: playback complete frames=%u elapsed=%.3fs skipped=%u\n",
                             state->handle->frames,
                             (NowMicroseconds() - state->startUs) / 1000000.0,
                             state->skippedFrames);
        }
        state->frameReady = false;
        UpdateDeadline(state);
    }

    COMPAT_ALIGNED_STACK int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_BinkWait(const uint32_t handle)
    {
        const auto found = g_BinkStates.find(handle);
        if (found == g_BinkStates.end())
            return 0;
        BinkState* const state = found->second;
        if (BinkFastMode())
        {
            state->deadlineUs = 0;
            return 0;
        }
        const uint64_t now = NowMicroseconds();
        if (now >= state->deadlineUs)
            return 0;

        uint64_t remaining = state->deadlineUs - now;
        if (remaining > 2000)
            remaining = 2000;
        struct timespec ts = {};
        ts.tv_sec = static_cast<time_t>(remaining / 1000000);
        ts.tv_nsec = static_cast<long>((remaining % 1000000) * 1000);
        nanosleep(&ts, nullptr);
        return 1;
    }
}

void AddBinkShims(std::vector<Win32Shim>& shims)
{
    shims.push_back({ "binkw32.dll", "_BinkOpen@8",
                       FunctionAddress(&Shim_BinkOpen), 0 });
    shims.push_back({ "binkw32.dll", "_BinkClose@4",
                       FunctionAddress(&Shim_BinkClose), 0 });
    shims.push_back({ "binkw32.dll", "_BinkDoFrame@4",
                       FunctionAddress(&Shim_BinkDoFrame), 0 });
    shims.push_back({ "binkw32.dll", "_BinkNextFrame@4",
                       FunctionAddress(&Shim_BinkNextFrame), 0 });
    shims.push_back({ "binkw32.dll", "_BinkWait@4",
                       FunctionAddress(&Shim_BinkWait), 0 });
    shims.push_back({ "binkw32.dll", "_BinkCopyToBuffer@28",
                       FunctionAddress(&Shim_BinkCopyToBuffer), 0 });
    shims.push_back({ "binkw32.dll", "_BinkGetError@0",
                       FunctionAddress(&Shim_BinkGetError), 0 });
}
