/**
 * @file       test_auth_login.cpp
 * @brief      Integration tests for auth handler priority override system
 * @date       2026-06-10
 * @author     Kenneth L. Hurley
 *
 * Tests the REGISTER_AUTH_HANDLER + REGISTER_ALL_AUTH_HANDLERS macro system:
 * - Generated stubs at priority 100
 * - Real handlers at priority 200
 * - Route() dispatches to highest priority
 * - GENIUS_TESTING_ENABLED skips registration
 */

#include <gtest/gtest.h>

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "Platform.hpp"
#include "singleton/PluginManager.hpp"
#include "singleton/CServiceLocator.hpp"
#include "singleton/IServiceLocator.hpp"
#include "storage/RocksDBEngine.hpp"
#include "storage/KeyBuilder.hpp"
#include "singleton/fnv1a.hpp"
#include "identity/auth_utils.hpp"
#include "identity/SessionStore.hpp"
#include "identity/identity_auth_handlers.hpp"
#include "base/DeploymentMode.hpp"
#include "base/http_error_status.hpp"
#include "base/http_status_for_result.hpp"
#include "nlohmann/json.hpp"

using json = nlohmann::json;
using namespace gnus::hash;
namespace fs = std::filesystem;

// ============================================================================
// 23.2-05 InfraGates substrate — BOTH infrastructure plugins reach this
// fixture through their registration entry points (Initialize). Each
// plugin .cpp is compiled into its OWN plugin-named namespace: the two
// files each define file-scope statics under the same names (g_storage,
// g_config, ...) so they cannot share one scope. The dlopen C-ABI entry
// point (EXPORT_PLUGIN's extern "C" CreatePlugin) cannot exist twice in
// one binary — this test never dlopens the plugins, so each include maps
// the export to a plain uniquely-named function; Initialize is the entry
// point the fixture actually drives. Their support classes are
// pre-included at GLOBAL scope so the plugin code binds to the SAME
// types the separately compiled support TUs define (tests/CMakeLists.txt
// adds those TUs to this target).
// ============================================================================

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#include <spdlog/spdlog.h>

// Guard-set at GLOBAL scope BEFORE the plugin includes below (their
// in-namespace include of this header must be a no-op, or the header's
// real EXPORT_PLUGIN would clobber the test override mid-include).
#include "singleton/PluginRegistration.hpp"
#include "archive/S3Client.hpp"
#include "archive/StreamingWorker.hpp"
#include "tunnel/BinaryDiscovery.hpp"
#include "tunnel/CloudflareClient.hpp"
#include "tunnel/SubprocessManager.hpp"

#undef EXPORT_PLUGIN
#define EXPORT_PLUGIN(ClassName) \
    IPlugin* TestCreate_##ClassName() { return new ClassName(); }
namespace archive_plugin_test
{
#include "archive/archive_plugin.cpp"
} // namespace archive_plugin_test

namespace tunnel_plugin_test
{
#include "tunnel/tunnel_plugin.cpp"
} // namespace tunnel_plugin_test
#undef EXPORT_PLUGIN

/// The plugin classes, for the fixture's registration helper.
using ArchivePlugin = archive_plugin_test::ArchivePlugin;
using TunnelPlugin = tunnel_plugin_test::TunnelPlugin;

// ============================================================================
// Stub handler — mimics auto-generated at priority 100
// ============================================================================

static std::string stub_login(
    const RequestContext& /*ctx*/,
    const std::string& /*method*/,
    const std::string& /*urlPath*/,
    const std::string& body)
{
    return body;  // just returns raw body (auto-generated behavior)
}

/// Stub users-create — mimics the generic CRUD handler: stores and returns
/// the body verbatim without contract-required defaults.
static std::string stub_users_create(
    const RequestContext& /*ctx*/,
    const std::string& /*method*/,
    const std::string& /*urlPath*/,
    const std::string& body)
{
    return body;  // verbatim (generic auto-generated behavior)
}

// ============================================================================
// Test Fixture
// ============================================================================

class AuthLoginTest : public ::testing::Test
{
protected:
    std::unique_ptr<RocksDBEngine> m_engine;
    PluginManager m_pm;
    CServiceLocator m_locator;
    fs::path m_tempPath;
    RequestContext m_ctx;
    /// D-03/Pitfall 4: the seed path is mode-gated; the pre-existing cases
    /// depend on the dev/test fixtures. Test mode is registered beside the
    /// test JwtSecret so mode-gating skips nothing for them.
    DeploymentMode m_testMode{DeploymentMode::Test};

    static inline const std::string kTestSecret = "test-secret-key-for-jwt-signing-32bytes!";
    static constexpr const char* kTestEmail = "admin@test.com";
    static constexpr const char* kTestPassword = "admin123";
    static constexpr int kOverridePriority = 200;
    /// Mirrors the handlers' kAdminRoleId (deterministic seeded id).
    static constexpr const char* kAdminRoleIdSeed =
        "adminrole00000000000000000000001";

    void SetUp() override
    {
        auto base = fs::current_path();
        auto timestamp = std::chrono::steady_clock::now()
            .time_since_epoch().count();
        m_tempPath = base / ("test_auth_login_" + std::to_string(timestamp));
        fs::create_directories(m_tempPath);

        auto result = RocksDBEngine::Create(m_tempPath.string());
        ASSERT_TRUE(result.has_value()) << "Failed to create engine: "
                                         << result.error().message();
        m_engine = std::move(result.value());

        m_locator.RegisterService(Fnv1a("PluginManager"), &m_pm);
        m_locator.RegisterService(Fnv1a("StorageEngine"), m_engine.get());
        m_locator.RegisterService(Fnv1a("JwtSecret"), const_cast<std::string*>(&kTestSecret));
        // Pitfall 4: Test mode beside the test JwtSecret — without this the
        // mode-gated seed path defaults to Production and every seed-dependent
        // pre-existing case fails.
        m_locator.RegisterService(Fnv1a("DeploymentMode"), &m_testMode);

        // Default caller: the tenant-default admin (wildcard permission).
        // Negative security tests override these to model narrower callers.
        m_ctx.tenantId = "default";
        m_ctx.permissions = {"*:*"};

        SeedUser(kTestEmail, kTestPassword, "user-test-001");

        // Register stub at priority 0 (simulates auto-generated baseline)
        m_pm.RegisterHandler("POST", "/api/v1/auth/login", "stub_login",
                             stub_login, "Identity", 0);
    }

    void TearDown() override
    {
        m_engine.reset();
        fs::remove_all(m_tempPath);
    }

    void SeedUser(const std::string& email,
                  const std::string& password,
                  const std::string& userId,
                  const json&        roles = json::array())
    {
        auto hashResult = HashPassword(password);
        ASSERT_FALSE(hashResult.salt.empty());

        static constexpr const char kHex[] = "0123456789abcdef";
        auto hexEncode = [](const auto& data)
        {
            std::string out;
            out.reserve(data.size() * 2);
            for (unsigned char b : data)
            {
                out += kHex[(b >> 4) & 0x0F];
                out += kHex[b & 0x0F];
            }
            return out;
        };

        json userJson;
        userJson["id"] = userId;
        userJson["email"] = email;
        userJson["display_name"] = "Test Admin";
        userJson["tenant_id"] = "default";
        userJson["organization_id"] = "default";
        userJson["status"] = "active";
        if (!roles.empty())
        {
            userJson["roles"] = roles;
        }
        userJson["created_at"] = "2026-01-01T00:00:00Z";
        userJson["updated_at"] = "2026-01-01T00:00:00Z";
        userJson["password_hash"] = hexEncode(hashResult.hash);
        userJson["password_salt"] = hexEncode(hashResult.salt);
        userJson["password_iterations"] = hashResult.iterations;

        auto userKey = KeyBuilder::Build("identity", "users", userId);
        ASSERT_TRUE(userKey.has_value());
        ASSERT_TRUE(m_engine->Put(userKey.value(), userJson.dump()));

        // A-20: the login index through the SAME normalized key the
        // production writers and login use (KeyBuilder::StripHyphens) —
        // a verbatim seed key diverges for any hyphenated email.
        auto emailKey = KeyBuilder::Build("identity", "users_by_email", email);
        ASSERT_TRUE(emailKey.has_value());
        ASSERT_TRUE(m_engine->Put(emailKey.value(), userId));
    }

    /// Puts a minimal user record WITHOUT hashing — for pagination tests
    /// that seed dozens of users (HashPassword per seed would dominate the
    /// runtime). Password fields are opaque strings nobody verifies here.
    void SeedRawUser(const std::string& userId)
    {
        json userJson;
        userJson["id"] = userId;
        userJson["email"] = userId + "@raw.test";
        userJson["display_name"] = userId;
        userJson["tenant_id"] = "default";
        userJson["organization_id"] = "default";
        userJson["status"] = "active";
        userJson["password_hash"] = "raw";
        userJson["password_salt"] = "raw";
        userJson["password_iterations"] = 1;

        auto key = KeyBuilder::Build("identity", "users", userId);
        ASSERT_TRUE(key.has_value());
        ASSERT_TRUE(m_engine->Put(key.value(), userJson.dump()));
    }

    /// Puts an arbitrary raw value under a user key — for malformed-record
    /// tolerance tests (non-JSON payloads, non-string id keys).
    void PutRawUserRecord(const std::string& userId, const std::string& rawValue)
    {
        auto key = KeyBuilder::Build("identity", "users", userId);
        ASSERT_TRUE(key.has_value());
        ASSERT_TRUE(m_engine->Put(key.value(), rawValue));
    }

    /// Overwrite one field of a stored user row (the record-mutation
    /// pattern) — how the status-enforcement cases seed the account status
    /// DIRECTLY (D-05 item 10: enforcement only, no status writer ships).
    void OverwriteUserField(const std::string& userId, const std::string& field,
                            const json& value)
    {
        auto key = KeyBuilder::Build("identity", "users", userId);
        ASSERT_TRUE(key.has_value());
        std::string stored;
        ASSERT_TRUE(m_engine->Get(key.value(), stored));
        json user = json::parse(stored);
        if (value.is_null())
        {
            user.erase(field);
        }
        else
        {
            user[field] = value;
        }
        ASSERT_TRUE(m_engine->Put(key.value(), user.dump()));
    }

    /// Put a contract-complete LIVE role row (B-J(c)): the resolvable shape
    /// the live permission resolution reads — identity/roles/<roleId> with
    /// a permissions array. Since 23.2-04 the id-less embedded snapshots
    /// reconcile to EMPTY permissions, so every positive grant fixture
    /// seeds resolvable live role rows.
    void PutLiveRole(const std::string& roleId,
                     const std::vector<std::string>& permissions)
    {
        json role;
        role["id"]              = roleId;
        role["name"]            = "role-" + roleId;
        role["permissions"]     = permissions;
        role["tenant_id"]       = "default";
        role["organization_id"] = "default";
        role["created_at"]      = "2026-01-01T00:00:00Z";
        role["updated_at"]      = "2026-01-01T00:00:00Z";
        role["scope"]           = "tenant";
        auto key = KeyBuilder::Build("identity", "roles", roleId);
        ASSERT_TRUE(key.has_value());
        ASSERT_TRUE(m_engine->Put(key.value(), role.dump()));
    }

    /// Seed a login-able user whose grants resolve from LIVE role rows
    /// (B-J(c): role_ids + real role records — the resolvable shape). One
    /// live role row is stored per (id, permissions) pair; the user doc
    /// carries the authoritative role_ids list plus the embedded display
    /// copies (the DefaultAdminRoles shape).
    void SeedUserWithLiveRoles(
        const std::string& email,
        const std::string& password,
        const std::string& userId,
        const std::vector<std::pair<std::string, std::vector<std::string>>>& roleSpecs)
    {
        json roles   = json::array();
        json roleIds = json::array();
        for (const auto& [roleId, permissions] : roleSpecs)
        {
            PutLiveRole(roleId, permissions);
            json embedded;
            embedded["id"]          = roleId;
            embedded["name"]        = "role-" + roleId;
            embedded["permissions"] = permissions;
            roles.push_back(embedded);
            roleIds.push_back(roleId);
        }
        SeedUser(email, password, userId, roles);
        auto userKey = KeyBuilder::Build("identity", "users", userId);
        ASSERT_TRUE(userKey.has_value());
        std::string stored;
        ASSERT_TRUE(m_engine->Get(userKey.value(), stored));
        json user  = json::parse(stored);
        user["role_ids"] = roleIds;
        ASSERT_TRUE(m_engine->Put(userKey.value(), user.dump()));
    }

    /// The caller context the middleware would build from an access token:
    /// userId + sessionId (plus every claim ValidateJwtToken extracts).
    /// PutLiveRole with an explicit scope and organization (23.2-05): the
    /// assignment gate reads the LIVE record's scope, so the gate fixtures
    /// must pin scope/organization per case instead of relying on the
    /// default "tenant"/"default" stamp.
    void PutLiveRoleScoped(const std::string& roleId,
                           const std::vector<std::string>& permissions,
                           const std::string& scope,
                           const std::string& organizationId)
    {
        json role;
        role["id"]              = roleId;
        role["name"]            = "role-" + roleId;
        role["permissions"]     = permissions;
        role["tenant_id"]       = "default";
        role["organization_id"] = organizationId;
        role["created_at"]      = "2026-01-01T00:00:00Z";
        role["updated_at"]      = "2026-01-01T00:00:00Z";
        role["scope"]           = scope;
        auto key = KeyBuilder::Build("identity", "roles", roleId);
        ASSERT_TRUE(key.has_value());
        ASSERT_TRUE(m_engine->Put(key.value(), role.dump()));
    }

    /// Seed a CALLER user record plus its live role row and point m_ctx at
    /// it (23.2-05): the assignment gate resolves the caller's OWN live
    /// roles for provenance (B-G), so positive-control callers must be
    /// establishable. The test still sets m_ctx.permissions itself (the
    /// route grants plus every delegated permission — the ceiling reads
    /// the flattened claim, the provenance reads these live rows).
    void SeedCaller(const std::string& callerId,
                    const std::string& organizationId,
                    const std::string& callerRoleId,
                    const std::vector<std::string>& callerPermissions,
                    const std::string& callerScope)
    {
        PutLiveRoleScoped(callerRoleId, callerPermissions, callerScope, organizationId);
        json user;
        user["id"]              = callerId;
        user["email"]           = callerId + "@caller.test";
        user["display_name"]    = callerId;
        user["tenant_id"]       = "default";
        user["organization_id"] = organizationId;
        user["status"]          = "active";
        json embedded;
        embedded["id"]          = callerRoleId;
        embedded["name"]        = "role-" + callerRoleId;
        embedded["permissions"] = callerPermissions;
        user["roles"]           = json::array({embedded});
        user["role_ids"]        = json::array({callerRoleId});
        user["created_at"]      = "2026-01-01T00:00:00Z";
        user["updated_at"]      = "2026-01-01T00:00:00Z";
        auto key = KeyBuilder::Build("identity", "users", callerId);
        ASSERT_TRUE(key.has_value());
        ASSERT_TRUE(m_engine->Put(key.value(), user.dump()));
        m_ctx.userId         = callerId;
        m_ctx.organizationId = organizationId;
    }

    /// 23.2-05 InfraGates: register BOTH infrastructure plugins on the
    /// fixture's PluginManager through their real registration entry
    /// points (Initialize) with the locator carrying the storage engine —
    /// their admin routes then dispatch through m_pm.Route exactly as the
    /// server dispatches them.
    void InitInfrastructurePlugins()
    {
        auto archive = std::make_shared<ArchivePlugin>();
        m_pm.RegisterPlugin(archive, archive_plugin_test::kArchivePluginPriority,
            {"/api/v1/admin/archive/configure",
             "/api/v1/admin/archive/status",
             "/api/v1/admin/archive/pause",
             "/api/v1/admin/archive/resume",
             "/api/v1/admin/archive/test"});
        ASSERT_TRUE(archive->Initialize(m_locator));

        auto tunnel = std::make_shared<TunnelPlugin>();
        m_pm.RegisterPlugin(tunnel, tunnel_plugin_test::kTunnelPluginPriority,
            {"/api/v1/admin/tunnel/configure",
             "/api/v1/admin/tunnel/status",
             "/api/v1/admin/tunnel/start",
             "/api/v1/admin/tunnel/stop",
             "/api/v1/admin/tunnel/restart",
             "/api/v1/admin/tunnel/logs",
             "/api/v1/admin/tunnel/setup"});
        ASSERT_TRUE(tunnel->Initialize(m_locator));
    }

    /// The normalized login-index key for an email (the A-20 one-home key
    /// — the same representation production writers and login use).
    static std::string TestEmailIndexKey(const std::string& email)
    {
        return KeyBuilder::Build("identity", "users_by_email", email).value();
    }

    RequestContext CtxFromAccessToken(const std::string& accessToken)
    {
        RequestContext ctx;
        EXPECT_TRUE(ValidateJwtToken(accessToken, kTestSecret, ctx));
        return ctx;
    }

    /// Registers real auth handler at priority 200, overriding stub at 100
    void RegisterRealLogin()
    {
        // For test simplicity, provide a thin real handler inline
        auto real_login = [this](
            const RequestContext& /*ctx*/,
            const std::string& /*method*/,
            const std::string& /*urlPath*/,
            const std::string& body) -> std::string
        {
            json req = json::parse(body);
            std::string email = req["email"].get<std::string>();
            std::string password = req["password"].get<std::string>();

            // A-20: same normalized login-index key as the production
            // writers (one home for the identity rule).
            auto emailKey = KeyBuilder::Build("identity", "users_by_email", email);
            std::string userId;
            if (!emailKey.has_value() || !m_engine->Get(emailKey.value(), userId))
            {
                return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
            }

            auto ukr = KeyBuilder::Build("identity", "users", userId);
            if (!ukr.has_value())
            {
                return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
            }
            std::string userStr;
            if (!m_engine->Get(ukr.value(), userStr))
            {
                return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
            }

            json userJson = json::parse(userStr);
            // Build PasswordHash from stored fields and verify
            PasswordHash stored;
            if (userJson.contains("password_hash") && userJson.contains("password_salt"))
            {
                auto hexDecode = [](const std::string& hex) -> std::string {
                    if (hex.size() % 2 != 0) return {};
                    auto hv = [](char c) -> int {
                        if (c >= '0' && c <= '9') return c - '0';
                        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                        return -1;
                    };
                    std::string r;
                    for (size_t i = 0; i < hex.size(); i += 2) {
                        int hi = hv(hex[i]), lo = hv(hex[i+1]);
                        if (hi < 0 || lo < 0) return {};
                        r += static_cast<char>((hi << 4) | lo);
                    }
                    return r;
                };
                std::string hashBin = hexDecode(userJson["password_hash"].get<std::string>());
                std::string saltBin = hexDecode(userJson["password_salt"].get<std::string>());
                stored.hash.assign(hashBin.begin(), hashBin.end());
                stored.salt.assign(saltBin.begin(), saltBin.end());
                stored.iterations = userJson.value("password_iterations", 100000);
            }
            if (!VerifyPassword(password, stored))
            {
                return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
            }

            std::string token = CreateJwtToken(
                kTestSecret, userId, userJson.value("tenant_id", ""),
                userJson.value("organization_id", ""), 3600);

            json response;
            response["access_token"] = token;
            response["token_type"] = "Bearer";
            response["expires_in"] = 3600;
            response["user"] = userJson;
            return response.dump();
        };

        m_pm.RegisterHandler(
            "POST", "/api/v1/auth/login", "real_login",
            HandlerFn(real_login), "IdentityAuth", kOverridePriority);
    }

    /// Registers a stub users-list at priority 0 that mimics the generated
    /// listUsers stub: raw prefix scan with tenant backfill, NO password
    /// stripping, NO role-contract normalization — the observed live defect
    /// shape of GET /api/v1/users.
    void RegisterStubUsersList()
    {
        auto stub_list = [this](
            const RequestContext& /*ctx*/,
            const std::string& /*method*/,
            const std::string& /*urlPath*/,
            const std::string& /*body*/) -> std::string
        {
            auto scanResult = m_engine->Scan(
                KeyBuilder::MakePrefix("identity", "users"));
            json result = json::array();
            for (const auto& [k, v] : scanResult)
            {
                json item = json::parse(v);
                if (!item.contains("tenant_id")) { item["tenant_id"] = "default"; }
                if (!item.contains("organization_id")) { item["organization_id"] = "default"; }
                result.push_back(item);
            }
            json response;
            response["data"] = result;
            json pagination;
            pagination["limit"] = 50;
            pagination["has_more"] = false;
            response["pagination"] = pagination;
            return response.dump();
        };

        m_pm.RegisterHandler(
            "GET", "/api/v1/users", "stub_users_list",
            HandlerFn(stub_list), "Identity", 0);
    }

    /// Registers leaky item-route stubs at priority 0, mirroring the
    /// generated getUser/updateUser (raw stored record verbatim, legacy
    /// roles shape, no stripping) — the observed defect shape of the item
    /// routes that the users_get/users_update overrides must beat.
    void RegisterStubUsersItemRoutes()
    {
        auto stub_get = [this](
            const RequestContext& /*ctx*/,
            const std::string& /*method*/,
            const std::string& urlPath,
            const std::string& /*body*/) -> std::string
        {
            const std::string id = urlPath.substr(urlPath.rfind('/') + 1);
            auto key = KeyBuilder::Build("identity", "users", id);
            if (!key.has_value()) { return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})"; }
            std::string value;
            if (!m_engine->Get(key.value(), value))
            {
                return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
            }
            return value; // raw stored record — password material included
        };
        auto stub_update = [this](
            const RequestContext& /*ctx*/,
            const std::string& /*method*/,
            const std::string& urlPath,
            const std::string& body) -> std::string
        {
            const std::string id = urlPath.substr(urlPath.rfind('/') + 1);
            auto key = KeyBuilder::Build("identity", "users", id);
            if (!key.has_value()) { return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})"; }
            std::string existing;
            if (!m_engine->Get(key.value(), existing))
            {
                return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
            }
            json updated = json::parse(existing);
            updated.update(json::parse(body));
            m_engine->Put(key.value(), updated.dump());
            return updated.dump(); // raw merged record — no stripping
        };

        m_pm.RegisterHandler(
            "GET", "/api/v1/users/{userId}", "stub_users_get",
            HandlerFn(stub_get), "Identity", 0);
        m_pm.RegisterHandler(
            "PATCH", "/api/v1/users/{userId}", "stub_users_update",
            HandlerFn(stub_update), "Identity", 0);
    }
};

// ============================================================================
// Priority Override Tests
// ============================================================================

TEST_F(AuthLoginTest, PriorityOverride_RealHandlerWins)
{
    RegisterRealLogin();

    json body;
    body["email"] = kTestEmail;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    // Real handler returns JWT (access_token), stub would return raw body
    EXPECT_TRUE(data.contains("access_token"))
        << "Stub at priority 0 was dispatched — real handler at 200 should win";
    EXPECT_FALSE(data.contains("error")) << "Unexpected error: " << response;
}

TEST_F(AuthLoginTest, PriorityOverride_StubWinsWhenNoOverride)
{
    // Don't call RegisterRealLogin — only stub at priority 100
    json body;
    body["email"] = kTestEmail;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    // Stub returns raw body — no access_token
    EXPECT_FALSE(data.contains("access_token"));
    EXPECT_EQ(kTestEmail, data["email"].get<std::string>());
}

TEST_F(AuthLoginTest, PriorityOverride_WrongPassword_ReturnsError)
{
    RegisterRealLogin();

    json body;
    body["email"] = kTestEmail;
    body["password"] = "wrong";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_CREDENTIALS", data["error"]["code"].get<std::string>());
}

TEST_F(AuthLoginTest, PriorityOverride_UnknownUser_ReturnsError)
{
    RegisterRealLogin();

    json body;
    body["email"] = "nobody@test.com";
    body["password"] = "x";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_CREDENTIALS", data["error"]["code"].get<std::string>());
}

// ============================================================================
// GENIUS_TESTING_ENABLED flag test
// ============================================================================

TEST_F(AuthLoginTest, TestingFlag_PreventsOverrideRegistration)
{
    // Simulate: GENIUS_TESTING_ENABLED = true
    // In the real system, REGISTER_ALL_AUTH_HANDLERS checks this flag
    // and skips registration when true. Stubs at priority 100 remain active.
    // We verify this by NOT calling RegisterRealLogin (simulating skip).

    bool testingEnabled = true;
    if (testingEnabled)
    {
        // Don't register real handler — stubs stay active for mocking
        SUCCEED() << "Testing mode: auth override registration skipped";
    }

    json body;
    body["email"] = kTestEmail;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    // Stub at priority 100 is active (no override)
    EXPECT_FALSE(data.contains("access_token"));
}

// ============================================================================
// Unhappy-Path Login Tests — empty credentials, missing fields, malformed body
// ============================================================================

TEST_F(AuthLoginTest, RealLogin_EmptyEmail_ReturnsInvalidCredentials)
{
    RegisterRealLogin();

    json body;
    body["email"] = std::string("");  // explicitly empty
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    // No user is keyed under "identity/users_by_email/" (empty email),
    // so the lookup misses and the handler returns INVALID_CREDENTIALS.
    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_CREDENTIALS", data["error"]["code"].get<std::string>());
}

TEST_F(AuthLoginTest, RealLogin_EmptyPassword_ReturnsInvalidCredentials)
{
    RegisterRealLogin();

    json body;
    body["email"] = kTestEmail;
    body["password"] = std::string("");  // explicitly empty

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    // The seeded user's hash was derived from a non-empty password, so an
    // empty plaintext must fail PBKDF2 verification.
    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_CREDENTIALS", data["error"]["code"].get<std::string>());
}

TEST_F(AuthLoginTest, RealLogin_EmptyEmailAndEmptyPassword_ReturnsInvalidCredentials)
{
    RegisterRealLogin();

    json body;
    body["email"]    = std::string("");
    body["password"] = std::string("");

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_CREDENTIALS", data["error"]["code"].get<std::string>());
}

TEST_F(AuthLoginTest, RealLogin_MalformedJsonBody_ThrowsAndPropagates)
{
    RegisterRealLogin();

    // The real_login handler invokes json::parse(body) with no try/catch,
    // and PluginManager::Route does not catch handler exceptions. A malformed
    // body therefore propagates as a nlohmann::json::parse_error. This test
    // documents the current behavior: callers must send valid JSON or the
    // process terminates the request with an uncaught exception.
    EXPECT_THROW(
        {
            m_pm.Route(m_ctx, "POST", "/api/v1/auth/login",
                       "this is not json {{{");
        },
        nlohmann::json::exception);
}

TEST_F(AuthLoginTest, RealLogin_MissingEmailField_ThrowsAndPropagates)
{
    RegisterRealLogin();

    // A well-formed JSON body that omits the "email" field causes
    // req["email"] (operator[]) to throw. Documents that the handler does
    // not pre-validate presence of required fields.
    json body;
    body["password"] = kTestPassword;
    // note: no "email" key

    EXPECT_THROW(
        {
            m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
        },
        nlohmann::json::exception);
}

TEST_F(AuthLoginTest, StubLogin_EmptyCredentialsBody_EchoesBody)
{
    // Without the real override registered, the stub at priority 0 echoes
    // the raw body back. An empty body is valid stub input.
    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", "");

    // Stub returns the body verbatim — empty in, empty out.
    EXPECT_TRUE(response.empty());
}

// ============================================================================
// Users Create Override Tests
//
// Regression (7da1328 relocation): the hand-written identity createUser
// (4d8144a) set status="active"; the generic CRUD handler that took over
// POST /api/v1/users stores/returns the body verbatim. The User response
// schema requires "status", so every created user broke client parsing.
// ============================================================================

TEST_F(AuthLoginTest, UsersCreate_WithoutOverride_BodyLacksStatus)
{
    // Baseline documenting the regression: only the generic stub (priority 0)
    // is registered — the response has no "status".
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);

    json body;
    body["email"] = "nostatus@test.com";
    body["display_name"] = "No Status";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);

    EXPECT_FALSE(data.contains("status"))
        << "Generic handler echoed the body — status must come from the override";
}

TEST_F(AuthLoginTest, UsersCreate_Override_SetsStatusAndRequiredFields)
{
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["email"] = "override@test.com";
    body["display_name"] = "Override User";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);

    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("active", data.value("status", ""))
        << "status is required by the User schema and must default to active";
    EXPECT_EQ("Override User", data["display_name"].get<std::string>());
    EXPECT_FALSE(data.value("id", "").empty());
    EXPECT_EQ(m_ctx.tenantId, data.value("tenant_id", std::string()));
    EXPECT_EQ(m_ctx.organizationId, data.value("organization_id", std::string()));
    EXPECT_FALSE(data.value("created_at", "").empty());
    EXPECT_EQ(data["created_at"], data["updated_at"]);
}

TEST_F(AuthLoginTest, UsersCreate_Override_DisplayNameFallsBackToEmail)
{
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["email"] = "fallback@test.com";
    // no display_name — handler must tolerate and fall back (4d8144a behavior)

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);

    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("fallback@test.com", data["display_name"].get<std::string>());
}

TEST_F(AuthLoginTest, UsersCreate_Override_MissingEmail_ReturnsInvalidRequest)
{
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["display_name"] = "No Email";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);

    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_REQUEST", data["error"]["code"].get<std::string>());
}

TEST_F(AuthLoginTest, UsersCreate_Override_NonStringEmail_ReturnsInvalidRequest)
{
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);

    // A non-string email used to throw json::type_error
    // through PluginManager::Route and terminate the request; the handler
    // must answer INVALID_REQUEST instead.
    json body;
    body["email"] = 7;
    body["display_name"] = "Numeric Email";

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);

    EXPECT_TRUE(data.contains("error"));
    EXPECT_EQ("INVALID_REQUEST", data["error"]["code"].get<std::string>());
}

