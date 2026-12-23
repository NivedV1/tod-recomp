#include "win32_paths.h"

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

    // Cleanup the temporary tree.
    rmdir((saveDir + "savegames").c_str());
    rmdir(saveDir.c_str());
    rmdir((rootStr + "/Documents").c_str());
    rmdir(rootStr.c_str());

    if (failures)
        std::printf("%d win32 path test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
