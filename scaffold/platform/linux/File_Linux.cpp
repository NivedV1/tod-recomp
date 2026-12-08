// POSIX implementation of the FileBufferImpl static helpers. The full
// FileBufferImpl buffered-reader path is ported separately; these free
// functions are what most game code calls for path/directory operations.
#include "File.h"
#include "ZipArch.h"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>

namespace
{
    void ResolvePath(String& path, const String& directory)
    {
        path.ConvertBackslashes();
        if (path.StartsWith('/') || directory.m_Length == 0)
            return;

        std::string resolved(directory.m_Str);
        if (path.m_Length != 0)
        {
            if (resolved.back() != '/')
                resolved += '/';
            resolved += path.m_Str;
        }
        path = resolved.c_str();
    }

    constexpr int BinaryRead = FILE_READ_DATA | 0x20;
    constexpr int NazFooterSize = 22;
    constexpr int NazEntrySize = 46;
    constexpr uint32_t NazEntryMagic = 0x0406F370;
    constexpr int LocalHeaderSize = 30;

    struct ArchiveEntry
    {
        int offset;
        int size;
    };

    struct Archive
    {
        std::string path;
        std::map<std::string, ArchiveEntry> entries;
    };

    std::vector<Archive> archives;
    std::mutex archiveMutex;
    std::mutex fileCountMutex;

    uint16_t ReadLE16(const unsigned char* bytes)
    {
        return static_cast<uint16_t>(bytes[0] | (static_cast<uint16_t>(bytes[1]) << 8));
    }

    uint32_t ReadLE32(const unsigned char* bytes)
    {
        return ReadLE16(bytes) | (static_cast<uint32_t>(ReadLE16(bytes + 2)) << 16);
    }

    std::string ArchiveName(std::string name)
    {
        for (char& ch : name)
        {
            if (ch == '\\')
                ch = '/';
            else if (ch >= 'A' && ch <= 'Z')
                ch += 'a' - 'A';
        }
        const auto first = name.find_first_not_of('/');
        return first == std::string::npos ? std::string() : name.substr(first);
    }

    int WriteFormatted(IFile& file, const char* format, va_list args)
    {
        if (!format)
            return -1;
        char buffer[1024];
        const int length = std::vsnprintf(buffer, sizeof(buffer), format, args);
        if (length < 0 || length >= static_cast<int>(sizeof(buffer)))
            return -1;
        for (int index = 0; index < length; ++index)
            if (!file._WriteBufferBlockAndInsertNewLine(buffer[index]))
                return -1;
        return length;
    }
}

FileBufferImpl* FileBufferImpl::ZipFilesArray[FILE_MAX_ZIP_FILES] = {};
bool FileBufferImpl::GameDiscFound = false;
String FileBufferImpl::WorkingDirectory;
String FileBufferImpl::GameWorkingDirectory;
unsigned int FileBuffer::FilesOpen = 0;
HANDLE FileBuffer::FilesSemaphoreArray[FILE_MAX_ZIP_FILES] = {};
std::vector<StringTuple> FileBuffer::DirectoryMappingsList;
unsigned int FileBuffer::AlignmentArray[3] = {1, 1, 4};

IFile::IFile() = default;
IFile::~IFile() = default;

int IFile::_vsnprintf(IFile* file, const char* format, ...)
{
    if (!file)
        return -1;
    va_list args;
    va_start(args, format);
    const int result = WriteFormatted(*file, format, args);
    va_end(args);
    return result;
}

int IFile::WriteFormattedVarlistDataToBuffer(char* buffer, va_list args)
{
    return WriteFormatted(*this, buffer, args);
}

int IFile::_scanf(IFile*, const char*, ...)
{
    errno = ENOSYS;
    return -1;
}

int IFile::_scanf_impl(char*, int*) { return IFile::_scanf(nullptr, nullptr); }
const char* IFile::GetFileName() const { return ""; }

