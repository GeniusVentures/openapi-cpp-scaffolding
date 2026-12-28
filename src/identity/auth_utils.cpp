/**
 * @file       auth_utils.cpp
 * @brief      JWT token creation/validation, PBKDF2 password hashing, and the
 *             identity-owned session-validity + live-permission helpers
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */

#include "identity/auth_utils.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "identity/SessionStore.hpp"
#include "storage/KeyBuilder.hpp"

// Suppress picojson tautological comparison warnings in jwt-cpp headers
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wtautological-type-limit-compare"
#include <jwt-cpp/jwt.h>
#pragma clang diagnostic pop

// ============================================================================
// Constants
// ============================================================================

static constexpr int    kSaltLength       = 16;
static constexpr int    kHashLength       = 32;
static constexpr int    kDefaultIterations = 100000;

// ============================================================================
// JWT Utilities
// ============================================================================

std::string CreateJwtToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds,
    const std::vector<std::string>& permissions,
    const std::string& sessionId) noexcept
{
    try
    {
        const auto now = std::chrono::system_clock::now();
        const auto exp = now + std::chrono::seconds{expirySeconds};

        auto token = jwt::create()
                         .set_type("JWS")
                         .set_issued_at(now)
                         .set_expires_at(exp)
                         .set_payload_claim("sub", jwt::claim(userId))
                         .set_payload_claim("tenant", jwt::claim(tenantId))
                         .set_payload_claim("org", jwt::claim(orgId))
                         .set_payload_claim("perms", jwt::claim(permissions.begin(), permissions.end()))
                         .set_payload_claim("typ", jwt::claim(std::string(kTokenTypeAccess)));
        if (!sessionId.empty())
        {
            token.set_payload_claim("sid", jwt::claim(sessionId));
        }
        return token.sign(jwt::algorithm::hs256{secret});
    }
    catch (...)
    {
        return {};
    }
}

std::string CreateRefreshToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds,
    const std::string& sessionId) noexcept
{
    try
    {
        // Random 16-byte jti (hex-encoded) — guarantees uniqueness across
        // same-second mints; see the header contract.
        unsigned char jtiBytes[16];
        if (RAND_bytes(jtiBytes, static_cast<int>(sizeof(jtiBytes))) != 1)
        {
            return {};
        }
        static constexpr char kHex[] = "0123456789abcdef";
        std::string jti;
        jti.reserve(sizeof(jtiBytes) * 2);
        for (unsigned char b : jtiBytes)
        {
            jti += kHex[(b >> 4) & 0xF];
            jti += kHex[b & 0xF];
        }

        const auto now = std::chrono::system_clock::now();
        const auto exp = now + std::chrono::seconds{expirySeconds};

        // A-14: build the empty perms claim from ONE named vector — the
        // begin()/end() pair must span a single object, never two distinct
        // temporaries (undefined behavior).
        const std::vector<std::string> noPermissions;

        auto token = jwt::create()
                         .set_type("JWS")
                         .set_issued_at(now)
                         .set_expires_at(exp)
                         .set_payload_claim("jti", jwt::claim(jti))
                         .set_payload_claim("sub", jwt::claim(userId))
                         .set_payload_claim("tenant", jwt::claim(tenantId))
                         .set_payload_claim("org", jwt::claim(orgId))
                         .set_payload_claim("perms", jwt::claim(noPermissions.begin(), noPermissions.end()))
                         .set_payload_claim("typ", jwt::claim(std::string(kTokenTypeRefresh)));
        if (!sessionId.empty())
        {
            token.set_payload_claim("sid", jwt::claim(sessionId));
        }
        return token.sign(jwt::algorithm::hs256{secret});
    }
    catch (...)
    {
        return {};
    }
}

bool ValidateJwtToken(
    const std::string& token,
    const std::string& secret,
    RequestContext&     ctx_out,
    int                 leewaySeconds) noexcept
{
    try
    {
        auto decoded = jwt::decode(token);

        jwt::verify()
            .allow_algorithm(jwt::algorithm::hs256{secret})
            .leeway(static_cast<size_t>(leewaySeconds))
            .verify(decoded);

        ctx_out.userId         = decoded.get_payload_claim("sub").as_string();
        ctx_out.tenantId       = decoded.get_payload_claim("tenant").as_string();
        ctx_out.organizationId = decoded.get_payload_claim("org").as_string();
        ctx_out.permissions.clear();
        if (decoded.has_payload_claim("perms"))
        {
            for (const auto& entry : decoded.get_payload_claim("perms").as_array())
            {
                if (entry.is<std::string>())
                {
                    ctx_out.permissions.push_back(entry.get<std::string>());
                }
            }
        }
        // Session/credential-type claims (D-05): empty on pre-claim tokens.
        ctx_out.sessionId.clear();
        if (decoded.has_payload_claim("sid"))
        {
            ctx_out.sessionId = decoded.get_payload_claim("sid").as_string();
        }
        ctx_out.tokenType.clear();
        if (decoded.has_payload_claim("typ"))
        {
            ctx_out.tokenType = decoded.get_payload_claim("typ").as_string();
        }
        ctx_out.authenticated  = true;

        return true;
    }
    catch (...)
    {
        return false;
    }
}

