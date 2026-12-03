/**
 * @file       test_auth.cpp
 * @brief      Unit tests for JWT token and PBKDF2 password utilities
 * @date       2026-05-29
 * @author     Kenneth L. Hurley
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "identity/auth_utils.hpp"
#include "nlohmann/json.hpp"

using json = nlohmann::json;

// ============================================================================
// Constants
// ============================================================================

static constexpr const char* kTestSecret  = "test-secret-key-for-jwt-signing-32b!";
static constexpr const char* kTestUserId  = "user-123";
static constexpr const char* kTestTenant  = "tenant-456";
static constexpr const char* kTestOrg     = "org-789";

/// Decode a base64url string (no padding) into bytes; returns empty on bad input.
static std::string Base64UrlDecode(const std::string& input)
{
    static constexpr const char kPad = '=';
    auto valueOf = [](char c) -> int
    {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '+') return 62;
        if (c == '_') return 63;
        if (c == '/') return 63;
        return -1;
    };

    std::string out;
    out.reserve(input.size() * 3 / 4);
    int buffer = 0;
    unsigned int bits = 0;
    for (char c : input)
    {
        if (c == kPad) { break; }
        const int v = valueOf(c);
        if (v < 0) { return {}; }
        buffer = (buffer << 6) | v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out += static_cast<char>((buffer >> bits) & 0xFF);
        }
    }
    return out;
}

/// Decode the payload segment of a compact JWT into JSON; {} on failure.
static json JwtPayload(const std::string& token)
{
    const auto firstDot = token.find('.');
    const auto secondDot = token.find('.', firstDot + 1);
    if (firstDot == std::string::npos || secondDot == std::string::npos)
    {
        return {};
    }
    return json::parse(Base64UrlDecode(token.substr(firstDot + 1, secondDot - firstDot - 1)));
}

// ============================================================================
// JWT Token Tests
// ============================================================================

TEST(AuthJwtTest, CreateJwtToken_ReturnsValidJwtFormat)
{
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg);

    // A valid JWT has exactly two '.' separators (header.payload.signature)
    const auto firstDot  = token.find('.');
    const auto secondDot = token.find('.', firstDot + 1);

    EXPECT_NE(std::string::npos, firstDot);
    EXPECT_NE(std::string::npos, secondDot);
    EXPECT_EQ(std::string::npos, token.find('.', secondDot + 1));
}

TEST(AuthJwtTest, ValidateJwtToken_ValidToken_RoundTrip)
{
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg);

    RequestContext ctx;
    const bool result = ValidateJwtToken(token, kTestSecret, ctx);

    EXPECT_TRUE(result);
    EXPECT_EQ(kTestUserId, ctx.userId);
    EXPECT_EQ(kTestTenant, ctx.tenantId);
    EXPECT_EQ(kTestOrg, ctx.organizationId);
    EXPECT_TRUE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_ExpiredToken_ReturnsFalse)
{
    // Create a token that expired 60 seconds ago
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, -60);

    RequestContext ctx;
    const bool result = ValidateJwtToken(token, kTestSecret, ctx);

    EXPECT_FALSE(result);
    EXPECT_FALSE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_WrongSecret_ReturnsFalse)
{
    const auto token = CreateJwtToken("secret-A", kTestUserId, kTestTenant, kTestOrg);

    RequestContext ctx;
    const bool result = ValidateJwtToken(token, "secret-B-different", ctx);

    EXPECT_FALSE(result);
    EXPECT_FALSE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_TamperedToken_ReturnsFalse)
{
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg);

    // Tamper with the payload by flipping a character
    std::string tampered = token;
    const auto firstDot  = tampered.find('.');
    const auto secondDot = tampered.find('.', firstDot + 1);
    if (secondDot > firstDot + 1)
    {
        tampered[firstDot + 1] = (tampered[firstDot + 1] == 'A') ? 'B' : 'A';
    }

    RequestContext ctx;
    const bool result = ValidateJwtToken(tampered, kTestSecret, ctx);

    EXPECT_FALSE(result);
}

// ============================================================================
// Password Hashing Tests
// ============================================================================

TEST(AuthPasswordTest, HashPassword_ReturnsCorrectSizes)
{
    const auto result = HashPassword("my-secure-password");

    EXPECT_EQ(16u, result.salt.size());
    EXPECT_EQ(32u, result.hash.size());
    EXPECT_EQ(100000, result.iterations);
}

TEST(AuthPasswordTest, VerifyPassword_CorrectPassword_ReturnsTrue)
{
    const auto stored = HashPassword("correct-password");

    EXPECT_TRUE(VerifyPassword("correct-password", stored));
}

TEST(AuthPasswordTest, VerifyPassword_WrongPassword_ReturnsFalse)
{
    const auto stored = HashPassword("correct-password");

    EXPECT_FALSE(VerifyPassword("wrong-password", stored));
}

TEST(AuthPasswordTest, HashPassword_SamePasswordDifferentSalts)
{
    const auto hash1 = HashPassword("same-password");
    const auto hash2 = HashPassword("same-password");

    // Salts must differ (random)
    EXPECT_NE(hash1.salt, hash2.salt);

    // But both must verify correctly
    EXPECT_TRUE(VerifyPassword("same-password", hash1));
    EXPECT_TRUE(VerifyPassword("same-password", hash2));
}

// ============================================================================
// Unhappy-Path Password / JWT Tests
// ============================================================================

TEST(AuthPasswordTest, HashPassword_EmptyPassword_StillProducesValidSizedHash)
{
    // Hashing the empty string must still produce a 16-byte salt and 32-byte
    // derived key (PBKDF2 accepts a zero-length input). The result is a valid
    // PasswordHash, distinct from the failure sentinel returned on RAND/PBKDF2
    // errors (which has empty salt/hash).
    const auto result = HashPassword("");

    EXPECT_EQ(16u, result.salt.size());
    EXPECT_EQ(32u, result.hash.size());
    EXPECT_EQ(100000, result.iterations);

    // The empty password verifies against its own hash.
    EXPECT_TRUE(VerifyPassword("", result));

    // A non-empty password does not verify against the empty-password hash.
    EXPECT_FALSE(VerifyPassword("non-empty", result));
}

TEST(AuthPasswordTest, VerifyPassword_EmptyPassword_AgainstNonEmptyHash_ReturnsFalse)
{
    const auto stored = HashPassword("real-password");

    // Empty plaintext must not verify against a hash of a non-empty password.
    EXPECT_FALSE(VerifyPassword("", stored));
}

TEST(AuthPasswordTest, VerifyPassword_ZeroLengthSalt_ReturnsFalse)
{
    // A stored hash with a zero-length salt is rejected by the size guard
    // before PBKDF2 is invoked (kSaltLength=16).
    PasswordHash malformed;
    // salt and hash intentionally left empty; iterations left at default
    EXPECT_TRUE(malformed.salt.empty());
    EXPECT_TRUE(malformed.hash.empty());

    EXPECT_FALSE(VerifyPassword("any-password", malformed));
}

TEST(AuthPasswordTest, VerifyPassword_ZeroLengthHash_ReturnsFalse)
{
    // A stored hash with a zero-length derived key is rejected by the size
    // guard (kHashLength=32), even if the salt is the correct length.
    PasswordHash malformed;
    malformed.salt.assign(16, 0xAB);  // valid 16-byte salt
    // hash intentionally left empty
    EXPECT_TRUE(malformed.hash.empty());

    EXPECT_FALSE(VerifyPassword("any-password", malformed));
}

TEST(AuthPasswordTest, VerifyPassword_WrongSaltSize_ReturnsFalse)
{
    // A 15-byte salt (off by one) is rejected by the size guard.
    PasswordHash malformed;
    malformed.salt.assign(15, 0xAB);
    malformed.hash.assign(32, 0xCD);

    EXPECT_FALSE(VerifyPassword("any-password", malformed));
}

TEST(AuthJwtTest, ValidateJwtToken_EmptyToken_ReturnsFalse)
{
    // An empty token string cannot be decoded and must be rejected.
    RequestContext ctx;
    const bool result = ValidateJwtToken("", kTestSecret, ctx);

    EXPECT_FALSE(result);
    EXPECT_FALSE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_MalformedToken_ReturnsFalse)
{
    // A token that is not a valid compact JWT (wrong segment count, non-base64
    // payload, etc.) must be rejected without crashing.
    RequestContext ctx;
    const bool result = ValidateJwtToken("not.a.valid.jwt", kTestSecret, ctx);

    EXPECT_FALSE(result);
    EXPECT_FALSE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_EmptySecret_RejectsValidFormatToken)
{
    // A token signed with a real secret must not validate against an empty
    // secret. (This documents signature verification, not token creation.)
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg);

    RequestContext ctx;
    const bool result = ValidateJwtToken(token, "", ctx);

    EXPECT_FALSE(result);
    EXPECT_FALSE(ctx.authenticated);
}

TEST(AuthJwtTest, CreateJwtToken_EmptySecret_ProducesNonEmptyToken)
{
    // jwt-cpp's hs256 accepts any secret length (no minimum enforced by the
    // library), so even an empty secret produces a signed token. Callers must
    // enforce the 32-byte minimum themselves; this test documents that the
    // utility does not reject short/empty secrets at creation time.
    const auto token = CreateJwtToken("", kTestUserId, kTestTenant, kTestOrg);

    EXPECT_FALSE(token.empty());
}

// ============================================================================
// ACL-CONTRACT-01: JWT claim names + permissions (PR #4 Codex P1 findings)
// The login contract documents claims sub/tenant/org/perms; creation,
// validation, and refresh must all speak those names, with perms the
// flattened {domain}:{action} permission list.
// ============================================================================

TEST(AuthJwtTest, CreateJwtToken_EmitsContractClaimNames)
{
    const std::vector<std::string> kPerms = {"identity:read", "hrm:write"};
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, 3600, kPerms);

    const json payload = JwtPayload(token);
    ASSERT_FALSE(payload.is_null()) << "JWT payload did not decode";

    EXPECT_EQ(kTestUserId, payload.at("sub").get<std::string>());
    EXPECT_EQ(kTestTenant, payload.at("tenant").get<std::string>());
    EXPECT_EQ(kTestOrg, payload.at("org").get<std::string>());
    EXPECT_EQ(json(kPerms), payload.at("perms"));

    // Legacy claim names must not be emitted alongside the contract names.
    EXPECT_FALSE(payload.contains("user_id"));
    EXPECT_FALSE(payload.contains("tenant_id"));
    EXPECT_FALSE(payload.contains("org_id"));
}

TEST(AuthJwtTest, CreateJwtToken_WithoutPermissions_EmitsEmptyPermsClaim)
{
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg);

    const json payload = JwtPayload(token);
    ASSERT_FALSE(payload.is_null());
    EXPECT_TRUE(payload.at("perms").is_array());
    EXPECT_TRUE(payload.at("perms").empty());
}

TEST(AuthJwtTest, ValidateJwtToken_RoundTripsPermissions)
{
    const std::vector<std::string> kPerms = {"orders:read", "orders:write"};
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, 3600, kPerms);

    RequestContext ctx;
    ASSERT_TRUE(ValidateJwtToken(token, kTestSecret, ctx));
    EXPECT_EQ(kPerms, ctx.permissions);
    EXPECT_TRUE(ctx.authenticated);
}

TEST(AuthJwtTest, ValidateJwtToken_EmptyPermsClaim_LeavesPermissionsEmpty)
{
    // A roleless user's token carries an empty perms claim; validation must
    // succeed and leave the context's permission list empty.
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, 3600, {});

    RequestContext ctx;
    ASSERT_TRUE(ValidateJwtToken(token, kTestSecret, ctx));
    EXPECT_TRUE(ctx.permissions.empty());
}

// ============================================================================
// Refresh semantics (PR #4 round-3 P1): the replacement token carries the
// caller-SUPPLIED permissions — never the old token's perms claim — so a
// caller that re-resolves roles from storage cannot resurrect revoked ones.
// ============================================================================

TEST(AuthJwtTest, RefreshJwtToken_MintsSuppliedPermissions)
{
    const std::vector<std::string> kStalePerms   = {"pos:operate", "inventory:read"};
    const std::vector<std::string> kCurrentPerms = {"pos:operate"};
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, 3600, kStalePerms);

    std::string refreshed;
    ASSERT_TRUE(RefreshJwtToken(token, kTestSecret, 86400, refreshed, 3600, kCurrentPerms))
        << "refresh must accept the token it just created";

    RequestContext ctx;
    ASSERT_TRUE(ValidateJwtToken(refreshed, kTestSecret, ctx));
    EXPECT_EQ(kCurrentPerms, ctx.permissions) << "refresh must mint the supplied perms, not the old claim";
}

TEST(AuthJwtTest, RefreshJwtToken_DefaultPermissions_MintEmptyPerms)
{
    // A caller that resolves no roles (fully revoked user) gets an empty
    // perms claim even though the old token carried privileges.
    const std::vector<std::string> kStalePerms = {"pos:operate"};
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, 3600, kStalePerms);

    std::string refreshed;
    ASSERT_TRUE(RefreshJwtToken(token, kTestSecret, 86400, refreshed));

    RequestContext ctx;
    ASSERT_TRUE(ValidateJwtToken(refreshed, kTestSecret, ctx));
    EXPECT_TRUE(ctx.permissions.empty());
}

// ============================================================================
// Refresh leeway: refresh accepts recently-expired tokens within its window
// ============================================================================

TEST(AuthJwtTest, ValidateJwtToken_Leeway_AcceptsRecentlyExpiredToken)
{
    // A negative lifetime mints a token already expired, so leeway is
    // exercised without sleeping.
    static constexpr int kExpiredSecondsAgo = 10;
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, -kExpiredSecondsAgo);

    RequestContext ctx;
    EXPECT_FALSE(ValidateJwtToken(token, kTestSecret, ctx))
        << "strict validation must reject an expired token";
    EXPECT_TRUE(ValidateJwtToken(token, kTestSecret, ctx, 86400))
        << "refresh leeway must accept a recently expired token";
}

TEST(AuthJwtTest, ValidateJwtToken_Leeway_RejectsTokenExpiredBeyondWindow)
{
    static constexpr int kExpiredSecondsAgo = 90000;  // 25h — past the 24h window
    const auto token = CreateJwtToken(kTestSecret, kTestUserId, kTestTenant, kTestOrg, -kExpiredSecondsAgo);

    RequestContext ctx;
    EXPECT_FALSE(ValidateJwtToken(token, kTestSecret, ctx, 86400));
}

// ============================================================================
// Permission checks: HasPermission grants only an exact match or the admin
// wildcard; nothing else.
// ============================================================================

TEST(AuthPermissionTest, HasPermission_ExactMatch_ReturnsTrue)
{
    RequestContext ctx;
    ctx.permissions = {"pos:operate", "orders:read"};

    EXPECT_TRUE(HasPermission(ctx, "pos:operate"));
    EXPECT_TRUE(HasPermission(ctx, "orders:read"));
}

TEST(AuthPermissionTest, HasPermission_AdminWildcard_GrantsEverything)
{
    RequestContext ctx;
    ctx.permissions = {std::string(kAdminWildcardPermission)};

    EXPECT_TRUE(HasPermission(ctx, "pos:operate"));
    EXPECT_TRUE(HasPermission(ctx, "anything:at_all"));
}

TEST(AuthPermissionTest, HasPermission_EmptyPermissionList_ReturnsFalse)
{
    RequestContext ctx;

    EXPECT_FALSE(HasPermission(ctx, "pos:operate"));
}

TEST(AuthPermissionTest, HasPermission_UnrelatedPermission_ReturnsFalse)
{
    RequestContext ctx;
    ctx.permissions = {"pos:operate"};

    EXPECT_FALSE(HasPermission(ctx, "pos:manage"));
    EXPECT_FALSE(HasPermission(ctx, "orders:read"));
    EXPECT_FALSE(HasPermission(ctx, "pos"));
}