void FileBuffer::OpenZip(const char* zipName)
{
    FileBufferImpl file(zipName, BinaryRead, true);
    if (!file.WriteFromBufferAndSetToEnd())
        return;
    const int end = file.GetPosition() - NazFooterSize;
    if (end < 0)
        return;

    unsigned char footer[NazFooterSize];
    file.Seek(end);
    if (file.Read(footer, sizeof(footer)) != sizeof(footer) ||
        ReadLE32(footer) != FILE_ZIP_MAGIC_HEADER || ReadLE16(footer + 8) != ReadLE16(footer + 10))
        return;
    const auto directoryOffset = ReadLE32(footer + 16);
    const auto directorySize = ReadLE32(footer + 12);
    const auto count = ReadLE16(footer + 10);
    if (directoryOffset > static_cast<unsigned int>(end) ||
        (directorySize != 0 && directorySize != end - directoryOffset) ||
        count > (end - directoryOffset) / NazEntrySize)
        return;

    Archive archive;
    std::error_code error;
    archive.path = std::filesystem::absolute(file.m_WorkingDir.m_Str, error).string();
    if (error)
        return;

    file.Seek(directoryOffset);
    for (unsigned int index = 0; index < count; ++index)
    {
        unsigned char header[NazEntrySize];
        if (end - file.GetPosition() < NazEntrySize ||
            file.Read(header, sizeof(header)) != sizeof(header) || ReadLE32(header) != NazEntryMagic)
            return;

        const int nameSize = ReadLE16(header + 20);
        const int extraSize = ReadLE16(header + 22);
        const int commentSize = ReadLE16(header + 24);
        const int next = nameSize + extraSize + commentSize;
        const int headerEnd = file.GetPosition();
        if (next > end - headerEnd)
            return;

        const uint32_t size = ReadLE32(header + 12);
        const uint64_t start = static_cast<uint64_t>(ReadLE32(header + 34)) +
                               LocalHeaderSize + nameSize + extraSize;
        if (start > directoryOffset || size > directoryOffset - start)
            return;

        const bool stored = ReadLE16(header + 44) == 0 && size == ReadLE32(header + 16);
        if (stored && !(ReadLE16(header + 42) & 1) && nameSize > 0)
        {
            std::string name(nameSize, '\0');
            if (file.Read(name.data(), nameSize) != nameSize)
                return;
            for (char& ch : name)
            {
                const auto byte = static_cast<unsigned char>(ch);
                ch = static_cast<char>((byte << 2) | (byte >> 6));
            }
            name.resize(std::strlen(name.c_str()));
            name = ArchiveName(std::move(name));
            if (!name.empty())
                archive.entries.emplace(std::move(name), ArchiveEntry{static_cast<int>(start),
                                                                      static_cast<int>(size)});
        }
        file.Seek(headerEnd + next);
    }
    if (file.GetPosition() != end)
        return;

    std::lock_guard<std::mutex> lock(archiveMutex);
    const auto found = std::find_if(archives.begin(), archives.end(), [&](const Archive& entry)
    {
        return entry.path == archive.path;
    });
    if (found == archives.end() && archives.size() < FILE_MAX_ZIP_FILES)
        archives.push_back(std::move(archive));
}

void FileBuffer::ReadZipDirectories(const char* fileSystem)
{
    const std::string filenames(fileSystem ? fileSystem : "");
    auto start = filenames.find_first_not_of(" ,");
    while (start != std::string::npos)
    {
        const auto end = filenames.find_first_of(" ,", start);
        OpenZip(filenames.substr(start, end - start).c_str());
        start = filenames.find_first_not_of(" ,", end);
    }
}

