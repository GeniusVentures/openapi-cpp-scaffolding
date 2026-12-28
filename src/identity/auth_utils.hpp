/**
 * @file       auth_utils.hpp
 * @brief      JWT token creation/validation, PBKDF2 password hashing, the
 *             identity-owned session-validity + live-permission helpers, and
 *             the one public permission check consuming their result
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */
#ifndef AUTH_UTILS_HPP
#define AUTH_UTILS_HPP

#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "singleton/IPlugin.hpp"
#include "storage/IStorageEngine.hpp"

///
/// Payload typ claim values (D-05): the credential-type discriminator minted
/// on every credential — "access" by CreateJwtToken, "refresh" by
/// CreateRefreshToken. The refresh boundary rejects an access-typed
/// credential (A-07/IN-06); the header typ stays "JWS".
///
inline constexpr char kTokenTypeAccess[]  = "access";
inline constexpr char kTokenTypeRefresh[] = "refresh";

///
/// PBKDF2 password hash result containing the derived key, salt, and iteration count.
///
struct PasswordHash
{
    std::vector<unsigned char> salt;       ///< 16-byte random salt
    std::vector<unsigned char> hash;       ///< 32-byte derived key
    int                        iterations = 100000; ///< PBKDF2 iteration count
};

///
/// Create an HS256-signed JWT access token with identity claims.
/// Emits the ACL-CONTRACT-01 claim names: sub (userId), tenant (tenantId),
/// org (orgId), and perms (flattened {domain}:{action} permission list), plus
/// the credential-type claim typ = "access" (intrinsic to this function) and,
/// when sessionId is non-empty, the session discriminator claim sid.
/// @param secret          Signing secret (minimum 32 bytes recommended)
/// @param userId          User identifier claim (sub)
/// @param tenantId        Tenant identifier claim (tenant)
/// @param orgId           Organization identifier claim (org)
/// @param expirySeconds   Token lifetime in seconds (default 3600)
/// @param permissions     Flattened permission strings for the perms claim (default empty)
/// @param sessionId       Session discriminator for the sid claim (default empty — omit the claim)
/// @return Compact JWT string in header.payload.signature format
///
std::string CreateJwtToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds = 3600,
    const std::vector<std::string>& permissions = {},
    const std::string& sessionId = "") noexcept;

///
/// Create an HS256-signed JWT refresh credential with identity claims and a
/// random jti claim. Identical to CreateJwtToken except that the credential
/// carries no permissions (it is a refresh credential, never an authorization
/// token) and always embeds a unique jti: two credentials minted for the same
/// user within the same second must still differ byte-for-byte, which the
/// latest-wins refresh-record comparison (D-04) depends on — CreateJwtToken's
/// second-resolution iat/exp claims alone cannot guarantee that. The
/// credential carries typ = "refresh" (intrinsic) and, when sessionId is
/// non-empty, the sid claim — refresh rotation PRESERVES the session (D-15).
/// @param secret          Signing secret (minimum 32 bytes recommended)
/// @param userId          User identifier claim (sub)
/// @param tenantId        Tenant identifier claim (tenant)
/// @param orgId           Organization identifier claim (org)
/// @param expirySeconds   Credential lifetime in seconds
/// @param sessionId       Session discriminator for the sid claim (default empty — omit the claim)
/// @return Compact JWT string in header.payload.signature format, empty on failure
///
std::string CreateRefreshToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds,
    const std::string& sessionId = "") noexcept;

///
/// Validate an HS256-signed JWT token and extract claims into a RequestContext.
/// Populates ctx_out.userId/tenantId/organizationId from the sub/tenant/org
/// claims, ctx_out.permissions from the perms claim when present, and
/// ctx_out.sessionId/tokenType from the sid/typ claims when present (both
/// stay empty on pre-claim tokens).
/// @param token          Compact JWT string to validate
/// @param secret         Signing secret to verify against
/// @param ctx_out        Output context populated on success
/// @param leewaySeconds  How far past expiry to still accept (default 0 —
///                       strict; refresh paths pass the refresh window)
/// @return true if signature valid, not expired (within leeway), and all claims present; false otherwise
///
bool ValidateJwtToken(
    const std::string& token,
    const std::string& secret,
    RequestContext&     ctx_out,
    int                 leewaySeconds = 0) noexcept;

