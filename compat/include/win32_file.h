#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

inline uint32_t CompatFileOpenError(const int error)
{
    switch (error)
    {
    case ENOENT: return 2;  // ERROR_FILE_NOT_FOUND
    case ENOTDIR: return 3; // ERROR_PATH_NOT_FOUND
    case EACCES:
    case EPERM:
    case EROFS: return 5;   // ERROR_ACCESS_DENIED
    case EMFILE:
    case ENFILE: return 4; // ERROR_TOO_MANY_OPEN_FILES
    case EEXIST: return 80; // ERROR_FILE_EXISTS
    case ENOSPC: return 112; // ERROR_DISK_FULL
    case EINVAL: return 87; // ERROR_INVALID_PARAMETER
    default: return 31;    // ERROR_GEN_FAILURE
    }
}

inline FILE* CompatOpenFile(const char* path, const uint32_t access,
                            const uint32_t creation, uint32_t& error)
{
    constexpr uint32_t kGenericRead = 0x80000000u;
    constexpr uint32_t kGenericWrite = 0x40000000u;
    const bool writable = (access & kGenericWrite) != 0;
    const bool readable = (access & kGenericRead) != 0 || !writable;
    const int accessFlags = writable ? (readable ? O_RDWR : O_WRONLY) : O_RDONLY;
    error = 0;

    // Creation disposition controls whether an existing file is truncated.
    // In particular, OPEN_ALWAYS is how SavePoint reopens an existing save
    // to pad it or write its checksum. fopen("wb") would erase the save.
    int flags = accessFlags | O_CLOEXEC;
    switch (creation)
    {
    case 1: // CREATE_NEW
        flags |= O_CREAT | O_EXCL;
        break;
    case 2: // CREATE_ALWAYS
    case 4: // OPEN_ALWAYS
        flags |= O_CREAT | O_EXCL;
        break;
    case 3: // OPEN_EXISTING
        break;
    case 5: // TRUNCATE_EXISTING
        if (!writable)
        {
            error = 5; // ERROR_ACCESS_DENIED
            return nullptr;
        }
        flags |= O_TRUNC;
        break;
    default:
        error = 87; // ERROR_INVALID_PARAMETER
        return nullptr;
    }

    int fd = open(path, flags, 0666);
    if (fd < 0 && errno == EEXIST && (creation == 2 || creation == 4))
    {
        flags = accessFlags | O_CLOEXEC | O_CREAT;
        if (creation == 2)
            flags |= O_TRUNC;
        fd = open(path, flags, 0666);
        if (fd >= 0)
            error = 183; // ERROR_ALREADY_EXISTS
    }
    if (fd < 0)
    {
        error = CompatFileOpenError(errno);
        return nullptr;
    }

    // fdopen associates a stream with an already-open descriptor. Its "w"
    // mode does not truncate the underlying file, and does not force append.
    FILE* file = fdopen(fd, writable ? (readable ? "r+b" : "wb") : "rb");
    if (!file)
    {
        error = CompatFileOpenError(errno);
        close(fd);
    }
    return file;
}