FileBuffer::FileBuffer(const char* filename, int access, bool eager)
    : m_FileHandle(nullptr), m_FileReadAttribute((access >> 7) & 1), m_ReadFromZip(false),
      m_SeekPosition(0), m_OffsetInZip(0), m_SizeInZip(0), m_ZipSlot(-1),
      m_ExecuteAttribute((access & 0x20) != 0), m_ZipFileHandle(nullptr)
{
    GetPathFromDirectoryMappings(m_FileName, filename);
    if (m_FileName.m_Length != 0 && (access & FILE_READ_DATA))
    {
        const auto key = ArchiveName(m_FileName.m_Str);
        std::lock_guard<std::mutex> lock(archiveMutex);
        for (const auto& archive : archives)
        {
            const auto found = archive.entries.find(key);
            if (found == archive.entries.end())
                continue;
            const auto& entry = found->second;
            auto* file = new FileBufferImpl(archive.path.c_str(), access, true);
            if (!file->SetReadRange(entry.offset, entry.size))
            {
                delete file;
                continue;
            }
            m_ReadFromZip = true;
            m_SizeInZip = entry.size;
            m_FileHandle = file;
            break;
        }
    }
    if (!m_FileHandle)
        m_FileHandle = new FileBufferImpl(m_FileName.m_Str, access, eager);
    CountOpenFile();
}

FileBuffer::~FileBuffer()
{
    if (m_CountedOpen)
    {
        const std::lock_guard<std::mutex> lock(fileCountMutex);
        --FilesOpen;
    }
    delete m_FileHandle;
}

void FileBuffer::CountOpenFile()
{
    if (!m_CountedOpen && IsFileOpen())
    {
        const std::lock_guard<std::mutex> lock(fileCountMutex);
        ++FilesOpen;
        m_CountedOpen = true;
    }
}

bool FileBuffer::IsFileOpen() const { return m_FileHandle && m_FileHandle->m_File; }
int FileBuffer::GetPosition() const { return m_FileHandle->GetPosition(); }
const char* FileBuffer::GetFileName() const { return m_FileName.m_Str; }
HANDLE FileBuffer::GetFileHandle() { return m_ReadFromZip ? nullptr : m_FileHandle->m_File; }

char FileBuffer::ReadBlock() { return static_cast<char>(m_FileHandle->ReadBlock()); }

int FileBuffer::ReadBlockAndGetPosition()
{
    const int position = GetPosition();
    const int byte = m_FileHandle->ReadBlock();
    Seek(position);
    return byte;
}

char FileBuffer::ReadIfNotEOF() { return m_FileHandle->_437790(); }
char FileBuffer::ReadBlockDecreasePosition() { return m_FileHandle->ReadBlockDecreasePosition(); }
int FileBuffer::Seek(int position) { return m_FileHandle->Seek(position); }
char FileBuffer::_WriteBufferAndSetToStart() { return Seek(0) >= 0; }
char FileBuffer::WriteFromBuffer() { return m_FileHandle->WriteFromBufferAndSetToEnd(); }

unsigned int FileBuffer::GetSize()
{
    const int position = GetPosition();
    if (!WriteFromBuffer())
        return 0;
    const int size = GetPosition();
    Seek(position);
    return size;
}

int FileBuffer::Read(void* output, unsigned int size)
{
    return size <= INT_MAX ? m_FileHandle->Read(output, static_cast<int>(size)) : -1;
}

int FileBuffer::WriteBufferWithSize(const char* buffer, int size)
{
    const int result = m_FileHandle->WriteBuffer(buffer, size);
    CountOpenFile();
    return result;
}

int FileBuffer::WriteBuffer(const char* buffer)
{
    if (!buffer)
        return -1;
    const auto size = std::strlen(buffer);
    return size <= INT_MAX ? WriteBufferWithSize(buffer, static_cast<int>(size)) : -1;
}

char FileBuffer::_WriteBufferBlockAndInsertNewLine(char byte)
{
    const char result = m_FileHandle->_WriteBufferBlockAndInsertNewLine(byte);
    CountOpenFile();
    return result;
}

int FileBuffer::_vsnprintf(FileBuffer* file, const char* format, ...)
{
    if (!file)
        return -1;
    va_list args;
    va_start(args, format);
    const int result = WriteFormatted(*file, format, args);
    va_end(args);
    return result;
}

int FileBuffer::WriteFormattedVarlistDataToBuffer(char* buffer, va_list args)
{
    return WriteFormatted(*this, buffer, args);
}