// ============================================================================
// Users List Override + roles seed: GET /api/v1/users must
// satisfy the regenerated Dart client's checked contracts — every embedded
// roles entry carries ALL of id/tenant_id/organization_id/created_at/
// updated_at/name/scope (Role.fromJson $checkKeys) and no password material
// survives serialization — and the identity/roles prefix gets a canonical
// admin role so the admin Role List screen is not empty.
// ============================================================================

TEST_F(AuthLoginTest, UsersList_Override_NormalizesRolesAndStripsPasswords)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("legacy-roles@test.com", kTestPassword, "user-legacy-001",
             json::array({
                 json{{"name", "admin"},
                      {"permissions", json::array({"*:*"})}},
             }));

    std::string response = m_pm.Route(m_ctx, "GET", "/api/v1/users", "");
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;

    ASSERT_TRUE(data.contains("data")) << response;
    ASSERT_TRUE(data.at("data").is_array()) << response;
    const json* listed = nullptr;
    for (const auto& item : data.at("data"))
    {
        if (item.value("id", "") == "user-legacy-001") { listed = &item; }
    }
    ASSERT_NE(nullptr, listed)
        << "seeded legacy-shape user must appear in the list: " << response;

    // No password material on the wire.
    EXPECT_FALSE(listed->contains("password_hash"));
    EXPECT_FALSE(listed->contains("password_salt"));
    EXPECT_FALSE(listed->contains("password_iterations"));

    // Role.fromJson $checkKeys required list, in full.
    ASSERT_TRUE(listed->contains("roles")) << response;
    ASSERT_TRUE(listed->at("roles").is_array()) << response;
    ASSERT_GE(listed->at("roles").size(), 1u) << response;
    const json& role = listed->at("roles").at(0);
    for (const char* key : {"id", "tenant_id", "organization_id",
                            "created_at", "updated_at", "name", "scope"})
    {
        EXPECT_TRUE(role.contains(key))
            << "Role.fromJson requires '" << key << "': " << role.dump();
    }
    // Authorization data passes through verbatim (ACL-CONTRACT-01 unchanged).
    EXPECT_EQ("admin", role.value("name", ""));
    EXPECT_EQ(json::array({"*:*"}), role.at("permissions"));

    ASSERT_TRUE(data.contains("pagination")) << response;
    EXPECT_TRUE(data.at("pagination").contains("limit")) << response;
    EXPECT_TRUE(data.at("pagination").contains("has_more")) << response;
}

TEST_F(AuthLoginTest, UsersList_Override_ToleratesMissingRoles)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    // user-test-001 (SetUp) was stored with NO roles key at all — the list
    // must surface it, never fail to parse.

    std::string response = m_pm.Route(m_ctx, "GET", "/api/v1/users", "");
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    ASSERT_TRUE(data.at("data").is_array()) << response;

    bool found = false;
    for (const auto& item : data.at("data"))
    {
        if (item.value("id", "") == "user-test-001")
        {
            found = true;
            EXPECT_FALSE(item.contains("password_hash"));
            if (item.contains("roles"))
            {
                EXPECT_TRUE(item.at("roles").is_array())
                    << "roles must be an array when present: " << item.dump();
            }
        }
    }
    EXPECT_TRUE(found)
        << "stored user without a roles key must still be listed: " << response;
}

// ============================================================================
// Users List Pagination (WR-02: the pagination logic shipped with zero test
// coverage) + malformed-record tolerance (WR-01's type-safe id read).
// ============================================================================

TEST_F(AuthLoginTest, UsersList_Pagination_PagesChainGaplessAndDuplicateFree)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    // SetUp's user-test-001 + init's touch-pos PIN user + 58 raw users
    // = 60 total; ids sort lexicographically
    // ("pin_user_*" < "user-page-*" < "user-test-001").
    for (int i = 2; i <= 59; ++i)
    {
        char id[32];
        std::snprintf(id, sizeof(id), "user-page-%03d", i);
        SeedRawUser(id);
    }

    m_ctx.queryString = "limit=50";
    auto page1 = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    ASSERT_FALSE(page1.contains("error")) << page1.dump();
    ASSERT_EQ(50u, page1.at("data").size()) << page1.dump();
    EXPECT_TRUE(page1.at("pagination").at("has_more").get<bool>());
    ASSERT_TRUE(page1.at("pagination").contains("next_cursor")) << page1.dump();
    const std::string next1 =
        page1.at("pagination").at("next_cursor").get<std::string>();
    // next_cursor is the id of the LAST row on this page — the resume point.
    EXPECT_EQ(page1.at("data").at(49).at("id").get<std::string>(), next1);

    m_ctx.queryString = "limit=50&cursor=" + next1;
    auto page2 = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    ASSERT_FALSE(page2.contains("error")) << page2.dump();
    ASSERT_EQ(10u, page2.at("data").size()) << page2.dump();
    // End of list: has_more false and NO next_cursor key (absent, not null).
    EXPECT_FALSE(page2.at("pagination").at("has_more").get<bool>());
    EXPECT_FALSE(page2.at("pagination").contains("next_cursor"));

    // Union across pages is gapless and duplicate-free: 60 distinct ids,
    // every page-2 id strictly after the cursor, none of page 1's past it.
    std::set<std::string> ids;
    for (const auto& item : page1.at("data"))
    {
        ids.insert(item.at("id").get<std::string>());
        EXPECT_LE(item.at("id").get<std::string>(), next1);
    }
    for (const auto& item : page2.at("data"))
    {
        ids.insert(item.at("id").get<std::string>());
        EXPECT_GT(item.at("id").get<std::string>(), next1);
    }
    EXPECT_EQ(60u, ids.size());
}

TEST_F(AuthLoginTest, UsersList_Pagination_LimitParsingCapAndFallbacks)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    // 260 raw users + SetUp's user-test-001 = 261 — enough to observe the
    // limit=250 cap (the contract's maximum), not just the default.
    for (int i = 0; i < 260; ++i)
    {
        char id[32];
        std::snprintf(id, sizeof(id), "user-cap-%03d", i);
        SeedRawUser(id);
    }

    const auto dataSizeFor = [this](const std::string& query) {
        m_ctx.queryString = query;
        auto resp = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
        EXPECT_FALSE(resp.contains("error")) << query << ": " << resp.dump();
        return std::make_pair(resp.at("data").size(),
                              resp.at("pagination").at("limit").get<unsigned int>());
    };

    // Cap: limit=300 serves at most 250 and reports the effective limit.
    auto [capped, capLimit] = dataSizeFor("limit=300");
    EXPECT_EQ(250u, capped);
    EXPECT_EQ(250u, capLimit);

    // Fallbacks: non-numeric, negative, and zero all serve the default 50.
    EXPECT_EQ(50u, dataSizeFor("limit=abc").first);
    EXPECT_EQ(50u, dataSizeFor("limit=-1").first);
    EXPECT_EQ(50u, dataSizeFor("limit=0").first);
    // Absent limit: default 50.
    EXPECT_EQ(50u, dataSizeFor("").first);
}

TEST_F(AuthLoginTest, UsersList_MalformedRecordsSkippedNotFatal)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);

    // Non-JSON payload under a user key — the parse guard skips it.
    PutRawUserRecord("user-broken-json", "this is not json {{{");
    // JSON record whose id key holds a number — storable today via the
    // generic update stub's body merge; WR-01: must not throw type_error.
    PutRawUserRecord("user-broken-id", R"({"id":123,"email":"x@y.z"})");
    // JSON record whose tenant_id holds a number — G1-05: RowTenantId's
    // value() throws type_error on it, so the tenant read must sit inside
    // the per-record try; the row is skipped, not fatal for the list.
    PutRawUserRecord("user-broken-tenant", R"({"id":"user-broken-tenant","tenant_id":123})");
    // JSON record whose tenant_id holds a number — G1-05: RowTenantId's
    // value() throws type_error on it, so the tenant read must sit inside
    // the per-record try; the row is skipped, not fatal for the list.
    PutRawUserRecord("user-broken-tenant", R"({"id":"user-broken-tenant","tenant_id":123})");

    m_ctx.queryString = "";
    auto resp = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    ASSERT_TRUE(resp.at("data").is_array());

    // SetUp's valid user still listed; neither malformed record is.
    // Type-safe id read in the verification loop too — the same
    // value()-on-non-string trap WR-01 fixed in the handler.
    bool found = false;
    for (const auto& item : resp.at("data"))
    {
        ASSERT_TRUE(item.contains("id")) << resp.dump();
        ASSERT_TRUE(item.at("id").is_string())
            << "non-string ids must never reach the wire: " << item.dump();
        const std::string id = item.at("id").get<std::string>();
        if (id == "user-test-001") { found = true; }
        EXPECT_NE("user-broken-json", id);
        EXPECT_NE("user-broken-id", id);
        EXPECT_NE("user-broken-tenant", id);
        EXPECT_NE("user-broken-tenant", id);
    }
    EXPECT_TRUE(found) << "valid user must survive malformed neighbors: "
                       << resp.dump();
}

// ============================================================================
// Users Item-Route Overrides (CR-01: GET/PATCH /api/v1/users/{userId} must
// not leak password material and must emit the contract-complete role shape)
// ============================================================================

TEST_F(AuthLoginTest, UsersGet_ItemRoute_StripsPasswordsAndNormalizesRoles)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("item-get@test.com", kTestPassword, "user-item-001",
             json::array({
                 json{{"name", "admin"},
                      {"permissions", json::array({"*:*"})}},
             }));

    auto resp = json::parse(
        m_pm.Route(m_ctx, "GET", "/api/v1/users/user-item-001", ""));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    ASSERT_EQ("user-item-001", resp.at("id").get<std::string>());

    // T-o39-01 on the item route: no password material on the wire.
    EXPECT_FALSE(resp.contains("password_hash")) << resp.dump();
    EXPECT_FALSE(resp.contains("password_salt")) << resp.dump();
    EXPECT_FALSE(resp.contains("password_iterations")) << resp.dump();

    // Role.fromJson contract, in full, on the single-user fetch.
    ASSERT_TRUE(resp.contains("roles")) << resp.dump();
    const json& role = resp.at("roles").at(0);
    for (const char* key : {"id", "tenant_id", "organization_id",
                            "created_at", "updated_at", "name", "scope"})
    {
        EXPECT_TRUE(role.contains(key))
            << "Role.fromJson requires '" << key << "': " << role.dump();
    }
}

TEST_F(AuthLoginTest, UsersGet_ItemRoute_UnknownUserNotFound)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);

    auto resp = json::parse(
        m_pm.Route(m_ctx, "GET", "/api/v1/users/user-never-seeded", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("NOT_FOUND", resp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, UsersUpdate_ItemRoute_StripsPasswordsAndRefusesInjection)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("item-update@test.com", kTestPassword, "user-item-002",
             json::array({
                 json{{"name", "admin"},
                      {"permissions", json::array({"*:*"})}},
             }));

    const std::string body =
        R"({"display_name":"Renamed","password_hash":"evil",)"
        R"("password_salt":"evil","password_iterations":1})";
    auto resp = json::parse(
        m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-item-002", body));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("Renamed", resp.at("display_name").get<std::string>());

    // Response copy: no password material, roles normalized.
    EXPECT_FALSE(resp.contains("password_hash")) << resp.dump();
    EXPECT_FALSE(resp.contains("password_salt")) << resp.dump();
    EXPECT_FALSE(resp.contains("password_iterations")) << resp.dump();
    const json& role = resp.at("roles").at(0);
    for (const char* key : {"id", "tenant_id", "organization_id",
                            "created_at", "updated_at", "name", "scope"})
    {
        EXPECT_TRUE(role.contains(key))
            << "Role.fromJson requires '" << key << "': " << role.dump();
    }

    // Stored record: STILL carries the ORIGINAL password (login keeps
    // working) and never took the injected values.
    auto key = KeyBuilder::Build("identity", "users", "user-item-002");
    ASSERT_TRUE(key.has_value());
    std::string stored;
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    json storedJson = json::parse(stored);
    EXPECT_TRUE(storedJson.contains("password_hash"));
    EXPECT_NE("evil", storedJson.value("password_hash", std::string()));
    EXPECT_NE("evil", storedJson.value("password_salt", std::string()));
    EXPECT_EQ("Renamed", storedJson.value("display_name", std::string()));
}

// ============================================================================
// Identity route hardening (PR #49 review): permission gates, tenant
// isolation, and the UserUpdate allowlist — negative security tests.
// ============================================================================

TEST_F(AuthLoginTest, UsersList_ForbiddenWithoutPermission)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear(); // authenticated caller, no role permissions

    auto resp = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("FORBIDDEN", resp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, UsersGet_ItemRoute_ForbiddenWithoutPermission)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear();

    auto resp = json::parse(
        m_pm.Route(m_ctx, "GET", "/api/v1/users/user-test-001", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("FORBIDDEN", resp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, UsersList_TenantIsolation_OtherTenantHidden)
{
    RegisterStubUsersList();
    init_identity_overrides(&m_pm, m_locator);
    // A row belonging to another tenant — raw write (SeedUser stamps
    // tenant "default" unconditionally).
    PutRawUserRecord("user-other-tenant",
        R"({"id":"user-other-tenant","email":"x@other.test","tenant_id":"other"})");

    auto resp = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    for (const auto& item : resp.at("data"))
    {
        EXPECT_NE("user-other-tenant", item.value("id", std::string()))
            << "another tenant's user must never be listed: " << resp.dump();
    }
    // The caller's own tenant rows are still served.
    bool found = false;
    for (const auto& item : resp.at("data"))
    {
        if (item.value("id", std::string()) == "user-test-001") { found = true; }
    }
    EXPECT_TRUE(found) << "same-tenant user must still be listed: " << resp.dump();
}

TEST_F(AuthLoginTest, UsersGet_ItemRoute_CrossTenantIsNotFound)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    PutRawUserRecord("user-other-tenant",
        R"({"id":"user-other-tenant","email":"x@other.test","tenant_id":"other"})");

    auto resp = json::parse(
        m_pm.Route(m_ctx, "GET", "/api/v1/users/user-other-tenant", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    // Cross-tenant rows are indistinguishable from missing ones — no oracle.
    EXPECT_EQ("NOT_FOUND", resp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, UsersUpdate_ItemRoute_CrossTenantIsNotFoundAndUntouched)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    PutRawUserRecord("user-other-tenant",
        R"({"id":"user-other-tenant","email":"x@other.test","tenant_id":"other"})");

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-other-tenant",
        R"({"email":"stolen@evil.test"})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("NOT_FOUND", resp.at("error").at("code").get<std::string>());

    // Stored row untouched by the cross-tenant attempt.
    auto key = KeyBuilder::Build("identity", "users", "user-other-tenant");
    ASSERT_TRUE(key.has_value());
    std::string stored;
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    EXPECT_EQ("x@other.test", json::parse(stored).value("email", std::string()));
}

TEST_F(AuthLoginTest, UsersUpdate_ItemRoute_AllowlistProtectsServerOwnedFields)
{
    RegisterStubUsersItemRoutes();
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("allowlist@test.com", kTestPassword, "user-allow-001");

    // Attempt to rewrite identity, tenancy, roles, and credentials.
    const std::string body =
        R"({"display_name":"Legit Rename",)"
        R"("id":"forged-id","tenant_id":"other","organization_id":"other",)"
        R"("roles":[{"name":"admin"}],"role":"admin",)"
        R"("password_hash":"evil","password_salt":"evil","password_iterations":1,)"
        R"("created_at":"1999-01-01T00:00:00Z"})";
    auto resp = json::parse(
        m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-allow-001", body));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();

    // The contract field applies.
    EXPECT_EQ("Legit Rename", resp.at("display_name").get<std::string>());
    // Server-owned fields keep their stored values on the wire AND in
    // storage — only UserUpdate's fields (email, display_name, person_id,
    // role_ids, status) are patchable.
    auto key = KeyBuilder::Build("identity", "users", "user-allow-001");
    ASSERT_TRUE(key.has_value());
    std::string stored;
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    json s = json::parse(stored);
    EXPECT_EQ("user-allow-001", s.value("id", std::string()));
    EXPECT_EQ("default", s.value("tenant_id", std::string()));
    EXPECT_EQ("default", s.value("organization_id", std::string()));
    EXPECT_EQ("active", s.value("status", std::string()));
    EXPECT_NE("1999-01-01T00:00:00Z", s.value("created_at", std::string()));
    EXPECT_NE("evil", s.value("password_hash", std::string()));
    // Stored roles are whatever the seed wrote (absent when the seed
    // carried none) — never the request's forged inline shape.
    EXPECT_FALSE(
        s.contains("roles")
        && s.at("roles") == json::array({json{{"name", "admin"}}}))
        << "forged roles must never be stored: " << s.dump();
}

// The Restaurant spec owns the POS capability vocabulary. Identity compiles
// the POS role seeding in only where the generated pos_capabilities.hpp is on
// the include path (a bare standalone clone has no spec); the tests that
// depend on the seeded roles follow the same switch.
#if __has_include("pos_capabilities.hpp")
inline constexpr unsigned int kSeededPosRoles = 2;
#else
inline constexpr unsigned int kSeededPosRoles = 0;
#endif

/// The parent build generates pos_capabilities.hpp before compiling the
/// scaffold, so its identity plugin must carry the POS role seeding.
#if defined(SCAFFOLD_PARENT_BUILD)
TEST(PosRoleSeeding, IsCompiledIntoTheParentBuild)
{
    EXPECT_EQ(2u, kSeededPosRoles)
        << "pos_capabilities.hpp is generated for the parent build: identity must compile the POS role seeding";
}
#endif

#if __has_include("pos_capabilities.hpp")
TEST_F(AuthLoginTest, PosDefaultsRespectTenantNamesCanonicalRowsAndDeletedBindings)
{
    const auto roleKey = [](const std::string& id) {
        return KeyBuilder::Build("identity", "roles", id).value();
    };
    const auto userKey = KeyBuilder::Build("identity", "users", "member").value();
    const json member = {{"id", "member"}, {"tenant_id", "a-b"}, {"role_ids", {"floor-role612d62"}}};
    ASSERT_TRUE(m_engine->Put(userKey, member.dump()));
    const json renamed = {{"id", "managerrole612d62"}, {"tenant_id", "a-b"}, {"name", "lead"},
                          {"permissions", {"view_orders"}}};
    ASSERT_TRUE(m_engine->Put(roleKey("managerrole612d62"), renamed.dump()));
    const json other = {{"id", "other"}, {"tenant_id", "ab"}, {"name", "floor"}};
    ASSERT_TRUE(m_engine->Put(roleKey("other"), other.dump()));
    const json collision = {{"id", "managerrole6162"}, {"tenant_id", "foreign"}, {"name", "reserved"}};
    ASSERT_TRUE(m_engine->Put(roleKey("managerrole6162"), collision.dump()));
    init_identity_overrides(&m_pm, m_locator);
    std::string raw;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet(roleKey("floorrole612d62"), raw));
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet(roleKey("floorrole6162"), raw));
    ASSERT_TRUE(m_engine->Get(roleKey("managerrole612d62"), raw));
    EXPECT_EQ(renamed.dump(), raw);
    ASSERT_TRUE(m_engine->Get(roleKey("managerrole6162"), raw));
    EXPECT_EQ(collision.dump(), raw);
    ASSERT_TRUE(m_engine->Get(roleKey("floorrole666f726569676e"), raw));
    EXPECT_EQ("foreign", json::parse(raw).at("tenant_id"));
    ASSERT_TRUE(m_engine->Get(userKey, raw));
    EXPECT_EQ(member.dump(), raw);
}

TEST_F(AuthLoginTest, FirstTenantProvisioningPreservesPendingRoleAndNeverAssignsDefaults)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.tenantId = "a";
    const auto created =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/roles", R"({"name":"floor","scope":"tenant"})"));
    ASSERT_TRUE(created.contains("id")) << created.dump();
    std::string raw;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet("identity/roles/floorrole61", raw));
    ASSERT_TRUE(m_engine->Get("identity/roles/managerrole61", raw));
    EXPECT_EQ("a", json::parse(raw).at("tenant_id"));
    m_ctx.tenantId = "b";
    const auto user = json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/users", R"({"email":"new@example.org"})"));
    ASSERT_TRUE(user.contains("id")) << user.dump();
    EXPECT_TRUE(user.at("roles").empty());
    EXPECT_TRUE(m_engine->Get("identity/roles/floorrole62", raw));
    EXPECT_TRUE(m_engine->Get("identity/roles/managerrole62", raw));
}

TEST_F(AuthLoginTest, MalformedUserRowDoesNotBlockOtherTenantProvisioning)
{
    // One corrupt user row must be skipped (and logged), not fail every
    // tenant's users_create/roles_create — the tolerance the other identity
    // scans already have. floor is pending (name wins), so only manager seeds.
    PutRawUserRecord("corrupt", "not-json{");
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.tenantId = "b";
    const auto created =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/roles", R"({"name":"floor","scope":"tenant"})"));
    ASSERT_TRUE(created.contains("id")) << created.dump();
    std::string raw;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet("identity/roles/floorrole62", raw));
    ASSERT_TRUE(m_engine->Get("identity/roles/managerrole62", raw));
    EXPECT_EQ("b", json::parse(raw).at("tenant_id"));
}
#endif  // __has_include("pos_capabilities.hpp")

TEST_F(AuthLoginTest, RolesSeed_Idempotent_FirstRunThenExisting)
{
    // DB has users (SetUp seeded one) but an empty identity/roles prefix —
    // the exact state of existing dev databases, where nothing ever seeded
    // identity/roles and GET /api/v1/roles returned {"data":[]}.
    init_identity_overrides(&m_pm, m_locator);

    auto scanned = m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    ASSERT_EQ(1u + kSeededPosRoles, scanned.size()) << "exactly one canonical admin role must be seeded";
    std::string admin;
    ASSERT_TRUE(m_engine->Get(KeyBuilder::Build("identity", "roles", kAdminRoleIdSeed).value(), admin));
    json role = json::parse(admin);
    EXPECT_EQ(json::array({"*:*"}), role.at("permissions"));
    EXPECT_TRUE(role.contains("id")) << role.dump();
    EXPECT_EQ("admin", role.value("name", ""));
    EXPECT_TRUE(role.contains("scope")) << role.dump();
    EXPECT_TRUE(role.contains("permissions")) << role.dump();

    // Idempotency: a second init (server restart) must add nothing.
    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ(1u + kSeededPosRoles, m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles")).size())
        << "repeated starts must not duplicate the seeded role";
    EXPECT_EQ(scanned, m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles")));

#if __has_include("pos_capabilities.hpp")
    json expected = json::array({"pos:table_service", "pos:quick_order", "pos:payment_terminal", "pos:view_checks"});
    for (const std::string name : {"floor", "manager"})
    {
        if (name == "manager")
        {
            expected.push_back("pos:view_reports");
            expected.push_back("pos:custom_item");
        }
        const auto id = name + "role64656661756c74";
        std::string row;
        ASSERT_TRUE(m_engine->Get(KeyBuilder::Build("identity", "roles", id).value(), row));
        const auto seeded = json::parse(row);
        EXPECT_EQ(id, seeded.at("id"));
        EXPECT_EQ(name, seeded.at("name"));
        EXPECT_EQ("default", seeded.at("tenant_id"));
        EXPECT_EQ("tenant", seeded.at("scope"));
        EXPECT_EQ(expected, seeded.at("permissions"));
    }
#endif  // __has_include("pos_capabilities.hpp")
}

// ============================================================================
// role_ids → embedded roles agreement: the admin UI
// sends role_ids (the UserCreate/UserUpdate contract's only role field);
// storing it verbatim meant the role normalizer never saw it and created
// users showed role: null. Create and update must both resolve role_ids to
// the identity/roles records they name, and the list must still surface
// records stored before the fix.
// ============================================================================

TEST_F(AuthLoginTest, UsersCreate_RoleIdsResolveToEmbeddedRoles)
{
    static constexpr const char* kAdminRoleId =
        "adminrole00000000000000000000001";
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator); // seeds the canonical admin role
    m_ctx.permissions = {"*:*"}; // the overrides gate on identity:users:* grants

    json body;
    body["email"] = "roled@test.com";
    body["password"] = kTestPassword;
    body["role_ids"] = json::array({kAdminRoleId});
    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto created = json::parse(response);
    ASSERT_FALSE(created.contains("error")) << response;

    // The contract key is consumed; the resolved role is embedded.
    EXPECT_FALSE(created.contains("role_ids")) << response;
    ASSERT_TRUE(created.contains("roles")) << response;
    ASSERT_TRUE(created.at("roles").is_array()) << response;
    ASSERT_EQ(1u, created.at("roles").size()) << response;
    const json& role = created.at("roles").at(0);
    EXPECT_EQ(kAdminRoleId, role.value("id", "")) << response;
    EXPECT_EQ("admin", role.value("name", "")) << response;

    // And the list override serves the same resolved shape.
    std::string listResponse = m_pm.Route(m_ctx, "GET", "/api/v1/users", "");
    auto listed = json::parse(listResponse);
    ASSERT_FALSE(listed.contains("error")) << listResponse;
    const json* row = nullptr;
    for (const auto& item : listed.at("data"))
    {
        if (item.value("email", "") == "roled@test.com") { row = &item; }
    }
    ASSERT_NE(nullptr, row) << listResponse;
    ASSERT_EQ(1u, row->at("roles").size()) << listResponse;
    EXPECT_EQ(kAdminRoleId, row->at("roles").at(0).value("id", ""))
        << listResponse;
    for (const char* key : {"tenant_id", "organization_id",
                            "created_at", "updated_at", "scope"})
    {
        EXPECT_TRUE(row->at("roles").at(0).contains(key))
            << "Role.fromJson requires '" << key << "': "
            << row->at("roles").at(0).dump();
    }
}

TEST_F(AuthLoginTest, UsersUpdate_RoleIdsReplaceEmbeddedRoles)
{
    static constexpr const char* kAdminRoleId =
        "adminrole00000000000000000000001";
    m_pm.RegisterHandler("PATCH", "/api/v1/users/{userId}", "stub_users_update",
                         stub_users_create, "Identity", 0); // verbatim stub baseline
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions = {"*:*"}; // the overrides gate on identity:users:* grants
    // SetUp seeded user-test-001 with NO roles key — the pre-fix stored shape.

    json body;
    body["role_ids"] = json::array({kAdminRoleId});
    std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    auto updated = json::parse(response);
    ASSERT_FALSE(updated.contains("error")) << response;

    EXPECT_FALSE(updated.contains("role_ids")) << response;
    ASSERT_TRUE(updated.contains("roles")) << response;
    ASSERT_EQ(1u, updated.at("roles").size()) << response;
    EXPECT_EQ(kAdminRoleId, updated.at("roles").at(0).value("id", "")) << response;
    EXPECT_EQ("admin", updated.at("roles").at(0).value("name", "")) << response;
    // Merge semantics keep the stored identity fields and strip password
    // material from the response (the stub echoed it back).
    EXPECT_EQ(kTestEmail, updated.value("email", "")) << response;
    EXPECT_FALSE(updated.contains("password_hash")) << response;

    // The stored record carries the resolved roles, not the raw key.
    auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string stored;
    ASSERT_TRUE(m_engine->Get(userKey.value(), stored));
    json storedJson = json::parse(stored);
    EXPECT_FALSE(storedJson.contains("role_ids")) << stored;
    ASSERT_EQ(1u, storedJson.at("roles").size()) << stored;
}

TEST_F(AuthLoginTest, UsersUpdate_RoleIdsWithoutUsersWrite_Forbidden)
{
    // role assignment is privilege assignment: without a users-write grant
    // (or a wildcard) a PATCH naming role_ids must be refused before any
    // storage read, and the stored record must keep its roles.
    m_pm.RegisterHandler("PATCH", "/api/v1/users/{userId}", "stub_users_update",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear(); // m_ctx carries NO permissions — the plain signed-in caller

    json body;
    body["role_ids"] = json::array({"adminrole00000000000000000000001"});
    std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data["error"]["code"].get<std::string>()) << response;

    auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string stored;
    ASSERT_TRUE(m_engine->Get(userKey.value(), stored));
    json storedJson = json::parse(stored);
    EXPECT_FALSE(storedJson.contains("roles")) << stored;
}

TEST_F(AuthLoginTest, UsersUpdate_ServerOwnedFieldsDropped_RecordUntouched)
{
    // The generated stub merged the raw body, so a PATCH could overwrite
    // id and password_hash on the stored record. The allowlist drops
    // server-owned fields — credential material and identity included —
    // before anything merges, so even the wildcard admin cannot leave the
    // UserUpdate schema.
    m_pm.RegisterHandler("PATCH", "/api/v1/users/{userId}", "stub_users_update",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions = {"*:*"};

    auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string before;
    ASSERT_TRUE(m_engine->Get(userKey.value(), before));
    const json beforeJson = json::parse(before);
    ASSERT_TRUE(beforeJson.contains("password_hash"))
        << "precondition: the seeded record carries credential material";

    json body;
    body["password_hash"] = "attacker-hash";
    body["id"] = "admin-00000000000000000000000000000001";
    std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_FALSE(data.contains("password_hash")) << response;
    EXPECT_EQ("user-test-001", data.value("id", "")) << response;

    std::string after;
    ASSERT_TRUE(m_engine->Get(userKey.value(), after));
    const json afterJson = json::parse(after);
    EXPECT_EQ(beforeJson.value("password_hash", ""),
              afterJson.value("password_hash", ""))
        << "a dropped field must not overwrite credential material";
    EXPECT_EQ("user-test-001", afterJson.value("id", "")) << after;
}

TEST_F(AuthLoginTest, UsersCreate_RoleIdsWithoutUsersWrite_Forbidden)
{
    // Same gate as update, on the create side: a caller without a
    // users-write grant cannot mint a user that already holds the admin
    // role.
    m_pm.RegisterHandler("POST", "/api/v1/users", "stub_users_create",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear(); // no users-write grant: the plain signed-in caller

    json body;
    body["email"] = "escalated@test.com";
    body["password"] = kTestPassword;
    body["role_ids"] = json::array({"adminrole00000000000000000000001"});
    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/users", body.dump());
    auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data["error"]["code"].get<std::string>()) << response;

    std::string notStored;
    EXPECT_FALSE(m_engine->Get("identity/users_by_email/escalated@test.com", notStored))
        << "a refused create must not leave the email index row behind";
}

TEST_F(AuthLoginTest, UsersList_LegacyRoleName_StableIdAcrossReads)
{
    // A legacy role NAME with no matching identity/roles row used to mint
    // a fresh random id on every read, so two lists of the same records
    // disagreed. The id must derive from the name.
    m_pm.RegisterHandler("GET", "/api/v1/users", "stub_users_list",
                         stub_users_create, "Identity", 0);
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("legacy@test.com", kTestPassword, "user-legacy-001");
    // Stamp the legacy role NAME the SeedUser helper cannot carry; no role
    // row named "chef" exists — the roles prefix holds only admin.
    {
        auto legacyKey = KeyBuilder::Build("identity", "users", "user-legacy-001");
        ASSERT_TRUE(legacyKey.has_value());
        std::string raw;
        ASSERT_TRUE(m_engine->Get(legacyKey.value(), raw));
        json legacyUser = json::parse(raw);
        legacyUser["role"] = "chef";
        ASSERT_TRUE(m_engine->Put(legacyKey.value(), legacyUser.dump()));
    }

    auto roleAt = [](const std::string& response) -> std::string
    {
        auto listed = json::parse(response);
        EXPECT_FALSE(listed.contains("error")) << response;
        for (const auto& item : listed.at("data"))
        {
            if (item.value("id", "") == "user-legacy-001")
            {
                if (!item.contains("roles") || !item.at("roles").is_array() ||
                    item.at("roles").empty())
                {
                    ADD_FAILURE() << "legacy role did not resolve: " << item.dump();
                    return "";
                }
                return item.at("roles").at(0).value("id", "");
            }
        }
        ADD_FAILURE() << "seeded legacy user missing from the list: " << response;
        return "";
    };

    const std::string first = roleAt(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));
    const std::string second = roleAt(m_pm.Route(m_ctx, "GET", "/api/v1/users", ""));

    EXPECT_EQ(first, second) << "the same record must list the same role id";
    EXPECT_EQ(std::string("legacyrole") , first.substr(0, 10))
        << "the id must be name-derived, not random: " << first;
}

// ============================================================================
// ACL-CONTRACT-01: login/refresh responses must satisfy the
// TokenResponse schema — required permissions flattened from the user's
// roles — and tokens must carry the documented sub/tenant/org/perms claims.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_Login_IncludesPermissionsFlattenedFromRoles)
{
    init_identity_overrides(&m_pm, m_locator);
    // B-J(c): the positive grant fixture seeds RESOLVABLE live role rows
    // (role records + the authoritative role_ids list) — the id-less
    // embedded snapshots reconcile to EMPTY permissions since 23.2-04.
    SeedUserWithLiveRoles(
        "roles@test.com", kTestPassword, "user-roles-001",
        {{"posrole00000000000000000000000001", {"orders:read", "orders:write"}},
         {"posrole00000000000000000000000002", {"orders:read", "inventory:read"}}});

    json body;
    body["email"] = "roles@test.com";
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;

    // Flattened from the LIVE role rows in first-seen order with duplicates
    // removed across roles.
    EXPECT_EQ(json::array({"orders:read", "orders:write", "inventory:read"}),
              data.at("permissions"))
        << response;

    // The access token carries the same list under the perms claim.
    RequestContext tokenCtx;
    ASSERT_TRUE(ValidateJwtToken(data.at("access_token").get<std::string>(),
                                 kTestSecret, tokenCtx));
    const std::vector<std::string> kExpected{"orders:read", "orders:write", "inventory:read"};
    EXPECT_EQ(kExpected, tokenCtx.permissions);
}

TEST_F(AuthLoginTest, RealHandler_Login_WithoutRoles_EmptyPermissionsArray)
{
    init_identity_overrides(&m_pm, m_locator);

    // kTestEmail was seeded in SetUp without roles.
    json body;
    body["email"] = kTestEmail;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;

    ASSERT_TRUE(data.contains("permissions")) << response;
    EXPECT_TRUE(data.at("permissions").is_array());
    EXPECT_TRUE(data.at("permissions").empty());
}

TEST_F(AuthLoginTest, RealHandler_Login_NullEmail_ReturnsInvalidRequest)
{
    init_identity_overrides(&m_pm, m_locator);

    // json null in a required field used to throw
    // json::type_error past the parse_error-only catch; must answer
    // INVALID_REQUEST without escaping the handler.
    json body;
    body["email"] = nullptr;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_Login_NumberEmail_ReturnsInvalidRequest)
{
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["email"] = 7;
    body["password"] = kTestPassword;

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(response);

    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_Refresh_IncludesPermissionsAndNewToken)
{
    init_identity_overrides(&m_pm, m_locator);
    // B-J(c): resolvable live role row (role record + role_ids).
    SeedUserWithLiveRoles(
        "refresh@test.com", kTestPassword, "user-refresh-001",
        {{"refreshrole0000000000000000000001", {"orders:read"}}});

    json loginBody;
    loginBody["email"] = "refresh@test.com";
    loginBody["password"] = kTestPassword;
    auto login = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(login.contains("error"));

    // D-03: the wire field is refresh_token; login must have issued one.
    ASSERT_FALSE(login.at("refresh_token").get<std::string>().empty())
        << "login must issue a refresh token alongside the access token";

    json refreshBody;
    refreshBody["refresh_token"] = login.at("refresh_token").get<std::string>();

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump());
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;

    EXPECT_FALSE(data.at("access_token").get<std::string>().empty());
    EXPECT_EQ(json::array({"orders:read"}), data.at("permissions")) << response;

    // Full TokenResponse (D-04): the spec-required user object is present and
    // the response carries a NEW refresh credential — rotation.
    ASSERT_TRUE(data.contains("user")) << response;
    EXPECT_NE(login.at("refresh_token").get<std::string>(),
              data.at("refresh_token").get<std::string>())
        << "each refresh must return a NEW refresh token";

    RequestContext tokenCtx;
    ASSERT_TRUE(ValidateJwtToken(data.at("access_token").get<std::string>(),
                                 kTestSecret, tokenCtx));
    const std::vector<std::string> kExpected{"orders:read"};
    EXPECT_EQ(kExpected, tokenCtx.permissions);
}

// ============================================================================
// Refresh re-resolves roles from storage: a revocation
// made after the token was minted must kill the privileges at the next
// refresh; a deleted account must not be able to refresh at all.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_Refresh_AfterRoleRevocation_DropsPermissions)
{
    init_identity_overrides(&m_pm, m_locator);
    // B-J(c): resolvable live role row — the revocation below deletes the
    // LIVE record, the shape a revoked/deleted role actually leaves behind.
    SeedUserWithLiveRoles(
        "revoke@test.com", kTestPassword, "user-revoke-001",
        {{"revokerole000000000000000000000001", {"orders:read", "orders:write"}}});

    json loginBody;
    loginBody["email"] = "revoke@test.com";
    loginBody["password"] = kTestPassword;
    std::string loginResponse = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump());
    auto login = json::parse(loginResponse);
    ASSERT_FALSE(login.contains("error")) << loginResponse;

    // Revoke the role AFTER the token was minted: delete the live role
    // record — a missing (revoked/deleted) role contributes nothing.
    auto roleKey = KeyBuilder::Build("identity", "roles", "revokerole000000000000000000000001");
    ASSERT_TRUE(roleKey.has_value());
    ASSERT_TRUE(m_engine->Delete(roleKey.value()));

    json refreshBody;
    refreshBody["refresh_token"] = login.at("refresh_token").get<std::string>();
    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump());
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;

    EXPECT_TRUE(data.at("permissions").empty())
        << "revoked roles must not survive the refresh";

    RequestContext tokenCtx;
    ASSERT_TRUE(ValidateJwtToken(data.at("access_token").get<std::string>(),
                                 kTestSecret, tokenCtx));
    EXPECT_TRUE(tokenCtx.permissions.empty())
        << "replacement token must not carry the revoked perms claim";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_DeletedUser_ReturnsInvalidToken)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("deleted@test.com", kTestPassword, "user-deleted-001");

    json loginBody;
    loginBody["email"] = "deleted@test.com";
    loginBody["password"] = kTestPassword;
    std::string loginResponse = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump());
    auto login = json::parse(loginResponse);
    ASSERT_FALSE(login.contains("error")) << loginResponse;

    auto userKey = KeyBuilder::Build("identity", "users", "user-deleted-001");
    ASSERT_TRUE(userKey.has_value());
    ASSERT_TRUE(m_engine->Delete(userKey.value()));

    json refreshBody;
    refreshBody["refresh_token"] = login.at("refresh_token").get<std::string>();
    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump());
    auto data = json::parse(response);

    EXPECT_EQ("INVALID_TOKEN", data.at("error").at("code").get<std::string>())
        << "a deleted account must not refresh into a live token";
}

