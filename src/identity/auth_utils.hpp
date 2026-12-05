/**
 * @file       auth_utils.hpp
 * @brief      JWT token creation/validation, permission checks, and PBKDF2 password hashing utilities
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */
#ifndef AUTH_UTILS_HPP
#define AUTH_UTILS_HPP

#include <string>
#include <string_view>
#include <vector>

#include "singleton/IPlugin.hpp"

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
/// Create an HS256-signed JWT token with identity claims.
/// Emits the ACL-CONTRACT-01 claim names: sub (userId), tenant (tenantId),
/// org (orgId), and perms (flattened {domain}:{action} permission list).
/// @param secret          Signing secret (minimum 32 bytes recommended)
/// @param userId          User identifier claim (sub)
/// @param tenantId        Tenant identifier claim (tenant)
/// @param orgId           Organization identifier claim (org)
/// @param expirySeconds   Token lifetime in seconds (default 3600)
/// @param permissions     Flattened permission strings for the perms claim (default empty)
/// @return Compact JWT string in header.payload.signature format
///
std::string CreateJwtToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds = 3600,
    const std::vector<std::string>& permissions = {}) noexcept;

///
/// Create an HS256-signed JWT refresh credential with identity claims and a
/// random jti claim. Identical to CreateJwtToken except that the credential
/// carries no permissions (it is a refresh credential, never an authorization
/// token) and always embeds a unique jti: two credentials minted for the same
/// user within the same second must still differ byte-for-byte, which the
/// latest-wins refresh-record comparison (D-04) depends on — CreateJwtToken's
/// second-resolution iat/exp claims alone cannot guarantee that.
/// @param secret          Signing secret (minimum 32 bytes recommended)
/// @param userId          User identifier claim (sub)
/// @param tenantId        Tenant identifier claim (tenant)
/// @param orgId           Organization identifier claim (org)
/// @param expirySeconds   Credential lifetime in seconds
/// @return Compact JWT string in header.payload.signature format, empty on failure
///
std::string CreateRefreshToken(
    const std::string& secret,
    const std::string& userId,
    const std::string& tenantId,
    const std::string& orgId,
    int                expirySeconds) noexcept;

///
/// Validate an HS256-signed JWT token and extract claims into a RequestContext.
/// Populates ctx_out.userId/tenantId/organizationId from the sub/tenant/org
/// claims and ctx_out.permissions from the perms claim when present.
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
/// The admin wildcard permission: granted permission string that stands for
/// every {domain}:{action} string.
///
constexpr std::string_view kAdminWildcardPermission = "*:*";

///
/// True when the context's flattened permission list grants the requested
/// {domain}:{action} string: an exact match or the admin wildcard. The set
/// checked here is what ValidateJwtToken built into the context from the
/// token's perms claim; domains call this check and never parse claims
/// themselves.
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
/// Validate a JWT token with extended leeway for refresh operations.
/// Allows tokens that are recently expired (within the leeway window) to be
/// accepted and mints a replacement with a fresh expiry. The new token
/// carries the caller-SUPPLIED permission list, never the old token's perms
/// claim — callers must re-resolve the user's current roles from storage so
/// revoked permissions cannot survive a refresh. Callers that need a storage
/// hop between validation and minting should use
/// ValidateJwtToken(leewaySeconds) + CreateJwtToken directly.
/// @param token           Compact JWT string (possibly expired)
/// @param secret          Signing secret to verify against
/// @param leewaySeconds   How far past expiry to still accept (e.g. 86400 for 24 hours)
/// @param newToken_out    Output — newly created JWT with fresh expiry
/// @param expirySeconds   New token lifetime in seconds (default 3600)
/// @param permissions     Permissions minted into the new token (default empty)
/// @return true if token was valid (within leeway) and new token created; false otherwise
///
bool RefreshJwtToken(
    const std::string& token,
    const std::string& secret,
    int                leewaySeconds,
    std::string&       newToken_out,
    int                expirySeconds = 3600,
    const std::vector<std::string>& permissions = {}) noexcept;

#endif // AUTH_UTILS_HPP
