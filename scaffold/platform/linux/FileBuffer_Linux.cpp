// POSIX implementation of the loose-file buffer.
#include "File.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
    constexpr int BinaryAccess = 0x20;
    constexpr int PreserveExisting = 0x10; // Win32 FILE_WRITE_EA flag used by FileBuffer.

    int FdOf(HANDLE handle)
    {
        return static_cast<int>(reinterpret_cast<uintptr_t>(handle) - 1);
    }

    HANDLE HandleOf(int fd)
    {
        // nullptr denotes a closed file, including when open() can return fd 0.
        return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(fd) + 1);
    }

    ssize_t ReadAt(int fd, void* buffer, size_t size, off_t position)
    {
        ssize_t result;
        do
            result = ::pread(fd, buffer, size, position);
        while (result < 0 && errno == EINTR);
        return result;
    }
}

FileBufferImpl::FileBufferImpl(const char* _filename, int _desiredaccess, bool _createifnotfound)
    : m_CriticalSection{}, m_File(nullptr), m_DesiredAccess_1(_desiredaccess),
      m_FilePosition(0), m_CreationDisposition(0), m_DesiredAccess_2(0),
      m_CreateIfNotFound(_createifnotfound), m_ExecuteAttribute((_desiredaccess & BinaryAccess) != 0),
      m_Read((_desiredaccess & FILE_READ_DATA) != 0), m_Buffer(nullptr),
      m_BufferBegin(nullptr), m_BufferEnd(nullptr), m_OwnsFile(false),
      m_ReadOffset(0), m_ReadSize(-1)
{
    if (!_filename || !*_filename)
        return;

    m_WorkingDir = _filename;
    m_GameWorkingDir = _filename;
    GetWorkingDirRelativePath(m_WorkingDir);
    GetGameWorkingDirRelativePath(m_GameWorkingDir);

    if (m_CreateIfNotFound)
        CreateFile_();
}

FileBufferImpl::~FileBufferImpl()
{
    if (m_OwnsFile)
        FlushAndClose(m_File);
    else
        ReleaseFileHandle();
    std::free(m_Buffer);
}

HANDLE FileBufferImpl::CreateFile_()
{
    if (m_File)
        return m_File;
    if (m_WorkingDir.m_Length == 0 || (!m_Read && !(m_DesiredAccess_1 & FILE_WRITE_DATA)))
        return nullptr;

    const int flags = m_Read ? O_RDONLY :
        O_WRONLY | O_CREAT | ((m_DesiredAccess_1 & PreserveExisting) ? 0 : O_TRUNC);
    int fd = ::open(m_WorkingDir.m_Str, flags | O_CLOEXEC, 0644);
    if (m_Read && fd < 0 && m_GameWorkingDir.m_Length != 0 &&
        std::strcmp(m_WorkingDir.m_Str, m_GameWorkingDir.m_Str) != 0)
    {
        fd = ::open(m_GameWorkingDir.m_Str, flags | O_CLOEXEC, 0644);
        if (fd >= 0)
            m_WorkingDir = m_GameWorkingDir;
    }
    if (fd < 0)
        return nullptr;

    m_File = HandleOf(fd);
    m_OwnsFile = true;
    return m_File;
}

void FileBufferImpl::SetFileHandle(HANDLE handle)
{
    if (m_OwnsFile || handle == m_File)
        return;
    ReleaseFileHandle();
    m_File = handle;
    if (m_File)
    {
        const off_t position = ::lseek(FdOf(m_File), 0, SEEK_CUR);
        m_FilePosition = position < 0 ? 0 : static_cast<int>(position);
    }
}

void FileBufferImpl::ReleaseFileHandle()
{
    if (m_OwnsFile)
        return;
    if (m_File)
        ::lseek(FdOf(m_File), m_FilePosition, SEEK_SET);
    m_File = nullptr;
    m_FilePosition = 0;
    m_ReadOffset = 0;
    m_ReadSize = -1;
    m_BufferBegin = m_BufferEnd = m_Buffer;
}

void FileBufferImpl::FlushAndClose(HANDLE handle)
{
    if (!handle || handle != m_File)
        return;

    const int fd = FdOf(handle);
    if (!m_Read)
        ::fsync(fd);
    ::close(fd);
    m_File = nullptr;
    m_OwnsFile = false;
    m_FilePosition = 0;
    m_ReadOffset = 0;
    m_ReadSize = -1;
    m_BufferBegin = m_BufferEnd = m_Buffer;
}

int FileBufferImpl::GetPosition() const
{
    return m_FilePosition;
}

void FileBufferImpl::SetExecuteAttr(unsigned char value) { m_ExecuteAttribute = value != 0; }

void FileBufferImpl::_436E30()
{
    // Writes go directly to the descriptor.
}

void FileBufferImpl::_436E70()
{
    m_BufferBegin = m_BufferEnd = m_Buffer;
}

bool FileBufferImpl::SetReadRange(int offset, int size)
{
    struct stat info;
    if (!m_File || !m_Read || offset < 0 || size < 0 || size > INT_MAX - offset ||
        ::fstat(FdOf(m_File), &info) < 0 || offset + size > info.st_size)
        return false;

    m_ReadOffset = offset;
    m_ReadSize = size;
    m_FilePosition = 0;
    _436E70();
    return true;
}

int FileBufferImpl::BytesReadable() const
{
    return m_ReadSize < 0 ? INT_MAX - m_FilePosition :
        std::max(0, m_ReadSize - m_FilePosition);
}