int FileBuffer::_scanf(FileBuffer*, const char*, ...) { return IFile::_scanf(nullptr, nullptr); }
int FileBuffer::_scanf_impl(char* format, int* args) { return IFile::_scanf_impl(format, args); }

void FileBuffer::AddDirectoryMappingsListEntry(const char* from, const char* to)
{
    if (from && *from && to)
        DirectoryMappingsList.emplace_back(from, to);
}

String& FileBuffer::GetPathFromDirectoryMappings(String& output, const char* path)
{
    std::string mapped(path ? path : "");
    for (const auto& entry : DirectoryMappingsList)
    {
        const auto size = entry.m_String_1.m_Length;
        if (size == 0 || mapped.compare(0, size, entry.m_String_1.m_Str) != 0)
            continue;
        if (mapped.size() != size && mapped[size] != '/' && mapped[size] != '\\' &&
            !entry.m_String_1.EndsWith('/') && !entry.m_String_1.EndsWith('\\'))
            continue;
        mapped.replace(0, size, entry.m_String_2.m_Str);
        break;
    }
    output = mapped.c_str();
    return output;
}

bool FileBuffer::FindFileEverywhere(const char* path, const int access)
{
    String mapped;
    GetPathFromDirectoryMappings(mapped, path);
    const auto key = ArchiveName(mapped.m_Str);
    const std::lock_guard<std::mutex> lock(archiveMutex);
    for (const auto& archive : archives)
        if (archive.entries.find(key) != archive.entries.end())
            return true;
    return FileBufferImpl::IsFileExists(mapped.m_Str, access);
}

bool FileBufferImpl::IsFileExists(const char* const file, const int)
{
    if (!file || !*file)
        return false;

    struct stat st;
    String path(file);
    GetWorkingDirRelativePath(path);
    if (::stat(path.m_Str, &st) == 0 && S_ISREG(st.st_mode))
        return true;

    if (GameWorkingDirectory.m_Length == 0)
        return false;
    path = file;
    GetGameWorkingDirRelativePath(path);
    return ::stat(path.m_Str, &st) == 0 && S_ISREG(st.st_mode);
}

bool FileBufferImpl::IsFileValid(const char* const file)
{
    return IsFileExists(file, 0);
}

bool FileBufferImpl::IsDirectoryValid(const char* const dir)
{
    struct stat st;
    return dir && stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
}

bool FileBufferImpl::IsFileReadOnly(const char* const file)
{
    return file && access(file, W_OK) != 0;
}

void FileBufferImpl::CreateNewDirectory(const char* const dir)
{
    if (dir)
        ::mkdir(dir, 0755);
}

void FileBufferImpl::RemoveDirectory_(const char* const dir)
{
    if (dir)
        ::rmdir(dir);
}

void FileBufferImpl::DeleteFileFromGameDir(const char* const filename)
{
    if (filename)
        ::unlink(filename);
}

void FileBufferImpl::MoveFileWithReplace(const char* const oldname, const char* const newname)
{
    if (oldname && newname)
        ::rename(oldname, newname);
}

void FileBufferImpl::SetFileAttrib(const char* const file, unsigned int, char)
{
    (void)file; // POSIX mode bits must be handled explicitly when required.
}

bool FileBufferImpl::CheckGameFileAttributes(const char* const filename, const FileAttribute mode)
{
    struct stat st;
    if (!filename || stat(filename, &st) != 0)
        return false;
    switch (mode)
    {
    case READONLY:  return (st.st_mode & S_IWUSR) == 0;
    case HIDDEN:    return filename[0] == '.';
    case ARCHIVE:   return S_ISREG(st.st_mode);
    default:        return false;
    }
}

void FileBufferImpl::SetWorkingDir(const char* const str)
{
    if (str)
    {
        WorkingDirectory = str;
        WorkingDirectory.ConvertBackslashes();
    }
}

void FileBufferImpl::SetGameWorkingDir(const char* const str)
{
    if (str)
    {
        GameWorkingDirectory = str;
        GameWorkingDirectory.ConvertBackslashes();
    }
}

