/**
 * @file       Platform.hpp
 * @brief      iOS platform abstractions (POSIX subset)
 * @date       2026-06-21
 */
#ifndef GENIUS_OS_PLATFORM_HPP
#define GENIUS_OS_PLATFORM_HPP

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <string>

#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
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
    static constexpr const char* kDylibExtension = ".dylib";
    const auto len = filename.size();
    const auto extLen = std::char_traits<char>::length(kDylibExtension);
    return (len > extLen && filename.compare(len - extLen, extLen, kDylibExtension) == 0);
}

// -- Executable path (iOS: dyld fallback to current dir) --
inline std::string GetExecutableDir()
{
    char buf[PATH_MAX];
    uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0)
    {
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

///
/// Owner read/write only — the mode a WritePrivateFile publication keeps.
///
constexpr mode_t kPrivateFileMode = 0600;

///
/// Outcome of a private-at-create file publication (P-08/B-H).
///
enum class PrivateFileResult
{
    Created,  ///< this caller published the file at path
    Exists,   ///< another writer won the race; path exists with complete contents
    Failed    ///< I/O failure; the final path is untouched — fail closed
};

///
/// Write a file that is PRIVATE FROM THE MOMENT IT EXISTS and publish it
/// IF-ABSENT (A-10/WR-12, P-08/B-H). The A-10 defect was write-then-chmod:
/// the old path created a world-readable key file and restricted it only
/// AFTER close, leaving a window where any local account could read the
/// signing secret. This function has no such window: the contents are
/// written to a UNIQUE private temp sibling (never the final pathname),
/// flushed with fsync, then published with an atomic operation that FAILS
/// when the final path already exists — link() returns EEXIST for an
/// existing destination (the portable publish-if-absent equivalent of
/// renameat2(..., RENAME_NOREPLACE) where the SDK provides it), so the
/// final pathname only ever appears with complete contents and a racing
/// reader can never observe a partial or empty file. The published file
/// keeps the temp's 0600 mode. A loser of the race returns Exists and must
/// re-read the winner's COMPLETE key; it never rewrites the destination.
/// @param  path      Final destination path (never exists partial or empty)
/// @param  contents  Full file contents
/// @return Created, Exists, or Failed
///
inline PrivateFileResult WritePrivateFile(const std::string& path, const std::string& contents)
{
    // Unique temp sibling: the pid alone can collide after pid reuse, so a
    // process-local counter disambiguates same-process contenders.
    static std::atomic<unsigned long> tempCounter{0};
    const std::string tempPath = path + ".tmp-" + std::to_string(::getpid())
        + "-" + std::to_string(tempCounter.fetch_add(1UL));

    const int fd = ::open(tempPath.c_str(), O_CREAT | O_EXCL | O_WRONLY, kPrivateFileMode);
    if (fd < 0)
    {
        if (errno == EEXIST)
        {
            // Stale temp from a crashed contender with a reused pid —
            // clear it so the next attempt starts clean, then fail.
            ::unlink(tempPath.c_str());
        }
        return PrivateFileResult::Failed;
    }

    size_t written = 0;
    while (written < contents.size())
    {
        const ssize_t n = ::write(fd, contents.data() + written, contents.size() - written);
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            ::close(fd);
            ::unlink(tempPath.c_str());
            return PrivateFileResult::Failed;
        }
        written += static_cast<size_t>(n);
    }

    // Durability before publication: the final pathname may only ever
    // appear with complete, on-disk contents.
    if (::fsync(fd) != 0)
    {
        ::close(fd);
        ::unlink(tempPath.c_str());
        return PrivateFileResult::Failed;
    }
    if (::close(fd) != 0)
    {
        ::unlink(tempPath.c_str());
        return PrivateFileResult::Failed;
    }

    // Publish-if-absent: link() is atomic and fails EEXIST when the final
    // path exists — never rename over a destination, never open the final
    // path for writing.
    if (::link(tempPath.c_str(), path.c_str()) != 0)
    {
        const int linkErrno = errno;
        ::unlink(tempPath.c_str());
        if (linkErrno == EEXIST)
        {
            return PrivateFileResult::Exists;
        }
        return PrivateFileResult::Failed;
    }
    ::unlink(tempPath.c_str());
    return PrivateFileResult::Created;
}

/// Mode bits any group/other access sets — the user-only rule's mask.
///
constexpr mode_t kNonOwnerAccessBits = 0077;

///
/// Report whether an existing file is reachable ONLY by its owner — the
/// user-only rule WritePrivateFile keeps and the JWT secret loader fails
/// closed on. POSIX reads the real access-mode bits: any group/other bit
/// means another local account can reach the file. A file that cannot be
/// inspected is NOT user-only — callers fail closed.
///
/// @param  path  File to inspect
/// @return true only when no non-owner access bit is set
///
inline bool IsFileUserOnly(const std::string& path)
{
    struct stat s;
    if (::stat(path.c_str(), &s) != 0)
    {
        return false;
    }
    return (s.st_mode & kNonOwnerAccessBits) == 0;
}

} // namespace genius::os

#endif // GENIUS_OS_PLATFORM_HPP
