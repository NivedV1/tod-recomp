// Native replacement for the Windows-only debug() implementation in
// TOD1/main.cpp and TOD1/Platform.cpp. The engine logs through this function
// from many platform-neutral sources.
#include "stdafx.h"
#include "LogDump.h"

#include <cstdarg>
#include <cstdio>

void debug(char* message, ...)
{
    if (!message)
        return;

    va_list args;
    va_start(args, message);
    std::vfprintf(stderr, message, args);
    std::fflush(stderr);
    va_end(args);
}

void LogDump::LogA(char* message, ...)
{
    if (!message)
        return;

    va_list args;
    va_start(args, message);
    std::vfprintf(stderr, message, args);
    std::fflush(stderr);
    va_end(args);
}
