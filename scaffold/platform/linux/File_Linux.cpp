// POSIX implementation of the FileBufferImpl static helpers. The full
// FileBufferImpl buffered-reader path is ported separately; these free
// functions are what most game code calls for path/directory operations.
#include "File.h"

#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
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
}

FileBufferImpl* FileBufferImpl::ZipFilesArray[FILE_MAX_ZIP_FILES] = {};
bool FileBufferImpl::GameDiscFound = false;
String FileBufferImpl::WorkingDirectory;
String FileBufferImpl::GameWorkingDirectory;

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
