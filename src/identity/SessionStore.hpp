/**
 * @file       SessionStore.hpp
 * @brief      THE serialized session-mutation mechanism for the identity domain (D-02/D-15)
 * @date       2026-12-04
 * @author     Kenneth L. Hurley
 *
 * One owning module for every write under identity/refresh_tokens/: login
 * replace, refresh rotate, logout revoke and administrative revoke all
 * route through this class, and NOTHING else writes that prefix (D-02).
 */

#ifndef SESSIONSTORE_HPP
#define SESSIONSTORE_HPP

#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "storage/IStorageEngine.hpp"

///
/// Outcome of a session mutation (D-02): the caller never has to guess
/// whether a failure mutated state — NoMatch and StorageError guarantee the
/// session was left exactly as it was.
///
enum class SessionMutationResult
{
    Success,      ///< The mutation committed
    NoMatch,      ///< Precondition failed (superseded/absent/legacy record, or a deleted/disabled account) — nothing was written or deleted
    StorageError  ///< A storage read or write failed — never reported as success; the session state is untouched
};

///
/// The only user status that may hold or mint a session (A-04): the auth
/// boundaries gate on it before any mutation, and the serialized login
/// commit revalidates it inside the mutex (P-11). One home for the literal —
/// identity_auth_handlers.cpp consumes this constant.
///
inline constexpr char kUserStatusActive[] = "active";

///
/// The other UserStatus values of the identity contract. An administrator
/// sets them through the user create and update routes; none of them may
/// hold or mint a session, which the auth boundaries read as "not active".
///
inline constexpr char kUserStatusInvited[] = "invited";
inline constexpr char kUserStatusDisabled[] = "disabled";
inline constexpr char kUserStatusLocked[] = "locked";

///
/// The ONE mutex-guarded session-mutation mechanism in the identity domain
/// (D-02). The stored record at identity/refresh_tokens/<userId> —
/// {session_id, refresh_digest, updated_at}, a SHA-256 digest, never the
/// plaintext credential (A-08/WR-10) — is THE session record: every session
/// transition (login replace, refresh rotate, logout revoke, admin revoke)
/// executes here, taking the mutex and re-reading the record through the
/// engine's TryGet before any conditional act (lock-then-refetch-then-
/// conditionally-mutate, the commerce mutex discipline).
///
/// The io_context is single-threaded today; the mutex makes the
/// single-writer invariant mechanical, testable, and immune to future
/// thread-pool changes. Reads distinguish absence from failure through
/// plan 02's ReadResult TryGet (P-03): a failed read is a StorageError,
/// never treated as absence.
///
class SessionStore
{
public:
    ///
    /// Construct the mechanism on a storage engine. ONE instance per engine;
    /// identity_auth_handlers.cpp holds it as a file-scope static
    /// re-initialized on the registered engine at plugin init.
    /// @param storage  The engine owning the identity keys (must outlive this object)
    ///
    explicit SessionStore(IStorageEngine& storage) noexcept
        : m_storage(storage)
    {
    }

    ///
    /// Login session replace — latest-login-wins (D-15 req 3).
    /// The account precondition is revalidated INSIDE the serialized commit
    /// (P-11): a user row that is absent, corrupt, or not active denies the
    /// login (NoMatch — no session is written for a deleted/disabled
    /// account), closing the check-then-act window the handler's credential
    /// check opens.
    /// @param userId  Owner of the session (record key + account to recheck)
    /// @param record  The session record {session_id, refresh_digest, updated_at}
    /// @return Success, NoMatch (account deleted/disabled at commit), or StorageError
    ///
    SessionMutationResult ReplaceSession(const std::string& userId, const nlohmann::json& record);

    ///
    /// Single-use refresh rotation conditional on the PRESENTED digest (A-13).
    /// Under the mutex the stored record is re-read: a read failure is a
    /// StorageError (P-03), absence/corrupt/legacy-plaintext/digest-mismatch
    /// are NoMatch (reject-on-read — the previous digest survives every
    /// failure, so the client is never stranded). On match the PRE-MINTED
    /// candidate record — carrying the candidate credential's digest and the
    /// PRESERVED session_id (P-04) — is written in the same critical section,
    /// which is what makes rotation single-use: the record only ever changes
    /// under the lock after the digest match, and only to the digest of the
    /// pair the handler will return.
    /// @param userId           Owner of the session (record key)
    /// @param presentedDigest  Sha256Hex of the presented refresh credential
    /// @param replacement      Candidate record to install (candidate digest + preserved session_id)
    /// @return Success, NoMatch (absent/superseded/legacy/mismatch), or StorageError
    ///
    SessionMutationResult RotateIfDigestMatches(const std::string& userId,
                                                const std::string& presentedDigest,
                                                const nlohmann::json& replacement);

    ///
    /// Logout revoke conditional on the session id (D-02): a superseded
    /// session can never delete or restore its successor — the Delete only
    /// happens when the record's session_id matches the caller's sid, under
    /// the mutex. A genuinely absent record is idempotent Success (never
    /// even calls Delete); a failed read is StorageError — logout never
    /// reports success on a failed read, because the session may still be
    /// live (P-03); a failed Delete is StorageError — never "revoked"
    /// (the D-02 correction of the ignore-the-bool logout instruction).
    /// @param userId  Owner of the session (record key)
    /// @param sid     The caller's session id (the token's sid claim)
    /// @return Success, NoMatch (empty args, corrupt record, or superseded — no mutation), or StorageError
    ///
    SessionMutationResult RevokeIfSessionMatches(const std::string& userId, const std::string& sid);

    ///
    /// Administrative revocation in the caller's batch (D-15c): appends the
    /// session key to the same WriteBatch that deletes the user row and
    /// email index, so the admin action kills the session atomically with
    /// the account. The WriteBatch bool is honored (StorageError on false).
    /// @param userId   Owner of the session (session-key derivation)
    /// @param puts     The caller's batch puts (the user-row deletion carries none)
    /// @param deletes  The caller's batch deletes (user row + email index)
    /// @return Success or StorageError
    ///
    SessionMutationResult RevokeWithUser(const std::string& userId,
                                         const std::vector<std::pair<std::string, std::string>>& puts,
                                         const std::vector<std::string>& deletes);

private:
    SessionStore(const SessionStore&) = delete;
    SessionStore& operator=(const SessionStore&) = delete;

    IStorageEngine& m_storage;  ///< Engine owning the identity keys
    std::mutex      m_mutex;    ///< THE serialization point — every mutation passes through it (D-02)
};

#endif // SESSIONSTORE_HPP