// ============================================================================
// Session validity + live-permission resolution (D-05 items 4/10, A-04/A-05/A-17)
// ============================================================================

/**
 * @brief      Collect the DISTINCT resolvable role ids from a user document
 *
 * The id source (D-06): the role_ids array when it is non-empty, ELSE each
 * roles[i]["id"] — user docs embed role OBJECTS ({"id","name","permissions"}
 * per DefaultAdminRoles); role_ids is the separate authoritative list. Ids
 * are deduplicated in first-seen order BEFORE any per-id Get, and non-string
 * or empty entries contribute nothing.
 *
 * @param      user   Parsed user document
 *
 * @return     Distinct role ids in first-seen order (possibly empty)
 */
std::vector<std::string> CollectRoleIds(const nlohmann::json& user)
{
    std::vector<std::string> ids;
    const auto appendDistinct = [&ids](const std::string& id)
    {
        if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end())
        {
            ids.push_back(id);
        }
    };

    // Authoritative list first: a non-empty role_ids array is the id source.
    if (user.contains("role_ids") && user.at("role_ids").is_array() &&
        !user.at("role_ids").empty())
    {
        for (const auto& id : user.at("role_ids"))
        {
            if (id.is_string())
            {
                appendDistinct(id.get<std::string>());
            }
        }
        return ids;
    }

    // Embedded display shape: role OBJECTS carrying their own id.
    if (user.contains("roles") && user.at("roles").is_array())
    {
        for (const auto& role : user.at("roles"))
        {
            if (role.is_object() && role.contains("id") && role.at("id").is_string())
            {
                appendDistinct(role.at("id").get<std::string>());
            }
        }
    }
    return ids;
}

/**
 * @brief      THE live-role fetch loop (A-05) — one home, no second loop
 *
 * For each DISTINCT role id, point-Gets the LIVE identity/roles record.
 * A MISSING record (revoked/deleted) is skipped: it contributes nothing and
 * the remaining grants stand. An unreadable or unparseable record fails
 * closed (ok = false) — authorization state that cannot be read grants
 * nothing. A parsed role object without a permissions array contributes
 * nothing (roles_create may legally write a grant-less role); the merged
 * result keeps first-seen order with duplicates removed, matching the
 * ACL-CONTRACT-01 flattening this replaces.
 *
 * @param      roleIds   Distinct role ids (from CollectRoleIds)
 * @param      storage   Engine owning the identity keys
 * @param      ok        Set false on a corrupt/unreadable role record
 *
 * @return     Merged live permission strings (valid only when ok is true)
 */
static std::vector<std::string> LivePermissionsFromRoleIds(
    const std::vector<std::string>& roleIds,
    IStorageEngine&                 storage,
    bool&                           ok)
{
    std::vector<std::string> permissions;
    ok = true;
    for (const std::string& id : roleIds)
    {
        auto key = KeyBuilder::Build("identity", "roles", id);
        if (!key.has_value())
        {
            // Unbuildable key — the same posture as the write-side by-id
            // resolution: the id can name no record, so it contributes
            // nothing.
            continue;
        }
        std::string stored;
        const ReadResult probe = storage.TryGet(key.value(), stored);
        if (probe == ReadResult::NotFound)
        {
            // Revoked/deleted role — gone from the effective grant set.
            continue;
        }
        if (probe == ReadResult::Error)
        {
            // A read failure is never absence (P-03) — fail closed.
            ok = false;
            return {};
        }
        try
        {
            const nlohmann::json role = nlohmann::json::parse(stored);
            if (!role.is_object())
            {
                // A non-object at a role key is a corrupt row — fail closed.
                ok = false;
                return {};
            }
            if (!role.contains("permissions") || !role.at("permissions").is_array())
            {
                // Legal grant-less role shape — contributes nothing.
                continue;
            }
            for (const auto& grant : role.at("permissions"))
            {
                if (grant.is_string() &&
                    std::find(permissions.begin(), permissions.end(),
                              grant.get<std::string>()) == permissions.end())
                {
                    permissions.push_back(grant.get<std::string>());
                }
            }
        }
        catch (const nlohmann::json::exception&)
        {
            // Corrupt role record — fail closed (A-17 deny path).
            ok = false;
            return {};
        }
    }
    return permissions;
}

