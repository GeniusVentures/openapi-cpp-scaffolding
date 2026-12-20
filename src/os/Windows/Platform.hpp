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
// WinSock v1 must never leak from the platform header: consumers that
// later include Boost.Asio hit `#error: WinSock.h has already been
// included` on MSVC (asio/socket_types.hpp) unless windows.h is asked
// to stay lean. Asio brings winsock2.h itself when it needs sockets.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// The private-at-create DACL construction below uses the advapi32
// security APIs (OpenProcessToken/GetTokenInformation/InitializeAcl/
// AddAccessAllowedAce/InitializeSecurityDescriptor/
// SetSecurityDescriptorDacl). This header delivers that dependency to
// every consumer, so it also names the library — no CMake changes ride
// along with a platform header.
#pragma comment(lib, "advapi32.lib")

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <stdlib.h>
#include <sys/stat.h>

// GetNamedSecurityInfoA (the DACL query in IsFileUserOnly below) is
// declared here; with WIN32_LEAN_AND_MEAN it is not pulled in transitively.
#include <aclapi.h>

namespace genius::os
{

// -- DllHandle type (Windows) --
using DllHandle = HMODULE;

// -- Shared library loading (Windows) --
inline DllHandle LoadDll(const char* path)
{
    return LoadLibraryA(path);
}

inline void UnloadDll(DllHandle handle)
{
    FreeLibrary(handle);
}

inline void* GetSymbol(DllHandle handle, const char* name)
{
    return reinterpret_cast<void*>(GetProcAddress(handle, name));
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

///
/// Set an environment variable for the current process (P-05/P-12b: C++ has
/// no standard set/unset, and CRT conditionals are forbidden in source —
/// the platform header is the sanctioned seam). Windows CRT equivalent of
/// POSIX setenv.
/// @param  name   Variable name
/// @param  value  Value to set
/// @return true on success
///
inline bool SetEnvVar(const char* name, const char* value)
{
    return _putenv_s(name, value) == 0;
}

///
/// Remove an environment variable from the current process. Consumption sites
/// call this after reading a secret so no child process can inherit it.
/// Windows CRT-documented removal form: an empty value deletes the entry.
/// @param  name  Variable name
/// @return true on success
///
inline bool ClearEnvVar(const char* name)
{
    std::string removal = std::string(name) + "=";
    return _putenv(removal.c_str()) == 0;
}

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
/// Largest single WriteFile chunk — WriteFile takes a DWORD length, so an
/// arbitrarily large payload is written in bounded pieces.
///
constexpr size_t kMaxWriteChunk = 0x40000000;

///
/// Write a file that is PRIVATE FROM THE MOMENT IT EXISTS and publish it
/// IF-ABSENT (A-10/WR-12, P-08/B-H). The A-10 defect was
/// write-then-restrict: the old path created a key file other accounts
/// could read and restricted it only afterwards, leaving an exposure
/// window. This function has no such window: the contents are written to
/// a UNIQUE private temp sibling (never the final pathname) created by
/// CreateFileA with an EXPLICIT user-only DACL — InitializeSecurityDescriptor
/// + InitializeAcl + AddAccessAllowedAce for the current user's SID only;
/// the traps are a NULL DACL (grants EVERYONE) and a null
/// security-descriptor pointer (token-default, typically inherited
/// permissive ACEs) — neither is used. The temp is fully written and
/// flushed with FlushFileBuffers, then published via
/// MoveFileEx(tempPath, finalPath, MOVEFILE_WRITE_THROUGH) WITHOUT
/// MOVEFILE_REPLACE_EXISTING — the publish-if-absent semantic: MoveFileEx
/// without REPLACE fails when the destination exists, so the winner's
/// complete key is never clobbered, and the final path is never CreateFile-d
/// first (that would publish an empty file). A loser of the race returns
/// Exists and must re-read the winner's COMPLETE key.
///
/// RECORDED VERIFICATION LIMIT (P-08/B-H): the effective access of the
/// user-only DACL is untestable on the POSIX dev machines — the Windows
/// CI lane is the proof. The POSIX implementations are what the dev suite
/// exercises.
///
/// @param  path      Final destination path (never exists partial or empty)
/// @param  contents  Full file contents
/// @return Created, Exists, or Failed
///
inline PrivateFileResult WritePrivateFile(const std::string& path, const std::string& contents)
{
    // Unique temp sibling: the pid alone can collide after pid reuse, so a
    // process-local counter disambiguates same-process contenders.
    static std::atomic<unsigned long> tempCounter{0};
    const std::string tempPath = path + ".tmp-" + std::to_string(GetCurrentProcessId())
        + "-" + std::to_string(tempCounter.fetch_add(1UL));

    // Explicit user-only DACL (P-08 traps: never a NULL DACL, never a null
    // descriptor pointer) — grant full access to the current user's SID.
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        return PrivateFileResult::Failed;
    }
    DWORD userSize = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &userSize);
    if (userSize == 0)
    {
        CloseHandle(token);
        return PrivateFileResult::Failed;
    }
    std::vector<unsigned char> userBuffer(userSize, 0);
    if (!GetTokenInformation(token, TokenUser, userBuffer.data(), userSize, &userSize))
    {
        CloseHandle(token);
        return PrivateFileResult::Failed;
    }
    auto* tokenUser = reinterpret_cast<TOKEN_USER*>(userBuffer.data());
    if (!IsValidSid(tokenUser->User.Sid))
    {
        CloseHandle(token);
        return PrivateFileResult::Failed;
    }

