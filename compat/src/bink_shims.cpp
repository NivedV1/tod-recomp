#include "com_shims.h"

#include <cstdint>
#include <cstring>

// Minimal stand-in for the Bink Video runtime (binkw32.dll).  The original
// game opens .bik movie streams through these imports and drives them from
// MoviePlayer::FrameInfo::ProcessFrame.  The compatibility layer does not
// decode video yet: BinkOpen returns a synthetic BINK handle describing a
// single-frame 640x360 clip, BinkCopyToBuffer fills the destination with
// black, and the BinkWait poll returns immediately.  Enough of the BINK
// header is present for the engine's Width/Height/Frames/FrameNum reads.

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

    // Standard BINK layout (see TOD1/BinkWrapper.h).  Only the leading fields
    // are read by the game; the rest is reserved zeroed space.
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
        uint32_t reserved[0x200];
    };

    static_assert(sizeof(BinkHandle) >= 0x400, "BINK handle padding");

    // BinkGetError: returns a description of the last error, or an empty
    // string when no error is pending.
    uint32_t __attribute__((stdcall)) Shim_BinkGetError()
    {
        static const char empty[] = "";
        return reinterpret_cast<uint32_t>(&empty[0]);
    }

    // BinkOpen: the game passes a file HANDLE (possibly positioned inside a
    // .naz archive) and open flags.  Return a synthetic single-frame clip.
    void* __attribute__((stdcall)) Shim_BinkOpen(
        const uint32_t, const uint32_t flags)
    {
        BinkHandle* const bink = new BinkHandle();
        std::memset(bink, 0, sizeof(BinkHandle));
        bink->width = 640;
        bink->height = 360;
        bink->frames = 1;
        bink->frameNum = 0;
        bink->lastFrameNum = 0;
        bink->frameRate = 30;
        bink->frameRateDiv = 1;
        bink->openFlags = flags;
        return bink;
    }

    // BinkClose: the handle is intentionally kept allocated, since the
    // engine clears its pointer immediately after the call and the leaked
    // records are tiny.
    void __attribute__((stdcall)) Shim_BinkClose(const uint32_t)
    {
    }

    // BinkDoFrame: no decoding is performed.
    void __attribute__((stdcall)) Shim_BinkDoFrame(const uint32_t)
    {
    }

    // BinkCopyToBuffer: fills the locked destination surface with black.
    // Argument order: bnk, dest, destpitch, destheight, destx, desty, flags.
    void __attribute__((stdcall)) Shim_BinkCopyToBuffer(
        const uint32_t handle, const uint32_t destination,
        const int32_t pitch, const uint32_t height,
        const uint32_t, const uint32_t, const uint32_t)
    {
        const BinkHandle* const bink =
            reinterpret_cast<const BinkHandle*>(static_cast<uintptr_t>(handle));
        if (!bink || !destination)
            return;
        const uint32_t width =
            pitch > 0 && static_cast<uint32_t>(pitch) / 4u < bink->width
                ? static_cast<uint32_t>(pitch) / 4u
                : bink->width;
        const uint32_t rows =
            height < bink->height ? height : bink->height;
        uint8_t* const pixels =
            reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(destination));
        for (uint32_t y = 0; y < rows; ++y)
            std::memset(pixels + static_cast<size_t>(y) * pitch, 0,
                        static_cast<size_t>(width) * 4u);
    }

    // BinkNextFrame: advances the synthetic clip up to its last frame.
    void __attribute__((stdcall)) Shim_BinkNextFrame(const uint32_t handle)
    {
        BinkHandle* const bink =
            reinterpret_cast<BinkHandle*>(static_cast<uintptr_t>(handle));
        if (bink && bink->frameNum < bink->frames)
            ++bink->frameNum;
    }

    // BinkWait: returns non-zero while the decoder is still busy; the
    // synthetic clip is always ready immediately.
    int32_t __attribute__((stdcall)) Shim_BinkWait(const uint32_t)
    {
        return 0;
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
