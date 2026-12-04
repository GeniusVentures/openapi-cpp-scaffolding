/**
 * @file       auth_utils.hpp
 * @brief      JWT token creation/validation and PBKDF2 password hashing utilities
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */
#ifndef AUTH_UTILS_HPP
#define AUTH_UTILS_HPP

#include <string>
#include <vector>

#include "singleton/IPlugin.hpp"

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
/// SHA-256 digest of an input string, hex-encoded (64 lowercase hex chars).
/// One home for the credential-at-rest digest (A-08/WR-10): the session
/// record stores Sha256Hex of the refresh credential — never the credential
/// itself — and rotation compares presented vs stored digests.
/// @param input   Bytes to digest
/// @return 64 lowercase hex chars; empty input or digest failure yields empty
///
std::string Sha256Hex(const std::string& input) noexcept;

#endif // AUTH_UTILS_HPP
