// Host tests for the Android storage layout helpers in android_paths.h.
// These exercise the exact same code the Android entry point uses, without
// requiring a device.

#include "android_paths.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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

    bool WriteFile(const std::string& path, const char* const text)
    {
        FILE* const file = std::fopen(path.c_str(), "wb");
        if (!file)
            return false;
        const bool ok = std::fputs(text, file) >= 0;
        std::fclose(file);
        return ok;
    }
}

int main()
{
    char temp[] = "/tmp/tod_android_paths_XXXXXX";
    const char* const root = mkdtemp(temp);
    check(root != nullptr, "create temporary root");
    if (!root)
        return 1;
    const std::string rootStr = root;
    const std::string internal = rootStr + "/internal";
    const std::string external = rootStr + "/external";
    mkdir(internal.c_str(), 0700);
    mkdir(external.c_str(), 0700);

    const compat_android::StorageLayout layout =
        compat_android::MakeStorageLayout(internal, external);
    check(layout.home == internal + "/home", "HOME is internal/home");
    check(layout.documents == internal + "/home/Documents",
          "documents is HOME/Documents");
    check(layout.saveGames ==
              internal + "/home/Documents/Total Overdose/savegames",
          "savegames is under Documents/Total Overdose");
    check(compat_android::MakeStorageLayout("", "").home.empty(),
          "empty internal produces no paths");

    std::string error;
    check(compat_android::PrepareStorageDirectories(layout, &error),
          "prepare creates the full storage tree");
    check(compat_android::PathIsDirectory(layout.saveGames),
          "savegames directory exists after prepare");
    check(compat_android::PathIsDirectory(layout.home + "/.config"),
          ".config directory exists after prepare");
    check(compat_android::PathIsDirectory(layout.home + "/.local/share"),
          ".local/share directory exists after prepare");
    check(compat_android::PrepareStorageDirectories(layout, &error),
          "prepare is idempotent");

    // Config discovery: external preferred over internal.
    check(compat_android::FindConfigFile(layout).empty(),
          "no config file before one is written");
    WriteFile(internal + "/config.txt", "--show-fps\n");
    check(compat_android::FindConfigFile(layout) == internal + "/config.txt",
          "internal config found when external is absent");
    WriteFile(external + "/config.txt", "--renderer vulkan\n");
    check(compat_android::FindConfigFile(layout) == external + "/config.txt",
          "external config takes precedence over internal");

    // Game image discovery: external preferred, fall back to internal.
    check(compat_android::FindDefaultGameImage(layout) ==
              external + "/TotalOverdose/TOD-GOG.exe",
          "default game path uses external TotalOverdose");
    check(compat_android::GameImageCandidates(layout).size() == 4,
          "four game image candidates are checked in order");

    // Writable save directory probe (real save path).
    check(compat_android::ProbeDirectoryWritable(layout.saveGames, &error),
          "savegames directory accepts a write/read probe");
    check(!compat_android::PathIsRegularFile(layout.saveGames +
                                             "/.tod_write_probe"),
          "write probe file is removed after the check");

    // Save-file create/reopen-append/read-back semantics on the Android path.
    check(compat_android::ProbeSaveFileSemantics(layout.saveGames, &error),
          "save file probe succeeds in the Android savegames folder");
    check(!compat_android::PathIsRegularFile(
              layout.saveGames + "/.tod_save_probe"),
          "save file probe is removed after the check");

    // Launch marker survives "restarts" (separate calls).
    check(compat_android::IncrementLaunchMarker(layout.internal) == 1,
          "first launch marker is 1");
    check(compat_android::IncrementLaunchMarker(layout.internal) == 2,
          "second launch marker increments to 2");
    check(compat_android::PathIsRegularFile(
              layout.internal + "/.tod_storage_launch"),
          "launch marker file is persisted under internal storage");

    // Read-only save directory fails the probe with a message.
    chmod(layout.saveGames.c_str(), 0500);
    std::string probeError;
    const bool writable =
        compat_android::ProbeDirectoryWritable(layout.saveGames, &probeError);
    chmod(layout.saveGames.c_str(), 0700);
    if (geteuid() != 0)
    {
        check(!writable, "read-only savegames directory fails the probe");
        check(!probeError.empty(), "probe failure carries an error message");
    }

    // A simulated save write/read sequence through the mapped path.
    const std::string slot = layout.saveGames + "/Slot00";
    check(WriteFile(slot, "save-payload"), "save slot can be written");
    check(compat_android::PathIsRegularFile(slot), "save slot exists on disk");
    unlink(slot.c_str());

    // Non-existent internal storage is rejected with an error.
    const compat_android::StorageLayout empty =
        compat_android::MakeStorageLayout("", "");
    std::string emptyError;
    check(!compat_android::PrepareStorageDirectories(empty, &emptyError) &&
              !emptyError.empty(),
          "missing internal storage is reported");

    // Cleanup.
    unlink((layout.saveGames + "/Slot00").c_str());
    unlink((layout.internal + "/.tod_storage_launch").c_str());
    unlink((layout.internal + "/config.txt").c_str());
    unlink((layout.external + "/config.txt").c_str());
    rmdir((layout.saveGames).c_str());
    rmdir((layout.documents + "/Total Overdose").c_str());
    rmdir(layout.documents.c_str());
    rmdir((layout.home + "/.config").c_str());
    rmdir((layout.home + "/.local/share").c_str());
    rmdir(layout.home.c_str());
    rmdir(internal.c_str());
    rmdir(external.c_str());
    rmdir(rootStr.c_str());

    if (failures)
        std::printf("%d android path test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
