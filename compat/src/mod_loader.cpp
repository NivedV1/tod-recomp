#include "mod_loader.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <limits.h>
#include <pthread.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
    pthread_mutex_t g_ModLock = PTHREAD_MUTEX_INITIALIZER;
    std::string g_GameDirectory;
    std::vector<std::string> g_ModDirectories;
    std::set<std::string> g_LoggedOverrides;
    bool g_ModsEnabled = false;

    std::string ToLower(std::string text)
    {
        for (char& ch : text)
            ch = static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        return text;
    }

    // Lexically normalizes an absolute or relative path: collapses //, ., ..
    std::string NormalizePath(const std::string& input)
    {
        if (input.empty())
            return input;
        const bool absolute = input[0] == '/';
        std::vector<std::string> parts;
        size_t start = 0;
        while (start <= input.size())
        {
            size_t end = input.find('/', start);
            if (end == std::string::npos)
                end = input.size();
            const std::string part = input.substr(start, end - start);
            if (part.empty() || part == ".")
            {
            }
            else if (part == "..")
            {
                if (!parts.empty() && parts.back() != "..")
                    parts.pop_back();
                else if (!absolute)
                    parts.push_back(part);
            }
            else
            {
                parts.push_back(part);
            }
            if (end == input.size())
                break;
            start = end + 1;
        }
        std::string result = absolute ? "/" : "";
        for (size_t i = 0; i < parts.size(); ++i)
        {
            if (i)
                result += '/';
            result += parts[i];
        }
        return result.empty() ? (absolute ? "/" : ".") : result;
    }

    std::string CanonicalDirectory(const std::string& input)
    {
        std::string path = input;
        if (path.empty())
        {
            char cwd[PATH_MAX] = {};
            if (getcwd(cwd, sizeof(cwd)))
                path = cwd;
        }
        else if (path[0] != '/')
        {
            char cwd[PATH_MAX] = {};
            if (getcwd(cwd, sizeof(cwd)))
                path = std::string(cwd) + "/" + path;
        }
        char resolved[PATH_MAX] = {};
        if (!path.empty() && realpath(path.c_str(), resolved))
            path = resolved;
        return NormalizePath(path);
    }

    bool IsDirectory(const std::string& path)
    {
        struct stat info = {};
        return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
    }

    bool IsRegularFile(const std::string& path)
    {
        struct stat info = {};
        return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
    }

    // Finds `relative` under `modDirectory`, first as an exact path and then
    // with case-insensitive component matching (Windows paths are not
    // case-sensitive, while Linux file systems are).
    bool FindModFile(const std::string& modDirectory,
                      const std::string& relative, std::string* out)
    {
        if (relative.empty())
            return false;
        const std::string exact = modDirectory + "/" + relative;
        if (IsRegularFile(exact))
        {
            if (out)
                *out = exact;
            return true;
        }

        std::string current = modDirectory;
        size_t start = 0;
        while (start < relative.size())
        {
            size_t end = relative.find('/', start);
            if (end == std::string::npos)
                end = relative.size();
            const std::string component = relative.substr(start, end - start);
            const bool last = end >= relative.size();
            if (component.empty())
            {
                start = end + 1;
                continue;
            }

            const std::string lowered = ToLower(component);
            DIR* const directory = opendir(current.c_str());
            if (!directory)
                return false;
            bool matched = false;
            while (struct dirent* const entry = readdir(directory))
            {
                if (ToLower(entry->d_name) != lowered)
                    continue;
                const std::string candidate = current + "/" + entry->d_name;
                if (last)
                {
                    if (IsRegularFile(candidate))
                    {
                        if (out)
                            *out = candidate;
                        closedir(directory);
                        return true;
                    }
                }
                else if (IsDirectory(candidate))
                {
                    current = candidate;
                    matched = true;
                    break;
                }
            }
            closedir(directory);
            if (last || !matched)
                return false;
            start = end + 1;
        }
        return false;
    }

    bool GameRelativePath(const std::string& hostPath, std::string* relative)
    {
        if (hostPath.empty() || g_GameDirectory.empty())
            return false;
        const std::string absolute = hostPath[0] == '/'
            ? NormalizePath(hostPath)
            : NormalizePath(g_GameDirectory + "/" + hostPath);
        const std::string prefix = g_GameDirectory + "/";
        if (absolute.compare(0, prefix.size(), prefix) != 0)
            return false;
        const std::string result = absolute.substr(prefix.size());
        if (result.empty())
            return false;
        if (relative)
            *relative = result;
        return true;
    }
}