// ============================================================================
// The seeded PIN user signs in through the server PIN route and authorizes via
// the seeded manager role of the default tenant (never the admin wildcard); its
// old derived email/password pair no longer opens the ordinary login.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_PinLogin_SeededPinUser_CarriesManagerPermissions)
{
    init_identity_overrides(&m_pm, m_locator);

    std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/auth/pin-login",
                                      json{{"pin", "0000"}}.dump());
    ASSERT_FALSE(response.empty()) << "pin-login route is not registered";
    auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << "a correct PIN must sign in";

#if __has_include("pos_capabilities.hpp")
    const json expected = json::array({"pos:table_service", "pos:quick_order",
                                       "pos:payment_terminal", "pos:view_checks",
                                       "pos:view_reports", "pos:custom_item"});
#else
    const json expected = json::array();
#endif
    EXPECT_EQ(expected, data.at("permissions"))
        << "the seeded PIN user must authorize via the seeded manager role";
    EXPECT_EQ("Bearer", data.at("token_type")) << "token_type must be Bearer";
}

TEST_F(AuthLoginTest, RealHandler_Login_SeededPinUser_DerivedPairRefused)
{
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["email"]    = "pin_user_0000@touchpos.local";
    body["password"] = "pin_0000";
    const std::string derived = m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump());
    auto data = json::parse(derived);
    ASSERT_TRUE(data.contains("error")) << "the derived pair must not open the ordinary login";
    EXPECT_EQ("INVALID_CREDENTIALS", data.at("error").at("code").get<std::string>())
        << derived;

    // Full-work denial: byte-identical to a wrong password on the same account.
    body["password"] = "not-the-pin-password";
    EXPECT_EQ(derived, m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", body.dump()));
}

// ============================================================================
// Rotating refresh-token contract (04.3-01, D-03/D-04/D-05): login issues the
// access + refresh pair, the latest-wins record at
// identity/refresh_tokens/<userId> is the single source of validity, and
// there is no window in which a rotated-out credential still authorizes a
// refresh. Timed waits are forbidden in this suite — every expiry case mints
// its credential directly, never ages one.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_Login_IssuesRefreshToken)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("rotate@test.com", kTestPassword, "user-rotate-001",
             json::array({
                 json{{"name", "pos"},
                      {"permissions", json::array({"orders:read"})}},
             }));

    json loginBody;
    loginBody["email"] = "rotate@test.com";
    loginBody["password"] = kTestPassword;
    auto login = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(login.contains("error")) << login.dump();

    ASSERT_TRUE(login.contains("refresh_token")) << login.dump();
    const std::string issued = login.at("refresh_token").get<std::string>();
    EXPECT_FALSE(issued.empty()) << "login must issue a refresh token (D-04)";

    // Prohibition P2: the embedded user carries no password material.
    ASSERT_TRUE(login.contains("user")) << login.dump();
    EXPECT_FALSE(login.at("user").contains("password_hash"));
    EXPECT_FALSE(login.at("user").contains("password_salt"));
    EXPECT_FALSE(login.at("user").contains("password_iterations"))
        << "login response user must carry no password fields (P2)";

    // Generated Dart User.fromJson parses roles as a checked List<Role>: the
    // embedded user's roles must satisfy the full Role contract too, not just
    // the legacy {name, permissions} shape.
    ASSERT_TRUE(login.at("user").contains("roles")) << login.dump();
    ASSERT_TRUE(login.at("user").at("roles").is_array()) << login.dump();
    ASSERT_GE(login.at("user").at("roles").size(), 1u) << login.dump();
    const json& loginRole = login.at("user").at("roles").at(0);
    EXPECT_TRUE(loginRole.contains("id")) << loginRole.dump();
    EXPECT_TRUE(loginRole.contains("scope")) << loginRole.dump();

    // The engine holds the latest-wins session record. 23.2-03 record-shape
    // migration (B-J(b), retire-with-mapping discipline): the OLD assertion
    //     EXPECT_EQ(issued, record.at("token").get<std::string>());
    // read the pre-upgrade plaintext record shape; the record now stores the
    // SHA-256 DIGEST of the issued credential plus the session_id (never the
    // credential itself — A-08/WR-10), so the same coverage intent asserts
    // refresh_digest == Sha256Hex(issued) here. Coverage is unchanged — the
    // stored record still pins exactly the credential that was returned.
    auto recordKey = KeyBuilder::Build("identity", "refresh_tokens", "user-rotate-001");
    ASSERT_TRUE(recordKey.has_value());
    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(recordKey.value(), recordStr));
    json record = json::parse(recordStr);
    EXPECT_EQ(Sha256Hex(issued), record.at("refresh_digest").get<std::string>())
        << "the stored latest-wins record must carry the digest of the issued credential";
    EXPECT_FALSE(record.contains("token"))
        << "the plaintext credential must never be stored (A-08/WR-10)";
    EXPECT_FALSE(record.at("session_id").get<std::string>().empty())
        << "the session record must carry its session_id (D-15)";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_RotatesLatestWins)
{
    init_identity_overrides(&m_pm, m_locator);
    // B-J(c): resolvable live role row (role record + role_ids).
    SeedUserWithLiveRoles(
        "rot2@test.com", kTestPassword, "user-rot2-001",
        {{"rotrole00000000000000000000000001", {"orders:read"}}});

    json loginBody;
    loginBody["email"] = "rot2@test.com";
    loginBody["password"] = kTestPassword;
    auto login = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string firstRefresh = login.at("refresh_token").get<std::string>();

    json refreshBody;
    refreshBody["refresh_token"] = firstRefresh;
    auto data = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump()));
    ASSERT_FALSE(data.contains("error")) << data.dump();

    const std::string secondRefresh = data.at("refresh_token").get<std::string>();
    EXPECT_NE(firstRefresh, secondRefresh)
        << "each refresh must return a NEW refresh token (D-04 rotation)";
    ASSERT_TRUE(data.contains("user")) << data.dump();
    // Prohibition P2: StripPasswordFields applies to the refresh path exactly
    // as it does to login — no password material in the embedded user.
    EXPECT_FALSE(data.at("user").contains("password_hash"));
    EXPECT_FALSE(data.at("user").contains("password_salt"));
    EXPECT_FALSE(data.at("user").contains("password_iterations"))
        << "refresh response user must carry no password fields (P2)";
    EXPECT_EQ(json::array({"orders:read"}), data.at("permissions"))
        << data.dump();

    // No window where both are valid: the OLD credential is dead on its next
    // presentation — the record now holds only the new one.
    auto replay = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump()));
    EXPECT_EQ("INVALID_TOKEN", replay.at("error").at("code").get<std::string>())
        << "the rotated-out refresh token must be rejected on replay (D-04)";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_SecondLoginInvalidatesFirst)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("latest@test.com", kTestPassword, "user-latest-001");

    json loginBody;
    loginBody["email"] = "latest@test.com";
    loginBody["password"] = kTestPassword;

    auto first = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(first.contains("error")) << first.dump();
    auto second = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(second.contains("error")) << second.dump();

    // Latest-wins per user (Pitfall 8 shape): the second login's Put
    // superseded the first's record.
    json staleBody;
    staleBody["refresh_token"] = first.at("refresh_token").get<std::string>();
    auto stale = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", staleBody.dump()));
    EXPECT_EQ("INVALID_TOKEN", stale.at("error").at("code").get<std::string>())
        << "a second login must invalidate the first login's refresh token";

    json liveBody;
    liveBody["refresh_token"] = second.at("refresh_token").get<std::string>();
    auto live = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", liveBody.dump()));
    ASSERT_FALSE(live.contains("error")) << live.dump()
        << "the newest login's refresh token must keep working";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_RejectsAccessTokenAsRefreshToken)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("asatk@test.com", kTestPassword, "user-asatk-001");

    json loginBody;
    loginBody["email"] = "asatk@test.com";
    loginBody["password"] = kTestPassword;
    auto login = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // The access token parses as a valid JWT but never matches the stored
    // refresh record — the constant-time compare must reject it.
    json refreshBody;
    refreshBody["refresh_token"] = login.at("access_token").get<std::string>();
    auto data = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump()));
    EXPECT_EQ("INVALID_TOKEN", data.at("error").at("code").get<std::string>())
        << "an access token must never double as a refresh credential";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_MissingFieldReturnsInvalidRequest)
{
    init_identity_overrides(&m_pm, m_locator);

    // D-03 wire-change proof: a body carrying ONLY the legacy single-word
    // token field never reaches validation — the handler requires the
    // refresh_token field and answers INVALID_REQUEST.
    std::string response = m_pm.Route(
        m_ctx, "POST", "/api/v1/auth/refresh", R"({"token":"legacy-field-only"})");
    auto data = json::parse(response);
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>())
        << "the legacy token field must not satisfy the refresh contract (D-03)";
}

TEST_F(AuthLoginTest, RealHandler_Refresh_ExpiredTokenRejected)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("expired@test.com", kTestPassword, "user-expired-001");

    // The expired credential is MINTED directly (negative lifetime), never
    // aged with a wait. Strict zero-leeway validation must reject it.
    const std::string expired =
        CreateJwtToken(kTestSecret, "user-expired-001", "", "", -60, {});
    ASSERT_FALSE(expired.empty());

    json refreshBody;
    refreshBody["refresh_token"] = expired;
    auto data = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/refresh", refreshBody.dump()));
    EXPECT_EQ("INVALID_TOKEN", data.at("error").at("code").get<std::string>())
        << "expired refresh credentials must be rejected — no leeway path";
}

// ============================================================================
// g7m-review round 2: DELETE route hardening, write-gate negatives, email
// index maintenance, allowlist type validation, role resolution, roles
// route guards.
// ============================================================================

TEST_F(AuthLoginTest, UsersDelete_ItemRoute_RemovesUserAndEmailIndex)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("delete-me@test.com", kTestPassword, "user-del-001");

    // Spec declares 204 only: the success response carries an empty body.
    const std::string response = m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-del-001", "");
    EXPECT_TRUE(response.empty()) << response;

    auto userKey = KeyBuilder::Build("identity", "users", "user-del-001");
    auto emailKey = KeyBuilder::Build("identity", "users_by_email", "delete-me@test.com");
    std::string leftover;
    EXPECT_FALSE(m_engine->Get(userKey.value(), leftover)) << "user row must be gone";
    EXPECT_FALSE(m_engine->Get(emailKey.value(), leftover)) << "login index row must be gone";
}

TEST_F(AuthLoginTest, UsersDelete_ItemRoute_CrossTenantIsNotFoundAndUntouched)
{
    init_identity_overrides(&m_pm, m_locator);
    PutRawUserRecord("user-other-tenant",
        R"({"id":"user-other-tenant","email":"x@other.test","tenant_id":"other"})");

    auto resp = json::parse(
        m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-other-tenant", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("NOT_FOUND", resp.at("error").at("code").get<std::string>());

    auto key = KeyBuilder::Build("identity", "users", "user-other-tenant");
    std::string stored;
    EXPECT_TRUE(m_engine->Get(key.value(), stored)) << "cross-tenant row must survive";
}

TEST_F(AuthLoginTest, UsersDelete_ItemRoute_ForbiddenWithoutPermission)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear();

    auto resp = json::parse(
        m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-test-001", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("FORBIDDEN", resp.at("error").at("code").get<std::string>());
    // The seeded admin survives the unauthorized attempt.
    auto key = KeyBuilder::Build("identity", "users", "user-test-001");
    std::string stored;
    EXPECT_TRUE(m_engine->Get(key.value(), stored));
}

TEST_F(AuthLoginTest, UsersCreate_And_Update_ForbiddenWithoutPermission)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions.clear();

    auto createResp = json::parse(m_pm.Route(
        m_ctx, "POST", "/api/v1/users", R"({"email":"nope@test.com"})"));
    ASSERT_TRUE(createResp.contains("error")) << createResp.dump();
    EXPECT_EQ("FORBIDDEN", createResp.at("error").at("code").get<std::string>());

    auto updateResp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", R"({"display_name":"X"})"));
    ASSERT_TRUE(updateResp.contains("error")) << updateResp.dump();
    EXPECT_EQ("FORBIDDEN", updateResp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, UsersCreate_WritesEmailIndexAndRejectsDuplicates)
{
    init_identity_overrides(&m_pm, m_locator);

    auto resp = json::parse(m_pm.Route(
        m_ctx, "POST", "/api/v1/users",
        R"({"email":"newuser@test.com","display_name":"New User"})"));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    const std::string id = resp.at("id").get<std::string>();

    auto emailKey = KeyBuilder::Build("identity", "users_by_email", "newuser@test.com");
    std::string resolved;
    ASSERT_TRUE(m_engine->Get(emailKey.value(), resolved))
        << "created user must be login-resolvable";
    EXPECT_EQ(id, resolved);
    // Wire contract: no password material on the create response.
    EXPECT_FALSE(resp.contains("password_hash"));

    auto dup = json::parse(m_pm.Route(
        m_ctx, "POST", "/api/v1/users", R"({"email":"newuser@test.com"})"));
    ASSERT_TRUE(dup.contains("error")) << dup.dump();
    // Its own code, so a client can point at the email field.
    EXPECT_EQ("EMAIL_IN_USE", dup.at("error").at("code").get<std::string>());
    // Nothing written: the index still resolves to the first user.
    ASSERT_TRUE(m_engine->Get(emailKey.value(), resolved));
    EXPECT_EQ(id, resolved);
}

TEST_F(AuthLoginTest, UsersCreate_DropsServerOwnedFieldsFromBody)
{
    init_identity_overrides(&m_pm, m_locator);
    auto resp = json::parse(m_pm.Route(
        m_ctx, "POST", "/api/v1/users",
        R"({"email":"crafted@test.com","roles":[{"name":"admin"}],)"
        R"("tenant_id":"other","password_hash":"evil"})"));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("default", resp.at("tenant_id").get<std::string>());
    // Absent from the body, the status takes its default.
    EXPECT_EQ("active", resp.at("status").get<std::string>());
    EXPECT_FALSE(resp.contains("password_hash"));
    // roles arrive only through role_ids resolution — never raw.
    ASSERT_TRUE(resp.at("roles").is_array());
    EXPECT_TRUE(resp.at("roles").empty());
}

TEST_F(AuthLoginTest, UsersUpdate_AllowlistRejectsTypeViolations)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("types@test.com", kTestPassword, "user-types-001");

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-types-001", R"({"email":123})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("INVALID_REQUEST", resp.at("error").at("code").get<std::string>());

    // Stored record unchanged — the checked-parse-breaking value never landed.
    auto key = KeyBuilder::Build("identity", "users", "user-types-001");
    std::string stored;
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    EXPECT_EQ("types@test.com", json::parse(stored).value("email", std::string()));
}

TEST_F(AuthLoginTest, UsersUpdate_EmailChangeMovesLoginIndex)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("moves@test.com", kTestPassword, "user-move-001");

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-move-001",
        R"({"email":"moved@test.com"})"));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();

    std::string resolved;
    EXPECT_FALSE(m_engine->Get(
        KeyBuilder::Build("identity", "users_by_email", "moves@test.com").value(),
        resolved)) << "old email must no longer resolve";
    ASSERT_TRUE(m_engine->Get(
        KeyBuilder::Build("identity", "users_by_email", "moved@test.com").value(),
        resolved)) << "new email must resolve";
    EXPECT_EQ("user-move-001", resolved);
}

TEST_F(AuthLoginTest, UsersUpdate_EmailConflictWhenTargetTaken)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("owner@test.com", kTestPassword, "user-owner-001");
    SeedUser("changer@test.com", kTestPassword, "user-changer-001");

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-changer-001",
        R"({"email":"owner@test.com"})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("EMAIL_IN_USE", resp.at("error").at("code").get<std::string>());
    // The owner's index still resolves to the owner.
    std::string resolved;
    ASSERT_TRUE(m_engine->Get(
        KeyBuilder::Build("identity", "users_by_email", "owner@test.com").value(),
        resolved));
    EXPECT_EQ("user-owner-001", resolved);
    // Nothing written: the changer keeps its own email.
    ASSERT_TRUE(m_engine->Get(
        KeyBuilder::Build("identity", "users", "user-changer-001").value(),
        resolved));
    EXPECT_EQ("changer@test.com", json::parse(resolved).value("email", std::string()));
}

TEST_F(AuthLoginTest, UsersCreate_StoresGivenStatus)
{
    init_identity_overrides(&m_pm, m_locator);

    for (const char* status : {"invited", "active", "disabled", "locked"})
    {
        auto resp = json::parse(m_pm.Route(
            m_ctx, "POST", "/api/v1/users",
            json{{"email", std::string(status) + "@test.com"},
                 {"display_name", status},
                 {"status", status}}
                .dump()));
        ASSERT_FALSE(resp.contains("error")) << resp.dump();
        EXPECT_EQ(status, resp.at("status").get<std::string>());

        std::string stored;
        ASSERT_TRUE(m_engine->Get(
            KeyBuilder::Build("identity", "users", resp.at("id").get<std::string>())
                .value(),
            stored));
        EXPECT_EQ(status, json::parse(stored).at("status").get<std::string>());
    }
}

TEST_F(AuthLoginTest, UsersCreate_UnknownStatusIsInvalidRequestAndWritesNothing)
{
    init_identity_overrides(&m_pm, m_locator);

    auto resp = json::parse(m_pm.Route(
        m_ctx, "POST", "/api/v1/users",
        R"({"email":"bogus@test.com","display_name":"Bogus","status":"bogus"})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("INVALID_REQUEST", resp.at("error").at("code").get<std::string>());

    // Nothing written: the email resolves to no user.
    std::string resolved;
    EXPECT_FALSE(m_engine->Get(
        KeyBuilder::Build("identity", "users_by_email", "bogus@test.com").value(),
        resolved));
}

TEST_F(AuthLoginTest, UsersUpdate_StoresGivenStatus)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("status@test.com", kTestPassword, "user-status-001");

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-status-001", R"({"status":"disabled"})"));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("disabled", resp.at("status").get<std::string>());

    std::string stored;
    ASSERT_TRUE(m_engine->Get(
        KeyBuilder::Build("identity", "users", "user-status-001").value(), stored));
    EXPECT_EQ("disabled", json::parse(stored).at("status").get<std::string>());
}

TEST_F(AuthLoginTest, UsersUpdate_UnknownStatusIsInvalidRequestAndWritesNothing)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("bogus-patch@test.com", kTestPassword, "user-bogus-001");

    auto key = KeyBuilder::Build("identity", "users", "user-bogus-001");
    std::string before;
    ASSERT_TRUE(m_engine->Get(key.value(), before));

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-bogus-001", R"({"status":"bogus"})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("INVALID_REQUEST", resp.at("error").at("code").get<std::string>());

    std::string after;
    ASSERT_TRUE(m_engine->Get(key.value(), after));
    EXPECT_EQ(before, after) << "a refused patch must not touch the record";
}

TEST_F(AuthLoginTest, UsersUpdate_CannotDisableYourOwnAccount)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("self@test.com", kTestPassword, "user-self-001");
    m_ctx.userId = "user-self-001";

    auto key = KeyBuilder::Build("identity", "users", "user-self-001");
    std::string before;
    ASSERT_TRUE(m_engine->Get(key.value(), before));

    auto resp = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-self-001", R"({"status":"disabled"})"));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("CONFLICT", resp.at("error").at("code").get<std::string>());

    std::string after;
    ASSERT_TRUE(m_engine->Get(key.value(), after));
    EXPECT_EQ(before, after) << "the refusal must not touch the record";
}