/**
 * @brief      Session + account validity with ONE user read (P-10)
 *
 * The shared read core of both exported helpers: the session record at
 * identity/refresh_tokens/<userId> must exist, parse, and carry a session_id
 * string-equal to the token's sid claim (plain equality — the sid is not a
 * secret; it must already sit inside a signature-valid JWT, D-06); the user
 * record must then exist, parse, and carry status == "active". userOut
 * receives the parsed user document so the permission resolution shares
 * this single read. Every anomaly throws or returns false at the caller —
 * corrupt data denies, never crashes (A-17).
 *
 * @param      ctx      Caller context (userId + sessionId from the token)
 * @param      storage  Engine owning the identity keys
 * @param      userOut  Receives the parsed user document on success
 *
 * @return     true when session and account are valid; false otherwise
 */
static bool SessionAndUserAreValid(const RequestContext& ctx,
                                   IStorageEngine&       storage,
                                   nlohmann::json&       userOut)
{
    if (ctx.userId.empty() || ctx.sessionId.empty())
    {
        // Pre-upgrade tokens carry no sid — a one-time re-login (D-15a).
        return false;
    }

    auto recordKey = KeyBuilder::Build("identity", "refresh_tokens", ctx.userId);
    if (!recordKey.has_value())
    {
        return false;
    }
    std::string recordStr;
    const ReadResult recordProbe = storage.TryGet(recordKey.value(), recordStr);
    if (recordProbe != ReadResult::Found)
    {
        // NotFound: logged out / deleted / never logged in. Error: a read
        // failure is never absence (P-03). Both deny.
        return false;
    }
    const nlohmann::json record = nlohmann::json::parse(recordStr);
    if (!record.is_object() || !record.contains("session_id") ||
        !record.at("session_id").is_string() ||
        record.at("session_id").get<std::string>() != ctx.sessionId)
    {
        // Corrupt or legacy record, or a superseded session — deny.
        return false;
    }

    auto userKey = KeyBuilder::Build("identity", "users", ctx.userId);
    if (!userKey.has_value())
    {
        return false;
    }
    std::string userStr;
    const ReadResult userProbe = storage.TryGet(userKey.value(), userStr);
    if (userProbe != ReadResult::Found)
    {
        // Deleted user / unreadable row — deny.
        return false;
    }
    userOut = nlohmann::json::parse(userStr);
    if (!userOut.is_object() || !userOut.contains("status") ||
        !userOut.at("status").is_string() ||
        userOut.at("status").get<std::string>() != kUserStatusActive)
    {
        // Disabled/locked/invited, or a missing status field — status is
        // spec-required and every writer emits it, so a missing field is a
        // corrupt row: fail closed on the anomaly.
        return false;
    }
    return true;
}

std::vector<std::string> ResolveLivePermissions(const nlohmann::json& user,
                                                IStorageEngine&       storage) noexcept
{
    try
    {
        bool ok = false;
        std::vector<std::string> permissions =
            LivePermissionsFromRoleIds(CollectRoleIds(user), storage, ok);
        if (!ok)
        {
            // Corrupt/unreadable role record — no grant survives.
            return {};
        }
        return permissions;
    }
    catch (...)
    {
        return {};
    }
}