void FileBufferImpl::GetWorkingDirRelativePath(String& path)
{
    ResolvePath(path, WorkingDirectory);
}

void FileBufferImpl::GetGameWorkingDirRelativePath(String& path)
{
    ResolvePath(path, GameWorkingDirectory);
}

ULARGE_INTEGER FileBufferImpl::GetStorageFreeSpace()
{
    ULARGE_INTEGER result{};
    struct statvfs fs{};
    if (::statvfs(".", &fs) == 0)
        result.QuadPart = static_cast<uint64_t>(fs.f_bavail) * fs.f_frsize;
    return result;
}

bool FileBufferImpl::IsStorageFull()
{
    return GetStorageFreeSpace().QuadPart < (16ULL * 1024ULL * 1024ULL);
}

bool FileBufferImpl::EnumerateFolderFiles(const char* const dir, std::vector<String>& outFilesList)
{
    if (!dir)
        return false;
    DIR* handle = ::opendir(dir);
    if (!handle)
        return false;

    struct dirent* entry = nullptr;
    while ((entry = ::readdir(handle)) != nullptr)
    {
        if (entry->d_name[0] == '.')
            continue;
        outFilesList.push_back(String(entry->d_name));
    }
    ::closedir(handle);
    return true;
}

bool FileBufferImpl::FindFileRecursive(const char* const dir, const char* const fname, String& outfullpath)
{
    if (!dir || !fname)
        return false;
    std::vector<String> entries;
    if (!EnumerateFolderFiles(dir, entries))
        return false;

    for (const String& entry : entries)
    {
        char candidate[4096];
        std::snprintf(candidate, sizeof(candidate), "%s/%s", dir, entry.m_Str);
        if (IsDirectoryValid(candidate))
        {
            if (FindFileRecursive(candidate, fname, outfullpath))
                return true;
        }
        else if (std::strcmp(entry.m_Str, fname) == 0)
        {
            outfullpath = candidate;
            return true;
        }
    }
    return false;
}

void FileBuffer::ExtractFilePath(const char* inFilePath, char* outDirectory,
                                 char* outFileName, char* outFileExtension)
{
    if (outDirectory) outDirectory[0] = '\0';
    if (outFileName) outFileName[0] = '\0';
    if (outFileExtension) outFileExtension[0] = '\0';
    if (!inFilePath || !*inFilePath)
        return;

    const char* slash = std::strrchr(inFilePath, '/');
    if (!slash)
        slash = std::strrchr(inFilePath, '\\');
    if (!slash)
    {
        if (outFileName)
            std::strncpy(outFileName, inFilePath, 15);
        return;
    }

    const char* dot = std::strrchr(slash + 1, '.');
    if (outDirectory)
    {
        const std::size_t length = static_cast<std::size_t>(slash - inFilePath + 1);
        std::memcpy(outDirectory, inFilePath, length);
        outDirectory[length] = '\0';
    }
    if (outFileName)
    {
        const std::size_t length = dot ? static_cast<std::size_t>(dot - slash - 1)
                                       : std::strlen(slash + 1);
        std::memcpy(outFileName, slash + 1, length);
        outFileName[length] = '\0';
    }
    if (outFileExtension && dot)
        std::strncpy(outFileExtension, dot + 1, 7);
}

void FileBufferImpl::FindGameDir()
{
    char cwd[4096] = {};
    if (::getcwd(cwd, sizeof(cwd)))
    {
        SetWorkingDir(cwd);
        const std::string discDirectory = std::string(cwd) + "/Program Files/Eidos/Total Overdose";
        GameDiscFound = IsDirectoryValid(discDirectory.c_str());
        SetGameWorkingDir(GameDiscFound ? discDirectory.c_str() : cwd);
    }
}

// ---------------------------------------------------------------------------
// FileBuffer / SaveFileHelper members that upstream defines in File.cpp. The
// POSIX layer keeps the same public surface so game code links unchanged.
// ---------------------------------------------------------------------------