TEST_F(AuthLoginTest, UsersUpdate_ResolvesRoleIdsIntoEmbeddedRoles)
{
    init_identity_overrides(&m_pm, m_locator); // seeds the canonical admin role
    SeedUser("roles@test.com", kTestPassword, "user-roles-001");

    const std::string body = std::string(R"({"role_ids":[")") + kAdminRoleIdSeed
        + R"("]})";
    auto resp = json::parse(
        m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-roles-001", body));
    ASSERT_FALSE(resp.contains("error")) << resp.dump();
    ASSERT_TRUE(resp.at("roles").is_array()) << resp.dump();
    ASSERT_EQ(1u, resp.at("roles").size()) << resp.dump();
    EXPECT_EQ("admin", resp.at("roles").at(0).at("name").get<std::string>());

    // Unknown ids are rejected, not silently dropped.
    auto bad = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-roles-001",
        R"({"role_ids":["nonexistent-role-id"]})"));
    ASSERT_TRUE(bad.contains("error")) << bad.dump();
    EXPECT_EQ("INVALID_REQUEST", bad.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, RolesRoutes_GuardedAndTenantScoped)
{
    init_identity_overrides(&m_pm, m_locator); // canonical admin role seeded

    m_ctx.permissions.clear();
    auto forbidden = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/roles", ""));
    ASSERT_TRUE(forbidden.contains("error")) << forbidden.dump();
    EXPECT_EQ("FORBIDDEN", forbidden.at("error").at("code").get<std::string>());

    m_ctx.permissions = {"*:*"};
    auto ok = json::parse(m_pm.Route(m_ctx, "GET", "/api/v1/roles", ""));
    ASSERT_FALSE(ok.contains("error")) << ok.dump();
    ASSERT_TRUE(ok.at("data").is_array());
    EXPECT_GE(ok.at("data").size(), 1u) << "seeded admin role must be listed";
}

TEST_F(AuthLoginTest, RolesDelete_RefusesCanonicalAdminRole)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string url = std::string("/api/v1/roles/") + kAdminRoleIdSeed;
    auto resp = json::parse(m_pm.Route(m_ctx, "DELETE", url, ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("CONFLICT", resp.at("error").at("code").get<std::string>());

    // The role survives.
    auto key = KeyBuilder::Build("identity", "roles", kAdminRoleIdSeed);
    std::string stored;
    EXPECT_TRUE(m_engine->Get(key.value(), stored));
}

///
/// The role scope is a choice of the contract's values, never free text:
/// the server stores the chosen value and refuses anything else before
/// the authority gate, so no row is written for a refused scope.
///
TEST_F(AuthLoginTest, RolesCreate_StoresGivenScope)
{
    init_identity_overrides(&m_pm, m_locator);

    json body;
    body["name"]        = "location-clerk";
    body["scope"]       = "location";
    body["permissions"] = json::array({"identity:users:read"});
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/roles", body.dump());
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("location", data.at("scope").get<std::string>()) << response;

    std::string stored;
    const auto key =
        KeyBuilder::Build("identity", "roles", data.at("id").get<std::string>());
    ASSERT_TRUE(key.has_value());
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    EXPECT_EQ("location", json::parse(stored).at("scope").get<std::string>());
}

TEST_F(AuthLoginTest, RolesCreate_UnknownScopeIsInvalidRequestAndWritesNothing)
{
    init_identity_overrides(&m_pm, m_locator);

    // A free-text description where the contract wants a scope value.
    json body;
    body["name"]        = "front-of-house";
    body["scope"]       = "Front of house staff";
    body["permissions"] = json::array({"identity:users:read"});
    const auto scanBefore =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/roles", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>()) << response;
    // The message names the vocabulary, not a missing field: the admin sent
    // a scope, just not one of the contract's values.
    EXPECT_NE(std::string::npos, data.at("error").at("message").get<std::string>().find("scope must be one of"))
        << response;

    const auto scanAfter =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    EXPECT_EQ(scanBefore.size(), scanAfter.size())
        << "a refused scope may write no role row";
}

TEST_F(AuthLoginTest, RolesUpdate_StoresGivenScope)
{
    init_identity_overrides(&m_pm, m_locator);
    PutLiveRoleScoped("role-scope-001", {"identity:users:read"}, "location",
                      "default");

    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/roles/role-scope-001", R"({"scope":"organization"})");
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("organization", data.at("scope").get<std::string>()) << response;

    std::string stored;
    const auto key = KeyBuilder::Build("identity", "roles", "role-scope-001");
    ASSERT_TRUE(key.has_value());
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    EXPECT_EQ("organization", json::parse(stored).at("scope").get<std::string>());
}

TEST_F(AuthLoginTest, RolesUpdate_UnknownScopeIsInvalidRequestAndWritesNothing)
{
    init_identity_overrides(&m_pm, m_locator);
    PutLiveRoleScoped("role-scope-002", {"identity:users:read"}, "tenant",
                      "default");
    const auto key = KeyBuilder::Build("identity", "roles", "role-scope-002");
    ASSERT_TRUE(key.has_value());
    std::string before;
    ASSERT_TRUE(m_engine->Get(key.value(), before));

    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/roles/role-scope-002",
        R"({"scope":"Front of house staff"})");
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>())
        << response;

    std::string after;
    ASSERT_TRUE(m_engine->Get(key.value(), after));
    EXPECT_EQ(before, after) << "a refused scope may not touch the stored role";
}

TEST_F(AuthLoginTest, RolesCreate_WithoutScopeIsInvalidRequestAndWritesNothing)
{
    init_identity_overrides(&m_pm, m_locator);

    // The contract requires a scope on create; an omitted one must not
    // reach the authority gate or the write.
    json body;
    body["name"] = "front-of-house";
    body["permissions"] = json::array({"identity:users:read"});
    const auto scanBefore = m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    const std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/roles", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>()) << response;
    EXPECT_NE(std::string::npos, data.at("error").at("message").get<std::string>().find("scope")) << response;

    const auto scanAfter = m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    EXPECT_EQ(scanBefore.size(), scanAfter.size()) << "a role without a scope may write no role row";
}

TEST_F(AuthLoginTest, RolesUpdate_OmittedScopeKeepsStoredScope)
{
    init_identity_overrides(&m_pm, m_locator);
    PutLiveRoleScoped("role-scope-003", {"identity:users:read"}, "location", "default");

    // A PATCH may omit the scope: only the fields it carries change.
    const std::string response = m_pm.Route(m_ctx, "PATCH", "/api/v1/roles/role-scope-003", R"({"name":"Renamed"})");
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("location", data.at("scope").get<std::string>()) << response;
    EXPECT_EQ("Renamed", data.at("name").get<std::string>()) << response;

    std::string stored;
    const auto key = KeyBuilder::Build("identity", "roles", "role-scope-003");
    ASSERT_TRUE(key.has_value());
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    EXPECT_EQ("location", json::parse(stored).at("scope").get<std::string>());
}

// ============================================================================
// IN-02 — a client-supplied string cannot inject envelope fields
// ============================================================================

///
/// A client-supplied string reaches the error envelope only through
/// nlohmann's escaper (IN-02). A value crafted as x","code":"UNAUTHORIZED
/// used to be concatenated raw: the envelope carried a second code pair,
/// still parsed as JSON, and the body mapper re-statused it 401 — a
/// response about a bad request field looked like a dead session. The
/// surviving surface is the unknown-role-id path (create and update both
/// answer "unknown role id: <id>"): both are pinned to still-valid JSON,
/// the original code, and a body-mapper status that never turns 401.
///
TEST_F(AuthLoginTest, UsersCreate_MaliciousRoleId_KeepsEnvelopeValid)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.tenantId       = "default";
    m_ctx.organizationId = "default";
    m_ctx.userId         = "user-test-001";

    static const std::string kInjectedKey = "x\",\"code\":\"UNAUTHORIZED";
    json createBody;
    createBody["email"]    = "escape.create@test.com";
    createBody["role_ids"] = json::array({kInjectedKey});

    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/users", createBody.dump());

    const json parsed = json::parse(response);  // throws when malformed
    ASSERT_TRUE(parsed.contains("error")) << response;
    EXPECT_EQ(parsed.at("error").value("code", ""), "INVALID_REQUEST") << response;
    EXPECT_EQ(parsed.at("error").value("message", ""),
              "unknown role id: " + kInjectedKey)
        << response;
    EXPECT_EQ(genius::os::HttpStatusForBody(response),
              boost::beast::http::status::ok)
        << "the injected second code must not re-status the response 401";
}

TEST_F(AuthLoginTest, UsersUpdate_MaliciousRoleId_KeepsEnvelopeValid)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.tenantId       = "default";
    m_ctx.organizationId = "default";
    m_ctx.userId         = "user-test-001";

    static const std::string kInjectedKey = "x\",\"code\":\"UNAUTHORIZED";
    json updateBody;
    updateBody["role_ids"] = json::array({kInjectedKey});

    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", updateBody.dump());

    const json parsed = json::parse(response);
    ASSERT_TRUE(parsed.contains("error")) << response;
    EXPECT_EQ(parsed.at("error").value("code", ""), "INVALID_REQUEST") << response;
    EXPECT_EQ(parsed.at("error").value("message", ""),
              "unknown role id: " + kInjectedKey)
        << response;
    EXPECT_EQ(genius::os::HttpStatusForBody(response),
              boost::beast::http::status::ok)
        << "the injected second code must not re-status the response 401";
}

// ============================================================================
// D-03 — deployment mode, seed gating, secure production bootstrap
// ============================================================================
//
// P-12a: the AuthLoginTest SetUp seeds a user BEFORE the fixture body runs,
// so "production seeds nothing" assertions against its engine never see an
// empty users prefix. The deployment-mode/bootstrap cases below run against
// genuinely empty storage: EmptyDbAuthTest holds ONLY engine + locator +
// PluginManager — no user seeding, no pre-populated rows; each test registers
// the mode it exercises.

/// Test-local engine decorator (B-C iii): forwards every call to the wrapped
/// engine and can inject one-shot failures — a read (Get or TryGet: both map
/// to the ReadResult triage the session machinery consumes), a Put, a
/// Delete, or a WriteBatch. Records whether a WriteBatch was ATTEMPTED so a
/// test can prove the bootstrap reached the batch and failed there rather
/// than being skipped. Every flag is ONE-SHOT: the next matching call fails
/// once, then the flag clears itself.
class FailingEngine : public IStorageEngine
{
public:
    explicit FailingEngine(IStorageEngine& wrapped)
        : m_wrapped(wrapped)
    {
    }

    bool m_failNextWriteBatch = false;  ///< Arm the next WriteBatch to fail
    bool m_writeBatchAttempted = false; ///< Set when WriteBatch is reached
    bool m_failNextGet = false;         ///< Arm the next read (Get or TryGet) to fail
    bool m_failNextPut = false;         ///< Arm the next Put to fail
    bool m_failNextDelete = false;      ///< Arm the next Delete to fail

    bool Put(const std::string& key, const std::string& value) noexcept override
    {
        if (m_failNextPut)
        {
            m_failNextPut = false;
            return false;
        }
        return m_wrapped.Put(key, value);
    }

    bool Get(const std::string& key, std::string& value_out) noexcept override
    {
        if (m_failNextGet)
        {
            m_failNextGet = false;
            value_out.clear();
            return false;
        }
        return m_wrapped.Get(key, value_out);
    }

    ReadResult TryGet(const std::string& key, std::string& value_out) noexcept override
    {
        if (m_failNextGet)
        {
            m_failNextGet = false;
            value_out.clear();
            return ReadResult::Error;
        }
        return m_wrapped.TryGet(key, value_out);
    }

    bool Delete(const std::string& key) noexcept override
    {
        if (m_failNextDelete)
        {
            m_failNextDelete = false;
            return false;
        }
        return m_wrapped.Delete(key);
    }

    std::vector<std::pair<std::string, std::string>>
        Scan(const std::string& prefix) noexcept override
    {
        return m_wrapped.Scan(prefix);
    }

    bool WriteBatch(
        const std::vector<std::pair<std::string, std::string>>& puts,
        const std::vector<std::string>& deletes) noexcept override
    {
        m_writeBatchAttempted = true;
        if (m_failNextWriteBatch)
        {
            m_failNextWriteBatch = false;
            return false;
        }
        return m_wrapped.WriteBatch(puts, deletes);
    }

    void RegisterChangeCallback(ChangeCallback callback) noexcept override
    {
        m_wrapped.RegisterChangeCallback(std::move(callback));
    }

private:
    IStorageEngine& m_wrapped;
};

class EmptyDbAuthTest : public ::testing::Test
{
protected:
    std::unique_ptr<RocksDBEngine> m_engine;
    PluginManager m_pm;
    CServiceLocator m_locator;
    fs::path m_tempPath;
    RequestContext m_ctx;
    /// The mode this test exercises — a fixture member so the registered
    /// pointer outlives the locator call.
    DeploymentMode m_mode{DeploymentMode::Test};
    /// Bootstrap credential values the main()-shaped handoff registers —
    /// the same locator names the server entry point uses (B-C i).
    std::string m_bootstrapEmail;
    std::string m_bootstrapPassword;

    /// Test JWT secret — an instance member (registered by pointer), so no
    /// static-storage std::string initialization can throw.
    std::string m_testSecret = "test-secret-key-for-jwt-signing-32bytes!";
    /// Fixture bootstrap credentials (test data, never a real secret).
    static constexpr const char* kBootstrapEmail = "bootstrap.admin@test.local";
    static constexpr const char* kBootstrapPassword = "bootstrap-password-32-chars-test!!";
    /// Mirrors the handlers' kAdminRoleId (deterministic canonical role id).
    static constexpr const char* kAdminRoleIdSeed =
        "adminrole00000000000000000000001";

    void SetUp() override
    {
        auto base = fs::current_path();
        auto timestamp = std::chrono::steady_clock::now()
            .time_since_epoch().count();
        m_tempPath = base / ("test_auth_login_empty_" + std::to_string(timestamp));
        fs::create_directories(m_tempPath);

        auto result = RocksDBEngine::Create(m_tempPath.string());
        ASSERT_TRUE(result.has_value()) << "Failed to create engine: "
                                         << result.error().message();
        m_engine = std::move(result.value());

        m_locator.RegisterService(Fnv1a("PluginManager"), &m_pm);
        m_locator.RegisterService(Fnv1a("StorageEngine"), m_engine.get());
        m_locator.RegisterService(Fnv1a("JwtSecret"), &m_testSecret);

        m_ctx.tenantId = "default";
        m_ctx.permissions = {"*:*"};
    }

    void TearDown() override
    {
        // P-12b: restore environment state on every exit path (ASSERT
        // failures return mid-body); clearing an unset variable is a no-op.
        genius::os::ClearEnvVar("GENIUS_ADMIN_EMAIL");
        genius::os::ClearEnvVar("GENIUS_ADMIN_PASSWORD");
        m_engine.reset();
        fs::remove_all(m_tempPath);
    }

    /// Register the deployment mode this test exercises (the locator allows
    /// re-registration — the fixture member's address is stable).
    void RegisterMode(DeploymentMode mode)
    {
        m_mode = mode;
        m_locator.RegisterService(Fnv1a("DeploymentMode"), &m_mode);
    }

    /// The main()-shaped credential handoff, exactly as production performs
    /// it (B-C i): getenv-read -> locator-register -> os::ClearEnvVar — all
    /// before init_identity_overrides. P-12b: environment access goes
    /// through the os:: seam, never raw setenv/unsetenv.
    void PerformAdminBootstrapHandoff()
    {
        const char* email = std::getenv("GENIUS_ADMIN_EMAIL");
        const char* password = std::getenv("GENIUS_ADMIN_PASSWORD");
        m_bootstrapEmail = (email != nullptr) ? email : "";
        m_bootstrapPassword = (password != nullptr) ? password : "";
        m_locator.RegisterService(Fnv1a("AdminBootstrapEmail"), &m_bootstrapEmail);
        m_locator.RegisterService(Fnv1a("AdminBootstrapPassword"), &m_bootstrapPassword);
        ASSERT_TRUE(genius::os::ClearEnvVar("GENIUS_ADMIN_EMAIL"));
        ASSERT_TRUE(genius::os::ClearEnvVar("GENIUS_ADMIN_PASSWORD"));
    }

    /// The bootstrap completion marker's storage key (the handlers write
    /// identity/bootstrap/completed atomically with the account — P-05).
    static std::string BootstrapMarkerKey()
    {
        return KeyBuilder::Build("identity", "bootstrap", "completed").value();
    }
};

/// Parse contract: missing (nullptr) and empty BOTH mean Production
/// (fail-safe default); exact lowercase strings map to their modes;
/// anything else — including wrong casing — is invalid (nullopt), never a
/// guess from build type, hostname, address or platform.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_InvalidModeValueRejected)
{
    EXPECT_EQ(DeploymentMode::Production, ParseDeploymentMode(nullptr));
    EXPECT_EQ(DeploymentMode::Production, ParseDeploymentMode(""));
    EXPECT_EQ(DeploymentMode::Test, ParseDeploymentMode("test"));
    EXPECT_EQ(DeploymentMode::Development, ParseDeploymentMode("development"));
    EXPECT_EQ(DeploymentMode::Production, ParseDeploymentMode("production"));
    EXPECT_FALSE(ParseDeploymentMode("staging").has_value());
    EXPECT_FALSE(ParseDeploymentMode("PRODUCTION").has_value())
        << "exact lowercase only — casing must not be forgiven";
}

#if __has_include("pos_capabilities.hpp")
TEST_F(EmptyDbAuthTest, PosDefaultsFailClosedOnIncompleteScanAndFailedBatch)
{
    RegisterMode(DeploymentMode::Production);
    FailingEngine incomplete(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &incomplete);
    init_identity_overrides(&m_pm, m_locator);
    EXPECT_TRUE(m_engine->Scan("").empty());
    EXPECT_FALSE(incomplete.m_writeBatchAttempted);
    const auto rejected = json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/roles", R"({"name":"new","scope":"tenant"})"));
    EXPECT_EQ("STORAGE_ERROR", rejected.at("error").at("code"));
    EXPECT_TRUE(m_engine->Scan("").empty());
}
#endif  // __has_include("pos_capabilities.hpp")

/// Production defaults grant no user access and never complete bootstrap.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_ProductionSeedsOnlyPosRoles)
{
    RegisterMode(DeploymentMode::Production);
    init_identity_overrides(&m_pm, m_locator);

    EXPECT_TRUE(m_engine->Scan(KeyBuilder::MakePrefix("identity", "users")).empty());
    EXPECT_TRUE(m_engine->Scan(KeyBuilder::MakePrefix("identity", "users_by_email")).empty());
    EXPECT_EQ(kSeededPosRoles, m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles")).size());
    std::string marker;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet(BootstrapMarkerKey(), marker))
        << "role provisioning must not mark bootstrap complete";
}

/// The mode gate gates BOTH directions: Test mode authorization runs the
/// same admin and PIN fixtures the production-mode case proves absent.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_TestModeSeedsRun)
{
    RegisterMode(DeploymentMode::Test);
    init_identity_overrides(&m_pm, m_locator);

    auto adminKey = KeyBuilder::Build("identity", "users",
                                      "admin-00000000000000000000000000000001");
    ASSERT_TRUE(adminKey.has_value());
    std::string adminRow;
    EXPECT_EQ(ReadResult::Found, m_engine->TryGet(adminKey.value(), adminRow))
        << "test mode must seed the admin fixture";

    auto pinIndexKey = KeyBuilder::Build("identity", "users_by_email",
                                         "pin_user_0000@touchpos.local");
    ASSERT_TRUE(pinIndexKey.has_value());
    std::string pinUserId;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(pinIndexKey.value(), pinUserId));
    auto pinKey = KeyBuilder::Build("identity", "users", pinUserId);
    ASSERT_TRUE(pinKey.has_value());
    std::string pinRow;
    EXPECT_EQ(ReadResult::Found, m_engine->TryGet(pinKey.value(), pinRow))
        << "test mode must seed the touch-pos PIN fixture";
}

/// Deleting a dev fixture and restarting in production mode does not
/// recreate it — the roma.gnus.ai recreate-on-restart defect (A-01's
/// second half).
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_RestartDoesNotRecreateDeletedSeedInProduction)
{
    RegisterMode(DeploymentMode::Test);
    init_identity_overrides(&m_pm, m_locator);

    auto pinIndexKey = KeyBuilder::Build("identity", "users_by_email",
                                         "pin_user_0000@touchpos.local");
    ASSERT_TRUE(pinIndexKey.has_value());
    std::string pinUserId;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(pinIndexKey.value(), pinUserId));
    auto pinKey = KeyBuilder::Build("identity", "users", pinUserId);
    ASSERT_TRUE(pinKey.has_value());

    // Remove the fixture the way an operator removes an account: user row +
    // email index via the engine.
    ASSERT_TRUE(m_engine->Delete(pinKey.value()));
    ASSERT_TRUE(m_engine->Delete(pinIndexKey.value()));

    // Restart in production mode.
    RegisterMode(DeploymentMode::Production);
    init_identity_overrides(&m_pm, m_locator);

    std::string resurrected;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet(pinIndexKey.value(), resurrected))
        << "production mode must never recreate a deleted dev fixture";
    for (const auto& entry : m_engine->Scan(KeyBuilder::MakePrefix("identity", "users")))
    {
        const json row = json::parse(entry.second);
        EXPECT_NE("pin_user_0000@touchpos.local", row.value("email", std::string()))
            << "the deleted PIN user row must stay deleted in production";
    }
}

/// The production bootstrap writes account + email index + canonical role
/// row + completion marker atomically; the fresh administrator actually
/// authenticates through the live login path (P-02); re-running with the
/// same env is idempotent (P-05).
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_BootstrapCreatesAdminRoleAndMarkerAtomically)
{
    RegisterMode(DeploymentMode::Production);
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", kBootstrapEmail));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", kBootstrapPassword));
    PerformAdminBootstrapHandoff();

    init_identity_overrides(&m_pm, m_locator);

    // The email index resolves the account...
    auto emailKey = KeyBuilder::Build("identity", "users_by_email", kBootstrapEmail);
    ASSERT_TRUE(emailKey.has_value());
    std::string adminId;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(emailKey.value(), adminId));

    // ...whose row stores a password HASH (never the plaintext) plus the
    // wildcard role assignment.
    auto userKey = KeyBuilder::Build("identity", "users", adminId);
    ASSERT_TRUE(userKey.has_value());
    std::string userRow;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(userKey.value(), userRow));
    const json user = json::parse(userRow);
    ASSERT_TRUE(user.contains("password_hash"));
    ASSERT_TRUE(user.contains("password_salt"));
    EXPECT_NE(kBootstrapPassword, user.value("password_hash", std::string()))
        << "the bootstrap password must never be stored in plaintext";
    ASSERT_TRUE(user.at("roles").is_array());
    ASSERT_FALSE(user.at("roles").empty());
    EXPECT_EQ("*:*",
              user.at("roles").at(0).at("permissions").at(0).get<std::string>());

    // P-02: the bootstrap wrote the AUTHORITATIVE canonical role row
    // (production skips the dev/test role seed) — without it the fresh
    // admin could never resolve live permissions.
    auto roleKey = KeyBuilder::Build("identity", "roles", kAdminRoleIdSeed);
    ASSERT_TRUE(roleKey.has_value());
    std::string roleRow;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(roleKey.value(), roleRow));
    const json role = json::parse(roleRow);
    EXPECT_EQ(kAdminRoleIdSeed, role.value("id", std::string()));

    // P-05: the completion marker exists.
    std::string marker;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(BootstrapMarkerKey(), marker));

    // P-02: the fresh administrator actually authenticates through the live
    // login path with the wildcard permission.
    json loginBody;
    loginBody["email"] = kBootstrapEmail;
    loginBody["password"] = kBootstrapPassword;
    const auto login = json::parse(
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", loginBody.dump()));
    ASSERT_FALSE(login.contains("error")) << login.dump();
    EXPECT_FALSE(login.at("access_token").get<std::string>().empty());
    bool hasWildcard = false;
    for (const auto& permission : login.at("permissions"))
    {
        if (permission.get<std::string>() == "*:*")
        {
            hasWildcard = true;
        }
    }
    EXPECT_TRUE(hasWildcard) << "the bootstrapped admin must carry *:*";

    // Idempotent: re-supply the same env (the handoff cleared it — B-C iv)
    // and init again; exactly ONE user with that email, one role row, and
    // the marker is still present.
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", kBootstrapEmail));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", kBootstrapPassword));
    PerformAdminBootstrapHandoff();
    init_identity_overrides(&m_pm, m_locator);

    unsigned int usersWithEmail = 0;
    for (const auto& entry : m_engine->Scan(KeyBuilder::MakePrefix("identity", "users")))
    {
        const json row = json::parse(entry.second);
        if (row.value("email", std::string()) == kBootstrapEmail)
        {
            ++usersWithEmail;
        }
    }
    EXPECT_EQ(1u, usersWithEmail) << "the bootstrap must be idempotent";
    EXPECT_EQ(1u + kSeededPosRoles, m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles")).size());
    std::string markerStill;
    EXPECT_EQ(ReadResult::Found, m_engine->TryGet(BootstrapMarkerKey(), markerStill));
}

/// The marker — not email absence — is the completion gate (P-05's headline
/// case): deleting the bootstrapped administrator and restarting with the
/// credentials explicitly re-supplied does NOT recreate it.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_BootstrapMarkerPreventsRecreationAfterDeletion)
{
    RegisterMode(DeploymentMode::Production);
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", kBootstrapEmail));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", kBootstrapPassword));
    PerformAdminBootstrapHandoff();
    init_identity_overrides(&m_pm, m_locator);

    auto emailKey = KeyBuilder::Build("identity", "users_by_email", kBootstrapEmail);
    ASSERT_TRUE(emailKey.has_value());
    std::string adminId;
    ASSERT_EQ(ReadResult::Found, m_engine->TryGet(emailKey.value(), adminId));

    // The runbook's account removal: user row + email index via the engine.
    auto userKey = KeyBuilder::Build("identity", "users", adminId);
    ASSERT_TRUE(userKey.has_value());
    ASSERT_TRUE(m_engine->Delete(userKey.value()));
    ASSERT_TRUE(m_engine->Delete(emailKey.value()));

    // RE-SUPPLY the inputs EXPLICITLY (B-C iv: the handoff cleared them
    // after the first read — a test that does not re-supply passes
    // vacuously).
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", kBootstrapEmail));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", kBootstrapPassword));
    PerformAdminBootstrapHandoff();
    init_identity_overrides(&m_pm, m_locator);

    // The deleted administrator was NOT recreated.
    EXPECT_TRUE(m_engine->Scan(KeyBuilder::MakePrefix("identity", "users")).empty())
        << "the marker must prevent recreation of the deleted administrator";
    std::string indexResurrected;
    EXPECT_EQ(ReadResult::NotFound,
              m_engine->TryGet(emailKey.value(), indexResurrected));
}

/// Production with no bootstrap credentials creates nothing at all — the
/// handoff registers the (empty) services exactly as the entry point does.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_BootstrapWithoutEnvCreatesNothing)
{
    RegisterMode(DeploymentMode::Production);
    ASSERT_TRUE(genius::os::ClearEnvVar("GENIUS_ADMIN_EMAIL"));
    ASSERT_TRUE(genius::os::ClearEnvVar("GENIUS_ADMIN_PASSWORD"));
    PerformAdminBootstrapHandoff();
    init_identity_overrides(&m_pm, m_locator);

    EXPECT_TRUE(m_engine->Scan(KeyBuilder::MakePrefix("identity", "users")).empty());
    EXPECT_TRUE(m_engine->Scan(KeyBuilder::MakePrefix("identity", "users_by_email")).empty());
    EXPECT_EQ(kSeededPosRoles, m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles")).size());
    std::string marker;
    EXPECT_EQ(ReadResult::NotFound, m_engine->TryGet(BootstrapMarkerKey(), marker));
}

/// The handoff closes the inheritance path (P-05/T-23.2-02-08): after the
/// main()-shaped sequence, BOTH env vars are gone — not just the password
/// (B-C iv). The probe values are never printed.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_EnvSecretClearedAfterBootstrap)
{
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", "probe-email@test.local"));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", "probe-value"));

    // The main()-shaped handoff EXACTLY as production performs it:
    // getenv-read -> locator-register -> os::ClearEnvVar.
    PerformAdminBootstrapHandoff();

    const char* email = std::getenv("GENIUS_ADMIN_EMAIL");
    const char* password = std::getenv("GENIUS_ADMIN_PASSWORD");
    EXPECT_TRUE(email == nullptr || email[0] == '\0')
        << "the bootstrap email must be consumed and cleared";
    EXPECT_TRUE(password == nullptr || password[0] == '\0')
        << "the bootstrap password must be consumed and cleared";
}

/// A failed bootstrap transaction is all-or-nothing (B-C iii): with the
/// WriteBatch armed to fail, the bootstrap REACHES the batch (attempt
/// recorded), nothing is written — user row, email index, canonical role
/// row and completion marker are ALL absent — and the bootstrap is not
/// marked complete.
TEST_F(EmptyDbAuthTest, RealHandler_DeploymentMode_BootstrapFailedBatchWritesNothing)
{
    RegisterMode(DeploymentMode::Production);
    // The PRODUCTION HANDOFF FIRST so the locator carries the credentials
    // exactly as the live server would.
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_EMAIL", kBootstrapEmail));
    ASSERT_TRUE(genius::os::SetEnvVar("GENIUS_ADMIN_PASSWORD", kBootstrapPassword));
    PerformAdminBootstrapHandoff();

    // Wrap the engine: every call forwards to RocksDB; the next WriteBatch
    // fails and the attempt is recorded.
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    failingEngine.m_failNextWriteBatch = true;

    init_identity_overrides(&m_pm, m_locator);

    // The bootstrap REACHED the batch and failed there — not skipped.
    EXPECT_TRUE(failingEngine.m_writeBatchAttempted)
        << "the bootstrap must have attempted its transaction";

    // All four keys stay absent — the failed batch wrote nothing.
    EXPECT_TRUE(failingEngine.Scan(KeyBuilder::MakePrefix("identity", "users")).empty());
    EXPECT_TRUE(failingEngine.Scan(KeyBuilder::MakePrefix("identity", "users_by_email")).empty());
    EXPECT_TRUE(failingEngine.Scan(KeyBuilder::MakePrefix("identity", "roles")).empty());
    std::string marker;
    EXPECT_EQ(ReadResult::NotFound, failingEngine.TryGet(BootstrapMarkerKey(), marker))
        << "a failed bootstrap must not be marked complete";
}

