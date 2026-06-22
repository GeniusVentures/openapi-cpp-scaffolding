/**
 * @file       Platform.hpp
 * @brief      Windows platform abstractions
 * @date       2026-06-21
 */
#ifndef GENIUS_OS_PLATFORM_HPP
#define GENIUS_OS_PLATFORM_HPP

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <sys/stat.h>

namespace genius::os
{

// -- DllHandle type (normalized to void* on all platforms for ABI consistency) --
using DllHandle = void*;

// -- Shared library loading (Windows) --
inline DllHandle LoadDll(const char* path)
{
    return static_cast<DllHandle>(LoadLibraryA(path));
}

inline bool UnloadDll(DllHandle handle)
{
    return FreeLibrary(static_cast<HMODULE>(handle)) != 0;
}

inline void* GetSymbol(DllHandle handle, const char* name)
{
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
}

inline bool IsSharedLibrary(const std::string& filename)
{
    static constexpr const char* kDllExtension = ".dll";
    const auto len = filename.size();
    const auto extLen = std::char_traits<char>::length(kDllExtension);
    return (len > extLen && filename.compare(len - extLen, extLen, kDllExtension) == 0);
}

// -- Executable path --
inline std::string GetExecutableDir()
{
    char buf[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len > 0)
    {
        std::string path(buf, len);
        auto pos = path.rfind('\\');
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

} // namespace genius::os

#endif // GENIUS_OS_PLATFORM_HPP
