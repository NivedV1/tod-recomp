#pragma once

// Storage layout and path helpers shared by the Android entry point and the
// host unit tests (win32_path_tests).  Keeping the layout logic in a plain
// header lets the host tests exercise it without an Android device.  Paths
// follow the app-sandboxed layout created by android_port.cpp:
//
//   <internal>/home                          HOME
//   <internal>/home/Documents                SHGetFolderPathA(CSIDL_PERSONAL)
//   <internal>/home/Documents/Total Overdose/savegames
//   <internal>/config.txt                    fallback config
//   <external>/config.txt                    preferred config
//   <external>/TotalOverdose/TOD-GOG.exe     preferred default image
//   <internal>/TotalOverdose/TOD-GOG.exe     fallback image

#include "win32_file.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace compat_android
{
    struct StorageLayout
    {
        std::string internal;
        std::string external;
        std::string home;
        std::string documents;
        std::string saveGames;
    };

    inline bool PathIsRegularFile(const std::string& path)
    {
        struct stat info = {};
        return !path.empty() && stat(path.c_str(), &info) == 0 &&
               S_ISREG(info.st_mode);
    }

    inline bool PathIsDirectory(const std::string& path)
    {
        struct stat info = {};
        return !path.empty() && stat(path.c_str(), &info) == 0 &&
               S_ISDIR(info.st_mode);
    }

    inline std::string ParentDirectory(const std::string& path)
    {
        const size_t slash = path.find_last_of('/');
        if (slash == std::string::npos)
            return ".";
        if (slash == 0)
            return "/";
        return path.substr(0, slash);
    }

    inline bool MakeDirectoryRecursive(const std::string& path, mode_t mode,
                                       std::string* error = nullptr)
    {
        if (path.empty() || PathIsDirectory(path))
            return true;
        const size_t slash = path.find_last_of('/');
        if (slash != std::string::npos && slash > 0)
        {
            if (!MakeDirectoryRecursive(path.substr(0, slash), mode, error))
                return false;
        }
        if (mkdir(path.c_str(), mode) == 0 || errno == EEXIST)
            return true;
        if (error)
            *error = path + ": " + std::strerror(errno);
        return false;
    }

    inline StorageLayout MakeStorageLayout(const std::string& internal,
                                           const std::string& external)
    {
        StorageLayout layout;
        layout.internal = internal;
        layout.external = external;
        if (!internal.empty())
        {
            layout.home = internal + "/home";
            layout.documents = layout.home + "/Documents";
            layout.saveGames = layout.documents + "/Total Overdose/savegames";
        }
        return layout;
    }

    inline std::vector<std::string> ConfigFileCandidates(
        const StorageLayout& layout)
    {
        std::vector<std::string> candidates;
        if (!layout.external.empty())
            candidates.push_back(layout.external + "/config.txt");
        if (!layout.internal.empty())
            candidates.push_back(layout.internal + "/config.txt");
        return candidates;
    }

    inline std::string FindConfigFile(const StorageLayout& layout)
    {
        for (const std::string& candidate : ConfigFileCandidates(layout))
            if (PathIsRegularFile(candidate))
                return candidate;
        return std::string();
    }

    inline std::vector<std::string> GameImageCandidates(
        const StorageLayout& layout)
    {
        std::vector<std::string> candidates;
        if (!layout.external.empty())
        {
            candidates.push_back(layout.external + "/TotalOverdose/TOD-GOG.exe");
            candidates.push_back(layout.external + "/TOD-GOG.exe");
        }
        if (!layout.internal.empty())
        {
            candidates.push_back(layout.internal + "/TotalOverdose/TOD-GOG.exe");
            candidates.push_back(layout.internal + "/TOD-GOG.exe");
        }
        return candidates;
    }

    inline std::string FindDefaultGameImage(const StorageLayout& layout)
    {
        const std::vector<std::string> candidates = GameImageCandidates(layout);
        for (const std::string& candidate : candidates)
            if (PathIsRegularFile(candidate))
                return candidate;
        return candidates.empty() ? std::string() : candidates.front();
    }

    // A save directory is usable when it can be created and a probe file can
    // be written and reopened.  This is checked on device at startup so an
    // unmounted or read-only storage location produces a clear log error.
    inline bool ProbeDirectoryWritable(const std::string& directory,
                                       std::string* error = nullptr)
    {
        if (!MakeDirectoryRecursive(directory, 0700, error))
            return false;
        const std::string probe = directory + "/.tod_write_probe";
        FILE* const file = std::fopen(probe.c_str(), "wb");
        if (!file)
        {
            if (error)
                *error = probe + ": " + std::strerror(errno);
            return false;
        }
        const bool wrote = std::fwrite("tod", 1, 3, file) == 3;
        std::fclose(file);
        if (!wrote)
        {
            if (error)
                *error = probe + ": short write";
            unlink(probe.c_str());
            return false;
        }
        FILE* const readBack = std::fopen(probe.c_str(), "rb");
        char bytes[4] = {};
        const bool readOk =
            readBack && std::fread(bytes, 1, 3, readBack) == 3 &&
            std::memcmp(bytes, "tod", 3) == 0;
        if (readBack)
            std::fclose(readBack);
        unlink(probe.c_str());
        if (!readOk)
        {
            if (error)
                *error = probe + ": read-back failed";
            return false;
        }
        return true;
    }

    // Creates the full sandboxed storage tree and returns false with a
    // message for the first directory that cannot be created.
    inline bool PrepareStorageDirectories(const StorageLayout& layout,
                                          std::string* error = nullptr)
    {
        if (layout.internal.empty())
        {
            if (error)
                *error = "app internal storage directory is unavailable";
            return false;
        }
        const std::string directories[] = {
            layout.internal,
            layout.home,
            layout.documents,
            layout.documents + "/Total Overdose",
            layout.saveGames,
            layout.home + "/.config",
            layout.home + "/.local/share",
        };
        for (const std::string& directory : directories)
        {
            if (!MakeDirectoryRecursive(directory, 0700, error))
                return false;
        }
        return true;
    }

    // Exercises the Win32 save-file sequence inside the Android save folder:
    // CREATE_ALWAYS write, close, OPEN_ALWAYS reopen+append, OPEN_EXISTING
    // read back.  Returns false and fills error on the first mismatch.  The
    // probe file is removed afterwards so real save slots are untouched.
    inline bool ProbeSaveFileSemantics(const std::string& directory,
                                       std::string* error = nullptr)
    {
        if (!MakeDirectoryRecursive(directory, 0700, error))
            return false;
        const std::string slot = directory + "/.tod_save_probe";
        constexpr uint32_t readAccess = 0x80000000u;
        constexpr uint32_t writeAccess = 0x40000000u;
        const unsigned char payload[] = { 0x09, 0x00, 0x23, 0x45, 0x67, 0x89 };
        const unsigned char checksum[] = { 0xAB, 0xCD, 0xEF, 0x01 };
        uint32_t openError = 0;
        auto fail = [&](const char* const what) {
            if (error)
                *error = std::string(what) + " (" + slot + ")";
            unlink(slot.c_str());
            return false;
        };

        // CREATE_ALWAYS: create the slot file and write the payload.
        FILE* file = CompatOpenFile(slot.c_str(), writeAccess, 2, openError);
        if (!file || openError != 0)
            return fail("CREATE_ALWAYS failed");
        if (std::fwrite(payload, 1, sizeof(payload), file) != sizeof(payload))
        {
            std::fclose(file);
            return fail("save payload write failed");
        }
        std::fclose(file);

        // OPEN_ALWAYS: reopen, seek past the payload and append the checksum.
        file = CompatOpenFile(slot.c_str(), writeAccess, 4, openError);
        if (!file || openError != 183)
            return fail("OPEN_ALWAYS did not reopen the existing save");
        if (std::fseek(file, sizeof(payload), SEEK_SET) != 0 ||
            std::fwrite(checksum, 1, sizeof(checksum), file) != sizeof(checksum))
        {
            std::fclose(file);
            return fail("save checksum append failed");
        }
        std::fclose(file);

        // OPEN_EXISTING: read back payload + appended checksum, no extra bytes.
        file = CompatOpenFile(slot.c_str(), readAccess, 3, openError);
        if (!file)
            return fail("OPEN_EXISTING failed");
        unsigned char actual[sizeof(payload) + sizeof(checksum)] = {};
        const size_t got = std::fread(actual, 1, sizeof(actual), file);
        const int trailing = std::fgetc(file);
        std::fclose(file);
        if (got != sizeof(actual) || trailing != EOF ||
            std::memcmp(actual, payload, sizeof(payload)) != 0 ||
            std::memcmp(actual + sizeof(payload), checksum, sizeof(checksum)) != 0)
            return fail("save read-back mismatch");

        if (unlink(slot.c_str()) != 0)
            return fail("probe save could not be removed");
        return true;
    }

    // Records a launch counter under the save directory.  A value greater
    // than one proves the app-private storage survived a previous process
    // launch (used for the device storage self-test).
    inline unsigned IncrementLaunchMarker(const std::string& directory)
    {
        const std::string marker = directory + "/.tod_storage_launch";
        unsigned count = 0;
        if (FILE* const file = std::fopen(marker.c_str(), "rb"))
        {
            if (std::fscanf(file, "%u", &count) != 1)
                count = 0;
            std::fclose(file);
        }
        ++count;
        if (FILE* const file = std::fopen(marker.c_str(), "wb"))
        {
            std::fprintf(file, "%u\n", count);
            std::fclose(file);
        }
        return count;
    }
}
