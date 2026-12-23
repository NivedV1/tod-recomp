#pragma once

#include <string>
#include <vector>

// Loose-file mod overlay for the compatibility layer.
//
// A mod is a directory whose contents mirror the game directory.  When the
// game opens or stats a file inside the game directory, the enabled mod
// directories are searched in reverse order (the last enabled mod wins) and
// the first matching regular file is used instead.  Only reads are
// redirected; the game's own files are never modified.
//
// If `modNames` is empty, every immediate subdirectory of `modDirectory`
// (default: <gameDirectory>/mods) is enabled in lexical order.  If
// `modNames` is non-empty, each name is looked up under `modDirectory`; a
// missing mod is an error.
bool CompatModsInit(const std::string& gameDirectory,
                     const std::string& modDirectory,
                     const std::vector<std::string>& modNames,
                     std::string* error);

// Clears the enabled mod list (used by tests and shutdown).
void CompatModsShutdown();

bool CompatModsEnabled();

// Copy of the enabled mod directories in load order (lowest priority first).
std::vector<std::string> CompatModDirectories();

// Returns the overriding host path for `hostPath` when an enabled mod
// provides the corresponding file under the game directory; otherwise
// returns `hostPath` unchanged.  Safe to call before CompatModsInit (returns
// the input unchanged).
std::string CompatModResolvePath(const std::string& hostPath);
