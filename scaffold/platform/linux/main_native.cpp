// Native entry point for the Linux port.
//
// Mirrors the REA-observed Windows startup sequence at 0x9536c0 (CRT entry ->
// WinMain) and TOD1/Platform.cpp::WinMain:
//   Timer::Init(); Sleep(10); Timer::Calculate();
//   set the instance handle and command line;
//   resolve the executable path and its directory;
//   discover the game directory and mount the default archives;
//   InitialiseGame(cmdline).
//
// --intro plays the opening Bink/Ogg directly from the mounted game archives.
// --engine enables the linked initializer while startup is being validated.
#include "Timer.h"
#include "File.h"
#include "Intro_Linux.h"
#include "KapowEngineClass.h"
#include "Platform.h"
#include "Platform_Linux.h"
#include "AssetManager.h"
#include "DataType.h"
#include "ScriptDatabase.h"
#include "SceneSaveLoad.h"

#include <SDL2/SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

namespace
{
    // The original engine's default Script::Filesystem list.
    constexpr char BaseArchives[] = "blocks.naz, sounds.naz, videos00.naz, videos01.naz";

    int CheckAsset(const char* path)
    {
        constexpr int BinaryRead = FILE_READ_DATA | 0x20;
        FileBuffer asset(path, BinaryRead, true);
        if (!asset.IsFileOpen())
        {
            std::fprintf(stderr, "[native] could not open asset: %s\n", path);
            return 1;
        }

        const unsigned int size = asset.GetSize();
        unsigned char firstByte;
        if (size > 0 && asset.Read(&firstByte, 1) != 1)
        {
            std::fprintf(stderr, "[native] could not read asset: %s\n", path);
            return 1;
        }
        std::printf("[native] opened %s from %s (%u bytes)\n",
                    path, asset.GetFileHandle() ? "loose file" : "archive", size);
        return 0;
    }

    std::string CommandLineFromArgv(int argc, char** argv)
    {
        std::string result;
        for (int i = 1; i < argc; ++i)
        {
            if (!result.empty())
                result += ' ';
            result += argv[i];
        }
        return result;
    }

    std::string ExecutablePath(const char* fallback)
    {
        char buffer[4096] = {};
        const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        if (length > 0)
        {
            buffer[length] = '\0';
            return buffer;
        }
        return fallback ? fallback : "";
    }

    // --script-selftest: run the script database registration twice across a
    // ClearScriptLists() and compare the observable results. This exercises the
    // re-registration path documented in PORT_NOTES.md section 130.
    struct ScriptSnapshot
    {
        size_t scriptCount = 0;
        size_t typeCount = 0;
        std::vector<std::pair<std::string, int>> scriptSizes;
        std::vector<std::pair<int, std::string>> bindings;
        bool allEntriesNonNull = true;
    };

    const int ScriptTestBindingIndices[] = { 65, 50, 203, 18, 380, 25, 251, 5, 147, 368 };

    int g_ScriptTestFailures = 0;

