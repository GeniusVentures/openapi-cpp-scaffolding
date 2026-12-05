/**
 * @file       auth_utils.cpp
 * @brief      JWT token creation/validation and PBKDF2 password hashing implementations
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */

#include "identity/auth_utils.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#include <openssl/evp.h>
#include <openssl/rand.h>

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
    const std::vector<std::string>& permissions) noexcept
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
                         .sign(jwt::algorithm::hs256{secret});

        return token;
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
    int                expirySeconds) noexcept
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

        auto token = jwt::create()
                         .set_type("JWS")
                         .set_issued_at(now)
                         .set_expires_at(exp)
                         .set_payload_claim("jti", jwt::claim(jti))
                         .set_payload_claim("sub", jwt::claim(userId))
                         .set_payload_claim("tenant", jwt::claim(tenantId))
                         .set_payload_claim("org", jwt::claim(orgId))
                         .set_payload_claim("perms", jwt::claim(std::vector<std::string>{}.begin(),
                                                                std::vector<std::string>{}.end()))
                         .sign(jwt::algorithm::hs256{secret});

        return token;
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
        ctx_out.authenticated  = true;

        return true;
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

    // Constant-time comparison to prevent timing attacks
    return std::equal(derived.begin(), derived.end(), stored.hash.begin());
}

bool RefreshJwtToken(
    const std::string& token,
    const std::string& secret,
    int                leewaySeconds,
    std::string&       newToken_out,
    int                expirySeconds,
    const std::vector<std::string>& permissions) noexcept
{
    try
    {
        auto decoded = jwt::decode(token);

        jwt::verify()
            .allow_algorithm(jwt::algorithm::hs256{secret})
            .leeway(static_cast<size_t>(leewaySeconds))
            .verify(decoded);

        newToken_out = CreateJwtToken(
            secret,
            decoded.get_payload_claim("sub").as_string(),
            decoded.get_payload_claim("tenant").as_string(),
            decoded.get_payload_claim("org").as_string(),
            expirySeconds,
            permissions);
        return !newToken_out.empty();
    }
    catch (...)
    {
        return false;
    }
}
