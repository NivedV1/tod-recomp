// POSIX implementation of the FileBufferImpl buffered I/O path. The original
// used Win32 CreateFile/ReadFile; here m_File holds a small fd cast to HANDLE.
#include "File.h"

#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace
{
    inline int FdOf(HANDLE h) { return static_cast<int>(reinterpret_cast<intptr_t>(h)); }
    inline HANDLE HandleOf(int fd) { return reinterpret_cast<HANDLE>(static_cast<intptr_t>(fd)); }
}

FileBufferImpl::FileBufferImpl(const char* _filename, int _desiredaccess, bool _createifnotfound)
    : m_File(nullptr), m_DesiredAccess_1(_desiredaccess), m_FilePosition(0),
      m_CreationDisposition(0), m_DesiredAccess_2(0),
      m_CreateIfNotFound(_createifnotfound), m_ExecuteAttribute(false),
      m_Read(false), m_Buffer(nullptr), m_BufferBegin(nullptr), m_BufferEnd(nullptr)
{
    if (!_filename)
        return;

    m_WorkingDir = _filename;
    m_GameWorkingDir = _filename;
    GetWorkingDirRelativePath(m_WorkingDir);
    GetGameWorkingDirRelativePath(m_GameWorkingDir);

    if (_desiredaccess & FILE_READ_DATA)
    {
        m_DesiredAccess_2 = 0x80000000;
        m_Read = true;
        m_CreationDisposition = OPEN_EXISTING;
    }
    else if (_desiredaccess & FILE_WRITE_DATA)
    {
        m_DesiredAccess_2 = 0x40000000;
        m_Read = false;
        m_CreationDisposition = _createifnotfound ? CREATE_ALWAYS : OPEN_EXISTING;
    }
}

FileBufferImpl::~FileBufferImpl()
{
    if (m_File)
        FlushAndClose(m_File);
    std::free(m_Buffer);
}

HANDLE FileBufferImpl::CreateFile_()
{
    if (m_File)
        return m_File;

    const char* path = m_WorkingDir.m_Str;
    int flags = m_Read ? O_RDONLY : (O_WRONLY | O_CREAT | (m_CreateIfNotFound ? O_TRUNC : 0));
    int fd = ::open(path, flags, 0644);
    if (fd < 0)
        return nullptr;

    m_File = HandleOf(fd);
    m_Buffer = static_cast<char*>(std::malloc(FILE_BUFFER_SIZE));
    m_BufferBegin = m_BufferEnd = m_Buffer;
    return m_File;
}

void FileBufferImpl::SetFileHandle(HANDLE h) { m_File = h; }
void FileBufferImpl::ReleaseFileHandle() { m_File = nullptr; }

void FileBufferImpl::FlushAndClose(HANDLE h)
{
    if (!h)
        return;
    int fd = FdOf(h);
    if (!m_Read)
        ::fsync(fd);
    ::close(fd);
    if (h == m_File)
        m_File = nullptr;
    std::free(m_Buffer);
    m_Buffer = m_BufferBegin = m_BufferEnd = nullptr;
}

int FileBufferImpl::GetPosition() const
{
    if (!m_File)
        return m_FilePosition;
    off_t pos = ::lseek(FdOf(m_File), 0, SEEK_CUR);
    return pos < 0 ? m_FilePosition : static_cast<int>(pos);
}

void FileBufferImpl::SetExecuteAttr(unsigned char value) { m_ExecuteAttribute = value != 0; }
void FileBufferImpl::_436E30() {}
void FileBufferImpl::_436E70() {}

void FileBufferImpl::ReadBlock_Internal()
{
    if (!m_File || !m_Buffer)
        return;
    ssize_t n = ::read(FdOf(m_File), m_Buffer, FILE_BUFFER_SIZE);
    m_BufferBegin = m_Buffer;
    m_BufferEnd = n > 0 ? m_Buffer + n : m_Buffer;
}

void FileBufferImpl::ReadBlockFromOffset()
{
    if (m_File)
        ::lseek(FdOf(m_File), m_FilePosition, SEEK_SET);
    ReadBlock_Internal();
}

int FileBufferImpl::ReadBlock()
{
    if (!m_Buffer)
        ReadBlock_Internal();
    if (!m_Buffer || m_BufferBegin >= m_BufferEnd)
        return -1;
    return static_cast<unsigned char>(*m_BufferBegin++);
}

int FileBufferImpl::Read(LPVOID out, int count)
{
    return static_cast<int>(::read(FdOf(m_File), out, count));
}

int FileBufferImpl::WriteBuffer(const char* data, int size)
{
    if (!m_File)
        CreateFile_();
    return static_cast<int>(::write(FdOf(m_File), data, size));
}

int FileBufferImpl::Seek(int pos)
{
    m_FilePosition = pos;
    if (!m_File)
        return pos;
    m_BufferBegin = m_BufferEnd = m_Buffer;
    return static_cast<int>(::lseek(FdOf(m_File), pos, SEEK_SET));
}

char FileBufferImpl::_WriteBufferBlockAndInsertNewLine(char c)
{
    WriteBuffer(&c, 1);
    if (c != '\n')
        WriteBuffer("\n", 1);
    return c;
}

char FileBufferImpl::WriteFromBufferAndSetToEnd()
{
    if (m_Buffer && m_BufferEnd > m_BufferBegin)
        WriteBuffer(m_BufferBegin, static_cast<int>(m_BufferEnd - m_BufferBegin));
    m_BufferBegin = m_BufferEnd = m_Buffer;
    return 1;
}

char FileBufferImpl::ReadBlockDecreasePosition()
{
    int result = ReadBlock();
    if (result >= 0)
        --m_FilePosition;
    return static_cast<char>(result);
}

char FileBufferImpl::_437790() { return 0; }

void FileBufferImpl::GetLastErrorMessage(char* out)
{
    if (out)
        std::strncpy(out, std::strerror(errno), 511);
}