// ============================================================================
// Session-revocation contract (23.2-03, D-02/D-15): the ONE serialized
// session-mutation mechanism — sid mint/preserve/revoke, digest records,
// single-use rotation, real logout, batch admin revocation — plus the D-02
// atomicity correction (storage failure is never success; a superseded
// logout cannot touch its successor) and the P-03/P-04/P-11 read-triage and
// commit-recheck cases. Every case is a synchronous m_pm.Route dispatch on
// the fresh RocksDB fixture — zero timed waits.
// ============================================================================

/// The session-record key for a user (the SessionStore-owned key), for
/// direct engine probes in the revocation contract tests.
static std::string SessionRecordKeyFor(const std::string& userId)
{
    return KeyBuilder::Build("identity", "refresh_tokens", userId).value();
}

/// Route a login through the REAL handler and return the parsed response.
static json LoginViaRoute(PluginManager&        pm,
                          const RequestContext& ctx,
                          const std::string&     email,
                          const std::string&     password)
{
    json body;
    body["email"]    = email;
    body["password"] = password;
    return json::parse(pm.Route(ctx, "POST", "/api/v1/auth/login", body.dump()));
}

/// Route a refresh through the REAL handler and return the parsed response.
static json RefreshViaRoute(PluginManager& pm, const RequestContext& ctx, const std::string& refreshToken)
{
    json body;
    body["refresh_token"] = refreshToken;
    return json::parse(pm.Route(ctx, "POST", "/api/v1/auth/refresh", body.dump()));
}

/// True when every char is a lowercase hex digit.
static bool IsLowercaseHex(const std::string& value)
{
    for (const char c : value)
    {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return false;
        }
    }
    return true;
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_LoginMintsSessionId)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const json record = json::parse(recordStr);
    ASSERT_TRUE(record.contains("session_id"));
    const std::string sid = record.at("session_id").get<std::string>();
    ASSERT_EQ(32u, sid.size()) << "the session id is 16 bytes hex-encoded (D-15)";
    EXPECT_TRUE(IsLowercaseHex(sid)) << "the session id is lowercase hex: " << sid;

    // Claim plumbing end to end: the access token carries the same sid.
    RequestContext tokenCtx;
    ASSERT_TRUE(ValidateJwtToken(login.at("access_token").get<std::string>(),
                                 kTestSecret, tokenCtx));
    EXPECT_EQ(sid, tokenCtx.sessionId);
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_SecondLoginRotatesSessionId)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto first = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(first.contains("error")) << first.dump();
    const auto second = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(second.contains("error")) << second.dump();

    RequestContext firstCtx;
    ASSERT_TRUE(ValidateJwtToken(first.at("access_token").get<std::string>(), kTestSecret, firstCtx));
    RequestContext secondCtx;
    ASSERT_TRUE(ValidateJwtToken(second.at("access_token").get<std::string>(), kTestSecret, secondCtx));

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const json record = json::parse(recordStr);

    EXPECT_NE(firstCtx.sessionId, secondCtx.sessionId)
        << "each login mints a fresh session id (D-15)";
    EXPECT_EQ(secondCtx.sessionId, record.at("session_id").get<std::string>())
        << "the record carries the SECOND login's session (latest-login-wins)";
    EXPECT_NE(firstCtx.sessionId, record.at("session_id").get<std::string>())
        << "the first token's session is no longer the record's";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_LogoutDeletesRecord)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    // The caller ctx the middleware would build: userId + sid from the token.
    RequestContext logoutCtx;
    ASSERT_TRUE(ValidateJwtToken(login.at("access_token").get<std::string>(), kTestSecret, logoutCtx));

    // Spec declares 204 only: logout succeeds with an empty body.
    const std::string response = m_pm.Route(logoutCtx, "POST", "/api/v1/auth/logout", "");
    EXPECT_TRUE(response.empty()) << response;

    // CR-01: the record is GONE.
    std::string leftover;
    EXPECT_FALSE(m_engine->Get(SessionRecordKeyFor("user-test-001"), leftover))
        << "logout must delete the session record";

    // The pre-logout ctx no longer matches any record: the refresh credential
    // is dead too.
    auto denied = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>())
        << "a logged-out session must not refresh";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_LogoutWithoutUserIdReturnsUnauthorized)
{
    init_identity_overrides(&m_pm, m_locator);

    RequestContext anonCtx; // no userId
    auto resp = json::parse(m_pm.Route(anonCtx, "POST", "/api/v1/auth/logout", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("UNAUTHORIZED", resp.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_RefreshPreservesSessionId)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const std::string originalSid =
        json::parse(recordStr).at("session_id").get<std::string>();

    const auto refreshed =
        RefreshViaRoute(m_pm, m_ctx, login.at("refresh_token").get<std::string>());
    ASSERT_FALSE(refreshed.contains("error")) << refreshed.dump();

    std::string rotatedStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), rotatedStr));
    const json rotated = json::parse(rotatedStr);
    EXPECT_EQ(originalSid, rotated.at("session_id").get<std::string>())
        << "rotation must PRESERVE the session — no self-eviction (D-15)";

    RequestContext tokenCtx;
    ASSERT_TRUE(ValidateJwtToken(refreshed.at("access_token").get<std::string>(),
                                 kTestSecret, tokenCtx));
    EXPECT_EQ(originalSid, tokenCtx.sessionId);
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_MissingRecordFailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    // The record-mutation pattern (the established direct-engine way): remove
    // the record, then prove the mechanism fails closed at its boundary.
    ASSERT_TRUE(m_engine->Delete(SessionRecordKeyFor("user-test-001")));

    json candidate;
    candidate["session_id"]     = "a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6";
    candidate["refresh_digest"] = Sha256Hex("candidate-credential");
    candidate["updated_at"]     = "2026-01-01T00:00:00Z";
    SessionStore store(*m_engine);
    EXPECT_EQ(SessionMutationResult::NoMatch,
              store.RotateIfDigestMatches("user-test-001", Sha256Hex(issuedRefresh), candidate))
        << "rotation must fail closed on an absent record";

    auto denied = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>())
        << "a session with no record must not refresh";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_PreUpgradeRecordWithoutSessionIdFailsRefresh)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    // Hand-craft the pre-upgrade shape (plaintext token, no session_id, no
    // refresh_digest) over the live record — the direct-engine mutation way.
    json legacy;
    legacy["token"]      = issuedRefresh;
    legacy["updated_at"] = "2026-01-01T00:00:00Z";
    ASSERT_TRUE(m_engine->Put(SessionRecordKeyFor("user-test-001"), legacy.dump()));

    auto denied = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_TRUE(denied.contains("error")) << denied.dump();
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>())
        << "a pre-upgrade sessionless record must never refresh — reject-on-read "
           "is revocation (A-08/A-15), one re-login";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_UserDeleteRevokesSession)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("victim-session@test.com", kTestPassword, "user-victim-session-001");

    // Log in as the target — its session record is live.
    const auto login = LoginViaRoute(m_pm, m_ctx, "victim-session@test.com", kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    std::string present;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-victim-session-001"), present))
        << "precondition: the target holds a live session record";

    // Admin caller (the fixture default carries identity:users:write via *:*).
    const std::string response = m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-victim-session-001", "");
    EXPECT_TRUE(response.empty()) << response;

    std::string leftover;
    EXPECT_FALSE(m_engine->Get(SessionRecordKeyFor("user-victim-session-001"), leftover))
        << "users_delete must revoke the session in the same WriteBatch (D-15c)";
}

// ----------------------------------------------------------------------------
// The owner's D-02 atomicity correction: storage failure is never success,
// and a superseded session can never delete or restore its successor.
// ----------------------------------------------------------------------------

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_D02_LogoutStorageFailureReturnsStorageError)
{
    // Wrap FIRST so init binds the handlers' store to the decorator.
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    RequestContext logoutCtx;
    ASSERT_TRUE(ValidateJwtToken(login.at("access_token").get<std::string>(), kTestSecret, logoutCtx));

    failingEngine.m_failNextDelete = true;
    auto resp = json::parse(m_pm.Route(logoutCtx, "POST", "/api/v1/auth/logout", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("STORAGE_ERROR", resp.at("error").at("code").get<std::string>())
        << "a failed Delete must never report the session revoked (D-02)";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_D02_SupersededLogoutCannotDeleteSuccessor)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto first = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(first.contains("error")) << first.dump();
    const auto second = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(second.contains("error")) << second.dump();

    RequestContext staleCtx;
    ASSERT_TRUE(ValidateJwtToken(first.at("access_token").get<std::string>(), kTestSecret, staleCtx));

    // A superseded logout answers success — but reveals nothing and TOUCHES
    // nothing: the successor's record survives (the D-02 headline case).
    const std::string response = m_pm.Route(staleCtx, "POST", "/api/v1/auth/logout", "");
    EXPECT_TRUE(response.empty()) << response;

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const json record = json::parse(recordStr);
    RequestContext successorCtx;
    ASSERT_TRUE(ValidateJwtToken(second.at("access_token").get<std::string>(), kTestSecret, successorCtx));
    EXPECT_EQ(successorCtx.sessionId, record.at("session_id").get<std::string>())
        << "the successor's session survived the superseded logout";
    EXPECT_EQ(Sha256Hex(second.at("refresh_token").get<std::string>()),
              record.at("refresh_digest").get<std::string>())
        << "the successor's credential digest is untouched";

    // ...and the successor's token still refreshes.
    auto refreshed =
        RefreshViaRoute(m_pm, m_ctx, second.at("refresh_token").get<std::string>());
    ASSERT_FALSE(refreshed.contains("error")) << refreshed.dump();
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_D02_RotateStorageFailureLeavesRecordIntact)
{
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    std::string before;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), before));

    failingEngine.m_failNextPut = true;
    auto failed = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_TRUE(failed.contains("error")) << failed.dump();
    EXPECT_EQ("STORAGE_ERROR", failed.at("error").at("code").get<std::string>())
        << "a failed rotation write is an error, never success (D-02)";

    // The record is UNCHANGED — single-use did not consume the credential.
    std::string after;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), after));
    EXPECT_EQ(json::parse(before), json::parse(after))
        << "the failed rotation must leave session_id and refresh_digest intact";

    // The old credential still works once the one-shot failure cleared.
    auto retried = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_FALSE(retried.contains("error")) << retried.dump()
        << "the previous digest must survive a failed rotation (P-04)";
}

// ----------------------------------------------------------------------------
// Read-failure triage and the serialized commit (P-03/P-04/P-11): a read
// failure is a STORAGE_ERROR never mistaken for absence, a failed mutation
// never strands the client, rotation is single-use, and the login commit
// revalidates the account inside the mutex.
// ----------------------------------------------------------------------------

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_ReadFailure_LogoutReadErrorReturnsStorageErrorNotSuccess)
{
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    RequestContext logoutCtx;
    ASSERT_TRUE(ValidateJwtToken(login.at("access_token").get<std::string>(), kTestSecret, logoutCtx));

    failingEngine.m_failNextGet = true;
    auto resp = json::parse(m_pm.Route(logoutCtx, "POST", "/api/v1/auth/logout", ""));
    ASSERT_TRUE(resp.contains("error")) << resp.dump();
    EXPECT_EQ("STORAGE_ERROR", resp.at("error").at("code").get<std::string>())
        << "logout never reports success on a failed read — the session may "
           "still be live (P-03)";

    // The failure flag was one-shot: a direct engine Get shows the record
    // STILL PRESENT with its original digest.
    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const json record = json::parse(recordStr);
    EXPECT_EQ(Sha256Hex(issuedRefresh), record.at("refresh_digest").get<std::string>())
        << "the failed read must not have mutated the session";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_ReadFailure_RefreshSucceedsOnSecondAttemptAfterReadFailure)
{
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    failingEngine.m_failNextGet = true;
    auto failed = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_TRUE(failed.contains("error")) << failed.dump();
    EXPECT_EQ("STORAGE_ERROR", failed.at("error").at("code").get<std::string>())
        << "a mutation-time read error is a storage error, never absence (P-03)";

    // The previous digest is intact: the retry with the SAME credential
    // succeeds (the P-04 no-strand contract)...
    auto retried = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_FALSE(retried.contains("error")) << retried.dump()
        << "a failed mutation never strands the client";

    // ...and the returned credential works on the NEXT refresh.
    auto next = RefreshViaRoute(m_pm, m_ctx, retried.at("refresh_token").get<std::string>());
    ASSERT_FALSE(next.contains("error")) << next.dump()
        << "the credential returned after the failed attempt must be live";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_ReadFailure_ConcurrentRotationCommitsExactlyOneSuccessor)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();
    const std::string presentedDigest = Sha256Hex(issuedRefresh);

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const std::string preservedSid =
        json::parse(recordStr).at("session_id").get<std::string>();

    // Deterministic interleaving at the owning-module boundary (synchronous):
    // two immediate-succession rotations with the SAME presented digest but
    // two different candidates — exactly ONE commits (single-use, A-13).
    auto candidate = [&preservedSid](const std::string& seed)
    {
        json record;
        record["session_id"]     = preservedSid;
        record["refresh_digest"] = Sha256Hex(seed);
        record["updated_at"]     = "2026-01-01T00:00:00Z";
        return record;
    };

    SessionStore store(*m_engine);
    const SessionMutationResult first =
        store.RotateIfDigestMatches("user-test-001", presentedDigest, candidate("first-candidate"));
    const SessionMutationResult second =
        store.RotateIfDigestMatches("user-test-001", presentedDigest, candidate("second-candidate"));

    EXPECT_EQ(SessionMutationResult::Success, first);
    EXPECT_EQ(SessionMutationResult::NoMatch, second)
        << "the second presentation of the same digest is dead — single-use";

    std::string after;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), after));
    EXPECT_EQ(Sha256Hex("first-candidate"),
              json::parse(after).at("refresh_digest").get<std::string>())
        << "the stored digest is the SUCCESS candidate's";
}

TEST_F(AuthLoginTest, RealHandler_SessionRevocation_ReadFailure_LoginCommitFailsForDeletedUser)
{
    init_identity_overrides(&m_pm, m_locator);

    // The commit-time account revalidation (P-11), aimed DIRECTLY at the
    // mechanism: routing a full login after deleting the user row never
    // reaches the commit recheck (the handler's own credential lookup
    // rejects first, so a Route-level case would pass vacuously). REMOVE
    // the recheck inside ReplaceSession and this test MUST FAIL.
    auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    ASSERT_TRUE(m_engine->Delete(userKey.value()));

    json candidate;
    candidate["session_id"]     = "a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6";
    candidate["refresh_digest"] = Sha256Hex("candidate-credential");
    candidate["updated_at"]     = "2026-01-01T00:00:00Z";

    SessionStore store(*m_engine);
    EXPECT_EQ(SessionMutationResult::NoMatch, store.ReplaceSession("user-test-001", candidate))
        << "the serialized commit must revalidate the account inside the mutex";

    std::string written;
    EXPECT_FALSE(m_engine->Get(SessionRecordKeyFor("user-test-001"), written))
        << "no session row may be written for a deleted user";
}

// ----------------------------------------------------------------------------
// Purpose claims (D-05): typ enforcement at the refresh boundary, and the
// record stores a digest, never the credential.
// ----------------------------------------------------------------------------

TEST_F(AuthLoginTest, RealHandler_PurposeClaims_RefreshRejectsAccessTokenCredential)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Present the ACCESS token where only a refresh credential belongs —
    // typ enforcement at the refresh boundary (A-07/IN-06).
    auto denied = RefreshViaRoute(m_pm, m_ctx, login.at("access_token").get<std::string>());
    ASSERT_TRUE(denied.contains("error")) << denied.dump();
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_PurposeClaims_RecordStoresDigestNotCredential)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));

    EXPECT_EQ(std::string::npos, recordStr.find(issuedRefresh))
        << "the plaintext credential must never appear in the record bytes (A-08)";
    const json record = json::parse(recordStr);
    const std::string digest = record.at("refresh_digest").get<std::string>();
    EXPECT_EQ(64u, digest.size()) << "the digest is SHA-256 hex";
    EXPECT_TRUE(IsLowercaseHex(digest)) << "the digest is lowercase hex: " << digest;
}

// ============================================================================
// Account-status enforcement (23.2-04, A-04 / D-05 item 10) — the read-side
// session check denies a non-active account at the NEXT authenticated
// request, and the login/refresh boundaries deny it with the byte-identical
// envelopes. Enforcement only: the status is seeded DIRECTLY via the engine
// (no status-writer ships, per the owner directive).
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_DisabledUserDeniedAtSessionCheck)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Seed the status directly (the record-mutation pattern).
    OverwriteUserField("user-test-001", "status", "disabled");

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_FALSE(ValidateActiveSession(ctx, *m_engine))
        << "a disabled account must fail the next session check";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_ActiveUserPassesSessionCheck)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Explicit active seed — the guard against an over-broad deny.
    OverwriteUserField("user-test-001", "status", "active");

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_TRUE(ValidateActiveSession(ctx, *m_engine))
        << "an active account with a live session must pass";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_MissingStatusFieldFailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Corrupt-row posture: status is spec-required and every writer emits
    // it — a missing field is an anomaly, and the check fails closed.
    OverwriteUserField("user-test-001", "status", nullptr);

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_FALSE(ValidateActiveSession(ctx, *m_engine))
        << "a user row without a status field must deny";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_DeletedUserRecordFailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    ASSERT_TRUE(m_engine->Delete(userKey.value()));

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_FALSE(ValidateActiveSession(ctx, *m_engine))
        << "a deleted account must fail the session check";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_DisabledUserCannotSignIn)
{
    init_identity_overrides(&m_pm, m_locator);

    // Seed the status directly, then sign in with the CORRECT credentials.
    OverwriteUserField("user-test-001", "status", "disabled");

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_TRUE(login.contains("error")) << login.dump();
    // The byte-identical wrong-password envelope (plan 03's boundary gate):
    // no account-status oracle in the body.
    EXPECT_EQ("INVALID_CREDENTIALS", login.at("error").at("code").get<std::string>());
    EXPECT_EQ("Invalid email or password",
              login.at("error").at("message").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_DisabledUserCannotRefresh)
{
    init_identity_overrides(&m_pm, m_locator);

    // Login while active — the session record is live.
    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    // Then the account is disabled.
    OverwriteUserField("user-test-001", "status", "disabled");

    const auto denied = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_TRUE(denied.contains("error")) << denied.dump();
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>())
        << "a disabled account must not refresh";

    // The denied refresh consumed/rotated NOTHING (the pre-mutation status
    // gate): the stored digest still names the issued credential.
    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    const json record = json::parse(recordStr);
    EXPECT_EQ(Sha256Hex(issuedRefresh),
              record.at("refresh_digest").get<std::string>())
        << "the denied refresh must leave the session record untouched";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_UserDisabledThroughUpdateCannotSignIn)
{
    init_identity_overrides(&m_pm, m_locator);

    // Disabled through the admin update, with the correct credentials.
    const auto patch = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", R"({"status":"disabled"})"));
    ASSERT_FALSE(patch.contains("error")) << patch.dump();

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_TRUE(login.contains("error")) << login.dump();
    EXPECT_EQ("INVALID_CREDENTIALS", login.at("error").at("code").get<std::string>());
    EXPECT_EQ("Invalid email or password",
              login.at("error").at("message").get<std::string>());
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_UserDisabledThroughUpdateCannotRefresh)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();
    const std::string issuedRefresh = login.at("refresh_token").get<std::string>();

    // Then an admin disables the account.
    const auto patch = json::parse(m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", R"({"status":"disabled"})"));
    ASSERT_FALSE(patch.contains("error")) << patch.dump();

    const auto denied = RefreshViaRoute(m_pm, m_ctx, issuedRefresh);
    ASSERT_TRUE(denied.contains("error")) << denied.dump();
    EXPECT_EQ("INVALID_TOKEN", denied.at("error").at("code").get<std::string>())
        << "a disabled account must not refresh";

    std::string recordStr;
    ASSERT_TRUE(m_engine->Get(SessionRecordKeyFor("user-test-001"), recordStr));
    EXPECT_EQ(Sha256Hex(issuedRefresh),
              json::parse(recordStr).at("refresh_digest").get<std::string>())
        << "the denied refresh must leave the session record untouched";
}

TEST_F(AuthLoginTest, RealHandler_StatusEnforcement_AbsentSessionRecordFailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // The middleware deny path at the predicate level: logout/admin
    // revocation deletes the record, and the next check must fail closed
    // (plan 03's MissingRecordFailsClosed pins the SessionStore boundary;
    // this pins the read side).
    ASSERT_TRUE(m_engine->Delete(SessionRecordKeyFor("user-test-001")));

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_FALSE(ValidateActiveSession(ctx, *m_engine))
        << "a session with no record must fail the check";
}

// ============================================================================
// Live-permission resolution (23.2-04, A-05 / P-10) — revocation is
// effective on the NEXT resolution with no re-login and no refresh; grants
// are REPLACED from the live role records, never appended; corrupt role
// rows fail closed; id-less legacy assignments reconcile to zero grants.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_LivePermissions_RoleRevocationEffectiveWithoutNewLogin)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUserWithLiveRoles(
        "revoke-live@test.com", kTestPassword, "user-revoke-live-001",
        {{"revokeliverole000000000000000000001", {"orders:read", "orders:write"}}});

    const auto login =
        LoginViaRoute(m_pm, m_ctx, "revoke-live@test.com", kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Revoke ONE grant by editing the live role record AFTER minting.
    PutLiveRole("revokeliverole000000000000000000001", {"orders:read"});

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    std::vector<std::string> out;
    EXPECT_TRUE(ValidateSessionAndResolvePermissions(ctx, *m_engine, out));
    EXPECT_NE(std::find(out.begin(), out.end(), "orders:read"), out.end())
        << "the surviving grant stands";
    EXPECT_EQ(std::find(out.begin(), out.end(), "orders:write"), out.end())
        << "the revoked grant is gone from the next resolution — no re-login, no refresh";
}

TEST_F(AuthLoginTest, RealHandler_LivePermissions_CorruptRoleRecordFailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUserWithLiveRoles(
        "corrupt-role@test.com", kTestPassword, "user-corrupt-role-001",
        {{"corruptrole000000000000000000000001", {"orders:read"}}});

    const auto login =
        LoginViaRoute(m_pm, m_ctx, "corrupt-role@test.com", kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    auto roleKey =
        KeyBuilder::Build("identity", "roles", "corruptrole000000000000000000000001");
    ASSERT_TRUE(roleKey.has_value());
    ASSERT_TRUE(m_engine->Put(roleKey.value(), "this is not json {{{"));

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    std::vector<std::string> out;
    EXPECT_FALSE(ValidateSessionAndResolvePermissions(ctx, *m_engine, out))
        << "a corrupt role record must fail closed";
}

TEST_F(AuthLoginTest, RealHandler_LivePermissions_EmptyRolesResolveTrue)
{
    init_identity_overrides(&m_pm, m_locator);

    // kTestEmail is seeded with no roles and no role_ids.
    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    std::vector<std::string> out;
    EXPECT_TRUE(ValidateSessionAndResolvePermissions(ctx, *m_engine, out));
    EXPECT_TRUE(out.empty()) << "no roles means no grants";
}

TEST_F(AuthLoginTest, RealHandler_LivePermissions_StaleWildcardClaimYieldsEmptyWhenLiveGrantRemoved)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUserWithLiveRoles(
        "wild@test.com", kTestPassword, "user-wild-001",
        {{"wildrole00000000000000000000000001", {"*:*"}}});

    const auto login = LoginViaRoute(m_pm, m_ctx, "wild@test.com", kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // The minted token's perms claim carries the wildcard...
    RequestContext minted;
    ASSERT_TRUE(ValidateJwtToken(login.at("access_token").get<std::string>(),
                                 kTestSecret, minted));
    ASSERT_NE(std::find(minted.permissions.begin(), minted.permissions.end(), "*:*"),
              minted.permissions.end());

    // ...then the LIVE grant is removed while the token stays
    // signature-valid (P-10's headline case).
    PutLiveRole("wildrole00000000000000000000000001", {});

    std::vector<std::string> out;
    EXPECT_TRUE(ValidateSessionAndResolvePermissions(minted, *m_engine, out))
        << "session validity is unaffected by the grant removal";
    EXPECT_EQ(std::find(out.begin(), out.end(), "*:*"), out.end())
        << "REPLACE semantics: the stale claim grant is gone from effective permissions";
    EXPECT_TRUE(out.empty());
}

TEST_F(AuthLoginTest, RealHandler_LivePermissions_IdlessLegacyRolesResolveEmpty)
{
    init_identity_overrides(&m_pm, m_locator);

    // The PRE-UPGRADE shape: roles embedded with names+permissions, no id,
    // no role_ids. Resolution is true with EMPTY permissions — the
    // fail-closed legacy reconciliation (authenticated, zero effective
    // grants; an admin must re-assign resolvable roles — never
    // embedded-grant restoration).
    SeedUser("legacy-idless@test.com", kTestPassword, "user-idless-001",
             json::array({
                 json{{"name", "pos"},
                      {"permissions", json::array({"orders:read"})}},
             }));

    const auto login =
        LoginViaRoute(m_pm, m_ctx, "legacy-idless@test.com", kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump()
        << "the legacy account still authenticates";

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    std::vector<std::string> out;
    EXPECT_TRUE(ValidateSessionAndResolvePermissions(ctx, *m_engine, out));
    EXPECT_TRUE(out.empty())
        << "id-less legacy assignments reconcile to zero effective permissions";
}

// ============================================================================
// Containment (23.2-04, A-17/WR-13) — a corrupt stored record fails closed
// per request WITHOUT crashing the dispatch boundary, and the next request
// is still served.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_Containment_CorruptUserRecordDoesNotCrashServer)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("second@test.com", kTestPassword, "user-second-001");

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    // Corrupt the caller's stored row with a non-JSON payload.
    PutRawUserRecord("user-test-001", "this is not json {{{");

    // GET /api/v1/auth/me answers the contained error envelope — NOT a
    // crash (the handler's contained parse; the dispatch catch is the belt
    // at the boundary below the middleware).
    const RequestContext meCtx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    const std::string me = m_pm.Route(meCtx, "GET", "/api/v1/auth/me", "");
    const json meDoc = json::parse(me);
    EXPECT_TRUE(meDoc.contains("error")) << me;

    // The very next request is still served — one corrupt record cannot
    // take the server down.
    const auto second =
        LoginViaRoute(m_pm, m_ctx, "second@test.com", kTestPassword);
    ASSERT_FALSE(second.contains("error")) << second.dump()
        << "the dispatch boundary must keep serving after a corrupt-record request";
}

TEST_F(AuthLoginTest, RealHandler_Containment_CorruptSessionRecordDeniedNotCrash)
{
    init_identity_overrides(&m_pm, m_locator);

    const auto login = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_FALSE(login.contains("error")) << login.dump();

    ASSERT_TRUE(m_engine->Put(SessionRecordKeyFor("user-test-001"), "not json {{{"));

    const RequestContext ctx =
        CtxFromAccessToken(login.at("access_token").get<std::string>());
    EXPECT_FALSE(ValidateActiveSession(ctx, *m_engine))
        << "a corrupt session record must deny, never crash";
}

TEST_F(AuthLoginTest, RealHandler_Containment_CorruptCredentialRowDeniedNotCrash)
{
    init_identity_overrides(&m_pm, m_locator);

    // A type-violating password_hash (storable via the generic update stub's
    // body merge): the credential parse fails closed (G1-01) — the shared
    // INVALID_CREDENTIALS envelope, never a json::exception escaping the
    // credential reader and terminating the process.
    OverwriteUserField("user-test-001", "password_hash", 123);
    const auto badHash = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_TRUE(badHash.contains("error")) << badHash.dump();
    EXPECT_EQ("INVALID_CREDENTIALS",
              badHash.at("error").at("code").get<std::string>());

    // The iteration cases below need an otherwise-VALID hash row: against
    // the corrupt hash above, the credential parse denies before any
    // iteration bound is consulted. Re-seed the minted credential first.
    SeedUser(kTestEmail, kTestPassword, "user-test-001");

    // A FRACTIONAL count must be rejected as a type, before any numeric
    // conversion (G1-01 residual): under truncating conversion
    // <minted>.5 narrows to the minted count and the corrupt row still
    // VERIFIES against the valid hash.
    const json fractionalIterations =
        static_cast<double>(HashPassword(kTestPassword).iterations) + 0.5;
    OverwriteUserField("user-test-001", "password_iterations", fractionalIterations);
    const auto badFraction = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_TRUE(badFraction.contains("error")) << badFraction.dump();
    EXPECT_EQ("INVALID_CREDENTIALS",
              badFraction.at("error").at("code").get<std::string>());

    // An absurd iteration count is rejected by the sane bound (G1-01)
    // instead of pinning the single thread inside PBKDF2 for hours — same
    // denial envelope; without the bound this login would never return.
    OverwriteUserField("user-test-001", "password_iterations", 2000000000);
    const auto badIterations = LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword);
    ASSERT_TRUE(badIterations.contains("error")) << badIterations.dump();
    EXPECT_EQ("INVALID_CREDENTIALS",
              badIterations.at("error").at("code").get<std::string>());
}