bool CompatModsInit(const std::string& gameDirectory,
                     const std::string& modDirectory,
                     const std::vector<std::string>& modNames,
                     std::string* error)
{
    pthread_mutex_lock(&g_ModLock);
    g_GameDirectory = CanonicalDirectory(gameDirectory);
    g_ModDirectories.clear();
    g_LoggedOverrides.clear();
    g_ModsEnabled = false;

    if (g_GameDirectory.empty() || g_GameDirectory == "/")
    {
        pthread_mutex_unlock(&g_ModLock);
        if (error)
            *error = "cannot determine game directory for mods";
        return false;
    }

    std::string directory = modDirectory;
    if (directory.empty())
        directory = g_GameDirectory + "/mods";
    else if (directory[0] != '/')
        directory = g_GameDirectory + "/" + directory;
    directory = NormalizePath(directory);

    if (!modNames.empty())
    {
        for (const std::string& name : modNames)
        {
            if (name.empty())
            {
                pthread_mutex_unlock(&g_ModLock);
                if (error)
                    *error = "empty --mod name";
                return false;
            }
            const std::string path = name[0] == '/'
                ? NormalizePath(name)
                : NormalizePath(directory + "/" + name);
            if (!IsDirectory(path))
            {
                pthread_mutex_unlock(&g_ModLock);
                if (error)
                    *error = "mod not found: " + name + " (looked in " +
                             path + ")";
                return false;
            }
            g_ModDirectories.push_back(path);
        }
    }
    else if (IsDirectory(directory))
    {
        std::vector<std::string> names;
        DIR* const dir = opendir(directory.c_str());
        if (dir)
        {
            while (struct dirent* const entry = readdir(dir))
            {
                if (entry->d_name[0] == '.')
                    continue;
                const std::string path = directory + "/" + entry->d_name;
                if (IsDirectory(path))
                    names.push_back(entry->d_name);
            }
            closedir(dir);
        }
        std::sort(names.begin(), names.end());
        for (const std::string& name : names)
            g_ModDirectories.push_back(directory + "/" + name);
    }

    g_ModsEnabled = !g_ModDirectories.empty();
    if (g_ModsEnabled)
    {
        for (const std::string& path : g_ModDirectories)
        {
            std::fprintf(stderr, "mod: enabled %s\n", path.c_str());
        }
        std::fflush(stderr);
    }
    pthread_mutex_unlock(&g_ModLock);
    return true;
}

void CompatModsShutdown()
{
    pthread_mutex_lock(&g_ModLock);
    g_ModDirectories.clear();
    g_LoggedOverrides.clear();
    g_GameDirectory.clear();
    g_ModsEnabled = false;
    pthread_mutex_unlock(&g_ModLock);
}

bool CompatModsEnabled()
{
    pthread_mutex_lock(&g_ModLock);
    const bool enabled = g_ModsEnabled;
    pthread_mutex_unlock(&g_ModLock);
    return enabled;
}

std::vector<std::string> CompatModDirectories()
{
    pthread_mutex_lock(&g_ModLock);
    const std::vector<std::string> directories = g_ModDirectories;
    pthread_mutex_unlock(&g_ModLock);
    return directories;
}

std::string CompatModResolvePath(const std::string& hostPath)
{
    if (hostPath.empty())
        return hostPath;
    pthread_mutex_lock(&g_ModLock);
    if (!g_ModsEnabled || g_ModDirectories.empty() || g_GameDirectory.empty())
    {
        pthread_mutex_unlock(&g_ModLock);
        return hostPath;
    }

    std::string relative;
    if (!GameRelativePath(hostPath, &relative))
    {
        // Nothing under the game directory (or an unrelated absolute path).
        pthread_mutex_unlock(&g_ModLock);
        return hostPath;
    }

    for (auto it = g_ModDirectories.rbegin();
         it != g_ModDirectories.rend(); ++it)
    {
        std::string candidate;
        if (FindModFile(*it, relative, &candidate))
        {
            if (g_LoggedOverrides.insert(candidate).second)
            {
                std::fprintf(stderr, "mod: override %s -> %s\n",
                             relative.c_str(), candidate.c_str());
                std::fflush(stderr);
            }
            pthread_mutex_unlock(&g_ModLock);
            return candidate;
        }
    }
    pthread_mutex_unlock(&g_ModLock);
    return hostPath;
}