bool TryResolveLivePermissions(const nlohmann::json& user,
                               IStorageEngine&            storage,
                               std::vector<std::string>&  permissionsOut) noexcept
{
    try
    {
        bool ok = false;
        std::vector<std::string> permissions =
            LivePermissionsFromRoleIds(CollectRoleIds(user), storage, ok);
        if (!ok)
        {
            return false;
        }
        permissionsOut = std::move(permissions);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

bool ValidateSessionAndResolvePermissions(const RequestContext&     ctx,
                                           IStorageEngine&           storage,
                                           std::vector<std::string>& permissionsOut) noexcept
{
    try
    {
        nlohmann::json user;
        if (!SessionAndUserAreValid(ctx, storage, user))
        {
            return false;
        }
        bool ok = false;
        std::vector<std::string> fresh =
            LivePermissionsFromRoleIds(CollectRoleIds(user), storage, ok);
        if (!ok)
        {
            // Corrupt live role record — fail closed.
            return false;
        }
        // REPLACE, never append (P-10): a stale wildcard in the token's
        // perms claim cannot survive a revoked live grant.
        permissionsOut = std::move(fresh);
        return true;
    }
    catch (...)
    {
        // Corrupt stored record (A-17) — deny, never crash.
        return false;
    }
}

bool ValidateActiveSession(const RequestContext& ctx,
                           IStorageEngine&       storage) noexcept
{
    try
    {
        nlohmann::json user; // parsed and discarded — the ONE shared user read
        return SessionAndUserAreValid(ctx, storage, user);
    }
    catch (...)
    {
        return false;
    }
}

// ============================================================================
// Permission checking
// ============================================================================

bool HasPermission(const RequestContext& ctx, std::string_view permission) noexcept
{
    for (const std::string& granted : ctx.permissions)
    {
        if (granted == permission || granted == kAdminWildcardPermission)
        {
            return true;
        }
    }
    return false;
}

// ============================================================================
// Password Hashing Utilities
// ============================================================================

/// Arbitrary fill bytes for the dummy verification hash — never a stored
/// credential; only the PBKDF2 work performed against them matters.
static constexpr unsigned char kDummyHashFill = 0x5A;
static constexpr unsigned char kDummySaltFill = 0xA5;

/// A-19/WR-11/IN-05: the dummy hash the login path verifies against when
/// the account does not exist (see the header contract). Defined BESIDE the
/// hashing parameters it mirrors so the sizes and iteration count have one
/// home — if kSaltLength/kHashLength/kDefaultIterations change, the dummy's
/// equal-work guarantee changes with them.
PasswordHash DummyVerificationHash()
{
    return PasswordHash{
        std::vector<unsigned char>(kSaltLength, kDummySaltFill),
        std::vector<unsigned char>(kHashLength, kDummyHashFill),
        kDefaultIterations};
}

PasswordHash HashPassword(const std::string& password) noexcept
{
    PasswordHash result;
    result.salt.resize(kSaltLength);
    result.hash.resize(kHashLength);
    result.iterations = kDefaultIterations;

    // Generate random salt
    if (RAND_bytes(result.salt.data(), kSaltLength) != 1)
    {
        return PasswordHash{};
    }

    // Derive key via PBKDF2-HMAC-SHA256
    if (PKCS5_PBKDF2_HMAC(
            password.c_str(),
            static_cast<int>(password.size()),
            result.salt.data(),
            kSaltLength,
            kDefaultIterations,
            EVP_sha256(),
            kHashLength,
            result.hash.data()) != 1)
    {
        return PasswordHash{};
    }

    return result;
}

bool VerifyPassword(
    const std::string&  password,
    const PasswordHash& stored) noexcept
{
    if (stored.salt.size() != static_cast<size_t>(kSaltLength) ||
        stored.hash.size() != static_cast<size_t>(kHashLength))
    {
        return false;
    }

    std::vector<unsigned char> derived(kHashLength);

    if (PKCS5_PBKDF2_HMAC(
            password.c_str(),
            static_cast<int>(password.size()),
            stored.salt.data(),
            static_cast<int>(stored.salt.size()),
            stored.iterations,
            EVP_sha256(),
            kHashLength,
            derived.data()) != 1)
    {
        return false;
    }

    // WR-11: constant-time comparison — CRYPTO_memcmp over the fixed
    // kHashLength buffers. A byte-by-byte early-exit compare leaks the
    // match length through timing; both buffers here are exactly
    // kHashLength (the size guard above), so no length branch.
    return CRYPTO_memcmp(derived.data(), stored.hash.data(), kHashLength) == 0;
}

std::string Sha256Hex(const std::string& input) noexcept
{
    if (input.empty())
    {
        return {};
    }

    // One-shot EVP digest — same OpenSSL EVP usage family as HashPassword's
    // PKCS5_PBKDF2_HMAC below in this file.
    static constexpr unsigned int kSha256DigestLength = 32;
    unsigned char       digest[kSha256DigestLength];
    unsigned int        digestLength = 0;
    if (EVP_Digest(input.data(), input.size(), digest, &digestLength,
                   EVP_sha256(), nullptr) != 1 ||
        digestLength != kSha256DigestLength)
    {
        return {};
    }

    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(digestLength * 2);
    for (unsigned char b : digest)
    {
        hex += kHexDigits[(b >> 4) & 0xF];
        hex += kHexDigits[b & 0xF];
    }
    return hex;
}
