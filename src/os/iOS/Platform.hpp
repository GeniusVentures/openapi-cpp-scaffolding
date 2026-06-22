/**
 * @file       Platform.hpp
 * @brief      iOS platform abstractions (POSIX subset)
 * @date       2026-06-21
 */
#ifndef GENIUS_OS_PLATFORM_HPP
#define GENIUS_OS_PLATFORM_HPP

#include <cstdint>
#include <cstring>
#include <string>

#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <sys/stat.h>

namespace genius::os
{

// -- DllHandle type (POSIX) --
using DllHandle = void*;

// -- Shared library loading (POSIX) --
inline DllHandle LoadDll(const char* path)
{
    return dlopen(path, RTLD_NOW | RTLD_GLOBAL);
}

inline bool UnloadDll(DllHandle handle)
{
    return dlclose(handle) == 0;
}

inline void* GetSymbol(DllHandle handle, const char* name)
{
    return dlsym(handle, name);
}

inline bool IsSharedLibrary(const std::string& filename)
{
    static constexpr const char* kDylibExtension = ".dylib";
    const auto len = filename.size();
    const auto extLen = std::char_traits<char>::length(kDylibExtension);
    return (len > extLen && filename.compare(len - extLen, extLen, kDylibExtension) == 0);
}

// -- Executable path (iOS: dyld two-pass to avoid PATH_MAX truncation) --
inline std::string GetExecutableDir()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);          // query required length
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) == 0)
    {
        buf.resize(std::strlen(buf.c_str()));      // strip trailing NULs
        const auto pos = buf.rfind('/');
        if (pos != std::string::npos)
        {
            return buf.substr(0, pos);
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

} // namespace genius::os

#endif // GENIUS_OS_PLATFORM_HPP
