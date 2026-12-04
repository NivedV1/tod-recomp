// Native entry point for the Linux port.
//
// Mirrors the REA-observed Windows startup sequence at 0x9536c0 (CRT entry ->
// WinMain) and TOD1/Platform.cpp::WinMain:
//   Timer::Init(); Sleep(10); Timer::Calculate();
//   set the instance handle and command line;
//   resolve the executable path and its directory;
//   FileBufferImpl::FindGameDir();
//   InitialiseGame(cmdline).
//
// KapowEngineClass::Init is not ported yet, so InitialiseGame is represented
// by a native SDL/Platform_Linux loop. The Windows process-enumeration check
// has no POSIX equivalent and is deliberately not emulated.
#include "Timer.h"
#include "File.h"
#include "Platform_Linux.h"

#include <SDL2/SDL.h>

#include <cstdio>
#include <string>
#include <unistd.h>

namespace
{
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
}

int main(int argc, char** argv)
{
    Timer::Init();
    SDL_Delay(10);
    Timer::Calculate();

    const std::string commandLine = CommandLineFromArgv(argc, argv);
    std::fprintf(stderr, "[native] command line: %s\n", commandLine.c_str());

    const std::string exePath = ExecutablePath(argc > 0 ? argv[0] : nullptr);
    char exedir[1024] = {};
    char fname[16] = {};
    char exeext[8] = {};
    FileBuffer::ExtractFilePath(exePath.c_str(), exedir, fname, exeext);
    std::fprintf(stderr, "[native] executable: %s (dir: %s)\n", exePath.c_str(), exedir);

    FileBufferImpl::FindGameDir();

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