// ============================================================================
// 23.2-05 — AssignmentGate: the ONE role-assignment authority gate
// (A-02/A-03, P-01). Every case dispatches through m_pm.Route against the
// real handlers on fresh RocksDB; negative cases override m_ctx.permissions
// to model narrow callers and prove the denial leaves the user record and
// the email index byte-identical (B-G: no partial write).
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_UsersWriteOnlyCannotSelfPromote)
{
    init_identity_overrides(&m_pm, m_locator);

    // Fixture setup as the wildcard admin: a stored role carrying a
    // permission the narrow caller will NOT hold (A-02's escalation path).
    json roleBody;
    roleBody["name"]        = "powerful-role";
    roleBody["permissions"] = json::array({"identity:roles:write"});
    roleBody["scope"]       = "tenant";
    const auto created =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/roles", roleBody.dump()));
    ASSERT_FALSE(created.contains("error")) << created.dump();
    const std::string powerfulRoleId = created.value("id", std::string());
    ASSERT_FALSE(powerfulRoleId.empty()) << created.dump();

    // The narrow caller: users-write ONLY.
    m_ctx.permissions = {"identity:users:write"};

    const auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));
    const std::string indexKey = TestEmailIndexKey(kTestEmail);
    std::string indexBefore;
    ASSERT_TRUE(m_engine->Get(indexKey, indexBefore));

    json body;
    body["role_ids"] = json::array({powerfulRoleId});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    // The denial left NO partial write: record and login index
    // byte-identical to their pre-request snapshots.
    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter);
    std::string indexAfter;
    ASSERT_TRUE(m_engine->Get(indexKey, indexAfter));
    EXPECT_EQ(indexBefore, indexAfter);
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_CrossTenantRoleBindDenied)
{
    init_identity_overrides(&m_pm, m_locator);

    // A role row of ANOTHER tenant, carrying exactly the permissions the
    // caller holds — only the tenant-ownership rule can deny (P-01).
    json foreignRole;
    foreignRole["id"]              = "foreigntenantrole00000000000001";
    foreignRole["name"]            = "foreign-role";
    foreignRole["permissions"]      = json::array({"identity:users:write", "identity:roles:write"});
    foreignRole["tenant_id"]       = "other-tenant";
    foreignRole["organization_id"]  = "";
    foreignRole["scope"]            = "tenant";
    const auto roleKey = KeyBuilder::Build("identity", "roles", "foreigntenantrole00000000000001");
    ASSERT_TRUE(roleKey.has_value());
    ASSERT_TRUE(m_engine->Put(roleKey.value(), foreignRole.dump()));

    m_ctx.permissions = {"identity:users:write", "identity:roles:write"};

    const auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));

    json body;
    body["role_ids"] = json::array({"foreigntenantrole00000000000001"});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter)
        << "a denied foreign-tenant bind must not touch the user record";
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_EmptyOrganizationOnOrgScopedGrantDenied)
{
    init_identity_overrides(&m_pm, m_locator);

    // An organization-scoped role carrying an EMPTY organization id: the
    // grant's organization provenance cannot be established (B-G's
    // scope-validation rule — deny, never grant at an assumed org).
    PutLiveRoleScoped("orgscope-noorg-role", {"identity:users:write"},
                      "organization", "");

    m_ctx.permissions = {"identity:users:write"};

    const auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));

    json body;
    body["role_ids"] = json::array({"orgscope-noorg-role"});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter);
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_WildcardCallerCanAssign)
{
    init_identity_overrides(&m_pm, m_locator);

    // Positive control (A-03: the seeded wildcard admin is unaffected): the
    // same role shape the escalation case uses, assigned by the wildcard
    // caller, succeeds.
    json roleBody;
    roleBody["name"]        = "wildcard-assignable";
    roleBody["permissions"] = json::array({"identity:roles:write"});
    roleBody["scope"]       = "tenant";
    const auto created =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/roles", roleBody.dump()));
    ASSERT_FALSE(created.contains("error")) << created.dump();
    const std::string roleId = created.value("id", std::string());
    ASSERT_FALSE(roleId.empty()) << created.dump();

    json body;
    body["role_ids"] = json::array({roleId});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    ASSERT_TRUE(data.at("roles").is_array()) << response;
    ASSERT_FALSE(data.at("roles").empty()) << response;
    EXPECT_EQ(roleId, data.at("roles").at(0).value("id", std::string())) << response;
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_SameTenantDifferentOrganizationDenied)
{
    init_identity_overrides(&m_pm, m_locator);

    // P-01 organization rule: a role of the SAME tenant but another
    // organization, carrying only permissions the caller holds.
    PutLiveRoleScoped("crossorg-role", {"identity:users:write"}, "tenant", "org-b");
    m_ctx.permissions    = {"identity:users:write"};
    m_ctx.organizationId = "org-a";

    const auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));
    const std::string indexKey = TestEmailIndexKey(kTestEmail);
    std::string indexBefore;
    ASSERT_TRUE(m_engine->Get(indexKey, indexBefore));

    json body;
    body["role_ids"] = json::array({"crossorg-role"});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter);
    std::string indexAfter;
    ASSERT_TRUE(m_engine->Get(indexKey, indexAfter));
    EXPECT_EQ(indexBefore, indexAfter);
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_CrossTenantTargetKeepsNotFoundEnvelope)
{
    init_identity_overrides(&m_pm, m_locator);

    // The user row moves to another tenant, then the admin PATCHes it: the
    // established cross-tenant contract answers NOT_FOUND — the gated path
    // introduces no new cross-tenant oracle (B-G: never both envelopes).
    OverwriteUserField("user-test-001", "tenant_id", "other-tenant");

    const auto userKey = KeyBuilder::Build("identity", "users", "user-test-001");
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));

    json body;
    body["role_ids"] = json::array({kAdminRoleIdSeed});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("NOT_FOUND", data.at("error").at("code").get<std::string>()) << response;
    EXPECT_EQ("Entity not found",
              data.at("error").at("message").get<std::string>()) << response;

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter);
}

TEST_F(AuthLoginTest, RealHandler_AssignmentGate_SecondClaimOnSameEmailRejected)
{
    init_identity_overrides(&m_pm, m_locator);

    // S-05 pin (B-J d): the login index is the uniqueness constraint — a
    // second create claiming the same email is refused as a duplicate email
    // (EMAIL_IN_USE, Conflict category), and the first account is untouched.
    json firstBody;
    firstBody["email"]        = "dup@test.com";
    firstBody["display_name"] = "Dup One";
    const auto first =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/users", firstBody.dump()));
    ASSERT_FALSE(first.contains("error")) << first.dump();
    const std::string firstId = first.value("id", std::string());
    ASSERT_FALSE(firstId.empty()) << first.dump();

    const auto userKey = KeyBuilder::Build("identity", "users", firstId);
    ASSERT_TRUE(userKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordBefore));
    const std::string indexKey = TestEmailIndexKey("dup@test.com");
    std::string indexBefore;
    ASSERT_TRUE(m_engine->Get(indexKey, indexBefore));

    const auto second =
        json::parse(m_pm.Route(m_ctx, "POST", "/api/v1/users", firstBody.dump()));
    ASSERT_TRUE(second.contains("error")) << second.dump();
    EXPECT_EQ("EMAIL_IN_USE", second.at("error").at("code").get<std::string>()) << second.dump();

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(userKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter)
        << "the first user record must be untouched by the rejected claim";
    std::string indexAfter;
    ASSERT_TRUE(m_engine->Get(indexKey, indexAfter));
    EXPECT_EQ(indexBefore, indexAfter)
        << "the login index must still resolve to the FIRST account";
}

// ============================================================================
// 23.2-05 — RolesCeiling: the delegation ceiling over the roles writers
// (A-03, P-01) — every grant is bounded by what the caller holds, the
// POST-PATCH effective role is what is evaluated, and the canonical admin
// role is spelling-proof.
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_CeilingBlocksUnheldPermissionGrant)
{
    init_identity_overrides(&m_pm, m_locator);

    // A narrow role writer (roles:write only) submits roles_create whose
    // permission array includes a permission it does NOT hold.
    m_ctx.permissions = {"identity:roles:write"};

    const auto scanBefore =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));

    json body;
    body["name"]        = "over-grant";
    body["scope"]       = "tenant";
    body["permissions"] = json::array({"identity:users:write"});
    const std::string response = m_pm.Route(m_ctx, "POST", "/api/v1/roles", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    // No role row was written (Pitfall 5: the ceiling denies the GRANT,
    // not just the delta).
    const auto scanAfter =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    EXPECT_EQ(scanBefore.size(), scanAfter.size())
        << "a refused roles_create must not leave a role row behind";
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_CanonicalAdminRoleDeleteRejectedIncludingHyphenatedVariant)
{
    init_identity_overrides(&m_pm, m_locator);

    // A-03: the hyphenated spelling maps to the SAME storage key after
    // KeyBuilder::StripHyphens — the normalized protection must reject it
    // exactly like the raw form.
    const std::string hyphenated = "adminrole-00000000-00000000-0000001";
    ASSERT_EQ(kAdminRoleIdSeed, KeyBuilder::StripHyphens(hyphenated))
        << "precondition: the variant normalizes to the canonical id";

    const std::string rawUrl = std::string("/api/v1/roles/") + kAdminRoleIdSeed;
    const auto rawResponse   = json::parse(m_pm.Route(m_ctx, "DELETE", rawUrl, ""));
    ASSERT_TRUE(rawResponse.contains("error")) << rawResponse.dump();
    EXPECT_EQ("CONFLICT", rawResponse.at("error").at("code").get<std::string>())
        << rawResponse.dump();

    const std::string hyphenUrl = "/api/v1/roles/" + hyphenated;
    const auto hyphenResponse   = json::parse(m_pm.Route(m_ctx, "DELETE", hyphenUrl, ""));
    ASSERT_TRUE(hyphenResponse.contains("error")) << hyphenResponse.dump();
    EXPECT_EQ("CONFLICT", hyphenResponse.at("error").at("code").get<std::string>())
        << hyphenResponse.dump();

    // The admin role survives both attempts.
    const auto key = KeyBuilder::Build("identity", "roles", kAdminRoleIdSeed);
    std::string stored;
    ASSERT_TRUE(key.has_value());
    EXPECT_TRUE(m_engine->Get(key.value(), stored));
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_CanonicalAdminRoleUpdateRejectedHyphenated)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string hyphenated = "adminrole-00000000-00000000-0000001";
    ASSERT_EQ(kAdminRoleIdSeed, KeyBuilder::StripHyphens(hyphenated));

    json body;
    body["name"] = "hijacked";

    const std::string hyphenUrl = "/api/v1/roles/" + hyphenated;
    const auto hyphenResponse =
        json::parse(m_pm.Route(m_ctx, "PATCH", hyphenUrl, body.dump()));
    ASSERT_TRUE(hyphenResponse.contains("error")) << hyphenResponse.dump();
    EXPECT_EQ("CONFLICT", hyphenResponse.at("error").at("code").get<std::string>())
        << hyphenResponse.dump();

    const std::string rawUrl = std::string("/api/v1/roles/") + kAdminRoleIdSeed;
    const auto rawResponse =
        json::parse(m_pm.Route(m_ctx, "PATCH", rawUrl, body.dump()));
    ASSERT_TRUE(rawResponse.contains("error")) << rawResponse.dump();
    EXPECT_EQ("CONFLICT", rawResponse.at("error").at("code").get<std::string>())
        << rawResponse.dump();

    // The admin role row is untouched — name unchanged.
    const auto key = KeyBuilder::Build("identity", "roles", kAdminRoleIdSeed);
    std::string stored;
    ASSERT_TRUE(key.has_value());
    ASSERT_TRUE(m_engine->Get(key.value(), stored));
    const auto storedJson = json::parse(stored);
    EXPECT_NE("hijacked", storedJson.value("name", std::string())) << stored;
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_NarrowRoleWriterOwnRoleEditSucceeds)
{
    init_identity_overrides(&m_pm, m_locator);

    // Pitfall 5 positive control: a narrow role writer holding
    // identity:roles:write AND every permission the role carries, same
    // organization, supported scope covered by its own live scope — the
    // edit succeeds (the gate does not over-deny legitimate work).
    SeedCaller("caller-edit-001", "org-a", "caller-edit-role",
               {"identity:roles:write", "identity:users:read"}, "tenant");
    m_ctx.permissions = {"identity:roles:write", "identity:users:read"};
    PutLiveRoleScoped("target-edit-role", {"identity:users:read"},
                      "organization", "org-a");

    json body;
    body["name"] = "renamed-in-scope";
    const std::string response =
        m_pm.Route(m_ctx, "PATCH", "/api/v1/roles/target-edit-role", body.dump());
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    EXPECT_EQ("renamed-in-scope", data.value("name", std::string())) << response;
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_ScopeOnlyExpansionDenied)
{
    init_identity_overrides(&m_pm, m_locator);

    // P-01: a location-scoped caller holding every role permission submits
    // roles_update changing ONLY the scope (location -> organization; zero
    // permission delta). The POST-PATCH effective role is evaluated and
    // the expansion is denied.
    SeedCaller("caller-loc-001", "default", "caller-loc-role",
               {"identity:roles:write", "identity:users:read"}, "location");
    m_ctx.permissions = {"identity:roles:write", "identity:users:read"};
    PutLiveRoleScoped("target-loc-role", {"identity:users:read"},
                      "location", "default");

    const auto roleKey = KeyBuilder::Build("identity", "roles", "target-loc-role");
    ASSERT_TRUE(roleKey.has_value());
    std::string recordBefore;
    ASSERT_TRUE(m_engine->Get(roleKey.value(), recordBefore));

    json body;
    body["scope"] = "organization";
    const std::string response =
        m_pm.Route(m_ctx, "PATCH", "/api/v1/roles/target-loc-role", body.dump());
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;

    std::string recordAfter;
    ASSERT_TRUE(m_engine->Get(roleKey.value(), recordAfter));
    EXPECT_EQ(recordBefore, recordAfter)
        << "the denied scope expansion must leave the role row byte-identical";
}

TEST_F(AuthLoginTest, RoleScopeRejectsInvalidCreateAndUpdate)
{
    init_identity_overrides(&m_pm, m_locator);
    const std::string path = "/api/v1/roles";
    const auto created = json::parse(m_pm.Route(m_ctx, "POST", path, R"({"name":"valid","scope":"tenant"})"));
    const auto prefix = KeyBuilder::MakePrefix("identity", "roles");
    const auto before = m_engine->Scan(prefix);
    for (const bool create : {true, false})
    {
        const auto result = m_pm.RouteTyped(m_ctx,
                                            create ? "POST" : "PATCH",
                                            create ? path : path + "/" + created.at("id").get<std::string>(),
                                            R"({"name":"invalid","scope":"weird"})");
        EXPECT_EQ(boost::beast::http::status::bad_request, genius::os::HttpStatusForResult(result));
        EXPECT_EQ(before, m_engine->Scan(prefix));
        const auto error = json::parse(result.GetBody()).value("error", json::object());
        EXPECT_EQ("INVALID_REQUEST", error.value("code", ""));
        EXPECT_NE(std::string::npos,
                  error.value("message", "").find(R"(scope must be one of ["tenant", "organization", "location"])"));
    }
}

TEST_F(AuthLoginTest, RoleScopeAllowsAllValuesAndPartialUpdates)
{
    init_identity_overrides(&m_pm, m_locator);
    const std::string path = "/api/v1/roles";
    std::string previous = "location";
    for (const std::string scope : {"tenant", "organization", "location"})
    {
        const json body = {{"name", scope}, {"scope", scope}};
        const auto created = json::parse(m_pm.Route(m_ctx, "POST", path, body.dump()));
        ASSERT_EQ(scope, created.at("scope"));
        const auto url = path + "/" + created.at("id").get<std::string>();
        const json patch = {{"scope", previous}};
        EXPECT_EQ(previous, json::parse(m_pm.Route(m_ctx, "PATCH", url, patch.dump())).at("scope"));
        const auto renamed = json::parse(m_pm.Route(m_ctx, "PATCH", url, R"({"name":"renamed"})"));
        EXPECT_EQ("renamed", renamed.at("name"));
        EXPECT_EQ(previous, renamed.at("scope"));
        previous = scope;
    }
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_UnsupportedScopeValueDenied)
{
    init_identity_overrides(&m_pm, m_locator);

    // B-G scope establishment: a role whose effective scope is not in the
    // contract vocabulary {tenant, organization, location} cannot be
    // established -> deny, with no row written. On create the refusal is
    // the request validation (it runs before the authority gate), so a
    // narrow caller gets the same answer as a wildcard one.
    m_ctx.permissions = {"identity:roles:write"};

    const auto scanBefore =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));

    json createBody;
    createBody["name"]        = "galaxy-scope";
    createBody["scope"]       = "galaxy";
    createBody["permissions"] = json::array({"identity:roles:read"});
    const std::string createResponse =
        m_pm.Route(m_ctx, "POST", "/api/v1/roles", createBody.dump());
    const auto createData = json::parse(createResponse);
    ASSERT_TRUE(createData.contains("error")) << createResponse;
    EXPECT_EQ("INVALID_REQUEST",
              createData.at("error").at("code").get<std::string>())
        << createResponse;

    const auto scanAfter =
        m_engine->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    EXPECT_EQ(scanBefore.size(), scanAfter.size())
        << "no role row may be written for an unestablishable scope";

    // The ABSENT scope is equally unestablishable on update: a stored row
    // with no scope key cannot be edited into shape by a narrow caller.
    json scopeless;
    scopeless["id"]              = "scopelessrole0000000000000001";
    scopeless["name"]            = "scopeless";
    scopeless["permissions"]     = json::array({"identity:roles:read"});
    scopeless["tenant_id"]       = "default";
    scopeless["organization_id"]  = "";
    const auto scopelessKey =
        KeyBuilder::Build("identity", "roles", "scopelessrole0000000000000001");
    ASSERT_TRUE(scopelessKey.has_value());
    const std::string scopelessBefore = scopeless.dump();
    ASSERT_TRUE(m_engine->Put(scopelessKey.value(), scopelessBefore));

    json updateBody;
    updateBody["permissions"] = json::array({"identity:roles:read"});
    const std::string updateResponse = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/roles/scopelessrole0000000000000001", updateBody.dump());
    const auto updateData = json::parse(updateResponse);
    ASSERT_TRUE(updateData.contains("error")) << updateResponse;
    EXPECT_EQ("FORBIDDEN", updateData.at("error").at("code").get<std::string>())
        << updateResponse;

    std::string scopelessAfter;
    ASSERT_TRUE(m_engine->Get(scopelessKey.value(), scopelessAfter));
    EXPECT_EQ(scopelessBefore, scopelessAfter)
        << "the scope-less role row must be byte-identical after the denial";
}

TEST_F(AuthLoginTest, RealHandler_RolesCeiling_InScopePositiveControlSucceeds)
{
    init_identity_overrides(&m_pm, m_locator);

    // P-01 positive control: an organization-scoped caller of org-a
    // assigns an organization-scoped role of the SAME organization whose
    // permissions it holds — the gate does not over-deny in-scope work.
    SeedCaller("caller-inscope-001", "org-a", "caller-inscope-role",
               {"identity:users:write", "identity:users:read"}, "organization");
    m_ctx.permissions = {"identity:users:write", "identity:users:read"};
    PutLiveRoleScoped("target-inscope-role", {"identity:users:read"},
                      "organization", "org-a");

    json body;
    body["role_ids"] = json::array({"target-inscope-role"});
    const std::string response = m_pm.Route(
        m_ctx, "PATCH", "/api/v1/users/user-test-001", body.dump());
    const auto data = json::parse(response);
    ASSERT_FALSE(data.contains("error")) << response;
    ASSERT_TRUE(data.at("roles").is_array() && !data.at("roles").empty())
        << response;
    EXPECT_EQ("target-inscope-role",
              data.at("roles").at(0).value("id", std::string())) << response;
}

// ============================================================================
// 23.2-05 — InfraGates (A-06): archive and tunnel admin routes demand
// infrastructure authority. One negative + one positive-control dispatch
// test per plugin, through m_pm.Route with the plugins registered via
// their real Initialize entry points (the fixture substrate above).
// ============================================================================

TEST_F(AuthLoginTest, RealHandler_InfraGates_TunnelAdminDeniedWithoutTunnelPermission)
{
    InitInfrastructurePlugins();

    // A narrow caller with no infrastructure grant — the mutating
    // configure route must answer the FORBIDDEN envelope.
    m_ctx.permissions = {"identity:users:read"};
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/admin/tunnel/configure", "{}");
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;
}

TEST_F(AuthLoginTest, RealHandler_InfraGates_TunnelAdminProceedsWithTunnelWritePermission)
{
    InitInfrastructurePlugins();

    // Positive control: the same route with the tunnel write grant
    // PROCEEDS PAST THE GATE — the empty body's deeper validation error is
    // the proof the gate passed.
    m_ctx.permissions = {"infrastructure:tunnel:write"};
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/admin/tunnel/configure", "{}");
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_NE("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>())
        << response;
}

TEST_F(AuthLoginTest, RealHandler_InfraGates_ArchiveAdminDeniedWithoutArchivePermission)
{
    InitInfrastructurePlugins();

    m_ctx.permissions = {"identity:users:read"};
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/admin/archive/configure", "{}");
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_EQ("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;
}

TEST_F(AuthLoginTest, RealHandler_InfraGates_ArchiveAdminProceedsWithArchiveWritePermission)
{
    InitInfrastructurePlugins();

    m_ctx.permissions = {"infrastructure:archive:write"};
    const std::string response =
        m_pm.Route(m_ctx, "POST", "/api/v1/admin/archive/configure", "{}");
    const auto data = json::parse(response);
    ASSERT_TRUE(data.contains("error")) << response;
    EXPECT_NE("FORBIDDEN", data.at("error").at("code").get<std::string>()) << response;
    EXPECT_EQ("INVALID_REQUEST", data.at("error").at("code").get<std::string>())
        << response;
}

// ============================================================================
// 23.2-06 A-19/WR-11/IN-05 — the equal-work login's observable envelope.
// ============================================================================

///
/// The missing-account login and the wrong-password login answer the
/// BYTE-IDENTICAL INVALID_CREDENTIALS envelope — the observable half of
/// the equal-work fix. (Both branches also share one PBKDF2 path via
/// kDummyVerificationHash; a timing assertion is flaky by nature and is
/// not attempted — the shared path is the design assurance.)
///
TEST_F(AuthLoginTest, RealHandler_CredentialHygiene_MissingAccountAndWrongPasswordEnvelopesIdentical)
{
    init_identity_overrides(&m_pm, m_locator);

    json missingBody;
    missingBody["email"] = "no-such-account@test.com";
    missingBody["password"] = "some-password-input";
    const std::string missingResponse =
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", missingBody.dump());

    json wrongBody;
    wrongBody["email"] = kTestEmail;
    wrongBody["password"] = "definitely-the-wrong-password";
    const std::string wrongResponse =
        m_pm.Route(m_ctx, "POST", "/api/v1/auth/login", wrongBody.dump());

    EXPECT_EQ(wrongResponse, missingResponse)
        << "missing-account and wrong-password must be indistinguishable";
    EXPECT_EQ(
        R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})",
        missingResponse);
}

// ============================================================================
// 23.2-06 A-10/P-08/B-H — fallback-signing-secret creation-path tests. The
// sequence under test mirrors main.cpp LoadJwtSecret's file-priority
// decision table (read FIRST; an existing file is never truncated or
// rewritten; generation publishes IF-ABSENT via os::WritePrivateFile; a
// lost race re-reads and adopts the winner's complete key; every adopted
// file's user-only mode is verified). The platform mechanism itself is
// production code — the cases exercise os::WritePrivateFile directly.
// ============================================================================

/// Minimum JWT signing-secret length — mirrors LoadJwtSecret's constant.
constexpr size_t kJwtSecretMinChars = 32;

/// Mode bits any group/other access sets — mirrors LoadJwtSecret's
/// The low nine mode bits, for mode comparisons (POSIX-only reporting —
/// the user-only RULE itself is the platform abstraction
/// genius::os::IsFileUserOnly; the CRT's stat() synthesizes 0666 for every
/// writable file on Windows, so mode bits prove nothing there).
constexpr unsigned int kAccessModeMask = 0777;

/// Fresh generation's shape: 64 hex characters.
constexpr size_t kGeneratedSecretHexChars = 64;

/// Read a file's full contents — empty on failure or a genuinely empty
/// file (main.cpp ReadFile's shape).
static std::string ReadFileContents(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        return {};
    }
    std::ostringstream contents;
    contents << file.rdbuf();
    return contents.str();
}

/// Strip trailing whitespace/newlines exactly as LoadJwtSecret does before
/// adopting a key (all-whitespace content reads as empty).
static std::string StripTrailingWhitespace(std::string value)
{
    const auto end = value.find_last_not_of(" \t\r\n");
    if (end == std::string::npos)
    {
        value.clear();
        return value;
    }
    value.erase(end + 1);
    return value;
}

/// The observed POSIX access mode (low nine bits); 0 when the file cannot
/// be inspected.
static unsigned int ObservedAccessMode(const fs::path& path)
{
    struct stat s;
    if (stat(path.string().c_str(), &s) != 0)
    {
        return 0u;
    }
    return static_cast<unsigned int>(s.st_mode & kAccessModeMask);
}

/// The user-only rule — LoadJwtSecret's VerifyJwtSecretFileIsUserOnly
/// shape, delegated to the platform abstraction: POSIX mode bits, Windows
/// DACL (the CRT's stat() synthesizes 0666 for writable files there, so
/// mode bits would reject every DACL-private file).
static bool FileIsUserOnly(const fs::path& path)
{
    return genius::os::IsFileUserOnly(path.string());
}

/// Count a directory's entries (the temp-litter assertion).
static size_t CountDirectoryEntries(const fs::path& dir)
{
    size_t count = 0;
    for (const auto& entry : fs::directory_iterator(dir))
    {
        (void)entry;
        ++count;
    }
    return count;
}

/// The loader sequence's outcome (mirrors LoadJwtSecret's decision table;
/// the error string names the fail-closed reason the production path logs
/// before exiting).
struct FallbackSecretOutcome
{
    bool        ok{false};               ///< a usable secret was adopted
    bool        created{false};          ///< WritePrivateFile published this caller's candidate
    bool        contentAccepted{false};  ///< the content passed the configured-key checks
    std::string error;                   ///< names the fail-closed reason when ok is false
    std::string secret;                  ///< the adopted secret (valid when ok)
};

/// The loader sequence — the mirror of LoadJwtSecret's file path +
/// generation path: read the path FIRST (an existing file is never
/// truncated or rewritten; empty or too-short content fails closed; a
/// valid configured key of >= 32 chars is accepted in ANY shape), else
/// generate (the caller's candidate) and publish via os::WritePrivateFile,
/// adopting the winner's complete key on a lost race and verifying the
/// user-only mode on every adopted file.
static FallbackSecretOutcome RunFallbackSecretSequence(const fs::path& secretPath,
                                                       const std::string& candidate)
{
    FallbackSecretOutcome out;

    if (fs::exists(secretPath))
    {
        const std::string existing = StripTrailingWhitespace(ReadFileContents(secretPath));
        if (existing.empty())
        {
            out.error = "empty-or-unreadable";
            return out;
        }
        if (existing.size() < kJwtSecretMinChars)
        {
            out.error = "too-short";
            return out;
        }
        out.contentAccepted = true;
        out.secret = existing;
        out.ok = FileIsUserOnly(secretPath);
        if (!out.ok)
        {
            out.error = "mode-not-user-only";
        }
        return out;
    }

    const auto result = genius::os::WritePrivateFile(secretPath.string(), candidate);
    if (result == genius::os::PrivateFileResult::Failed)
    {
        out.error = "write-failed";
        return out;
    }
    out.created = (result == genius::os::PrivateFileResult::Created);

    const std::string published = StripTrailingWhitespace(ReadFileContents(secretPath));
    if (out.created)
    {
        // Own-format completeness — ONLY on the file this generator just
        // wrote: the published file must be exactly the candidate.
        if (published != candidate)
        {
            out.error = "completeness";
            return out;
        }
    }
    else
    {
        // Lost the race: adopt the winner's COMPLETE key, never the local
        // candidate.
        if (published.size() < kJwtSecretMinChars)
        {
            out.error = "winner-unusable";
            return out;
        }
    }
    out.contentAccepted = true;
    out.secret = published;
    out.ok = FileIsUserOnly(secretPath);
    if (!out.ok)
    {
        out.error = "mode-not-user-only";
    }
    return out;
}

/// Fresh temp dir per fallback-secret case (these cases never touch the
/// RocksDB fixture).
class FallbackSecretTest : public ::testing::Test
{
protected:
    fs::path m_dir;

    void SetUp() override
    {
        const auto base = fs::current_path();
        const auto timestamp = std::chrono::steady_clock::now().time_since_epoch().count();
        m_dir = base / ("test_fallback_secret_" + std::to_string(timestamp));
        fs::create_directories(m_dir);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }

    fs::path SecretPath() const
    {
        return m_dir / "jwt_secret";
    }

    /// A 64-hex candidate built from one hex digit — the generator's own
    /// shape, distinct per contender (the "unique-prefixed candidate").
    static std::string HexCandidate(char digit)
    {
        return std::string(kGeneratedSecretHexChars, digit);
    }
};