    // One ACCESS_ALLOWED_ACE carrying the user's SID: the ACE's SidStart
    // placeholder overlaps the trailing DWORD, so the size subtracts it.
    const DWORD aclSize = sizeof(ACL)
        + sizeof(ACCESS_ALLOWED_ACE)
        - sizeof(DWORD)
        + GetLengthSid(tokenUser->User.Sid);
    std::vector<unsigned char> aclBuffer(aclSize, 0);
    auto* acl = reinterpret_cast<ACL*>(aclBuffer.data());
    SECURITY_DESCRIPTOR sd;
    if (!InitializeAcl(acl, aclSize, ACL_REVISION)
        || !AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, tokenUser->User.Sid)
        || !InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)
        || !SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE))
    {
        CloseHandle(token);
        return PrivateFileResult::Failed;
    }

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;

    // CREATE_NEW: the temp must not exist — the explicit DACL makes it
    // user-only from the moment it exists.
    const HANDLE file = CreateFileA(tempPath.c_str(), GENERIC_WRITE, 0, &sa,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    CloseHandle(token);
    if (file == INVALID_HANDLE_VALUE)
    {
        if (GetLastError() == ERROR_FILE_EXISTS)
        {
            // Stale temp from a crashed contender with a reused pid —
            // clear it so the next attempt starts clean, then fail.
            DeleteFileA(tempPath.c_str());
        }
        return PrivateFileResult::Failed;
    }

    size_t written = 0;
    while (written < contents.size())
    {
        const size_t remaining = contents.size() - written;
        const size_t piece = (remaining < kMaxWriteChunk) ? remaining : kMaxWriteChunk;
        DWORD wrote = 0;
        if (!WriteFile(file, contents.data() + written, static_cast<DWORD>(piece),
                       &wrote, nullptr)
            || wrote == 0)
        {
            CloseHandle(file);
            DeleteFileA(tempPath.c_str());
            return PrivateFileResult::Failed;
        }
        written += wrote;
    }

    // Durability before publication: the final pathname may only ever
    // appear with complete, on-disk contents.
    if (!FlushFileBuffers(file))
    {
        CloseHandle(file);
        DeleteFileA(tempPath.c_str());
        return PrivateFileResult::Failed;
    }
    if (!CloseHandle(file))
    {
        DeleteFileA(tempPath.c_str());
        return PrivateFileResult::Failed;
    }

    // Publish-if-absent: MoveFileEx WITHOUT MOVEFILE_REPLACE_EXISTING
    // fails when the destination exists — never REPLACE (clobbers the
    // winner's complete key), never CreateFile the final path first
    // (publishes an empty file). MOVEFILE_WRITE_THROUGH makes the rename
    // durable before it returns.
    if (!MoveFileExA(tempPath.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
    {
        const DWORD publishError = GetLastError();
        DeleteFileA(tempPath.c_str());
        if (publishError == ERROR_ALREADY_EXISTS || publishError == ERROR_FILE_EXISTS)
        {
            return PrivateFileResult::Exists;
        }
        return PrivateFileResult::Failed;
    }
    return PrivateFileResult::Created;
}

///
/// Report whether an existing file is reachable ONLY by the current user —
/// the user-only rule WritePrivateFile keeps and the JWT secret loader
/// fails closed on. Windows has no POSIX mode bits: the CRT's stat()
/// synthesizes 0666 for every writable file regardless of ACEs (an
/// observable trap — the mode-bit check that works on POSIX rejects every
/// DACL-private file here), so the rule is proven on the ACTUAL
/// authorization surface, the file's DACL. User-only means: a DACL is
/// present, and every ACE is an allow-ACE naming the current user's SID
/// alone — a NULL DACL (grants everyone), a missing DACL, or any ACE
/// naming another principal (Everyone, Administrators, ...) fails. A file
/// that cannot be inspected is NOT user-only — callers fail closed.
///
/// @param  path  File to inspect
/// @return true only when the DACL grants access to the current user alone
///
inline bool IsFileUserOnly(const std::string& path)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        return false;
    }
    DWORD userSize = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &userSize);
    if (userSize == 0)
    {
        CloseHandle(token);
        return false;
    }
    std::vector<unsigned char> userBuffer(userSize, 0);
    if (!GetTokenInformation(token, TokenUser, userBuffer.data(), userSize, &userSize))
    {
        CloseHandle(token);
        return false;
    }
    auto* tokenUser = reinterpret_cast<TOKEN_USER*>(userBuffer.data());
    if (!IsValidSid(tokenUser->User.Sid))
    {
        CloseHandle(token);
        return false;
    }

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PACL dacl = nullptr;
    const DWORD queryResult = GetNamedSecurityInfoA(path.c_str(), SE_FILE_OBJECT,
                                                     DACL_SECURITY_INFORMATION, nullptr,
                                                     nullptr, &dacl, nullptr, &descriptor);
    if (queryResult != ERROR_SUCCESS || dacl == nullptr)
    {
        // No DACL (or the query failed): access is not restricted to the
        // user — not user-only.
        if (descriptor != nullptr)
        {
            LocalFree(descriptor);
        }
        CloseHandle(token);
        return false;
    }

    bool userOnly = true;
    for (DWORD i = 0; i < dacl->AceCount; ++i)
    {
        void* ace = nullptr;
        if (!GetAce(dacl, i, &ace))
        {
            userOnly = false;
            break;
        }
        const auto* header = static_cast<const ACE_HEADER*>(ace);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
        {
            userOnly = false;
            break;
        }
        const auto* allowed = static_cast<const ACCESS_ALLOWED_ACE*>(ace);
        const PSID aceSid = reinterpret_cast<PSID>(
            const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(allowed))
            + offsetof(ACCESS_ALLOWED_ACE, SidStart));
        if (!EqualSid(aceSid, tokenUser->User.Sid))
        {
            userOnly = false;
            break;
        }
    }
    LocalFree(descriptor);
    CloseHandle(token);
    return userOnly;
}

} // namespace genius::os

#endif // GENIUS_OS_PLATFORM_HPP
