/**
 * @file       Platform.hpp
 * @brief      Android platform abstractions (POSIX subset)
 * @date       2026-06-21
 */
#ifndef GENIUS_OS_PLATFORM_HPP
#define GENIUS_OS_PLATFORM_HPP

#include <cstdint>
#include <string>

#include <dlfcn.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace genius::os
{

// -- DllHandle type (POSIX) --
using DllHandle = void*;

// -- Shared library loading (POSIX) --
inline DllHandle LoadDll(const char* path)
{
    return dlopen(path, RTLD_NOW | RTLD_GLOBAL);
}

inline void UnloadDll(DllHandle handle)
{
    dlclose(handle);
}

inline void* GetSymbol(DllHandle handle, const char* name)
{
    return dlsym(handle, name);
}

inline bool IsSharedLibrary(const std::string& filename)
{
    static constexpr const char* kDylibExtension = ".so";
    const auto len = filename.size();
    const auto extLen = std::char_traits<char>::length(kDylibExtension);
    return (len > extLen && filename.compare(len - extLen, extLen, kDylibExtension) == 0);
}

// -- Executable path (Android: /proc/self/exe) --
inline std::string GetExecutableDir()
{
    char buf[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len != -1)
    {
        buf[len] = '\0';
        std::string path(buf);
        auto pos = path.rfind('/');
        if (pos != std::string::npos)
        {
            return path.substr(0, pos);
        }
    }
    return ".";
}

// -- Path existence --
inline bool PathExists(const std::string& path)
{
    struct stat s;
    return stat(path.c_str(), &s) == 0;
}

///
/// Set an environment variable for the current process (P-05/P-12b: C++ has
/// no standard set/unset, and CRT conditionals are forbidden in source —
/// the platform header is the sanctioned seam).
/// @param  name   Variable name
/// @param  value  Value to set
/// @return true on success
///
inline bool SetEnvVar(const char* name, const char* value)
{
    return setenv(name, value, 1) == 0;
}

///
/// Remove an environment variable from the current process. Consumption sites
/// call this after reading a secret so no child process can inherit it.
/// @param  name  Variable name
/// @return true on success
///
inline bool ClearEnvVar(const char* name)
{
    return unsetenv(name) == 0;
}

} // namespace genius::os

#endif // GENIUS_OS_PLATFORM_HPP