char FileBuffer::ReadString(String& outStr)
{
    if (ReadIfNotEOF())
        return false;

    char _charread = ReadBlock();
    if (_charread == -1)
        return true;

    while (true)
    {
        if (_charread == '\n')
        {
            char _endsym = ReadBlock();
            if (_endsym != '\r' && _endsym != -1)
                ReadBlockDecreasePosition();
            return true;
        }

        if (_charread == '\r')
            break;

        char buf[2] = { _charread, NULL };
        outStr.Append(buf);

        _charread = ReadBlock();
        if (_charread == -1)
            return true;
    }

    char _endsym = ReadBlock();
    if (_endsym != '\n' && _endsym != -1)
        ReadBlockDecreasePosition();
    return true;
}

void FileBuffer::SetPosAligned(unsigned char alignind)
{
    Seek(~(AlignmentArray[alignind] - 1) & (AlignmentArray[alignind] + GetPosition() - 1));
}

int FileBuffer::ReadIntLittleToBigEndian()
{
    unsigned char b3 = ReadBlock();
    unsigned char b1 = ReadBlock();
    unsigned char b2 = ReadBlock();

    return b3 + ((b1 + ((b2 + ((unsigned char)ReadBlock() << 8)) << 8)) << 8);
}

short FileBuffer::ReadShortLittleToBigEndian()
{
    return ReadBlock() + ((unsigned char)ReadBlock() << 8);
}

String* FileBuffer::ExtractFileDir(String& outStr, const char* path)
{
    char buf[1024] = {};
    char buf_[1024] = {};
    ExtractFilePath(path, buf, buf_, buf_);

    outStr = buf;
    return &outStr;
}

String* FileBuffer::ExtractFileName(String& outStr, const char* path)
{
    char buf[1024] = {};
    char buf_[1024] = {};

    if (path && *path)
    {
        ExtractFilePath(path, buf_, buf, buf_);
        outStr = buf;
        return &outStr;
    }
    return NULL;
}

void FileBuffer::FindDirectoryMappedFileAndDelete(const char* const filename)
{
    String tempStr;
    GetPathFromDirectoryMappings(tempStr, filename);
    FileBufferImpl::DeleteFileFromGameDir(tempStr.m_Str);
}

time_t FileBuffer::GetFileTimestamp(const char* filename)
{
    String pathStr;
    GetPathFromDirectoryMappings(pathStr, filename);
    const auto key = ArchiveName(pathStr.m_Str);
    {
        std::lock_guard<std::mutex> lock(archiveMutex);
        for (const auto& archive : archives)
            if (archive.entries.find(key) != archive.entries.end())
            {
                const time_t ts = GetFileTimestamp_Impl(archive.path.c_str());
                return ts ? ts : 1;
            }
    }
    return GetFileTimestamp_Impl(pathStr.m_Str);
}

time_t FileBuffer::GetFileTimestamp_Impl(const char* path)
{
    struct stat info;
    if (::stat(path, &info) != 0)
        return 0;
    return info.st_mtime;
}

ULARGE_INTEGER FileBuffer::GetStorageFreeSpace()
{
    return FileBufferImpl::GetStorageFreeSpace();
}

bool FileBuffer::IsDirectoryValid(const char* const path)
{
    String pathStr;
    GetPathFromDirectoryMappings(pathStr, path);
    return FileBufferImpl::IsDirectoryValid(pathStr.m_Str);
}

bool FileBuffer::IsFileValid(const char* const file)
{
    String fileStr;
    GetPathFromDirectoryMappings(fileStr, file);
    return FileBufferImpl::IsFileValid(fileStr.m_Str);
}

void FileBuffer::CreateNewDirectory(const char* const dir)
{
    String dirStr;
    GetPathFromDirectoryMappings(dirStr, dir);
    FileBufferImpl::CreateNewDirectory(dirStr.m_Str);
}