///
/// Fresh creation is exclusive and private: no file present; the sequence
/// generates + publishes; the file exists with exactly the 64-hex
/// candidate and the POSIX mode is owner read/write only.
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_NewCreationIsExclusiveAndPrivate)
{
    const fs::path secretPath = SecretPath();
    const std::string candidate = HexCandidate('a');

    const auto out = RunFallbackSecretSequence(secretPath, candidate);

    ASSERT_TRUE(out.ok) << out.error;
    EXPECT_TRUE(out.created);
    EXPECT_TRUE(fs::exists(secretPath));

    const std::string published = StripTrailingWhitespace(ReadFileContents(secretPath));
    EXPECT_EQ(candidate, published);
    EXPECT_EQ(kGeneratedSecretHexChars, published.size());
    EXPECT_TRUE(genius::os::IsFileUserOnly(secretPath.string()));
}

///
/// An existing permissive (0644-shape) EMPTY file is neither adopted nor
/// truncated: the sequence fails closed on the unsafe/incomplete object,
/// the content stays empty, and the mode is left exactly as found (the old
/// write-then-chmod path rewrote both).
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_ExistingPermissiveFileIsNotAdoptedOrTruncated)
{
    const fs::path secretPath = SecretPath();

    // Pre-create: permissive group/other read, empty content.
    {
        std::ofstream out(secretPath, std::ios::binary);
    }
    fs::permissions(secretPath,
                    fs::perms::owner_read | fs::perms::owner_write
                        | fs::perms::group_read | fs::perms::others_read,
                    fs::perm_options::replace);
    const unsigned int modeBefore = ObservedAccessMode(secretPath);

    const auto result = RunFallbackSecretSequence(secretPath, HexCandidate('a'));

    EXPECT_FALSE(result.ok);
    EXPECT_EQ("empty-or-unreadable", result.error);
    EXPECT_FALSE(result.contentAccepted);

    // No truncation, no adoption, no mode mutation.
    EXPECT_TRUE(ReadFileContents(secretPath).empty());
    EXPECT_EQ(modeBefore, ObservedAccessMode(secretPath));
    // No temp litter.
    EXPECT_EQ(1u, CountDirectoryEntries(m_dir));
}

///
/// A pre-existing configured key (>= 32 chars, not necessarily 64-hex —
/// B-H compatibility) is ACCEPTED for use, but content acceptance never
/// blesses an unsafe MODE: the 0644 file is named a hard mode error.
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_ExistingLongKeyIsAcceptedAsIs)
{
    const fs::path secretPath = SecretPath();
    const std::string configuredSecret = "a-configured-secret-of-forty-characters-0123";

    {
        std::ofstream out(secretPath, std::ios::binary);
        out << configuredSecret;
    }
    fs::permissions(secretPath,
                    fs::perms::owner_read | fs::perms::owner_write
                        | fs::perms::group_read | fs::perms::others_read,
                    fs::perm_options::replace);

    const auto result = RunFallbackSecretSequence(secretPath, HexCandidate('a'));

    // B-H: the CONTENT is accepted — never rejected for its shape, and
    // the file is byte-identical (no rewrite).
    EXPECT_TRUE(result.contentAccepted) << result.error;
    EXPECT_EQ(configuredSecret, ReadFileContents(secretPath));

    // The MODE is verified separately: on POSIX the 0644 file is a hard
    // error naming the mode. (The Windows CRT's stat() maps no group/
    // other bits — that lane adopts the file, and the effective-access
    // proof for the DACL construction is the Windows CI lane's, the
    // recorded verification limit.)
    if (!result.ok)
    {
        EXPECT_EQ("mode-not-user-only", result.error);
    }
    else
    {
        EXPECT_EQ(configuredSecret, result.secret);
    }
}

///
/// A loser of a concurrent creation adopts the winner's key: publishing
/// against an existing complete 0600 file returns Exists, and the re-read
/// returns exactly the winner's configured-format key — the file is
/// byte-identical before and after.
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_LoserOfConcurrentCreationAdoptsWinnerKey)
{
    const fs::path secretPath = SecretPath();
    // The winner's key: a configured-format secret (B-H — not necessarily
    // 64-hex), already published user-only. The winner's file is created
    // through the production private-at-create mechanism itself: an
    // ofstream + fs::permissions(0600) file is user-only only on POSIX —
    // on Windows fs::permissions toggles just the read-only attribute and
    // the inherited default DACL (Administrators/SYSTEM) remains, which
    // IsFileUserOnly correctly reports as NOT user-only.
    const std::string winnerKey = "winner-configured-format-secret-0123456789ab";
    ASSERT_EQ(genius::os::PrivateFileResult::Created,
              genius::os::WritePrivateFile(secretPath.string(), winnerKey));

    const auto result = genius::os::WritePrivateFile(secretPath.string(), HexCandidate('b'));
    ASSERT_EQ(genius::os::PrivateFileResult::Exists, result);

    // The Exists path re-reads and adopts the WINNER's key.
    const std::string reread = StripTrailingWhitespace(ReadFileContents(secretPath));
    EXPECT_EQ(winnerKey, reread);

    // Byte-identical file, user-only mode preserved, no temp litter.
    EXPECT_EQ(winnerKey, ReadFileContents(secretPath));
    EXPECT_TRUE(FileIsUserOnly(secretPath));
    EXPECT_EQ(1u, CountDirectoryEntries(m_dir));
}

///
/// A partial pre-existing object fails closed: a 0600 file holding only 10
/// bytes is an unsafe/incomplete key — the sequence errors loudly and
/// never runs with it, leaving the file untouched and no temp behind.
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_PartialCreationFailsClosed)
{
    const fs::path secretPath = SecretPath();
    const std::string partialContent = "0123456789";
    {
        std::ofstream out(secretPath, std::ios::binary);
        out << partialContent;
    }
    fs::permissions(secretPath,
                    fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace);

    const auto result = RunFallbackSecretSequence(secretPath, HexCandidate('a'));

    EXPECT_FALSE(result.ok);
    EXPECT_EQ("too-short", result.error);
    EXPECT_FALSE(result.contentAccepted);

    // Untouched partial object — never truncated into a key, never
    // rewritten.
    EXPECT_EQ(partialContent, ReadFileContents(secretPath));
    // No temp file is left behind.
    EXPECT_EQ(1u, CountDirectoryEntries(m_dir));
}

///
/// Atomic publication never exposes a partial final file: two contenders
/// publish distinct candidates to the same fresh path, synchronized at
/// publication with a condition_variable (never a fixed-delay wait). Exactly one
/// publish succeeds; the other returns Exists, and a direct reader of the
/// final path observes the WINNER's exact published secret — never its
/// own, never empty.
///
TEST_F(FallbackSecretTest, RealHandler_FallbackSecret_AtomicPublicationNeverExposesPartialFinalFile)
{
    const fs::path secretPath = SecretPath();
    const std::string candidateA = HexCandidate('a');
    const std::string candidateB = HexCandidate('b');

    // Barrier: both contenders reach the publish call before either
    // proceeds (std::condition_variable, never a fixed-delay wait).
    constexpr unsigned int kContenderCount = 2;
    std::mutex barrierMutex;
    std::condition_variable barrierCv;
    unsigned int arrived = 0;

    auto contender = [&](const std::string& candidate,
                         genius::os::PrivateFileResult& result)
    {
        {
            std::unique_lock<std::mutex> lock(barrierMutex);
            ++arrived;
            if (arrived == kContenderCount)
            {
                barrierCv.notify_all();
            }
            else
            {
                // Init-capture, the form portable across both toolchains:
                // MSVC rejects the un-captured constexpr comparison
                // (C3493), while clang -Werror=unused-lambda-capture
                // rejects capturing a constant that needs no capture —
                // an init-capture creates the variable BY the capture,
                // so it is required on every compiler.
                barrierCv.wait(
                    lock, [&arrived, expected = kContenderCount] { return arrived == expected; });
            }
        }
        result = genius::os::WritePrivateFile(secretPath.string(), candidate);
    };

    genius::os::PrivateFileResult resultA = genius::os::PrivateFileResult::Failed;
    genius::os::PrivateFileResult resultB = genius::os::PrivateFileResult::Failed;
    std::thread threadA(contender, std::cref(candidateA), std::ref(resultA));
    std::thread threadB(contender, std::cref(candidateB), std::ref(resultB));
    threadA.join();
    threadB.join();

    // Exactly one publish succeeded; the other lost the race cleanly.
    ASSERT_NE(genius::os::PrivateFileResult::Failed, resultA);
    ASSERT_NE(genius::os::PrivateFileResult::Failed, resultB);
    const bool aCreated = (resultA == genius::os::PrivateFileResult::Created);
    const bool bCreated = (resultB == genius::os::PrivateFileResult::Created);
    EXPECT_NE(aCreated, bCreated);

    const std::string winner = aCreated ? candidateA : candidateB;
    const std::string loser  = aCreated ? candidateB : candidateA;

    // The post-race direct reader sees the WINNER's exact published
    // secret — complete, never the loser's, never empty.
    const std::string published = StripTrailingWhitespace(ReadFileContents(secretPath));
    EXPECT_EQ(winner, published);
    EXPECT_NE(loser, published);
    EXPECT_FALSE(published.empty());
    EXPECT_EQ(kGeneratedSecretHexChars, published.size());

    // Private from creation, and both temps cleaned up.
    EXPECT_TRUE(genius::os::IsFileUserOnly(secretPath.string()));
    EXPECT_EQ(1u, CountDirectoryEntries(m_dir));
}

// ============================================================================
// #101 Server PIN sign-in with an attempt limit.
//
// The attempt counter and the lock are SERVER state. Every test below drives
// the real handlers through PluginManager::Route and inspects the engine
// directly. The record lives at identity/pin_login_state/site; the PIN index
// at identity/users_by_pin/<token>. Never print a PIN-bearing body.
// ============================================================================

static const std::string kPinFixtureEmail = "pin_user_0000@touchpos.local";
static const std::string kPinFixturePin   = "0000";
constexpr long long       kPinLockSeconds = 60;
/// How long a competing request gets to answer while another one is parked.
constexpr auto kCompetitorAnswerBound = std::chrono::milliseconds(300);

/// The one site-wide attempt record.
static std::string PinLoginStateKey()
{
    return KeyBuilder::Build("identity", "pin_login_state", "site").value();
}
/// The PIN index prefix (identity/users_by_pin/).
static std::string PinIndexPrefix()
{
    return KeyBuilder::MakePrefix("identity", "users_by_pin");
}
static std::string UserKeyOf(const std::string& userId)
{
    return KeyBuilder::Build("identity", "users", userId).value();
}
static std::string EmailKeyOf(const std::string& email)
{
    return KeyBuilder::Build("identity", "users_by_email", email).value();
}
static long long NowEpoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
/// The stored record exactly as the handler writes it (both keys always present).
static std::string PinStateRecord(int attempts, long long lockedUntil)
{
    return json{{"attempts", attempts}, {"locked_until", lockedUntil}}.dump();
}
/// Route a raw body to the PIN route; empty means the route is not registered.
static std::string PinLoginRawBody(PluginManager&       pm,
                                   const RequestContext& ctx,
                                   const std::string&    body)
{
    return pm.Route(ctx, "POST", "/api/v1/auth/pin-login", body);
}
static std::string PinLoginRaw(PluginManager& pm, const RequestContext& ctx, const std::string& pin)
{
    return PinLoginRawBody(pm, ctx, json{{"pin", pin}}.dump());
}
/// PUT /api/v1/users/{userId}/pin; empty means 204 or an unregistered route.
static std::string SetPinRaw(PluginManager&       pm,
                             const RequestContext& ctx,
                             const std::string&    userId,
                             const std::string&    pin)
{
    return pm.Route(ctx, "PUT", "/api/v1/users/" + userId + "/pin",
                    json{{"pin", pin}}.dump());
}
/// Parse a route answer; an empty body (unregistered route, 204) parses as null.
static json ParseAnswer(const std::string& raw)
{
    return raw.empty() ? json() : json::parse(raw);
}
/// The user a PIN sign-in authenticated: empty unless the answer carries a valid access token.
static std::string SignedInUserId(const std::string& raw, const std::string& secret)
{
    const json data = ParseAnswer(raw);
    if (!data.is_object() || !data.contains("access_token") ||
        !data.at("access_token").is_string())
    {
        return {};
    }
    RequestContext ctx;
    if (!ValidateJwtToken(data.at("access_token").get<std::string>(), secret, ctx))
    {
        return {};
    }
    return ctx.userId;
}
static std::string PinSignInAs(PluginManager&       pm,
                               const RequestContext& ctx,
                               const std::string&    pin,
                               const std::string&    secret)
{
    return SignedInUserId(PinLoginRaw(pm, ctx, pin), secret);
}
static json StoredUserRow(IStorageEngine& engine, const std::string& userId)
{
    std::string raw;
    EXPECT_TRUE(engine.Get(UserKeyOf(userId), raw)) << "user row missing: " << userId;
    return raw.empty() ? json() : json::parse(raw);
}
static bool RowExists(IStorageEngine& engine, const std::string& userId)
{
    std::string raw;
    return engine.Get(UserKeyOf(userId), raw);
}
/// The user id the email index points at (raw string value), empty when absent.
static std::string UserIdOf(IStorageEngine& engine, const std::string& email)
{
    std::string raw;
    return engine.Get(EmailKeyOf(email), raw) ? raw : std::string();
}
/// Every user id owning a PIN index entry.
static std::vector<std::string> PinIndexOwners(IStorageEngine& engine)
{
    std::vector<std::string> owners;
    for (const auto& entry : engine.Scan(PinIndexPrefix()))
    {
        owners.push_back(entry.second);
    }
    return owners;
}
/// The token segment of every PIN index key (the text after the last '/').
static std::vector<std::string> PinIndexTokenSegments(IStorageEngine& engine)
{
    std::vector<std::string> segments;
    for (const auto& entry : engine.Scan(PinIndexPrefix()))
    {
        segments.push_back(entry.first.substr(entry.first.find_last_of('/') + 1));
    }
    return segments;
}
static size_t CountUsersWithEmail(IStorageEngine& engine, const std::string& email)
{
    size_t count = 0;
    for (const auto& entry : engine.Scan(KeyBuilder::MakePrefix("identity", "users")))
    {
        if (json::parse(entry.second).value("email", std::string()) == email)
        {
            ++count;
        }
    }
    return count;
}
/// The error code of a denial; empty for an empty body or a success envelope.
static std::string DenialCode(const std::string& raw)
{
    const json data = ParseAnswer(raw);
    if (!data.is_object() || !data.contains("error"))
    {
        return {};
    }
    return data.at("error").value("code", std::string());
}
/// Code plus the details object, for byte-uniformity checks.
static std::string DenialSummary(const std::string& raw)
{
    const json data = ParseAnswer(raw);
    if (!data.is_object() || !data.contains("error"))
    {
        return {};
    }
    const json& error = data.at("error");
    return error.value("code", std::string()) + " " + error.value("details", json()).dump();
}
static std::string HexBytes(const std::vector<unsigned char>& bytes)
{
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string           hex;
    for (unsigned char b : bytes)
    {
        hex += kHexDigits[(b >> 4) & 0xF];
        hex += kHexDigits[b & 0xF];
    }
    return hex;
}
/// RFC 3339 UTC stamp for an epoch time, the handler's locked_until format.
static std::string UtcStamp(long long epochSeconds)
{
    const std::time_t when  = static_cast<std::time_t>(epochSeconds);
    const std::tm     parts = *std::gmtime(&when);
    char              buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
                  parts.tm_hour, parts.tm_min, parts.tm_sec);
    return buffer;
}
static bool HasSessionRecord(IStorageEngine& engine, const std::string& userId)
{
    std::string raw;
    return engine.Get(SessionRecordKeyFor(userId), raw);
}
static bool RowHasPinFields(const json& row)
{
    return row.contains("pin_hash") && row.contains("pin_salt") &&
           row.contains("pin_iterations") && row.contains("pin_index_token");
}
/// The pre-change fixture row: admin wildcard role and the derived password.
static json LegacyPinFixtureRow(const std::string&  userId,
                                const std::string&  adminRoleId,
                                const PasswordHash& legacy)
{
    json role;
    role["id"]              = adminRoleId;
    role["name"]            = "admin";
    role["permissions"]     = json::array({"*:*"});
    role["tenant_id"]       = "default";
    role["organization_id"] = "default";
    role["scope"]           = "tenant";
    role["created_at"]      = "2026-01-01T00:00:00Z";
    role["updated_at"]      = "2026-01-01T00:00:00Z";
    json user;
    user["id"]                  = userId;
    user["email"]               = kPinFixtureEmail;
    user["display_name"]        = "Pin User";
    user["tenant_id"]           = "default";
    user["organization_id"]     = "default";
    user["status"]              = "active";
    user["role"]                = "admin";
    user["roles"]               = json::array({role});
    user["created_at"]          = "2026-01-01T00:00:00Z";
    user["updated_at"]          = "2026-01-01T00:00:00Z";
    user["password_hash"]       = HexBytes(legacy.hash);
    user["password_salt"]       = HexBytes(legacy.salt);
    user["password_iterations"] = legacy.iterations;
    return user;
}

/// What a gated read answers: pass through, look absent, or fail.
enum class ReadGate
{
    Pass,
    Hidden,
    Failed
};

/// Engine wrapper that parks, fails or hides single reads and single batches
/// for the race and failure tests. A parked call waits (bounded, no sleeps)
/// until Release(); afterwards nothing parks again.
class GateEngine : public IStorageEngine
{
public:
    explicit GateEngine(IStorageEngine& wrapped)
        : m_wrapped(wrapped)
    {
    }

    /// Park the next read of exactly this key inside the engine until Release().
    void BlockNextReadOf(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockReadKey = key;
    }
    /// Park the next read of any key under this prefix until Release().
    void BlockNextReadUnder(const std::string& prefix)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockReadPrefix = prefix;
    }
    /// Park the next batch touching this key until Release().
    void BlockNextWriteBatchTouching(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockBatchKey = key;
    }
    /// Make the next read of exactly this key answer an error.
    void FailNextReadOf(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_failReadKey = key;
    }
    /// Make the next batch touching this key fail.
    void FailNextWriteBatchTouching(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_failBatchKey = key;
    }
    /// After the next read of this key, hide the key (answer NotFound) until UnhideReadsOf.
    void HideReadsOfAfterNext(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_hideAfterNextKey = key;
    }
    /// Park the next read of exactly this key that is hidden until Release().
    void BlockNextHiddenReadOf(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blockHiddenReadKey = key;
    }
    void UnhideReadsOf(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_hiddenKeys.erase(key);
    }
    /// True once a read or batch is parked (bounded wait, no sleeps).
    bool WaitUntilBlocked()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_cv.wait_for(lock, std::chrono::seconds(10), [this] { return m_parked > 0; });
    }
    /// Let every parked call through; nothing parks again.
    void Release()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_open = true;
        m_cv.notify_all();
    }

    bool Put(const std::string& key, const std::string& value) noexcept override
    {
        return m_wrapped.Put(key, value);
    }

    bool Get(const std::string& key, std::string& value_out) noexcept override
    {
        if (BeforeRead(key) != ReadGate::Pass)
        {
            value_out.clear();
            return false;
        }
        return m_wrapped.Get(key, value_out);
    }

    ReadResult TryGet(const std::string& key, std::string& value_out) noexcept override
    {
        const ReadGate gate = BeforeRead(key);
        if (gate == ReadGate::Hidden)
        {
            return ReadResult::NotFound;
        }
        if (gate == ReadGate::Failed)
        {
            return ReadResult::Error;
        }
        return m_wrapped.TryGet(key, value_out);
    }

    bool Delete(const std::string& key) noexcept override
    {
        return m_wrapped.Delete(key);
    }

    std::vector<std::pair<std::string, std::string>>
    Scan(const std::string& prefix) noexcept override
    {
        return m_wrapped.Scan(prefix);
    }

    ScanResult TryScan(const std::string&                             prefix,
                       std::vector<std::pair<std::string, std::string>>& results_out) noexcept override
    {
        return m_wrapped.TryScan(prefix, results_out);
    }

    bool WriteBatch(const std::vector<std::pair<std::string, std::string>>& puts,
                    const std::vector<std::string>& deletes) noexcept override
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_blockBatchKey.empty() && Touches(puts, deletes, m_blockBatchKey))
        {
            m_blockBatchKey.clear();
            ParkLocked(lock);
        }
        if (!m_failBatchKey.empty() && Touches(puts, deletes, m_failBatchKey))
        {
            m_failBatchKey.clear();
            return false;
        }
        lock.unlock();
        return m_wrapped.WriteBatch(puts, deletes);
    }

    void RegisterChangeCallback(ChangeCallback callback) noexcept override
    {
        m_wrapped.RegisterChangeCallback(std::move(callback));
    }

private:
    ReadGate BeforeRead(const std::string& key)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_hiddenKeys.count(key) != 0)
        {
            if (ConsumeIfEqual(m_blockHiddenReadKey, key))
            {
                ParkLocked(lock);
            }
            return ReadGate::Hidden;
        }
        if (ConsumeIfEqual(m_hideAfterNextKey, key))
        {
            m_hiddenKeys.insert(key);
        }
        if (ConsumeIfEqual(m_failReadKey, key))
        {
            return ReadGate::Failed;
        }
        bool park = ConsumeIfEqual(m_blockReadKey, key);
        if (!m_blockReadPrefix.empty() && key.rfind(m_blockReadPrefix, 0) == 0)
        {
            m_blockReadPrefix.clear();
            park = true;
        }
        if (park)
        {
            ParkLocked(lock);
        }
        return ReadGate::Pass;
    }

    static bool ConsumeIfEqual(std::string& armed, const std::string& key)
    {
        if (armed.empty() || armed != key)
        {
            return false;
        }
        armed.clear();
        return true;
    }

    void ParkLocked(std::unique_lock<std::mutex>& lock)
    {
        ++m_parked;
        m_cv.notify_all();
        m_cv.wait_for(lock, std::chrono::seconds(10), [this] { return m_open; });
        --m_parked;
    }

    static bool Touches(const std::vector<std::pair<std::string, std::string>>& puts,
                        const std::vector<std::string>&                        deletes,
                        const std::string&                                    key)
    {
        for (const auto& entry : puts)
        {
            if (entry.first == key)
            {
                return true;
            }
        }
        return std::find(deletes.begin(), deletes.end(), key) != deletes.end();
    }

    IStorageEngine&     m_wrapped;
    std::mutex          m_mutex;
    std::condition_variable m_cv;
    bool                m_open = false;
    unsigned int        m_parked = 0;
    std::string         m_blockReadKey;
    std::string         m_blockReadPrefix;
    std::string         m_blockBatchKey;
    std::string         m_failReadKey;
    std::string         m_failBatchKey;
    std::string         m_hideAfterNextKey;
    std::string m_blockHiddenReadKey;
    std::set<std::string> m_hiddenKeys;
};

TEST_F(AuthLoginTest, PinLogin_CorrectPin_ReturnsSessionAndClearsTheCounter)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty()) << "the PIN fixture is not seeded";
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(3, 0)));

    const std::string raw = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    ASSERT_FALSE(raw.empty()) << "pin-login route is not registered";
    const json data = ParseAnswer(raw);
    ASSERT_FALSE(data.contains("error")) << "a correct PIN must sign in";
    EXPECT_TRUE(data.contains("access_token") && data.at("access_token").is_string());
    EXPECT_TRUE(data.contains("refresh_token") && data.at("refresh_token").is_string());
    EXPECT_EQ("Bearer", data.at("token_type").get<std::string>());
    EXPECT_EQ(fixtureId, SignedInUserId(raw, kTestSecret));
    EXPECT_TRUE(HasSessionRecord(*m_engine, fixtureId));

    std::string state;
    EXPECT_FALSE(m_engine->Get(stateKey, state)) << "a successful sign-in clears the counter";
}

TEST_F(AuthLoginTest, PinLogin_WrongPin_SpendsAnAttemptAndReportsTheRemainder)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string first = PinLoginRaw(m_pm, m_ctx, "1111");
    ASSERT_FALSE(first.empty()) << "pin-login route is not registered";
    const json denied = json::parse(first);
    ASSERT_TRUE(denied.contains("error")) << "a wrong PIN must be refused";
    EXPECT_EQ("INVALID_PIN", DenialCode(first)) << first;
    EXPECT_EQ("Invalid PIN", denied.at("error").at("message").get<std::string>());
    ASSERT_TRUE(denied.at("error").contains("details"));
    const json& details = denied.at("error").at("details");
    EXPECT_EQ(4, details.at("attempts_remaining").get<int>());
    EXPECT_FALSE(details.contains("locked_until"));

    EXPECT_EQ("INVALID_PIN {\"attempts_remaining\":3}",
              DenialSummary(PinLoginRaw(m_pm, m_ctx, "2222")));

    const std::string stateKey = PinLoginStateKey();
    std::string       state;
    ASSERT_TRUE(m_engine->Get(stateKey, state)) << "the failed tries must leave a counter record";
    EXPECT_EQ(2, json::parse(state).at("attempts").get<int>());

    const std::string signedIn = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    ASSERT_FALSE(signedIn.empty());
    ASSERT_FALSE(json::parse(signedIn).contains("error")) << "the counter must not block a correct PIN";
    EXPECT_FALSE(m_engine->Get(stateKey, state));
}

TEST_F(AuthLoginTest, PinLogin_LastAttempt_LocksWithAnExpiry)
{
    init_identity_overrides(&m_pm, m_locator);

    const long long   now      = NowEpoch();
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(4, 0)));

    const std::string raw = PinLoginRaw(m_pm, m_ctx, "1111");
    ASSERT_FALSE(raw.empty());
    const json denied = json::parse(raw);
    ASSERT_TRUE(denied.contains("error")) << "the last try must lock";
    EXPECT_EQ("PIN_LOCKED", DenialCode(raw)) << raw;
    EXPECT_EQ("Too many incorrect PIN attempts",
              denied.at("error").at("message").get<std::string>());
    const json& details = denied.at("error").at("details");
    EXPECT_EQ(0, details.at("attempts_remaining").get<int>());
    ASSERT_TRUE(details.contains("locked_until") && details.at("locked_until").is_string());
    const std::string lockedUntil = details.at("locked_until").get<std::string>();
    EXPECT_EQ(20u, lockedUntil.size());
    EXPECT_EQ('Z', lockedUntil.back());
    EXPECT_LT(UtcStamp(now), lockedUntil);
    EXPECT_GE(UtcStamp(now + kPinLockSeconds + 1), lockedUntil);

    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    const json    record     = json::parse(state);
    const long long storedLock = record.at("locked_until").get<long long>();
    EXPECT_EQ(5, record.at("attempts").get<int>());
    EXPECT_GT(storedLock, now);
    EXPECT_LE(storedLock, now + kPinLockSeconds + 1);
    EXPECT_EQ(UtcStamp(storedLock), lockedUntil);
    EXPECT_FALSE(HasSessionRecord(*m_engine, UserIdOf(*m_engine, kPinFixtureEmail)));
}

TEST_F(AuthLoginTest, PinLogin_LockedOut_CorrectPinIsRefusedAndMintsNothing)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string armed    = PinStateRecord(5, NowEpoch() + 60);
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, armed));

    const std::string raw = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    ASSERT_FALSE(raw.empty());
    const json denied = json::parse(raw);
    ASSERT_TRUE(denied.contains("error")) << "a locked site must refuse even the correct PIN";
    EXPECT_EQ("PIN_LOCKED", DenialCode(raw)) << raw;
    EXPECT_EQ(0, denied.at("error").at("details").at("attempts_remaining").get<int>());
    EXPECT_TRUE(denied.at("error").at("details").contains("locked_until"));

    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(armed, state) << "a refused try must not touch the armed record";
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, PinLogin_ExpiredLock_CountsInsteadOfRefusing)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(5, NowEpoch() - 1)));

    const std::string raw = PinLoginRaw(m_pm, m_ctx, "1111");
    ASSERT_FALSE(raw.empty());
    EXPECT_EQ("INVALID_PIN {\"attempts_remaining\":4}", DenialSummary(raw));
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(1, json::parse(state).at("attempts").get<int>());

    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(5, NowEpoch() - 1)));
    const std::string signedIn = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    ASSERT_FALSE(signedIn.empty());
    ASSERT_FALSE(json::parse(signedIn).contains("error")) << "an expired lock must not refuse a correct PIN";
}

TEST_F(AuthLoginTest, PinLogin_MalformedPin_IsRejectedWithoutSpendingAnAttempt)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::vector<std::string> malformed = {
        R"({"pin":"12a4"})", R"({"pin":"12345"})", R"({"pin":"123"})", R"({"pin":1234})", "{}"};
    for (size_t i = 0; i < malformed.size(); ++i)
    {
        EXPECT_EQ("INVALID_REQUEST", DenialCode(PinLoginRawBody(m_pm, m_ctx, malformed[i])))
            << "body index " << i;
    }
    EXPECT_EQ("PARSE_ERROR", DenialCode(PinLoginRawBody(m_pm, m_ctx, "{not json")));

    std::string state;
    EXPECT_FALSE(m_engine->Get(PinLoginStateKey(), state)) << "a malformed body spends no attempt";
}

TEST_F(AuthLoginTest, PinLogin_LastAttempt_TwoWrongTriesCannotBothSpendIt)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(4, 0)));

    // The contending try parks on the index read, outside the attempt mutex.
    gate.BlockNextReadUnder(PinIndexPrefix());
    std::string parked;
    std::thread contender(
        [&]
        {
            parked = PinLoginRaw(m_pm, m_ctx, "2222");
        });
    EXPECT_TRUE(gate.WaitUntilBlocked()) << "the contending try never reached the index read";
    const std::string winner = PinLoginRaw(m_pm, m_ctx, "1111");
    gate.Release();
    contender.join();

    ASSERT_FALSE(winner.empty());
    EXPECT_EQ(winner, parked) << "the second try must answer the locked denial, not spend";
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(5, json::parse(state).at("attempts").get<int>());
}