/// Return distinct authoritative role bindings, falling back to embedded role IDs.
std::vector<std::string> CollectRoleIds(const nlohmann::json& user);

///
/// Resolve a user document's effective permissions from the LIVE role
/// records (A-05) — the permission-only entry of the live-resolution owner
/// shared with ValidateSessionAndResolvePermissions. Used by the mint paths
/// (login/refresh), which already hold the parsed user document from their
/// own credential/status reads, so no second user read is paid.
///
/// Role ids come from the user doc's role_ids array when that array is
/// non-empty, else from each roles[i]["id"] (user docs embed role OBJECTS;
/// role_ids is the separate authoritative list). Each DISTINCT id is
/// resolved by a point-Get of the live identity/roles record:
///   - a MISSING role record (revoked/deleted) contributes NOTHING — the
///     remaining grants stand;
///   - an UNREADABLE or unparseable role record fails CLOSED: the result is
///     empty (authorization state that cannot be read grants nothing);
///   - a user whose resolvable id set is EMPTY (id-less legacy assignments —
///     embedded roles with names+permissions but no id and no role_ids)
///     resolves to EMPTY permissions: authenticated, zero effective grants,
///     never embedded-grant restoration.
///
/// The user-doc role embeds are DISPLAY data only — never an authorization
/// source (the stale-embed flatten this replaces carried revoked grants).
/// Cost: one O(1) point-Get per DISTINCT role id, no scans.
///
/// @param  user     Parsed user document (role ids read from role_ids/roles)
/// @param  storage Engine owning the identity keys
/// @return Freshly resolved permission strings (first-seen order); empty on
///         every failure path — fail closed
///
std::vector<std::string> ResolveLivePermissions(
    const nlohmann::json& user,
    IStorageEngine&       storage) noexcept;

///
/// The same live-role resolution as ResolveLivePermissions, for callers that
/// must tell an unreadable role record apart from a user with no grants:
/// permissionsOut is replaced and true returned only when every resolvable
/// role record was read or legitimately absent.
///
/// @param  user            Parsed user document (role ids read from role_ids/roles)
/// @param  storage         Engine owning the identity keys
/// @param  permissionsOut  Receives the fresh live-role permissions (REPLACE)
/// @return true when the live roles were readable; false otherwise (never throws)
///
bool TryResolveLivePermissions(const nlohmann::json& user,
                               IStorageEngine&            storage,
                               std::vector<std::string>&  permissionsOut) noexcept;

///
/// Validate the caller's session AND replace permissionsOut with the LIVE
/// role permissions — the middleware's ONE per-request helper (P-10
/// single-read shape; D-05 item 10). Performs exactly ONE user-record read,
/// shared by session validity and permission resolution. Fails closed on
/// every validity path:
///   - ctx.userId or ctx.sessionId empty -> false (pre-upgrade tokens carry
///     no sid — a one-time re-login, D-15a);
///   - the session record (identity/refresh_tokens/<userId>) absent,
///     unreadable, corrupt, or carrying a session_id not string-equal to the
///     token's sid claim -> false (plain equality — the sid is not a secret;
///     it must already sit inside a signature-valid JWT, D-06);
///   - the user record absent, unreadable, corrupt, or missing status ->
///     false (status is spec-required; a missing field is corrupt — deny);
///   - user status != "active" (disabled/locked/invited) -> false;
///   - a corrupt live role record -> false.
///
/// On success permissionsOut is ASSIGNED from the fresh live-role result —
/// REPLACED, never appended, so a stale wildcard in the token's perms claim
/// cannot survive a revoked live grant. A missing (revoked) role record
/// contributes nothing; an id-less legacy assignment resolves to EMPTY
/// permissions (authenticated, zero grants until an admin re-assigns
/// resolvable roles).
///
/// HONEST BOUND (B-I): a successful check costs 2 + R point reads (session
/// record + user record + one per DISTINCT role id), with R data-dependent —
/// the role schema carries NO maxItems cap, so none is claimed. Each read
/// is a RocksDB point-Get, O(1) per role id, no scans.
///
/// @param  ctx             Caller context (userId + sessionId from the token)
/// @param  storage         Engine owning the identity keys
/// @param  permissionsOut  Receives the fresh live-role permissions (REPLACE)
/// @return true when the session is live, the account is active, and the
///         live roles are readable; false otherwise (never throws)
///
bool ValidateSessionAndResolvePermissions(
    const RequestContext&     ctx,
    IStorageEngine&           storage,
    std::vector<std::string>& permissionsOut) noexcept;