void FileBufferImpl::ReadBlock_Internal()
{
    if (!m_File || !m_Read)
        return;
    const int size = std::min(FILE_BUFFER_SIZE, BytesReadable());
    if (size == 0)
        return;
    if (!m_Buffer)
    {
        m_Buffer = static_cast<char*>(std::malloc(FILE_BUFFER_SIZE));
        if (!m_Buffer)
            return;
    }
    const ssize_t bytes = ReadAt(FdOf(m_File), m_Buffer, size, m_ReadOffset + m_FilePosition);
    m_BufferBegin = m_Buffer;
    m_BufferEnd = bytes > 0 ? m_Buffer + bytes : m_Buffer;
}

void FileBufferImpl::ReadBlockFromOffset()
{
    ReadBlock_Internal();
}

int FileBufferImpl::ReadBlock()
{
    if (!m_File || !m_Read)
        return -1;
    if (m_BufferBegin == m_BufferEnd)
        ReadBlock_Internal();
    if (m_BufferBegin == m_BufferEnd)
        return -1;

    const auto byte = static_cast<unsigned char>(*m_BufferBegin++);
    ++m_FilePosition;
    if (!m_ExecuteAttribute && byte == '\r')
    {
        if (m_BufferBegin == m_BufferEnd)
            ReadBlock_Internal();
        if (m_BufferBegin != m_BufferEnd && *m_BufferBegin == '\n')
        {
            ++m_BufferBegin;
            ++m_FilePosition;
            return '\n';
        }
    }
    return byte;
}

int FileBufferImpl::Read(LPVOID out, int count)
{
    if (count == 0)
        return 0;
    if (!m_File || !m_Read || !out || count < 0)
        return -1;

    auto* bytes = static_cast<char*>(out);
    if (m_ExecuteAttribute)
    {
        int copied = 0;
        if (m_BufferBegin != m_BufferEnd)
        {
            copied = std::min(count, static_cast<int>(m_BufferEnd - m_BufferBegin));
            std::memcpy(bytes, m_BufferBegin, copied);
            m_BufferBegin += copied;
            m_FilePosition += copied;
        }
        if (copied == count)
            return copied;

        const int remaining = std::min(count - copied, BytesReadable());
        if (remaining == 0)
            return copied;
        const ssize_t result = ReadAt(FdOf(m_File), bytes + copied, remaining,
                                      m_ReadOffset + m_FilePosition);
        if (result < 0)
            return copied ? copied : -1;
        m_FilePosition += result;
        return copied + result;
    }

    int total = 0;
    while (total < count)
    {
        const int byte = ReadBlock();
        if (byte < 0)
            break;
        bytes[total++] = static_cast<char>(byte);
    }
    return total;
}

int FileBufferImpl::WriteBuffer(const char* data, int size)
{
    if (size == 0)
        return 0;
    if (m_Read || !data || size < 0 || size > INT_MAX - m_FilePosition || !CreateFile_())
        return -1;

    const int fd = FdOf(m_File);
    int total = 0;
    while (total < size)
    {
        const ssize_t bytes = ::pwrite(fd, data + total, size - total, m_FilePosition);
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes <= 0)
            return total > 0 ? total : -1;
        total += bytes;
        m_FilePosition += bytes;
    }
    return total;
}

int FileBufferImpl::Seek(int position)
{
    if (position < 0)
        return -1;
    if (position != m_FilePosition)
    {
        m_FilePosition = position;
        m_BufferBegin = m_BufferEnd = m_Buffer;
    }
    return m_FilePosition;
}

char FileBufferImpl::_WriteBufferBlockAndInsertNewLine(char byte)
{
    if (!m_ExecuteAttribute && byte == '\n')
        return WriteBuffer("\r\n", 2) == 2;
    return WriteBuffer(&byte, 1) == 1;
}

char FileBufferImpl::WriteFromBufferAndSetToEnd()
{
    if (m_ReadSize >= 0)
        return Seek(m_ReadSize) >= 0;

    struct stat info;
    if (!m_File || ::fstat(FdOf(m_File), &info) < 0 || info.st_size > INT_MAX)
        return false;
    return Seek(static_cast<int>(info.st_size)) >= 0;
}

char FileBufferImpl::ReadBlockDecreasePosition()
{
    if (!m_File || !m_Read || m_FilePosition == 0)
        return false;
    int position = m_FilePosition - 1;
    if (!m_ExecuteAttribute && position > 0 && (m_ReadSize < 0 || position < m_ReadSize))
    {
        char bytes[2];
        if (ReadAt(FdOf(m_File), bytes, sizeof(bytes), m_ReadOffset + position - 1) == sizeof(bytes) &&
            bytes[0] == '\r' && bytes[1] == '\n')
            --position;
    }
    return Seek(position) >= 0;
}

bool FileBuffer::WriteBuffers()
{
    return IsFileOpen() && !m_ReadFromZip &&
        (m_FileHandle->m_Read || ::fsync(FdOf(m_FileHandle->m_File)) == 0);
}

char FileBufferImpl::_437790()
{
    const int position = m_FilePosition;
    if (ReadBlock() < 0)
        return true;
    Seek(position);
    return false;
}

void FileBufferImpl::GetLastErrorMessage(char* out)
{
    if (out)
    {
        std::strncpy(out, std::strerror(errno), 511);
        out[511] = '\0';
    }
}