TEST_F(AuthLoginTest, PinLogin_VerifiedPinRacingTheLock_IsRefusedAndMintsNothing)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(4, 0)));

    // The correct PIN parks on the user-row read: verified after the lock armed.
    gate.BlockNextReadOf(UserKeyOf(fixtureId));
    std::string verified;
    std::thread contender(
        [&]
        {
            verified = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
        });
    EXPECT_TRUE(gate.WaitUntilBlocked()) << "the verified try never reached the user-row read";
    const std::string winner = PinLoginRaw(m_pm, m_ctx, "1111");
    gate.Release();
    contender.join();

    ASSERT_FALSE(winner.empty());
    EXPECT_EQ(winner, verified) << "a PIN verified before the lock armed must answer the locked denial";
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(5, json::parse(state).at("attempts").get<int>());
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, PinLogin_StorageFailure_NeverCountsAsABadPin)
{
    FailingEngine failingEngine(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &failingEngine);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();
    std::string       state;

    // The session commit fails: no count, no session.
    failingEngine.m_failNextPut = true;
    const std::string commitFailure = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    EXPECT_EQ("STORAGE_ERROR", DenialCode(commitFailure)) << "a failed session commit answers STORAGE_ERROR";
    EXPECT_FALSE(m_engine->Get(stateKey, state)) << "a storage failure must not count as a bad PIN";
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));

    // The counter write itself fails: the try is not spent.
    failingEngine.m_failNextPut = true;
    const std::string countFailure = PinLoginRaw(m_pm, m_ctx, "1111");
    EXPECT_EQ("STORAGE_ERROR", DenialCode(countFailure)) << "a failed counter write answers STORAGE_ERROR";
    EXPECT_FALSE(m_engine->Get(stateKey, state)) << "a storage failure must not count as a bad PIN";

    // The counter clear fails on a pre-existing record: refused, record intact.
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(3, 0)));
    failingEngine.m_failNextDelete = true;
    const std::string clearFailure = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    EXPECT_EQ("STORAGE_ERROR", DenialCode(clearFailure)) << "a failed counter clear answers STORAGE_ERROR";
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(3, json::parse(state).at("attempts").get<int>()) << "the record must stay intact";
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, PinLogin_StateRecord_SurvivesARestartThroughAFreshEngine)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string armed    = PinStateRecord(5, NowEpoch() + 60);
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, armed));

    m_engine.reset();
    auto reopened = RocksDBEngine::Create(m_tempPath.string());
    ASSERT_TRUE(reopened.has_value()) << "Failed to reopen the engine";
    m_engine = std::move(reopened.value());
    m_locator.RegisterService(Fnv1a("StorageEngine"), m_engine.get());
    init_identity_overrides(&m_pm, m_locator);

    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(armed, state);
    const std::string raw = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    ASSERT_FALSE(raw.empty());
    EXPECT_EQ("PIN_LOCKED", DenialCode(raw)) << raw;
}

TEST_F(AuthLoginTest, PinLogin_Denials_AreByteIdenticalFromTheSameCounterState)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();
    const std::string userKey  = UserKeyOf(fixtureId);

    std::string firstBody;
    std::string firstState;
    const auto checkDenial = [&](const std::string& raw, const char* flavor)
    {
        EXPECT_FALSE(raw.empty()) << flavor << ": pin-login route is not registered";
        if (raw.empty())
        {
            return;
        }
        EXPECT_EQ("INVALID_PIN", DenialCode(raw)) << flavor;
        std::string state;
        EXPECT_TRUE(m_engine->Get(stateKey, state)) << flavor << ": the failed try must leave a counter record";
        EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId)) << flavor;
        if (firstBody.empty())
        {
            firstBody  = raw;
            firstState = state;
            return;
        }
        EXPECT_EQ(firstBody, raw) << flavor;
        EXPECT_EQ(firstState, state) << flavor;
    };

    checkDenial(PinLoginRaw(m_pm, m_ctx, "1111"), "wrong PIN");
    ASSERT_TRUE(m_engine->Delete(stateKey));
    checkDenial(PinLoginRaw(m_pm, m_ctx, "9999"), "absent PIN");
    ASSERT_TRUE(m_engine->Delete(stateKey));

    const json activeRow = StoredUserRow(*m_engine, fixtureId);
    OverwriteUserField(fixtureId, "status", "disabled");
    checkDenial(PinLoginRaw(m_pm, m_ctx, kPinFixturePin), "verified PIN on a disabled account");
    ASSERT_TRUE(m_engine->Delete(stateKey));
    ASSERT_TRUE(m_engine->Put(userKey, activeRow.dump()));

    gate.HideReadsOfAfterNext(userKey);
    checkDenial(PinLoginRaw(m_pm, m_ctx, kPinFixturePin), "session commit denial");
    gate.UnhideReadsOf(userKey);

    EXPECT_EQ("INVALID_PIN {\"attempts_remaining\":4}", DenialSummary(firstBody));
}

TEST_F(AuthLoginTest, PinFixture_PreChangeRow_IsReconciledOnceAndOnlyOnce)
{
    const PasswordHash legacy = HashPassword("pin_0000");
    const std::string  userId = "pin-user-legacy-001";
    ASSERT_TRUE(m_engine->Put(UserKeyOf(userId), LegacyPinFixtureRow(userId, kAdminRoleIdSeed, legacy).dump()));
    ASSERT_TRUE(m_engine->Put(EmailKeyOf(kPinFixtureEmail), userId));

    init_identity_overrides(&m_pm, m_locator);

    const json reconciled = StoredUserRow(*m_engine, userId);
    EXPECT_TRUE(RowHasPinFields(reconciled));
    EXPECT_NE(HexBytes(legacy.hash), reconciled.value("password_hash", std::string()))
        << "the derived password must be replaced";
    const json denied = LoginViaRoute(m_pm, m_ctx, kPinFixtureEmail, "pin_0000");
    ASSERT_TRUE(denied.contains("error")) << "the derived pair must not open the ordinary login";
    EXPECT_EQ("INVALID_CREDENTIALS", denied.at("error").at("code").get<std::string>());
    EXPECT_EQ(userId, PinSignInAs(m_pm, m_ctx, kPinFixturePin, kTestSecret));

#if __has_include("pos_capabilities.hpp")
    const std::vector<std::string> expectedRoles = {"managerrole64656661756c74"};
    const std::vector<std::string> expectedPerms = {"pos:table_service",
                                                    "pos:quick_order",
                                                    "pos:payment_terminal",
                                                    "pos:view_checks",
                                                    "pos:view_reports",
                                                    "pos:custom_item"};
#else
    const std::vector<std::string> expectedRoles;
    const std::vector<std::string> expectedPerms;
#endif
    EXPECT_EQ(expectedRoles, CollectRoleIds(reconciled));
    EXPECT_EQ(expectedPerms, ResolveLivePermissions(reconciled, *m_engine));
    for (const auto& role : reconciled.value("roles", json::array()))
    {
        for (const auto& permission : role.value("permissions", json::array()))
        {
            EXPECT_NE(json("*:*"), permission) << "no admin fallback exists at any tree state";
        }
    }

    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ(reconciled.dump(), StoredUserRow(*m_engine, userId).dump())
        << "a second reconcile must be a no-op";

    EXPECT_TRUE(SetPinRaw(m_pm, m_ctx, userId, "4321").empty()) << "set-pin route is not registered";
    const std::string rotatedHash = StoredUserRow(*m_engine, userId).value("pin_hash", std::string());

    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, kPinFixturePin)));
    EXPECT_EQ(userId, PinSignInAs(m_pm, m_ctx, "4321", kTestSecret));
    EXPECT_EQ(rotatedHash, StoredUserRow(*m_engine, userId).value("pin_hash", std::string()))
        << "a reconcile must not touch a rotated PIN";
}

TEST_F(AuthLoginTest, PinFixture_UnreadableEmailIndex_SkipsTheSeedWithoutDuplicatingTheRow)
{
    const PasswordHash legacy = HashPassword("pin_0000");
    const std::string  userId = "pin-user-legacy-002";
    ASSERT_TRUE(m_engine->Put(UserKeyOf(userId), LegacyPinFixtureRow(userId, kAdminRoleIdSeed, legacy).dump()));
    ASSERT_TRUE(m_engine->Put(EmailKeyOf(kPinFixtureEmail), userId));

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    std::string before;
    ASSERT_TRUE(m_engine->Get(UserKeyOf(userId), before));
    const std::vector<std::string> ownersBefore = PinIndexOwners(*m_engine);

    gate.FailNextReadOf(EmailKeyOf(kPinFixtureEmail));
    init_identity_overrides(&m_pm, m_locator);

    std::string after;
    ASSERT_TRUE(m_engine->Get(UserKeyOf(userId), after));
    EXPECT_EQ(before, after) << "an unreadable index must skip the seed";
    EXPECT_EQ(1u, CountUsersWithEmail(*m_engine, kPinFixtureEmail))
        << "a failed read must never create a duplicate fixture row";
    EXPECT_EQ(ownersBefore, PinIndexOwners(*m_engine));

    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ(userId, PinSignInAs(m_pm, m_ctx, kPinFixturePin, kTestSecret));
}

TEST_F(AuthLoginTest, PinFixture_WriteFailure_AbortsTheSeedWithNothingWritten)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);

    gate.FailNextWriteBatchTouching(EmailKeyOf(kPinFixtureEmail));
    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ(0u, CountUsersWithEmail(*m_engine, kPinFixtureEmail))
        << "a failed batch must leave no partial fixture";
    EXPECT_TRUE(UserIdOf(*m_engine, kPinFixtureEmail).empty());
    EXPECT_TRUE(PinIndexOwners(*m_engine).empty());

    init_identity_overrides(&m_pm, m_locator);
    EXPECT_EQ(UserIdOf(*m_engine, kPinFixtureEmail), PinSignInAs(m_pm, m_ctx, kPinFixturePin, kTestSecret));
}

TEST_F(AuthLoginTest, PinLogin_IndexKeyspace_CarriesNoPlaintextPin)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string set = SetPinRaw(m_pm, m_ctx, "user-test-001", "4321");
    EXPECT_TRUE(set.empty()) << set;

    const std::vector<std::string> segments = PinIndexTokenSegments(*m_engine);
    ASSERT_GE(segments.size(), 2u) << "the fixture PIN and the set PIN must both be indexed";
    for (const std::string& token : segments)
    {
        EXPECT_TRUE(IsLowercaseHex(token)) << token;
        EXPECT_EQ(64u, token.size()) << token;
        EXPECT_NE(kPinFixturePin, token);
        EXPECT_NE("4321", token);
    }
}

TEST_F(AuthLoginTest, PinLogin_Responses_CarryNoPinMaterial)
{
    init_identity_overrides(&m_pm, m_locator);

    ASSERT_TRUE(SetPinRaw(m_pm, m_ctx, "user-test-001", "4321").empty());
    const std::string pinSignedIn = PinLoginRaw(m_pm, m_ctx, "4321");
    const json        data        = ParseAnswer(pinSignedIn);
    ASSERT_FALSE(data.is_null());
    ASSERT_TRUE(data.contains("access_token")) << "a set PIN must sign in its owner";
    const RequestContext signedIn = CtxFromAccessToken(data.at("access_token").get<std::string>());

    const std::vector<std::pair<std::string, std::string>> bodies = {
        {"user get", m_pm.Route(m_ctx, "GET", "/api/v1/users/user-test-001", "")},
        {"user list", m_pm.Route(m_ctx, "GET", "/api/v1/users", "")},
        {"user patch",
         m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-test-001", R"({"display_name":"Renamed"})")},
        {"pin sign-in", pinSignedIn},
        {"login", LoginViaRoute(m_pm, m_ctx, kTestEmail, kTestPassword).dump()},
        {"me", m_pm.Route(signedIn, "GET", "/api/v1/auth/me", "")},
        {"refresh", RefreshViaRoute(m_pm, m_ctx, data.at("refresh_token").get<std::string>()).dump()},
    };
    for (const char* field : {"pin_hash", "pin_salt", "pin_iterations", "pin_index_token"})
    {
        for (const auto& body : bodies)
        {
            EXPECT_EQ(std::string::npos, body.second.find(field)) << body.first << " leaks " << field;
        }
    }

    // A user patch never sets a PIN.
    SeedUser("third@test.com", kTestPassword, "user-third-003");
    EXPECT_TRUE(DenialCode(m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-third-003", R"({"pin":"1234"})")).empty());
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-third-003")))
        << "a user patch must never set a PIN";
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, "1234")));
}

TEST_F(AuthLoginTest, PinLogin_CommitDeniedAfterFailures_LocksFromTheExistingCounter)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(4, 0)));

    // The fifth failure lands at the serialized commit: the account is gone
    // by then. The four failures before it still count.
    gate.HideReadsOfAfterNext(UserKeyOf(fixtureId));
    const std::string raw = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    EXPECT_EQ("PIN_LOCKED", DenialCode(raw)) << raw;
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    const json record = json::parse(state);
    EXPECT_EQ(5, record.at("attempts").get<int>()) << "the earlier failures must not be forgotten";
    EXPECT_GT(record.at("locked_until").get<long long>(), NowEpoch());
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, PinLogin_CommitPending_CompetingDecisionsWait)
{
    SeedUser("second@test.com", kTestPassword, "user-second-002");
    ASSERT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();
    ASSERT_TRUE(m_engine->Put(stateKey, PinStateRecord(4, 0)));

    // The correct PIN parks at the session commit, after its clear, with the
    // account gone by then. A wrong PIN and a sign-in on another account
    // start meanwhile: neither may decide against the cleared counter.
    gate.HideReadsOfAfterNext(UserKeyOf(fixtureId));
    gate.BlockNextHiddenReadOf(UserKeyOf(fixtureId));
    auto first = std::async(std::launch::async,
                            [&]
                            {
                                return PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
                            });
    if (!gate.WaitUntilBlocked())
    {
        gate.Release();
        FAIL() << "the verified try never reached the session commit: " << first.get();
    }
    auto wrong = std::async(std::launch::async,
                            [&]
                            {
                                return PinLoginRaw(m_pm, m_ctx, "1111");
                            });
    EXPECT_EQ(std::future_status::timeout, wrong.wait_for(kCompetitorAnswerBound))
        << "a wrong PIN answered while the first request stood at its commit";
    auto other = std::async(std::launch::async,
                            [&]
                            {
                                return PinLoginRaw(m_pm, m_ctx, "8765");
                            });
    EXPECT_EQ(std::future_status::timeout, other.wait_for(kCompetitorAnswerBound))
        << "a sign-in on another account answered while the first request stood at its commit";
    gate.Release();
    const std::string firstAnswer = first.get();
    const std::string wrongAnswer = wrong.get();
    const std::string otherAnswer = other.get();

    // The parked request decides first: its refused commit is the fifth
    // denial, and the two behind it answer that same live lock.
    EXPECT_EQ("PIN_LOCKED", DenialCode(firstAnswer)) << firstAnswer;
    EXPECT_EQ("PIN_LOCKED", DenialCode(wrongAnswer)) << wrongAnswer;
    EXPECT_EQ("PIN_LOCKED", DenialCode(otherAnswer)) << otherAnswer;
    EXPECT_EQ(DenialSummary(firstAnswer), DenialSummary(wrongAnswer)) << "the deadline must not move";
    EXPECT_EQ(DenialSummary(firstAnswer), DenialSummary(otherAnswer));
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    const json record = json::parse(state);
    EXPECT_EQ(5, record.at("attempts").get<int>());
    EXPECT_GT(record.at("locked_until").get<long long>(), NowEpoch());
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
    EXPECT_FALSE(HasSessionRecord(*m_engine, "user-second-002")) << "no sign-in may complete behind the lock";
}

TEST_F(AuthLoginTest, PinLogin_StateRecordTheWriterNeverWrote_FailsClosed)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string stateKey = PinLoginStateKey();
    const std::vector<std::string> unwritable = {
        PinStateRecord(5, 0),  // the limit without the lock it comes with
        PinStateRecord(1, 1),  // a count beside a lock that never existed
    };
    for (const auto& record : unwritable)
    {
        ASSERT_TRUE(m_engine->Put(stateKey, record));
        const std::string raw = PinLoginRaw(m_pm, m_ctx, "1111");
        EXPECT_EQ("STORAGE_ERROR", DenialCode(raw)) << record;
        std::string after;
        ASSERT_TRUE(m_engine->Get(stateKey, after));
        EXPECT_EQ(record, after) << "a refused record must not be rewritten";
    }
}

TEST_F(AuthLoginTest, PinLogin_PinFreedBeforeTheDecision_IsASpentWrongPin)
{
    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    const std::string stateKey = PinLoginStateKey();

    // A rotation or a removal frees the PIN's index entry under s_pinMutex.
    // A sign-in that verified the row before that must not mint on it.
    gate.BlockNextReadOf(UserKeyOf(fixtureId));
    std::string answer;
    std::thread contender(
        [&]
        {
            answer = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
        });
    ASSERT_TRUE(gate.WaitUntilBlocked());
    for (const auto& entry : m_engine->Scan(PinIndexPrefix()))
    {
        if (entry.second == fixtureId)
        {
            EXPECT_TRUE(m_engine->Delete(entry.first));
        }
    }
    gate.Release();
    contender.join();

    EXPECT_EQ("INVALID_PIN", DenialCode(answer)) << answer;
    std::string state;
    ASSERT_TRUE(m_engine->Get(stateKey, state));
    EXPECT_EQ(1, json::parse(state).at("attempts").get<int>());
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, PinLogin_NonStringStatus_IsASpentWrongPin)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    OverwriteUserField(fixtureId, "status", 1);

    const std::string raw = PinLoginRaw(m_pm, m_ctx, kPinFixturePin);
    EXPECT_EQ("INVALID_PIN", DenialCode(raw)) << raw;
    std::string state;
    ASSERT_TRUE(m_engine->Get(PinLoginStateKey(), state));
    EXPECT_EQ(1, json::parse(state).at("attempts").get<int>());
    EXPECT_FALSE(HasSessionRecord(*m_engine, fixtureId));
}

TEST_F(AuthLoginTest, SetPin_SetsRotatesAndIsIdempotent)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("second@test.com", kTestPassword, "user-second-002");

    const std::string set = SetPinRaw(m_pm, m_ctx, "user-second-002", "4321");
    EXPECT_TRUE(set.empty()) << set;
    EXPECT_TRUE(RowHasPinFields(StoredUserRow(*m_engine, "user-second-002")));
    EXPECT_EQ("user-second-002", PinSignInAs(m_pm, m_ctx, "4321", kTestSecret));

    EXPECT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, "4321"))) << "the old PIN must be freed";
    EXPECT_EQ("user-second-002", PinSignInAs(m_pm, m_ctx, "8765", kTestSecret));

    EXPECT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());
    EXPECT_EQ("user-second-002", PinSignInAs(m_pm, m_ctx, "8765", kTestSecret))
        << "the index must survive a repeated set";
}

TEST_F(AuthLoginTest, SetPin_TakenPin_IsRefusedWithConflict)
{
    init_identity_overrides(&m_pm, m_locator);

    const std::string fixtureId = UserIdOf(*m_engine, kPinFixtureEmail);
    ASSERT_FALSE(fixtureId.empty());
    SeedUser("second@test.com", kTestPassword, "user-second-002");

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-second-002", kPinFixturePin);
    EXPECT_EQ("CONFLICT", DenialCode(raw)) << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-second-002")));
    EXPECT_EQ(fixtureId, PinSignInAs(m_pm, m_ctx, kPinFixturePin, kTestSecret));
}

TEST_F(AuthLoginTest, UsersDelete_PinHolder_FreesThePin)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("second@test.com", kTestPassword, "user-second-002");
    ASSERT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());

    const std::string deleted = m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-second-002", "");
    EXPECT_TRUE(deleted.empty()) << deleted;
    std::string raw;
    EXPECT_FALSE(m_engine->Get(EmailKeyOf("second@test.com"), raw));
    const std::vector<std::string> owners = PinIndexOwners(*m_engine);
    EXPECT_EQ(std::find(owners.begin(), owners.end(), "user-second-002"), owners.end())
        << "the deleted user must not own a PIN index entry";

    SeedUser("third@test.com", kTestPassword, "user-third-003");
    const std::string set = SetPinRaw(m_pm, m_ctx, "user-third-003", "8765");
    EXPECT_TRUE(set.empty()) << "the freed PIN must be reusable: " << set;
    EXPECT_EQ("user-third-003", PinSignInAs(m_pm, m_ctx, "8765", kTestSecret));
}

TEST_F(AuthLoginTest, UsersDelete_RacingARotation_LeavesNoDanglingIndex)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("second@test.com", kTestPassword, "user-second-002");
    ASSERT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    // The rotation parks inside its commit; the delete queues behind the mutex.
    gate.BlockNextWriteBatchTouching(UserKeyOf("user-second-002"));
    std::string rotated;
    std::thread rotation(
        [&]
        {
            rotated = SetPinRaw(m_pm, m_ctx, "user-second-002", "4321");
        });
    EXPECT_TRUE(gate.WaitUntilBlocked()) << "the rotation never reached its commit";
    std::string removed;
    std::thread removal(
        [&]
        {
            removed = m_pm.Route(m_ctx, "DELETE", "/api/v1/users/user-second-002", "");
        });
    gate.Release();
    rotation.join();
    removal.join();

    EXPECT_TRUE(rotated.empty()) << rotated;
    EXPECT_TRUE(removed.empty()) << removed;
    EXPECT_FALSE(RowExists(*m_engine, "user-second-002"));
    std::string raw;
    EXPECT_FALSE(m_engine->Get(EmailKeyOf("second@test.com"), raw));
    const std::vector<std::string> owners = PinIndexOwners(*m_engine);
    EXPECT_EQ(std::find(owners.begin(), owners.end(), "user-second-002"), owners.end())
        << "a deleted user must not keep a PIN index entry";
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, "8765")))
        << "no PIN of the deleted user may still sign in";
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, "4321")));
}

TEST_F(AuthLoginTest, UsersUpdate_RacingARotation_KeepsBothChanges)
{
    init_identity_overrides(&m_pm, m_locator);
    SeedUser("second@test.com", kTestPassword, "user-second-002");
    ASSERT_TRUE(SetPinRaw(m_pm, m_ctx, "user-second-002", "8765").empty());

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    gate.BlockNextWriteBatchTouching(UserKeyOf("user-second-002"));
    std::string rotated;
    std::thread rotation(
        [&]
        {
            rotated = SetPinRaw(m_pm, m_ctx, "user-second-002", "4321");
        });
    EXPECT_TRUE(gate.WaitUntilBlocked()) << "the rotation never reached its commit";
    std::string patched;
    std::thread update(
        [&]
        {
            patched = m_pm.Route(m_ctx, "PATCH", "/api/v1/users/user-second-002",
                                 R"({"display_name":"Renamed"})");
        });
    gate.Release();
    rotation.join();
    update.join();

    EXPECT_TRUE(rotated.empty()) << rotated;
    ASSERT_FALSE(patched.empty()) << "users_update route is not registered";
    EXPECT_EQ("Renamed", StoredUserRow(*m_engine, "user-second-002").at("display_name").get<std::string>());
    EXPECT_EQ("INVALID_PIN", DenialCode(PinLoginRaw(m_pm, m_ctx, "8765")));
    EXPECT_EQ("user-second-002", PinSignInAs(m_pm, m_ctx, "4321", kTestSecret))
        << "a full-row update must not undo a concurrent rotation";
}

TEST_F(AuthLoginTest, SetPin_CrossTenantTarget_IsNotFound)
{
    SeedCaller("caller-1", "default", "callerrole1", {"identity:users:write"}, "tenant");
    m_ctx.permissions = {"identity:users:write"};
    SeedUser("target@other.test", kTestPassword, "user-target-009");
    OverwriteUserField("user-target-009", "tenant_id", "other-tenant");
    init_identity_overrides(&m_pm, m_locator);

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-target-009", "4321");
    EXPECT_EQ("NOT_FOUND", DenialCode(raw)) << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-target-009")));
}

TEST_F(AuthLoginTest, SetPin_HigherPrivilegeTarget_IsForbidden)
{
    SeedCaller("caller-1", "default", "callerrole1", {"identity:users:write"}, "tenant");
    m_ctx.permissions = {"identity:users:write"};
    SeedUserWithLiveRoles("power@test.com", kTestPassword, "user-power-009", {{"powerrole", {"*:*"}}});
    init_identity_overrides(&m_pm, m_locator);

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-power-009", "4321");
    EXPECT_EQ("FORBIDDEN", DenialCode(raw)) << "a users:write caller must not PIN a higher-privilege account: " << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-power-009")));

    m_ctx.permissions = {"*:*"};
    EXPECT_TRUE(SetPinRaw(m_pm, m_ctx, "user-power-009", "4321").empty()) << "the administrator may PIN anyone";
    EXPECT_TRUE(RowHasPinFields(StoredUserRow(*m_engine, "user-power-009")));
}

TEST_F(AuthLoginTest, SetPin_ForeignOrganizationRole_IsForbidden)
{
    const std::vector<std::string> grants = {"identity:users:write", "pos:quick_order"};
    SeedCaller("caller-2", "default", "callerrole2", grants, "tenant");
    m_ctx.permissions = grants;
    SeedUserWithLiveRoles("foreign@test.com", kTestPassword, "user-foreign-012", {{"foreignrole", {"pos:quick_order"}}});
    PutLiveRoleScoped("foreignrole", {"pos:quick_order"}, "tenant", "other-org");
    init_identity_overrides(&m_pm, m_locator);

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-foreign-012", "4321");
    EXPECT_EQ("FORBIDDEN", DenialCode(raw)) << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-foreign-012")));
}

TEST_F(AuthLoginTest, SetPin_BroaderScopeProvenance_IsForbidden)
{
    SeedCaller("caller-3", "default", "callerrole3", {"identity:users:write"}, "location");
    m_ctx.permissions = {"identity:users:write"};
    SeedUserWithLiveRoles("broader@test.com", kTestPassword, "user-broader-013",
                          {{"broaderrole", {"identity:users:write"}}});
    init_identity_overrides(&m_pm, m_locator);

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-broader-013", "4321");
    EXPECT_EQ("FORBIDDEN", DenialCode(raw)) << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-broader-013")));
}

TEST_F(AuthLoginTest, SetPin_UnreadableTargetRole_DeniesWithStorageError)
{
    SeedUserWithLiveRoles("unreadable@test.com", kTestPassword, "user-unreadable-010",
                          {{"somerole", {"pos:quick_order"}}});

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    gate.FailNextReadOf(KeyBuilder::Build("identity", "roles", "somerole").value());
    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-unreadable-010", "4321");
    EXPECT_EQ("STORAGE_ERROR", DenialCode(raw)) << "an unreadable role record must never pass vacuously";
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-unreadable-010")));
}

TEST_F(AuthLoginTest, SetPin_UnreadableTarget_IsAStorageError)
{
    SeedUser("unreadable-target@test.com", kTestPassword, "user-unreadable-012");

    GateEngine gate(*m_engine);
    m_locator.RegisterService(Fnv1a("StorageEngine"), &gate);
    init_identity_overrides(&m_pm, m_locator);

    gate.FailNextReadOf(UserKeyOf("user-unreadable-012"));
    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-unreadable-012", "4321");
    EXPECT_EQ("STORAGE_ERROR", DenialCode(raw)) << "an unreadable target is not a missing one";
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-unreadable-012")));
}

TEST_F(AuthLoginTest, SetPin_GrantlessTarget_SucceedsForAnAuthorizedCaller)
{
    SeedCaller("caller-4", "default", "callerrole4", {"identity:users:write"}, "tenant");
    m_ctx.permissions = {"identity:users:write"};
    SeedUserWithLiveRoles("grantless@test.com", kTestPassword, "user-grantless-011", {{"emptyrole", {}}});
    init_identity_overrides(&m_pm, m_locator);

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-grantless-011", "4321");
    EXPECT_TRUE(raw.empty()) << raw;
    EXPECT_TRUE(RowHasPinFields(StoredUserRow(*m_engine, "user-grantless-011")));
    EXPECT_EQ("user-grantless-011", PinSignInAs(m_pm, m_ctx, "4321", kTestSecret));
}

TEST_F(AuthLoginTest, SetPin_MissingPermission_IsForbidden)
{
    init_identity_overrides(&m_pm, m_locator);
    m_ctx.permissions = {"identity:users:read"};

    const std::string raw = SetPinRaw(m_pm, m_ctx, "user-test-001", "4321");
    EXPECT_EQ("FORBIDDEN", DenialCode(raw)) << raw;
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-test-001")));
}

TEST_F(AuthLoginTest, SetPin_UnknownTarget_IsNotFound)
{
    init_identity_overrides(&m_pm, m_locator);

    EXPECT_EQ("NOT_FOUND", DenialCode(SetPinRaw(m_pm, m_ctx, "user-missing-404", "4321")));
}

TEST_F(AuthLoginTest, SetPin_MalformedPin_IsInvalidRequest)
{
    init_identity_overrides(&m_pm, m_locator);

    EXPECT_EQ("INVALID_REQUEST", DenialCode(SetPinRaw(m_pm, m_ctx, "user-test-001", "12a4")));
    EXPECT_EQ("INVALID_REQUEST", DenialCode(SetPinRaw(m_pm, m_ctx, "user-test-001", "12345")));
    EXPECT_EQ("INVALID_REQUEST",
              DenialCode(m_pm.Route(m_ctx, "PUT", "/api/v1/users/user-test-001/pin", "{}")));
    EXPECT_FALSE(RowHasPinFields(StoredUserRow(*m_engine, "user-test-001")));
}
