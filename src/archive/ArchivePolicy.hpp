/**
 * @file       ArchivePolicy.hpp
 * @brief      The one archive-exclusion policy owner (A-08) + the enqueue seam
 * @date       2026-12-04
 *
 * Header-only so the change-callback enqueue site and the tests reach the
 * same policy without linking the archive plugin (P-14/B-K).
 */
#ifndef ARCHIVE_POLICY_HPP
#define ARCHIVE_POLICY_HPP

#include <string>

///
/// A-08 defense-in-depth (archive half): which storage records may leave
/// storage is an EXPLICIT policy owned here — session records
/// (identity/refresh_tokens/*) stay local even though 23.2-03 made the
/// stored record digest-only, and the exact keys archive/config and
/// tunnel/config stay local because they hold the archive's own S3
/// credentials and the Cloudflare tokens (G2-CR-01). The predicate is
/// applied at ENQUEUE (before
/// the upload queue), never inside RocksDBEngine::FireChangeCallbacks:
/// the engine-level change callback is D-15 requirement-6 event
/// infrastructure (revocation events ride it) and stays untouched.
///
/// @param  key  Storage key of the changed record
/// @return true when the record must NOT be archived
///
inline bool ShouldExcludeFromArchive(const std::string& key)
{
    static constexpr char kSessionRecordPrefix[] = "identity/refresh_tokens/";

    // Exact-match credential config keys (G2-CR-01): archive/config holds
    // the archive bucket's own S3 access/secret keys; tunnel/config holds
    // the Cloudflare tunnel/api tokens. Exact keys, NOT prefixes.
    static constexpr const char* kCredentialConfigKeys[] = {
        "archive/config",
        "tunnel/config"
    };

    if (key.rfind(kSessionRecordPrefix, 0) == 0)
    {
        return true;
    }
    for (const char* const credentialKey : kCredentialConfigKeys)
    {
        if (key == credentialKey)
        {
            return true;
        }
    }
    return false;
}

///
/// The enqueue seam's sink contract. The archive plugin adapts its
/// StreamingWorker to this interface (thin adapter — production wiring);
/// tests pass a recording fake, so the seam is exercisable without the
/// archive plugin.
///
class ArchiveEnqueueSink
{
public:
    virtual ~ArchiveEnqueueSink() = default;

    ///
    /// Queue one change event for upload.
    /// @param  key      Storage key
    /// @param  value    Record value (empty for deletes)
    /// @param  isDelete true when the event is a delete
    ///
    virtual void Enqueue(const std::string& key,
                         const std::string& value,
                         bool               isDelete) = 0;
};

///
/// Enqueue one archive event through the exclusion policy. The predicate
/// runs FIRST — a credential-bearing session key produces NO sink call —
/// and every forwarded event keeps its FULL tuple (key, value, isDelete)
/// unchanged: StreamingWorker serializes by isDelete (B-K), so the seam
/// must never drop the operation type.
///
/// @param  sink     Destination (the worker, via the plugin's adapter)
/// @param  key      Storage key of the changed record
/// @param  value    Record value (empty for deletes)
/// @param  isDelete true when the event is a delete
///
inline void EnqueueArchiveEvent(ArchiveEnqueueSink& sink,
                                const std::string& key,
                                const std::string& value,
                                bool               isDelete)
{
    if (ShouldExcludeFromArchive(key))
    {
        return;
    }
    sink.Enqueue(key, value, isDelete);
}

#endif // ARCHIVE_POLICY_HPP
