#pragma once

// Runs the compatibility layer with desktop-style arguments and returns its
// process exit status. Shared by the desktop main() and the Android SDL_main
// entry point in android_port.cpp.
int CompatRun(int argc, char** argv);