///
/// Validity-only overload: the same session-record and user-record reads as
/// ValidateSessionAndResolvePermissions (including the active-status check),
/// for paths that must not touch permissions — no role-record reads are
/// paid. Cost: 2 point reads (session + user).
///
/// @param  ctx      Caller context (userId + sessionId from the token)
/// @param  storage  Engine owning the identity keys
/// @return true when the session record matches the token's sid and the
///         account is present, parseable, and active; false otherwise
///
bool ValidateActiveSession(
    const RequestContext& ctx,
    IStorageEngine&       storage) noexcept;

///
/// The admin wildcard permission: granted permission string that stands for
/// every {domain}:{action} string.
///
constexpr std::string_view kAdminWildcardPermission = "*:*";

///
/// True when the context's flattened permission list grants the requested
/// {domain}:{action} string: an exact match or the admin wildcard. The set
/// checked here is what ValidateJwtToken built into the context from the
/// token's perms claim — and, on the authenticated dispatch path, what the
/// middleware REPLACED with the live role permissions via
/// ValidateSessionAndResolvePermissions (so a grant revoked between requests
/// cannot survive in a stale token claim); domains call this check and never
/// parse claims themselves.
/// @param ctx         Request context carrying the caller's permissions
/// @param permission  Required {domain}:{action} string
/// @return true when granted; an empty permission list grants nothing
///
bool HasPermission(const RequestContext& ctx, std::string_view permission) noexcept;

///
/// Hash a password using PBKDF2-HMAC-SHA256 with a random 16-byte salt.
/// @param password   Plaintext password to hash
/// @return PasswordHash containing 16-byte salt, 32-byte derived key, and iteration count
///
PasswordHash HashPassword(const std::string& password) noexcept;

///
/// Verify a password against a stored PBKDF2 hash using constant-time comparison.
/// @param password   Plaintext password to verify
/// @param stored     Previously computed PasswordHash to compare against
/// @return true if the derived key matches the stored hash; false otherwise
///
bool VerifyPassword(
    const std::string&    password,
    const PasswordHash&   stored) noexcept;

///
/// NON-credential hash the login path verifies against when the account
/// does not exist (A-19/WR-11/IN-05 equal-work discipline): the
/// missing-account login performs the same PBKDF2 work as a wrong password
/// and answers the byte-identical INVALID_CREDENTIALS envelope, so neither
/// the response body nor the work performed reveals whether an account
/// exists. Defined in auth_utils.cpp beside the hashing parameters it
/// mirrors (salt/hash sizes and iteration count — one home); its bytes are
/// arbitrary and the verify result against it is discarded — only the work
/// is performed. Built per call rather than kept in a global: auth_utils is
/// linked into several plugins loaded with RTLD_GLOBAL, and each of them
/// would destroy that one global at exit.
/// @return a fresh value on every call; same bytes, sizes and iteration count
///
PasswordHash DummyVerificationHash();

///
/// SHA-256 digest of an input string, hex-encoded (64 lowercase hex chars).
/// One home for the credential-at-rest digest (A-08/WR-10): the session
/// record stores Sha256Hex of the refresh credential — never the credential
/// itself — and rotation compares presented vs stored digests.
/// @param input   Bytes to digest
/// @return 64 lowercase hex chars; empty input or digest failure yields empty
///
std::string Sha256Hex(const std::string& input) noexcept;

#endif // AUTH_UTILS_HPP