    void ScriptTestAssert(const bool ok, const std::string& what)
    {
        std::printf("[script-selftest] %s %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok)
            ++g_ScriptTestFailures;
    }

    void RunScriptInitPhases(KapowEngineClass& engine)
    {
        DataType::InitScriptTypes();
        engine.InitEntitiesDatabase();
        LoadScripts();
    }

    ScriptSnapshot TakeScriptSnapshot()
    {
        ScriptSnapshot snapshot;
        snapshot.scriptCount = Scriptbaked::ScriptsList.size();
        snapshot.typeCount = DataType::GetTypesListSize();

        for (size_t i = 0; i < Scriptbaked::ScriptsList.size(); ++i)
        {
            Scriptbaked* const script = Scriptbaked::ScriptsList[i];
            if (!script)
            {
                snapshot.allEntriesNonNull = false;
                snapshot.scriptSizes.emplace_back("<null>", -1);
                continue;
            }
            snapshot.scriptSizes.emplace_back(script->GetScriptName(), script->GetScriptSize());
        }

        for (const int index : ScriptTestBindingIndices)
        {
            void* const binding = GlobalScriptsArray[index];
            if (!binding)
            {
                snapshot.allEntriesNonNull = false;
                snapshot.bindings.emplace_back(index, "<null>");
                continue;
            }
            // LoadScripts stores DataType pointers in these slots.
            const DataType* const type = static_cast<const DataType*>(binding);
            snapshot.bindings.emplace_back(index, type->TypeName.m_Str);
        }
        return snapshot;
    }

    int RunScriptReinitSelfTest()
    {
        // The script database keeps thousands of String allocations alive;
        // let them use the native heap as the --engine path does.
        auto*& tempAllocator = MemoryManager::AllocatorsList[TEMP];
        auto* const previousTempAllocator = tempAllocator;
        tempAllocator = MemoryManager::AllocatorsList[DEFAULT];

        g_AssetManager = new AssetManager(false);
        KapowEngineClass engine;

        RunScriptInitPhases(engine);
        const ScriptSnapshot first = TakeScriptSnapshot();

        DataType::ClearScriptLists();

        RunScriptInitPhases(engine);
        const ScriptSnapshot second = TakeScriptSnapshot();

        ScriptTestAssert(first.scriptCount == second.scriptCount,
            "ScriptsList size (" + std::to_string(first.scriptCount) + " == " +
            std::to_string(second.scriptCount) + ")");
        ScriptTestAssert(first.typeCount == second.typeCount,
            "TypesList size (" + std::to_string(first.typeCount) + " == " +
            std::to_string(second.typeCount) + ")");
        ScriptTestAssert(first.allEntriesNonNull && second.allEntriesNonNull,
            "ScriptsList entries and GlobalScriptsArray bindings non-null");

        bool sizesMatch = first.scriptSizes.size() == second.scriptSizes.size();
        size_t sizeMismatches = 0;
        if (sizesMatch)
        {
            for (size_t i = 0; i < first.scriptSizes.size(); ++i)
            {
                const auto& a = first.scriptSizes[i];
                const auto& b = second.scriptSizes[i];
                if (a.first != b.first || a.second != b.second)
                {
                    ++sizeMismatches;
                    std::printf("[script-selftest] FAIL m_ScriptSize '%s' %d != '%s' %d\n",
                        a.first.c_str(), a.second, b.first.c_str(), b.second);
                }
            }
        }
        ScriptTestAssert(sizesMatch && sizeMismatches == 0,
            "per-name m_ScriptSize (" + std::to_string(first.scriptSizes.size()) +
            " scripts, " + std::to_string(sizeMismatches) + " mismatches)");

        for (size_t i = 0; i < first.bindings.size() && i < second.bindings.size(); ++i)
        {
            const auto& a = first.bindings[i];
            const auto& b = second.bindings[i];
            ScriptTestAssert(a.first == b.first && a.second == b.second && a.second != "<null>",
                "GlobalScriptsArray[" + std::to_string(a.first) + "] '" + a.second +
                "' == '" + b.second + "'");
        }

        tempAllocator = previousTempAllocator;
        SDL_Quit();
        return g_ScriptTestFailures ? 1 : 0;
    }
}

int main(int argc, char** argv)
{
    const char* gameDirectory = nullptr;
    const char* assetToCheck = nullptr;
    bool runEngine = false;
    bool playIntro = false;
    bool scriptSelfTest = false;
    bool saveSelfTest = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--engine") == 0)
        {
            runEngine = true;
            continue;
        }
        if (std::strcmp(argv[i], "--intro") == 0)
        {
            playIntro = true;
            continue;
        }
        if (std::strcmp(argv[i], "--script-selftest") == 0)
        {
            scriptSelfTest = true;
            continue;
        }
        if (std::strcmp(argv[i], "--save-selftest") == 0)
        {
            saveSelfTest = true;
            continue;
        }
        const bool gameDirectoryOption = std::strcmp(argv[i], "--game-dir") == 0;
        if (!gameDirectoryOption && std::strcmp(argv[i], "--check-asset") != 0)
            continue;
        if (i + 1 >= argc || !*argv[i + 1])
        {
            std::fprintf(stderr, "[native] %s requires a path\n", argv[i]);
            return 2;
        }
        (gameDirectoryOption ? gameDirectory : assetToCheck) = argv[++i];
    }

    Timer::Init();
    SDL_Delay(10);
    Timer::Calculate();

    std::string commandLine = CommandLineFromArgv(argc, argv);
    std::fprintf(stderr, "[native] command line: %s\n", commandLine.c_str());

    const std::string exePath = ExecutablePath(argc > 0 ? argv[0] : nullptr);
    const auto exeDirectory = std::filesystem::path(exePath).parent_path();
    std::fprintf(stderr, "[native] executable: %s (dir: %s)\n", exePath.c_str(), exeDirectory.c_str());

    if (gameDirectory)
    {
        std::error_code error;
        const auto directory = std::filesystem::canonical(gameDirectory, error);
        if (error || !std::filesystem::is_directory(directory, error))
        {
            std::fprintf(stderr, "[native] invalid game directory: %s\n", gameDirectory);
            return 2;
        }
        FileBufferImpl::SetWorkingDir(directory.c_str());
        FileBufferImpl::SetGameWorkingDir(directory.c_str());
    }
    else
        FileBufferImpl::FindGameDir();

    FileBuffer::ReadZipDirectories(BaseArchives);

    if (assetToCheck)
        return CheckAsset(assetToCheck);

    if (scriptSelfTest)
        return RunScriptReinitSelfTest();

    if (saveSelfTest)
    {
        const int result = SceneSaveLoad::RunSaveSelfTest();
        SDL_Quit();
        return result;
    }

    if (playIntro)
    {
        const int result = PlayIntro();
        SDL_Quit();
        return result;
    }

    if (runEngine)
    {
        // Script database registration keeps thousands of String allocations
        // alive. Let new strings use the native heap instead of exhausting
        // the fixed TEMP arena. Its existing allocations keep their owner.
        auto*& tempAllocator = MemoryManager::AllocatorsList[TEMP];
        auto* previousTempAllocator = tempAllocator;
        tempAllocator = MemoryManager::AllocatorsList[DEFAULT];
        SetGlobalCmdLinePtr(commandLine.data());
        InitialiseGame(commandLine.data());
        SetGlobalCmdLinePtr(nullptr);
        tempAllocator = previousTempAllocator;
        SDL_Quit();
        return 0;
    }

    Platform_Linux platform("Total Overdose - native port", 800, 600);
    if (!platform.CreateWindow())
    {
        std::fprintf(stderr, "[native] failed to create a window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    std::fprintf(stderr, "[native] config path: %s\n", platform.ConfigPath().c_str());

    while (platform.ProcessEvents())
    {
        if (platform.IsKeyPressed(SDL_SCANCODE_Q))
            break;
        platform.SwapBuffers();
        SDL_Delay(16);
    }

    SDL_Quit();
    return 0;
}