bool FileBuffer::SearchScriptFile(const char* const searchpath, const char* const scriptfilename,
                                  String& zipname)
{
    if (ZipArch::SlotId > 0)
    {
        int slotind;
        ZipArch::FileInfo zipfileinfo;
        char path[512] = {};

        strcpy(path, searchpath);
        strcat(path, scriptfilename);

        if (ZipArch::FindFile(path, zipfileinfo, &slotind))
            return true;
    }

    String mappedpath;
    GetPathFromDirectoryMappings(mappedpath, searchpath);
    return FileBufferImpl::FindFileRecursive(mappedpath.m_Str, scriptfilename, zipname);
}

SaveFileHelper::~SaveFileHelper()
{
    MESSAGE_CLASS_DESTROYED(SaveFileHelper);
    delete[] m_Buffer;
}

bool SaveFileHelper::WriteBuffers()
{
    return true;
}

char SaveFileHelper::ReadBlock()
{
    if (m_CurrentPos >= m_BufferSize)
        return -1;

    m_CurrentPos++;
    return m_Buffer[m_CurrentPos - 1];
}

int SaveFileHelper::ReadBlockAndGetPosition()
{
    return m_CurrentPos >= m_BufferSize ? -1 : (int)m_Buffer[m_CurrentPos];
}

char SaveFileHelper::_WriteBufferBlockAndInsertNewLine(char _newlinesym)
{
    if (m_CurrentPos + 1 > m_BufferSize)
    {
        m_Buffer = (char*)MemoryManager::Realloc(m_Buffer, m_CurrentPos + 1, false);
        m_BufferSize = m_CurrentPos + 1;
    }

    m_Buffer[m_CurrentPos++] = _newlinesym;
    return true;
}

int SaveFileHelper::Read(void* _buffer, unsigned int _numbytestoread)
{
    unsigned int readbuffsize = m_BufferSize - m_CurrentPos;
    if (_numbytestoread < readbuffsize)
        readbuffsize = _numbytestoread;

    memcpy(_buffer, &m_Buffer[m_CurrentPos], readbuffsize);
    m_CurrentPos += readbuffsize;
    return readbuffsize;
}

int SaveFileHelper::WriteBuffer(const char* _buf)
{
    unsigned int i = 0;
    if (*_buf)
        while (_buf[++i]);
    return WriteBufferWithSize(_buf, i);
}

int SaveFileHelper::WriteBufferWithSize(const char* _buf, int _size)
{
    if (m_CurrentPos + _size > m_BufferSize)
    {
        m_Buffer = (char*)MemoryManager::Realloc(m_Buffer, m_CurrentPos + _size, false);
        m_BufferSize = m_CurrentPos + _size;
    }

    memcpy(&m_Buffer[m_CurrentPos], _buf, _size);
    m_CurrentPos += _size;
    return _size;
}

int SaveFileHelper::Seek(int _pos)
{
    m_CurrentPos = (unsigned int)_pos <= m_BufferSize ? _pos : m_BufferSize;
    return NULL;
}

char SaveFileHelper::_WriteBufferAndSetToStart()
{
    m_CurrentPos = NULL;
    return true;
}

char SaveFileHelper::WriteFromBuffer()
{
    m_CurrentPos = m_BufferSize;
    return true;
}

int SaveFileHelper::GetPosition() const
{
    return m_CurrentPos;
}

char SaveFileHelper::ReadBlockDecreasePosition()
{
    if (m_CurrentPos)
        m_CurrentPos--;
    return true;
}

char SaveFileHelper::ReadIfNotEOF()
{
    return m_CurrentPos >= m_BufferSize;
}

//  FileBuffer wrappers used by the save-game code; the platform bodies live
//  in FileBufferImpl (see TOD1/File.cpp for the original wrappers).
void FileBuffer::RemoveDirectory_(const char* const dir)
{
    String dirStr;
    GetPathFromDirectoryMappings(dirStr, dir);
    FileBufferImpl::RemoveDirectory_(dirStr.m_Str);
}

bool FileBuffer::EnumerateFolderFiles(const char* const dir, std::vector<String>& outFilesList)
{
    String dirStr;
    GetPathFromDirectoryMappings(dirStr, dir);
    return FileBufferImpl::EnumerateFolderFiles(dirStr.m_Str, outFilesList);
}
