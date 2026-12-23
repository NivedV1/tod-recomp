#include "mod_loader.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    void EnsureDirectory(const std::string& path)
    {
        std::string current;
        for (size_t i = 0; i < path.size(); ++i)
        {
            current.push_back(path[i]);
            if (path[i] == '/' && current.size() > 1)
                mkdir(current.c_str(), 0777);
        }
        mkdir(current.c_str(), 0777);
    }

    void WriteFile(const std::string& path, const std::string& content)
    {
        const size_t slash = path.find_last_of('/');
        if (slash != std::string::npos)
            EnsureDirectory(path.substr(0, slash));
        FILE* const file = std::fopen(path.c_str(), "wb");
        if (!file)
            return;
        std::fwrite(content.data(), 1, content.size(), file);
        std::fclose(file);
    }

    std::string ReadFile(const std::string& path)
    {
        FILE* const file = std::fopen(path.c_str(), "rb");
        if (!file)
            return std::string();
        std::string content;
        char chunk[4096];
        size_t got = 0;
        while ((got = std::fread(chunk, 1, sizeof(chunk), file)) > 0)
            content.append(chunk, got);
        std::fclose(file);
        return content;
    }
}

int main()
{
    char tempTemplate[] = "/tmp/tod_mod_loader_test_XXXXXX";
    const char* const root = mkdtemp(tempTemplate);
    if (!root)
    {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    const std::string base = root;
    const std::string game = base + "/game";
    const std::string mods = game + "/mods";

    EnsureDirectory(game);
    WriteFile(game + "/blocks.naz", "original blocks");
    WriteFile(game + "/data/a.txt", "original a");
    WriteFile(game + "/data/upper.txt", "original upper");
    WriteFile(mods + "/base/blocks.naz", "mod base blocks");
    WriteFile(mods + "/base/data/a.txt", "mod base a");
    WriteFile(mods + "/base/extra.txt", "mod base extra");
    WriteFile(mods + "/top/blocks.naz", "mod top blocks");
    WriteFile(mods + "/case/DATA/UPPER.TXT", "mod case upper");
    WriteFile(mods + "/outside/not-in-game.txt", "outside");

    check(!CompatModsEnabled(), "mods are disabled before init");
    check(CompatModResolvePath(game + "/blocks.naz") == game + "/blocks.naz",
          "resolution is a no-op before init");

    std::string error;
    check(CompatModsInit(game, mods, { "base", "top" }, &error),
          "explicit mod list initializes");
    check(error.empty(), "successful init leaves error empty");
    check(CompatModsEnabled(), "mods are enabled after init");
    check(CompatModDirectories().size() == 2,
          "explicit list loads two mods in order");

    check(CompatModResolvePath(game + "/blocks.naz") ==
              mods + "/top/blocks.naz",
          "later mod overrides earlier mod");
    check(CompatModResolvePath(game + "/data/a.txt") ==
              mods + "/base/data/a.txt",
          "fallback to earlier mod when later one lacks file");
    check(CompatModResolvePath(game + "/missing.txt") ==
              game + "/missing.txt",
          "missing file falls back to original game path");
    check(CompatModResolvePath("blocks.naz") ==
              mods + "/top/blocks.naz",
          "relative Windows-style path resolves against game directory");
    check(CompatModResolvePath("data/a.txt") ==
              mods + "/base/data/a.txt",
          "relative path resolves against game directory");
    check(CompatModResolvePath("/somewhere/else/foo.txt") ==
              "/somewhere/else/foo.txt",
          "path outside game directory is not redirected");
    check(CompatModResolvePath(game + "/../game/blocks.naz") ==
              mods + "/top/blocks.naz",
          "dot-dot path is normalized before resolving");

    CompatModsShutdown();
    check(!CompatModsEnabled(), "shutdown disables mods");
    check(CompatModResolvePath(game + "/blocks.naz") == game + "/blocks.naz",
          "resolution is a no-op after shutdown");

    // Auto-discovery: every immediate subdirectory, sorted lexically.
    error.clear();
    check(CompatModsInit(game, mods, {}, &error),
          "auto-discovery initializes without explicit names");
    check(CompatModDirectories().size() == 4,
          "auto-discovery finds every immediate mod directory");
    check(CompatModResolvePath(game + "/blocks.naz") ==
              mods + "/top/blocks.naz",
          "lexically last auto-discovered mod wins");
    check(CompatModResolvePath(game + "/data/upper.txt") ==
              mods + "/case/DATA/UPPER.TXT",
          "case-insensitive component lookup finds uppercase mod path");

    CompatModsShutdown();

    // Missing explicit mod must be an error and leave mods disabled.
    error.clear();
    check(!CompatModsInit(game, mods, { "missing-mod" }, &error),
          "missing explicit mod is rejected");
    check(error.find("missing-mod") != std::string::npos,
          "missing mod error mentions the name");
    check(!CompatModsEnabled(), "failed init leaves mods disabled");

    // Missing default mods directory is not an error and simply disables mods.
    error.clear();
    check(CompatModsInit(game + "/no-mods-here", "", {}, &error),
          "missing default mods directory is allowed");
    check(!CompatModsEnabled(),
          "missing default mods directory leaves mods disabled");

    // Verify file contents through resolved paths.
    check(ReadFile(mods + "/top/blocks.naz") == "mod top blocks",
          "resolved mod file contains expected data");

    std::string cleanup = "rm -rf '" + base + "'";
    const int cleanupResult = std::system(cleanup.c_str());
    (void)cleanupResult;

    if (failures == 0)
        std::printf("all mod loader tests passed\n");
    else
        std::printf("%d mod loader test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
