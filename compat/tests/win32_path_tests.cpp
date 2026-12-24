#include "win32_paths.h"
#include "win32_file.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }
}

int main()
{
    check(CompatHostToWindowsPath("/home/user/Documents") ==
              "C:\\home\\user\\Documents",
          "host path becomes C: Windows path");
    check(CompatWindowsToHostPath("C:\\home\\user\\Documents") ==
              "/home/user/Documents",
          "C: Windows path becomes host path");
    check(CompatWindowsToHostPath(
              "C:\\home\\user\\Documents\\Total Overdose\\savegames\\Slot00") ==
              "/home/user/Documents/Total Overdose/savegames/Slot00",
          "mixed separators and spaces map to host path");
    check(CompatWindowsToHostPath("") == "/",
          "empty path maps to root");
    check(CompatHostToWindowsPath("/tmp/a b").size() ==
              std::strlen("C:\\tmp\\a b"),
          "HostToWindowsPath keeps spaces");

    char temp[] = "/tmp/tod_path_test_XXXXXX";
    const char* const root = mkdtemp(temp);
    check(root != nullptr, "create temporary home");
    if (!root)
        return 1;
    const std::string rootStr = root;
    setenv("HOME", rootStr.c_str(), 1);
    mkdir((rootStr + "/Documents").c_str(), 0755);

    const std::string rootWin = CompatHostToWindowsPath(rootStr);
    const std::string docs = CompatFolderPathForCsidl(0x05);
    check(docs == rootWin + "\\Documents",
          "CSIDL_PERSONAL maps to $HOME/Documents");
    check(CompatFolderPathForCsidl(0x8005) == docs,
          "CSIDL_PERSONAL with CSIDL_FLAG_CREATE maps to the same folder");
    check(CompatFolderPathForCsidl(0x06) == rootWin + "\\Pictures",
          "CSIDL_MYPICTURES maps to $HOME/Pictures");
    check(CompatFolderPathForCsidl(0x1a) == rootWin + "\\.config",
          "CSIDL_APPDATA maps to $HOME/.config");
    check(CompatFolderPathForCsidl(0xffff) == rootWin,
          "unknown CSIDL falls back to $HOME");

    // The game appends "/Total Overdose/" and writes savegames/Slot00 below it.
    const std::string saveDir = CompatWindowsToHostPath(
        docs + "\\Total Overdose\\");
    check(saveDir == rootStr + "/Documents/Total Overdose/",
          "save folder resolves under the real documents directory");
    check(mkdir(saveDir.c_str(), 0755) == 0,
          "save folder can be created on the host");
    check(mkdir((saveDir + "savegames").c_str(), 0755) == 0,
          "savegames directory can be created on the host");

    constexpr uint32_t readAccess = 0x80000000u;
    constexpr uint32_t writeAccess = 0x40000000u;
    const std::string slot = saveDir + "savegames/Slot00";
    uint32_t error = 0;
    const unsigned char payload[] = { 0x09, 0x00, 0x23, 0x45, 0x67, 0x89 };
    const unsigned char checksum[] = { 0xAB, 0xCD, 0xEF, 0x01 };

    FILE* file = CompatOpenFile(slot.c_str(), writeAccess, 2, error);
    check(file && error == 0, "CREATE_ALWAYS creates a missing save");
    if (file)
    {
        check(fwrite(payload, 1, sizeof(payload), file) == sizeof(payload),
              "write save payload");
        check(fclose(file) == 0, "close initial save");
    }

    file = CompatOpenFile(slot.c_str(), writeAccess, 4, error);
    check(file && error == 183, "write-only OPEN_ALWAYS reopens existing save");
    if (file)
    {
        // SavePoint::GenerateAndWriteCRC seeks back into the file after
        // reopening it, then writes the checksum. The payload must survive.
        check(fseek(file, sizeof(payload), SEEK_SET) == 0,
              "seek past existing save payload");
        check(fwrite(checksum, 1, sizeof(checksum), file) == sizeof(checksum),
              "write save checksum");
        check(fclose(file) == 0, "close updated save");
    }

    file = CompatOpenFile(slot.c_str(), readAccess, 3, error);
    check(file != nullptr, "OPEN_EXISTING reads updated save");
    if (file)
    {
        unsigned char actual[sizeof(payload) + sizeof(checksum)] = {};
        check(fread(actual, 1, sizeof(actual), file) == sizeof(actual) &&
              memcmp(actual, payload, sizeof(payload)) == 0 &&
              memcmp(actual + sizeof(payload), checksum, sizeof(checksum)) == 0 &&
              fgetc(file) == EOF,
              "save retains its entire payload and appended checksum");
        fclose(file);
    }

    file = CompatOpenFile(slot.c_str(), writeAccess, 4, error);
    check(file != nullptr, "OPEN_ALWAYS supports updating an existing header");
    if (file)
    {
        const unsigned char updatedVersion = 0x0A;
        check(fseek(file, 0, SEEK_SET) == 0 &&
              fwrite(&updatedVersion, 1, 1, file) == 1,
              "overwrite save header without appending");
        fclose(file);
    }
    file = CompatOpenFile(slot.c_str(), readAccess, 3, error);
    if (file)
    {
        unsigned char actual[sizeof(payload) + sizeof(checksum)] = {};
        check(fread(actual, 1, sizeof(actual), file) == sizeof(actual) &&
              actual[0] == 0x0A &&
              memcmp(actual + 1, payload + 1, sizeof(payload) - 1) == 0 &&
              memcmp(actual + sizeof(payload), checksum, sizeof(checksum)) == 0 &&
              fgetc(file) == EOF,
              "header update preserves the remaining file without appending");
        fclose(file);
    }
    else
        check(false, "read updated header");

    file = CompatOpenFile(slot.c_str(), writeAccess, 1, error);
    check(!file && error == 80, "CREATE_NEW rejects an existing save");
    if (file)
        fclose(file);

    file = CompatOpenFile(slot.c_str(), writeAccess, 3, error);
    check(file != nullptr, "write-only OPEN_EXISTING preserves file");
    if (file)
    {
        check(fseek(file, 0, SEEK_END) == 0 &&
              ftell(file) == static_cast<long>(sizeof(payload) + sizeof(checksum)),
              "OPEN_EXISTING did not truncate existing save");
        fclose(file);
    }

    file = CompatOpenFile(slot.c_str(), readAccess | writeAccess, 2, error);
    check(file && error == 183, "read/write CREATE_ALWAYS reopens existing save");
    if (file)
    {
        check(fgetc(file) == EOF, "CREATE_ALWAYS truncates existing save");
        fclose(file);
    }

    unlink(slot.c_str());
    file = CompatOpenFile(slot.c_str(), writeAccess, 3, error);
    check(!file && error == 2, "write-only OPEN_EXISTING rejects missing save");
    if (file)
        fclose(file);
    file = CompatOpenFile(slot.c_str(), writeAccess, 4, error);
    check(file && error == 0, "OPEN_ALWAYS creates missing save");
    if (file)
    {
        check(fwrite(payload, 1, sizeof(payload), file) == sizeof(payload),
              "populate save before truncation");
        fclose(file);
    }
    file = CompatOpenFile(slot.c_str(), writeAccess, 5, error);
    check(file != nullptr, "TRUNCATE_EXISTING opens existing save");
    if (file)
    {
        check(fseek(file, 0, SEEK_END) == 0 && ftell(file) == 0,
              "TRUNCATE_EXISTING clears previous contents");
        fclose(file);
    }
    unlink(slot.c_str());
    file = CompatOpenFile(slot.c_str(), writeAccess, 5, error);
    check(!file && error == 2, "TRUNCATE_EXISTING rejects missing save");
    if (file)
        fclose(file);

    // Cleanup the temporary tree.
    rmdir((saveDir + "savegames").c_str());
    rmdir(saveDir.c_str());
    rmdir((rootStr + "/Documents").c_str());
    rmdir(rootStr.c_str());

    if (failures)
        std::printf("%d win32 path test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
