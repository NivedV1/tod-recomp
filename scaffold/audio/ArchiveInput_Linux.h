#pragma once

#include "File.h"
#include <cerrno>
extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

class ArchiveInput
{
public:
    explicit ArchiveInput(const char* path)
        : m_File(path, FILE_READ_DATA | 0x20, true),
          m_Size(m_File.IsFileOpen() ? m_File.GetSize() : 0)
    {
        constexpr int bufferSize = 32 * 1024;
        if (m_Size == 0)
            return;
        auto* buffer = static_cast<uint8_t*>(av_malloc(bufferSize));
        if (!buffer)
            return;
        m_Input = avio_alloc_context(buffer, bufferSize, 0, this, Read, nullptr, Seek);
        if (!m_Input)
            av_free(buffer);
    }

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

    AVIOContext* Context() const { return m_Input; }

private:
    static int Read(void* opaque, uint8_t* buffer, int size)
    {
        auto& input = *static_cast<ArchiveInput*>(opaque);
        const int count = input.m_File.Read(buffer, size);
        return count > 0 ? count : count == 0 ? AVERROR_EOF : AVERROR(EIO);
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
        case SEEK_CUR: base = input.m_File.GetPosition(); break;
        case SEEK_END: base = input.m_Size; break;
        default: return AVERROR(EINVAL);
        }
        if (offset < -base || offset > input.m_Size - base)
            return AVERROR(EINVAL);
        const int result = input.m_File.Seek(static_cast<int>(base + offset));
        return result >= 0 ? result : AVERROR(EIO);
    }

    FileBuffer m_File;
    int64_t m_Size;
    AVIOContext* m_Input = nullptr;
};
