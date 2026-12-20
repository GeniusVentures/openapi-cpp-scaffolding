/**
 * @file       SessionStore.cpp
 * @brief      Serialized session-mutation mechanism for the identity domain (D-02/D-15)
 * @date       2026-12-04
 * @author     Kenneth L. Hurley
 *
 * Every write to identity/refresh_tokens/* executes here, under one mutex,
 * re-reading through the engine's TryGet before any conditional act. Storage
 * failure is never reported as success (D-02); absence is never mistaken for
 * a read failure and vice versa (P-03).
 */

#include "identity/SessionStore.hpp"

#include <optional>
#include <utility>

#include <openssl/crypto.h>

#include "nlohmann/json.hpp"
#include "storage/KeyBuilder.hpp"

using json = nlohmann::json;

///
/// Build the session-record key for a user. The ONE key this mechanism owns;
/// callers outside SessionStore never construct it.
/// @param userId  Owner of the session
/// @return The key, or nullopt when the id cannot form a valid key
///
static std::optional<std::string> SessionRecordKey(const std::string& userId) noexcept
{
    auto key = KeyBuilder::Build("identity", "refresh_tokens", userId);
    if (!key.has_value())
    {
        return std::nullopt;
    }
    return key.value();
}

SessionMutationResult SessionStore::ReplaceSession(const std::string& userId, const json& record)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    // P-11: the account precondition is revalidated INSIDE the serialized
    // commit — an admin delete interleaving between the handler's credential
    // check and this Put cannot strand a session for a deleted user.
    auto userKey = KeyBuilder::Build("identity", "users", userId);
    if (!userKey.has_value())
    {
        return SessionMutationResult::StorageError;
    }
    std::string userStr;
    const ReadResult userProbe = m_storage.TryGet(userKey.value(), userStr);
    if (userProbe == ReadResult::Error)
    {
        return SessionMutationResult::StorageError;
    }
    if (userProbe == ReadResult::NotFound)
    {
        return SessionMutationResult::NoMatch;
    }
    json user;
    try
    {
        user = json::parse(userStr);
    }
    catch (const json::exception&)
    {
        // A corrupt account row cannot prove the precondition — fail closed.
        return SessionMutationResult::NoMatch;
    }
    if (!user.contains("status") || !user.at("status").is_string() ||
        user.at("status").get<std::string>() != kUserStatusActive)
    {
        return SessionMutationResult::NoMatch;
    }

    const std::optional<std::string> key = SessionRecordKey(userId);
    if (!key.has_value())
    {
        return SessionMutationResult::StorageError;
    }
    if (!m_storage.Put(key.value(), record.dump()))
    {
        return SessionMutationResult::StorageError;
    }
    return SessionMutationResult::Success;
}

SessionMutationResult SessionStore::RotateIfDigestMatches(const std::string& userId,
                                                          const std::string& presentedDigest,
                                                          const json&        replacement)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    const std::optional<std::string> key = SessionRecordKey(userId);
    if (!key.has_value())
    {
        return SessionMutationResult::StorageError;
    }
    std::string recordStr;
    const ReadResult probe = m_storage.TryGet(key.value(), recordStr);
    if (probe == ReadResult::Error)
    {
        // P-03: a read failure is never absence — the previous digest stays.
        return SessionMutationResult::StorageError;
    }
    if (probe == ReadResult::NotFound)
    {
        return SessionMutationResult::NoMatch;
    }
    json record;
    try
    {
        record = json::parse(recordStr);
    }
    catch (const json::exception&)
    {
        // Corrupt record — fail closed, never crash the refresh path (A-17).
        return SessionMutationResult::NoMatch;
    }
    if (!record.contains("refresh_digest") || !record.at("refresh_digest").is_string())
    {
        // Legacy plaintext record carries no digest — reject-on-read is
        // revocation (A-08): the credential must be re-minted by a login.
        return SessionMutationResult::NoMatch;
    }
    const std::string stored = record.at("refresh_digest").get<std::string>();

    // Constant-time compare, length-checked first: equal sizes, then
    // CRYPTO_memcmp over the shared length. A mismatch means the presented
    // credential was superseded (rotated or a newer login) — NoMatch leaves
    // the stored digest exactly as it was.
    if (presentedDigest.empty() || stored.size() != presentedDigest.size() ||
        CRYPTO_memcmp(stored.data(), presentedDigest.data(), presentedDigest.size()) != 0)
    {
        return SessionMutationResult::NoMatch;
    }

    // Single-use is an invariant of this mutation: the record is only
    // rewritten here, under the lock, after the digest match — and only with
    // the candidate digest the handler minted BEFORE calling (P-04), so the
    // persisted digest always matches the credential the client holds.
    if (!m_storage.Put(key.value(), replacement.dump()))
    {
        return SessionMutationResult::StorageError;
    }
    return SessionMutationResult::Success;
}

SessionMutationResult SessionStore::RevokeIfSessionMatches(const std::string& userId, const std::string& sid)
{
    if (userId.empty() || sid.empty())
    {
        return SessionMutationResult::NoMatch;
    }

    std::lock_guard<std::mutex> lock(m_mutex);

    const std::optional<std::string> key = SessionRecordKey(userId);
    if (!key.has_value())
    {
        return SessionMutationResult::StorageError;
    }
    std::string recordStr;
    const ReadResult probe = m_storage.TryGet(key.value(), recordStr);
    if (probe == ReadResult::Error)
    {
        // Logout never reports success on a failed read — the session may
        // still be live (P-03).
        return SessionMutationResult::StorageError;
    }
    if (probe == ReadResult::NotFound)
    {
        // Idempotent: genuinely absent — no Delete call at all.
        return SessionMutationResult::Success;
    }
    json record;
    try
    {
        record = json::parse(recordStr);
    }
    catch (const json::exception&)
    {
        // Corrupt record — fail closed, no mutation.
        return SessionMutationResult::NoMatch;
    }
    if (!record.contains("session_id") || !record.at("session_id").is_string() ||
        record.at("session_id").get<std::string>() != sid)
    {
        // Superseded: NO deletion — the successor's session survives a stale
        // logout (D-02, GC-04 class).
        return SessionMutationResult::NoMatch;
    }

    if (!m_storage.Delete(key.value()))
    {
        // A failed Delete is an error, never "revoked" — the D-02
        // correction of the ignore-the-bool logout instruction.
        return SessionMutationResult::StorageError;
    }
    return SessionMutationResult::Success;
}

SessionMutationResult SessionStore::RevokeWithUser(const std::string& userId,
                                                  const std::vector<std::pair<std::string, std::string>>& puts,
                                                  const std::vector<std::string>& deletes)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    const std::optional<std::string> sessionKey = SessionRecordKey(userId);
    if (!sessionKey.has_value())
    {
        return SessionMutationResult::StorageError;
    }

    // D-15c: the session key joins the SAME batch that deletes the user row
    // and the email index — the admin action kills the session atomically
    // with the account. Deleting an absent session key is not an error
    // (RocksDB Delete-absent-is-OK), so this stays idempotent for users who
    // never held a session.
    std::vector<std::string> batchDeletes = deletes;
    batchDeletes.push_back(sessionKey.value());

    if (!m_storage.WriteBatch(puts, batchDeletes))
    {
        return SessionMutationResult::StorageError;
    }
    return SessionMutationResult::Success;
}
