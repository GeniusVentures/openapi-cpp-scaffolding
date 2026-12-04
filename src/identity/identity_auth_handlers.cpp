/**
 * @file       identity_auth_handlers.cpp
 * @brief      Real auth handler implementations for the identity plugin
 * @date       2026-06-10
 * @author     Kenneth L. Hurley
 *
 * init_identity_overrides(pm, locator) — called from hand-written
 * identity_plugin.cpp (IdentityPluginImpl::Initialize). Sets up storage/JWT,
 * seeds admin, registers auth handlers at kOverrideHandlerPriority (200).
 */

#include "identity/identity_auth_handlers.hpp"
#include "singleton/PluginRegistration.hpp"
#include "singleton/IServiceLocator.hpp"
#include "singleton/fnv1a.hpp"
#include "identity/auth_utils.hpp"
#include "identity/SessionStore.hpp"
#include "base/DeploymentMode.hpp"
#include "storage/IStorageEngine.hpp"
#include "storage/KeyBuilder.hpp"
#include "nlohmann/json.hpp"
#include <spdlog/spdlog.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <map>
#include <optional>
#include <random>
#include <sstream>

using json = nlohmann::json;
using namespace gnus::hash;

static IStorageEngine* s_storage = nullptr;
static std::string s_jwtSecret;

/// The ONE session-mutation mechanism, bound to the registered engine (P-04
/// store lifetime): re-initialized on the engine in init_identity_overrides;
/// every session mutation (login replace, refresh rotate, logout revoke,
/// admin revoke) shares it — nothing else writes identity/refresh_tokens/*
/// (D-02).
static std::optional<SessionStore> s_sessionStore;

// ============================================================================
// Auth Constants
// ============================================================================

static constexpr int kTokenExpirySeconds       = 3600;   ///< Access-token lifetime (D-05)
static constexpr int kRefreshTokenExpirySeconds = 604800; ///< Refresh-credential lifetime — 7d (D-05)

// ============================================================================
// Hex Helpers
// ============================================================================

static constexpr const char kHex[] = "0123456789abcdef";

static std::string HexDecode(const std::string& hex) noexcept
{
    if (hex.size() % 2 != 0) { return {}; }
    auto hv = [](char c) { return (c>='0'&&c<='9')?c-'0':(c>='a'&&c<='f')?c-'a'+10:(c>='A'&&c<='F')?c-'A'+10:-1; };
    std::string r; r.reserve(hex.size()/2);
    for (size_t i = 0; i < hex.size(); i += 2) { int hi=hv(hex[i]), lo=hv(hex[i+1]); if (hi<0||lo<0) return {}; r+=char((hi<<4)|lo); }
    return r;
}

static std::string HexEncode(const std::string& input) noexcept
{
    std::string r; r.reserve(input.size()*2);
    for (unsigned char b : input) { r += kHex[(b>>4)&0xF]; r += kHex[b&0xF]; }
    return r;
}

/**
 * @brief      Generate a session id: 16 random bytes hex-encoded to 32 chars
 *
 * RAND_bytes, mirroring the auth_utils jti block — never mt19937: the sid
 * must be unique per login with no same-second collision, because it is the
 * session discriminator both tokens carry and the record stores (D-15).
 *
 * @return     32 lowercase hex chars; empty on RAND_bytes failure
 */
static std::string GenerateSessionId() noexcept
{
    static constexpr size_t kSessionIdBytes = 16;
    unsigned char sidBytes[kSessionIdBytes];
    if (RAND_bytes(sidBytes, static_cast<int>(kSessionIdBytes)) != 1)
    {
        return {};
    }
    std::string sid;
    sid.reserve(kSessionIdBytes * 2);
    for (unsigned char b : sidBytes) { sid += kHex[(b>>4)&0xF]; sid += kHex[b&0xF]; }
    return sid;
}

static PasswordHash BuildStoredHash(const json& u) noexcept
{
    PasswordHash s;
    if (!u.contains("password_hash") || !u.contains("password_salt")) return s;
    auto hb = HexDecode(u["password_hash"].get<std::string>());
    auto sb = HexDecode(u["password_salt"].get<std::string>());
    s.hash.assign(hb.begin(), hb.end()); s.salt.assign(sb.begin(), sb.end());
    s.iterations = u.value("password_iterations", 100000);
    return s;
}

static void StripPasswordFields(json& u) noexcept { u.erase("password_hash"); u.erase("password_salt"); u.erase("password_iterations"); }

// ============================================================================
// Role contract (regenerated Dart client — checked deserialization)
// ============================================================================
//
// The regenerated api_client (engine 7.23.0) parses User.roles with
// checked: true: Role.fromJson's $checkKeys REQUIRES id, tenant_id,
// organization_id, created_at, updated_at, name and scope on every entry.
// Stored users embed the ACL-CONTRACT-01 shape ({name, permissions} only),
// so user-emitting paths backfill the display-only keys at read time while
// preserving name/permissions verbatim — authorization decisions stay
// server-side over the stored permission data.

static constexpr const char* kAdminRoleName              = "admin";
static constexpr const char* kAdminWildcardPermission    = "*:*";
/// Deterministic id for the seeded/normalized admin role — stable across
/// restarts so normalized output and the identity/roles seed agree.
static constexpr const char* kAdminRoleId                = "adminrole00000000000000000000001";
/// RoleScopeEnum values are tenant | organization | location; the seeded
/// admin path only ever uses tenant.
static constexpr const char* kRoleDefaultScope           = "tenant";
static constexpr const char* kRoleDefaultTenantId        = "default";
static constexpr const char* kRoleDefaultOrganizationId  = "default";
static constexpr const char* kRoleDefaultTimestamp       = "2026-01-01T00:00:00Z";
// User-management route permissions (the {domain}:{action} convention of
// the flattened perms claim; kAdminWildcardPermission grants everything).
static constexpr const char* kPermUsersRead              = "identity:users:read";
static constexpr const char* kPermUsersWrite             = "identity:users:write";
static constexpr const char* kPermRolesRead              = "identity:roles:read";
static constexpr const char* kPermRolesWrite             = "identity:roles:write";

/**
 * @brief      True when the caller's flattened role permissions grant the
 *             requested {domain}:{action} (ACL-CONTRACT-01 shape)
 *
 * The token's perms claim is flattened into RequestContext.permissions by
 * auth_utils; the admin wildcard grants every action. An empty permission
 * list grants nothing — the users routes are an admin surface.
 *
 * @param      ctx         Request context carrying the caller's permissions
 * @param      permission  Required {domain}:{action} string
 */
static bool CallerCan(const RequestContext& ctx, const char* permission)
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

/// The tenant a stored user row belongs to; pre-stamping rows count as
/// the default tenant (same rule as the parent-domain list handlers).
static std::string RowTenantId(const json& row)
{
    return row.value("tenant_id", kRoleDefaultTenantId);
}

/// The login index key for an email (login resolves email -> user id).
static auto EmailIndexKey(const std::string& email)
    -> decltype(KeyBuilder::Build("identity", "users_by_email", email))
{
    return KeyBuilder::Build("identity", "users_by_email", email);
}

/// IN-02: error envelopes are built through nlohmann so a client-supplied
/// string inside the message (an unknown role id, a rejected field) cannot
/// inject a second code pair — a value crafted as x","code":"UNAUTHORIZED
/// used to be concatenated raw and re-status the response 401 through the
/// body mapper.
static std::string InvalidRequestError(const std::string& message)
{
    return json{{"error",
                 {{"code", "INVALID_REQUEST"},
                  {"message", message}}}}
        .dump();
}

/**
 * @brief      Allowlist + type-validate a user create/update body
 *
 * Copies ONLY the UserCreate/UserUpdate contract fields (email,
 * display_name, person_id, role_ids) into allowed_out, rejecting type
 * violations: the generated Dart User.fromJson checked-converts
 * email/display_name as required strings, so persisting a non-string
 * would permanently break the admin list parse (the WR-01 lesson,
 * re-applied to the allowlist itself).
 *
 * @param      patch         Parsed request body
 * @param      allowed_out   Receives the validated allowlisted subset
 * @param      error_out     Human-readable reason on failure
 */
static bool ValidatedUserPatch(const json& patch, json& allowed_out, std::string& error_out)
{
    allowed_out = json::object();
    for (const char* field : {"email", "display_name", "person_id"})
    {
        if (patch.contains(field))
        {
            if (!patch.at(field).is_string())
            {
                error_out = std::string(field) + " must be a string";
                return false;
            }
            allowed_out[field] = patch.at(field);
        }
    }
    if (patch.contains("role_ids"))
    {
        const json& roleIds = patch.at("role_ids");
        if (!roleIds.is_array()
            || !std::all_of(roleIds.begin(), roleIds.end(),
                            [](const json& e) { return e.is_string(); }))
        {
            error_out = "role_ids must be an array of strings";
            return false;
        }
        allowed_out["role_ids"] = roleIds;
    }
    return true;
}

/**
 * @brief      Resolve role_ids into the embedded roles array via storage
 *
 * The stored contract embeds resolved roles (name/permissions/...), never
 * raw ids — the admin role dropdown and login permission flattening both
 * read the embedded shape. Unknown ids are rejected by name.
 */
static bool ResolveRoleIds(const json& roleIds, json& roles_out, std::string& error_out)
{
    roles_out = json::array();
    for (const json& idVal : roleIds)
    {
        const std::string roleId = idVal.get<std::string>();
        auto key = KeyBuilder::Build("identity", "roles", roleId);
        if (!key.has_value())
        {
            error_out = "invalid role id";
            return false;
        }
        std::string stored;
        if (!s_storage->Get(key.value(), stored))
        {
            error_out = "unknown role id: " + roleId;
            return false;
        }
        roles_out.push_back(json::parse(stored));
    }
    return true;
}

static std::string GenerateUserUuid() noexcept; // defined below (Users Create Override)

/**
 * @brief      Backfill the Role contract's required keys on user["roles"] in place
 *
 * For each element of user["roles"] (when it is an array), missing keys are
 * backfilled with deterministic values: id reuses the shared admin-role id
 * constant when name=="admin" (else a generated 32-hex uuid), tenant_id and
 * organization_id default to "default", created_at/updated_at to the epoch
 * constant, scope to "tenant". Existing name/permissions pass through
 * untouched so FlattenRolePermissions (ACL-CONTRACT-01) behavior is
 * unchanged. Users without a roles array (or with non-object entries) are
 * left as-is.
 *
 * @param      user   Stored user document (mutated in place)
 */
static void NormalizeEmbeddedRoles(json& user) noexcept
{
    if (!user.contains("roles") || !user.at("roles").is_array())
    {
        return;
    }
    for (auto& role : user.at("roles"))
    {
        if (!role.is_object())
        {
            continue;
        }
        if (!role.contains("id") || !role.at("id").is_string() ||
            role.at("id").get<std::string>().empty())
        {
            const bool isAdminRole = role.contains("name") && role.at("name").is_string() &&
                                     role.at("name").get<std::string>() == kAdminRoleName;
            role["id"] = isAdminRole ? std::string(kAdminRoleId) : GenerateUserUuid();
        }
        if (!role.contains("tenant_id"))       { role["tenant_id"]       = kRoleDefaultTenantId; }
        if (!role.contains("organization_id")) { role["organization_id"] = kRoleDefaultOrganizationId; }
        if (!role.contains("created_at"))      { role["created_at"]      = kRoleDefaultTimestamp; }
        if (!role.contains("updated_at"))      { role["updated_at"]      = kRoleDefaultTimestamp; }
        if (!role.contains("scope"))           { role["scope"]           = kRoleDefaultScope; }
    }
}

/**
 * @brief      Deterministic embedded-role id for an unmatched legacy role name
 *
 * "legacyrole" + the FNV-1a 64 of the name as 16 lowercase hex digits. The
 * random-uuid mint it replaces gave the same stored record a NEW id on
 * every read, so repeated users_list responses never agreed with each
 * other; a name-derived id is stable across reads and restarts.
 */
static std::string LegacyRoleId(const std::string& name)
{
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << Fnv1a(name);
    return "legacyrole" + oss.str();
}

/// Name → parsed identity/roles record (first row with that name wins).
/// Multi-row callers build it once per request and pass a pointer in;
/// single-row callers pass null and the lookup scans instead.
using RoleNameIndex = std::map<std::string, json>;

/**
 * @brief      Scan identity/roles once into a name→record index
 *
 * Malformed rows are skipped. Only callers that resolve many users build
 * this; a single-record caller resolves through the direct scan instead.
 */
static RoleNameIndex LoadRoleNameIndex()
{
    RoleNameIndex index;
    const auto rows = s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    for (const auto& [k, v] : rows)
    {
        try
        {
            json record = json::parse(v);
            if (!record.is_object() || !record.contains("name") ||
                !record.at("name").is_string())
            {
                continue;
            }
            index.emplace(record.at("name").get<std::string>(), std::move(record));
        }
        catch (const json::exception&)
        {
            continue;
        }
    }
    return index;
}

/**
 * @brief      Resolve a user document's role_ids/legacy role into embedded roles
 *
 * The admin UI creates and edits users through the UserCreate/UserUpdate
 * contract, whose only role field is role_ids[] — the create/update paths
 * then stored that key verbatim, and users_list (which normalizes only
 * "roles") showed role: null for every created user.
 * This helper is the one write-side agreement point: a non-empty role_ids
 * array REPLACES the embedded roles with the identity/roles records it
 * names (contract-complete copies — NormalizeEmbeddedRoles backfills any
 * missing key); a record no role row matches keeps its id as a minimal
 * embedded role so a picked role never silently vanishes. A legacy
 * "role": "<name>" string fills in only when no roles exist (the seeded
 * accounts already carry both), resolves through [roleNames] when given so
 * listing many users costs one roles scan instead of one per user, and
 * mints a name-derived id (LegacyRoleId) when no row matches.
 *
 * Storage is read through s_storage (identity/roles prefix); callers are
 * the users_create/users_update/users_list handlers, all post-init.
 *
 * @param      user       User document, mutated in place (role_ids removed)
 * @param      roleNames  Optional name→role index (users_list); null scans
 */
static void ResolveRolesFromRoleIds(json& user, const RoleNameIndex* roleNames = nullptr)
{
    // Authoritative input: a non-empty role_ids array replaces the roles.
    if (user.contains("role_ids") && user.at("role_ids").is_array() &&
        !user.at("role_ids").empty())
    {
        json roles = json::array();
        for (const auto& roleId : user.at("role_ids"))
        {
            if (!roleId.is_string() || roleId.get<std::string>().empty())
            {
                continue;
            }
            const std::string id = roleId.get<std::string>();
            json role;
            auto keyResult = KeyBuilder::Build("identity", "roles", id);
            std::string stored;
            if (keyResult.has_value() && s_storage->Get(keyResult.value(), stored))
            {
                try
                {
                    role = json::parse(stored);
                }
                catch (const json::exception&)
                {
                    role = json::object();
                }
            }
            if (!role.is_object())
            {
                // Unknown id — keep the pick visible rather than dropping it.
                role = json{{"id", id}, {"name", id}, {"permissions", json::array()}};
            }
            if (!role.contains("id") || !role.at("id").is_string() ||
                role.at("id").get<std::string>().empty())
            {
                role["id"] = id;
            }
            roles.push_back(role);
        }
        user["roles"] = roles;
        user.erase("role_ids");
        return;
    }

    // Legacy writer: a role NAME with no roles array — resolve by name.
    if ((!user.contains("roles") || !user.at("roles").is_array() ||
         user.at("roles").empty()) &&
        user.contains("role") && user.at("role").is_string())
    {
        const std::string name = user.at("role").get<std::string>();
        if (!name.empty())
        {
            json record;
            if (roleNames != nullptr)
            {
                const auto it = roleNames->find(name);
                if (it != roleNames->end())
                {
                    record = it->second;
                }
            }
            else
            {
                auto scanResult = s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles"));
                for (const auto& [k, v] : scanResult)
                {
                    try
                    {
                        json parsed = json::parse(v);
                        if (parsed.is_object() && parsed.contains("name") &&
                            parsed.at("name").is_string() &&
                            parsed.at("name").get<std::string>() == name)
                        {
                            record = std::move(parsed);
                            break;
                        }
                    }
                    catch (const json::exception&)
                    {
                        continue;
                    }
                }
            }
            if (record.is_object())
            {
                user["roles"] = json::array({record});
                NormalizeEmbeddedRoles(user);
                return;
            }
            // No role row carries that name — minimal embedded role with
            // the name-derived id (a fresh random id per read made list
            // output unstable).
            json role = json{{"id", LegacyRoleId(name)}, {"name", name}};
            user["roles"] = json::array({role});
            NormalizeEmbeddedRoles(user);
        }
    }
}

/// Get current UTC timestamp in ISO 8601 format
static std::string GetCurrentTimestamp() noexcept
{
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);
    std::ostringstream oss;
    oss << std::put_time(std::gmtime(&time), "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

/**
 * @brief      Mint a rotating refresh credential and build its session record (D-04/D-05)
 *
 * One refresh token per user: the record at identity/refresh_tokens/<userId>
 * is overwritten on every login/refresh, so issuing a new credential
 * invalidates the previously issued one atomically in a single key. The
 * credential carries a random jti claim so two mints for the same user in the
 * same second still differ byte-for-byte.
 *
 * The record {session_id, refresh_digest, updated_at} stores the SHA-256
 * digest of the credential — never the credential itself (A-08/WR-10) — and
 * is NOT written here: the commit goes through the SessionStore mutation the
 * caller performs (ReplaceSession at login, RotateIfDigestMatches at
 * refresh), the single writer of identity/refresh_tokens/* (D-02).
 *
 * @param      userId    User the credential belongs to (record key + sub claim)
 * @param      tenantId  Tenant claim (from the current user document)
 * @param      orgId     Organization claim (from the current user document)
 * @param      sessionId Session discriminator carried as the sid claim and stored in the record
 * @param      tokenOut  Output — the minted refresh credential (empty on failure)
 * @param      recordOut Output — the built session record (valid only on success)
 *
 * @return     nullopt on success; the error-envelope JSON string on failure
 */
static std::optional<std::string> IssueRefreshToken(const std::string& userId,
                                                    const std::string& tenantId,
                                                    const std::string& orgId,
                                                    const std::string& sessionId,
                                                    std::string&       tokenOut,
                                                    json&              recordOut)
{
    tokenOut = CreateRefreshToken(s_jwtSecret, userId, tenantId, orgId, kRefreshTokenExpirySeconds, sessionId);
    if (tokenOut.empty())
    {
        return std::optional<std::string>(R"({"error":{"code":"TOKEN_MINT_FAILED","message":"Failed to create token"}})");
    }

    recordOut["session_id"]     = sessionId;
    recordOut["refresh_digest"] = Sha256Hex(tokenOut);
    recordOut["updated_at"]     = GetCurrentTimestamp();
    return std::nullopt;
}

// ============================================================================
// Auth Handlers
// ============================================================================

/**
 * @brief      Flatten a user's role permissions per ACL-CONTRACT-01
 *
 * Walks user["roles"] (array of Role objects) and collects every string from
 * each role's permissions array in first-seen order, skipping duplicates so
 * overlapping roles contribute one entry. Users without a roles array yield
 * an empty list.
 *
 * @param      user   Stored user document
 *
 * @return     Flattened {domain}:{action} permission strings
 */
static std::vector<std::string> FlattenRolePermissions(const json& user)
{
    std::vector<std::string> permissions;
    if (!user.contains("roles") || !user.at("roles").is_array())
    {
        return permissions;
    }
    for (const auto& role : user.at("roles"))
    {
        if (!role.is_object() || !role.contains("permissions") || !role.at("permissions").is_array())
        {
            continue;
        }
        for (const auto& permission : role.at("permissions"))
        {
            if (permission.is_string() &&
                std::find(permissions.begin(), permissions.end(), permission.get<std::string>()) == permissions.end())
            {
                permissions.push_back(permission.get<std::string>());
            }
        }
    }
    return permissions;
}

// ============================================================================
// Seeded-account roles
// ============================================================================

/**
 * @brief      Default roles document for seeded dev accounts
 *
 * ACL-CONTRACT-01 flattens permissions from user["roles"]; the seeded
 * accounts previously carried only the legacy "role":"admin" marker, which
 * flattens to an EMPTY permission list. Seed an explicit admin role with the
 * wildcard permission so seeded logins actually authorize.
 *
 * The role is contract-complete for the regenerated Dart client (every
 * Role.fromJson $checkKeys required key present: id, tenant_id,
 * organization_id, created_at, updated_at, name, scope) so seeded accounts
 * parse under checked deserialization exactly like listed users.
 *
 * @return     roles array [{id: kAdminRoleId, name: "admin",
 *             permissions: ["*:*"], tenant_id/organization_id: "default",
 *             created_at/updated_at: epoch, scope: "tenant"}]
 */
static json DefaultAdminRoles()
{
    return json::array({json{{"id",               kAdminRoleId},
                             {"name",             kAdminRoleName},
                             {"permissions",      json::array({kAdminWildcardPermission})},
                             {"tenant_id",        kRoleDefaultTenantId},
                             {"organization_id",  kRoleDefaultOrganizationId},
                             {"created_at",       kRoleDefaultTimestamp},
                             {"updated_at",       kRoleDefaultTimestamp},
                             {"scope",            kRoleDefaultScope}}});
}

static std::string auth_login(const RequestContext& /*ctx*/, const std::string& /*m*/, const std::string& /*p*/, const std::string& body)
{
    try {
        json req = json::parse(body);
        if (!req.contains("email") || !req.contains("password"))
            return R"({"error":{"code":"INVALID_REQUEST","message":"Email and password are required"}})";
        std::string email = req["email"].get<std::string>();
        std::string pass  = req["password"].get<std::string>();

        std::string userId;
        if (!s_storage->Get("identity/users_by_email/"+email, userId))
            return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";

        auto ukr = KeyBuilder::Build("identity", "users", userId);
        if (!ukr.has_value()) return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
        std::string userStr;
        if (!s_storage->Get(ukr.value(), userStr))
            return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";

        json u = json::parse(userStr);
        if (!VerifyPassword(pass, BuildStoredHash(u)))
            return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";

        // A-04 (disabled half): only an active account may sign in. The gate
        // sits AFTER the PBKDF2 work and answers with the byte-identical
        // INVALID_CREDENTIALS envelope — no account-status oracle in the
        // body and no timing split (the equal-work discipline). The same
        // precondition is revalidated inside the serialized commit (P-11).
        if (u.value("status", std::string()) != kUserStatusActive)
            return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";

        const std::string sessionId = GenerateSessionId();
        if (sessionId.empty())
            return R"({"error":{"code":"TOKEN_MINT_FAILED","message":"Failed to create token"}})";

        std::vector<std::string> permissions = FlattenRolePermissions(u);
        std::string tok = CreateJwtToken(s_jwtSecret, userId, u.value("tenant_id",""), u.value("organization_id",""), kTokenExpirySeconds, permissions, sessionId);
        if (tok.empty()) return R"({"error":{"code":"TOKEN_MINT_FAILED","message":"Failed to create token"}})";

        // D-04/D-15: login issues the access + rotating refresh pair; the
        // record write goes through the ONE serialized mechanism (D-02) —
        // latest-login-wins, invalidating any previous login's session.
        std::string refreshTok;
        json sessionRecord;
        if (auto err = IssueRefreshToken(userId, u.value("tenant_id",""), u.value("organization_id",""), sessionId, refreshTok, sessionRecord))
            return *err;

        const SessionMutationResult committed = s_sessionStore->ReplaceSession(userId, sessionRecord);
        if (committed == SessionMutationResult::NoMatch)
        {
            // The account was deleted or disabled between the credential
            // check and the serialized commit (P-11) — same denial envelope,
            // nothing written.
            return R"({"error":{"code":"INVALID_CREDENTIALS","message":"Invalid email or password"}})";
        }
        if (committed == SessionMutationResult::StorageError)
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        }

        StripPasswordFields(u);
        NormalizeEmbeddedRoles(u);
        json r; r["access_token"]=tok; r["refresh_token"]=refreshTok; r["token_type"]="Bearer"; r["expires_in"]=kTokenExpirySeconds; r["user"]=u; r["permissions"]=permissions;
        return r.dump();
    } catch (const json::parse_error&) { return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})"; }
      catch (const json::exception&)   { return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})"; }
}

/**
 * @brief      Revoke the caller's session (CR-01/D-15): logout deletes the session record
 *
 * The session dies when the record dies: the stored digest is gone, so the
 * refresh credential is dead, and the sid no longer matches any record. The
 * revoke is conditional on the sid under the mutex (D-02): a superseded
 * session can never delete or restore its successor — a NoMatch logout
 * answers the SAME success envelope with NO storage mutation, revealing
 * nothing. A genuinely absent record is idempotent success; a failed read or
 * Delete is a STORAGE_ERROR, never success.
 */
static std::string auth_logout(const RequestContext& ctx, const std::string&, const std::string&, const std::string&)
{
    if (ctx.userId.empty())
        return R"({"error":{"code":"UNAUTHORIZED","message":"No authenticated user"}})";

    switch (s_sessionStore->RevokeIfSessionMatches(ctx.userId, ctx.sessionId))
    {
        case SessionMutationResult::Success:
            // Idempotent: covers the genuinely-absent record too.
            return R"({"success":true})";
        case SessionMutationResult::NoMatch:
            // Superseded (or sid-less pre-upgrade token): reveal nothing,
            // touch nothing — the successor's session survives.
            return R"({"success":true})";
        case SessionMutationResult::StorageError:
        default:
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})";
    }
}

static std::string auth_getCurrentUser(const RequestContext& ctx, const std::string&, const std::string&, const std::string&)
{
    if (ctx.userId.empty()) return R"({"error":{"code":"UNAUTHORIZED","message":"No authenticated user"}})";
    auto ukr = KeyBuilder::Build("identity", "users", ctx.userId);
    if (!ukr.has_value()) return R"({"error":{"code":"NOT_FOUND","message":"Invalid user ID"}})";
    std::string userStr;
    if (!s_storage->Get(ukr.value(), userStr)) return R"({"error":{"code":"NOT_FOUND","message":"User not found"}})";
    json u = json::parse(userStr); StripPasswordFields(u); NormalizeEmbeddedRoles(u); return u.dump();
}

static std::string auth_refreshToken(const RequestContext&, const std::string&, const std::string&, const std::string& body)
{
    // All post-validation denials share ONE envelope — absent, superseded,
    // legacy-record and disabled-account refreshes are indistinguishable (no
    // state oracle).
    static constexpr const char* kInvalidRefresh =
        R"({"error":{"code":"INVALID_TOKEN","message":"Refresh token is no longer valid"}})";

    try {
        json req = json::parse(body);
        // D-03: the wire field is refresh_token; the legacy token field no
        // longer exists on this handler.
        if (!req.contains("refresh_token") || !req["refresh_token"].is_string() || req["refresh_token"].get<std::string>().empty())
            return R"({"error":{"code":"INVALID_REQUEST","message":"Refresh token is required"}})";
        std::string presented = req["refresh_token"].get<std::string>();

        // D-04: STRICT validation — zero leeway; the stored latest-wins record
        // is the single validity notion.
        RequestContext ctx;
        if (!ValidateJwtToken(presented, s_jwtSecret, ctx, 0))
            return R"({"error":{"code":"INVALID_TOKEN","message":"Token is invalid or expired"}})";

        // A-07/IN-06: only a refresh-typed credential may rotate — an access
        // token is a capability for API calls, never a refresh credential.
        if (ctx.tokenType != kTokenTypeRefresh)
            return R"({"error":{"code":"INVALID_TOKEN","message":"Token is invalid or expired"}})";

        // A-04 (disabled half): the account must be active BEFORE any
        // mutation — a denied refresh consumes nothing. An unreadable user
        // row is a STORAGE_ERROR (a read failure is never absence, P-03); a
        // missing, corrupt or non-active account is the shared denial
        // envelope above.
        auto ukr = KeyBuilder::Build("identity", "users", ctx.userId);
        if (!ukr.has_value()) return kInvalidRefresh;
        std::string userStr;
        const ReadResult userProbe = s_storage->TryGet(ukr.value(), userStr);
        if (userProbe == ReadResult::Error)
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        if (userProbe == ReadResult::NotFound) return kInvalidRefresh;
        json u;
        try { u = json::parse(userStr); }
        catch (const json::exception&) { return kInvalidRefresh; }
        if (u.value("status", std::string()) != kUserStatusActive) return kInvalidRefresh;

        // The stored record's session_id — rotation PRESERVES the session (a
        // device refreshing must not evict itself, D-15). A record without a
        // session_id (pre-upgrade plaintext shape) is rejected on read: the
        // credential is revoked and the client must re-login once (A-08/A-15).
        auto rrKey = KeyBuilder::Build("identity", "refresh_tokens", ctx.userId);
        if (!rrKey.has_value()) return kInvalidRefresh;
        std::string recordStr;
        const ReadResult recordProbe = s_storage->TryGet(rrKey.value(), recordStr);
        if (recordProbe == ReadResult::Error)
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        if (recordProbe == ReadResult::NotFound) return kInvalidRefresh;
        json record;
        try { record = json::parse(recordStr); }
        catch (const json::exception&) { return kInvalidRefresh; }
        const std::string sessionId = record.value("session_id", std::string());
        if (sessionId.empty()) return kInvalidRefresh;

        // Re-resolve the user's CURRENT roles from storage — never carry the
        // old credential's perms claim, so a revoked role dies at the next
        // refresh (the existing mint source; plan 04's ResolveLivePermissions
        // replaces it in the same TU).
        std::vector<std::string> permissions = FlattenRolePermissions(u);

        // P-04 mint-before-commit: ONE complete candidate pair (preserved sid,
        // fresh jti) is minted BEFORE the serialized mutation, and only
        // RotateIfDigestMatches can install the candidate's digest — so the
        // persisted digest always matches the credential this response
        // returns, and every failure leaves the previous digest intact.
        std::string nw = CreateJwtToken(s_jwtSecret, ctx.userId, u.value("tenant_id", ctx.tenantId), u.value("organization_id", ctx.organizationId), kTokenExpirySeconds, permissions, sessionId);
        if (nw.empty()) return R"({"error":{"code":"TOKEN_MINT_FAILED","message":"Failed to create token"}})";

        std::string candidateRefresh;
        json candidateRecord;
        if (auto err = IssueRefreshToken(ctx.userId, u.value("tenant_id", ctx.tenantId), u.value("organization_id", ctx.organizationId), sessionId, candidateRefresh, candidateRecord))
            return *err;

        const SessionMutationResult rotation =
            s_sessionStore->RotateIfDigestMatches(ctx.userId, Sha256Hex(presented), candidateRecord);
        if (rotation == SessionMutationResult::NoMatch)
        {
            // Absent, superseded, legacy or mismatched — one envelope; the
            // candidate is discarded and the previous digest untouched.
            return kInvalidRefresh;
        }
        if (rotation == SessionMutationResult::StorageError)
        {
            // The previous digest is intact — the client can retry with the
            // same refresh credential (the P-04 no-strand contract).
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        }

        StripPasswordFields(u);
        NormalizeEmbeddedRoles(u);
        json r; r["access_token"]=nw; r["refresh_token"]=candidateRefresh; r["token_type"]="Bearer"; r["expires_in"]=kTokenExpirySeconds; r["user"]=u; r["permissions"]=permissions;
        return r.dump();
    } catch (const json::parse_error&) { return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})"; }
      catch (const json::exception&)   { return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})"; }
}

// ============================================================================
// Role-change permission gate
//
// Role assignment is privilege assignment: role_ids names the identity/roles
// records whose permissions flatten into the user's token at the next
// login/refresh, so writing it must require the same standing as writing
// roles. Without the gate any signed-in caller could PATCH role_ids onto
// their own record and hold "*:*" after the next refresh.
// ============================================================================

// ============================================================================
// Users Create Override
//
// Restores the hand-written create semantics (4d8144a) lost when generated
// CRUD took over POST /api/v1/users at the 7da1328 relocation: the User
// response schema requires "status", which the generic handler never sets.
// ============================================================================

static constexpr unsigned int kUuidHexLength    = 32;
static constexpr uint8_t      kHexDigitMax      = 15;
static constexpr const char*  kHexChars         = "0123456789abcdef";
// kUserStatusActive lives in identity/SessionStore.hpp — one home shared
// with the session-commit precondition (P-11).

/// Generate a random UUID (32 hex characters, no hyphens)
static std::string GenerateUserUuid() noexcept
{
    static thread_local std::mt19937 rng(std::random_device{}());
    static thread_local std::uniform_int_distribution<uint8_t> dist(0, kHexDigitMax);

    std::string result;
    result.reserve(kUuidHexLength);
    for (unsigned int i = 0; i < kUuidHexLength; ++i)
    {
        result += kHexChars[dist(rng)];
    }
    return result;
}

/**
 * @brief      Create a user with contract-required defaults
 *
 * Injects the fields the generic CRUD handler cannot: status defaults to
 * active (required by the User response schema), display_name falls back
 * to email. Tenant/organization come from the request context.
 *
 * The route is write-gated, and the body passes an allowlist + type
 * validation before anything is stored: exactly the UserCreate contract
 * fields survive, so credential material, tenancy and lifecycle are
 * server-owned and cannot be pre-set by a caller. role_ids resolve
 * through the roles store into the embedded roles array (unknown ids
 * rejected) — the contract stores roles, never raw ids.
 *
 * Login resolves users through the users_by_email index, so that index
 * row is written atomically with the user document. The index is also
 * the uniqueness constraint: a second create with the same email is a
 * CONFLICT, not a silent re-point that would orphan the first account.
 *
 * @param      ctx    Request context (tenant/organization stamping, grants)
 * @param      body   JSON body — UserCreate (email required)
 *
 * @return     JSON user record (no password material), or error JSON
 */
static std::string users_create(const RequestContext& ctx, const std::string& /*method*/, const std::string& /*urlPath*/, const std::string& body)
{
    if (!CallerCan(ctx, kPermUsersWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:users:write permission"}})";
    }
    try
    {
        json requestData = json::parse(body);
        if (!requestData.is_object())
        {
            return R"({"error":{"code":"INVALID_REQUEST","message":"Request body must be a JSON object"}})";
        }
        if (!requestData.contains("email"))
        {
            return R"({"error":{"code":"INVALID_REQUEST","message":"Email is required"}})";
        }
        // Allowlist + type validation: exactly the UserCreate contract
        // (email, display_name, person_id, role_ids). Everything else —
        // roles, credential material, tenancy, lifecycle — is
        // server-owned and silently dropped.
        json allowed;
        std::string validationError;
        if (!ValidatedUserPatch(requestData, allowed, validationError))
        {
            return InvalidRequestError(validationError);
        }
        if (!allowed.contains("email"))
        {
            return R"({"error":{"code":"INVALID_REQUEST","message":"Email is required"}})";
        }
        const std::string email = allowed.at("email").get<std::string>();

        // role_ids resolve through the roles store into the embedded
        // roles array (unknown ids rejected) — the contract stores roles,
        // never raw role ids.
        json roles = json::array();
        if (allowed.contains("role_ids"))
        {
            if (!ResolveRoleIds(allowed.at("role_ids"), roles, validationError))
            {
                return InvalidRequestError(validationError);
            }
        }

        std::string id = GenerateUserUuid();
        json user;
        user["id"] = id;
        user["email"] = email;
        user["display_name"] = allowed.value("display_name", email);
        if (allowed.contains("person_id")) { user["person_id"] = allowed.at("person_id"); }
        user["tenant_id"] = ctx.tenantId;
        user["organization_id"] = ctx.organizationId;
        user["status"] = kUserStatusActive;
        user["roles"] = roles;
        user["created_at"] = GetCurrentTimestamp();
        user["updated_at"] = user["created_at"];

        auto keyResult = KeyBuilder::Build("identity", "users", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
        }
        auto emailKey = EmailIndexKey(email);
        if (!emailKey.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Failed to build email index key"}})";
        }
        // Uniqueness: the login index IS the email uniqueness constraint.
        std::string existingId;
        if (s_storage->Get(emailKey.value(), existingId))
        {
            return R"({"error":{"code":"CONFLICT","message":"A user with this email already exists"}})";
        }
        if (!s_storage->WriteBatch(
                {{keyResult.value(), user.dump()}, {emailKey.value(), id}}, {}))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        }
        // Uniform wire contract: no password material (none exists on a
        // created user — password-set is a separate flow), normalized roles.
        json wire = user;
        StripPasswordFields(wire);
        NormalizeEmbeddedRoles(wire);
        return wire.dump();
    }
    catch (const json::parse_error&)
    {
        return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})";
    }
}

// ============================================================================
// Users List Override
//
// GET /api/v1/users was never overridden after the 7da1328 generated-CRUD
// relocation (only POST was — see the Users Create Override above), so the
// generic listUsers stub serialized raw storage records: password_hash/
// salt/iterations leaked on the wire and the legacy embedded
// roles shape ({name, permissions}) broke the regenerated Dart client's
// checked Role.fromJson contract, which is what failed the admin User List
// screen. This override mirrors the stub's scan shape and adds the contract
// fixes per record.
// ============================================================================

static constexpr unsigned int kUsersListDefaultLimit = 50;
static constexpr unsigned int kUsersListMaxLimit     = 100;

/**
 * @brief      List users with password stripping and role normalization
 *
 * Scans the identity/users prefix, backfills tenant_id/organization_id for
 * pre-stamping records (same as the generated stub), strips password
 * material and normalizes embedded roles to the Role contract, then wraps
 * in the wire envelope {"data": [...], "pagination": {limit, has_more,
 * next_cursor}}. limit comes from ?limit=N (default 50, capped at 100);
 * cursor comes from ?cursor=ID (the next_cursor of a previous page) and
 * skips records at or before it, so pages chain. next_cursor carries the
 * id of the last row on this page whenever has_more is true. Empty storage
 * is valid and yields an empty data array — never an error envelope.
 *
 * @param      ctx    Request context (raw queryString carries ?limit=N&cursor=ID)
 *
 * @return     JSON list response
 */
static std::string users_list(const RequestContext& ctx, const std::string& /*method*/, const std::string& /*urlPath*/, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermUsersRead))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:users:read permission"}})";
    }
    unsigned int limit = kUsersListDefaultLimit;
    const size_t limitPos = ctx.queryString.find("limit=");
    if (limitPos != std::string::npos)
    {
        const size_t valuePos = limitPos + 6; // strlen("limit=")
        const size_t endPos   = ctx.queryString.find('&', valuePos);
        const std::string value = ctx.queryString.substr(
            valuePos, endPos == std::string::npos ? std::string::npos : endPos - valuePos);
        try
        {
            const long parsed = std::stol(value);
            if (parsed > 0)
            {
                limit = static_cast<unsigned int>(std::min<long>(parsed, kUsersListMaxLimit));
            }
        }
        catch (const std::exception&)
        {
            // Non-numeric limit — keep the default.
        }
    }

    // Opaque continuation token: the id of the last row served on the
    // previous page. Records at or before it were already delivered.
    std::string cursor;
    const size_t cursorPos = ctx.queryString.find("cursor=");
    if (cursorPos != std::string::npos)
    {
        const size_t valuePos = cursorPos + 7; // strlen("cursor=")
        const size_t endPos   = ctx.queryString.find('&', valuePos);
        cursor = ctx.queryString.substr(
            valuePos, endPos == std::string::npos ? std::string::npos : endPos - valuePos);
    }

    auto scanResult = s_storage->Scan(KeyBuilder::MakePrefix("identity", "users"));

    // One roles scan per request, not one per legacy-role user row.
    const RoleNameIndex roleNames = LoadRoleNameIndex();

    json result = json::array();
    for (const auto& [k, v] : scanResult)
    {
        json item;
        try
        {
            item = json::parse(v);
        }
        catch (const json::exception&)
        {
            continue; // skip malformed records rather than fail the whole list
        }
        // Backfill multi-tenant fields for records created before tenant
        // stamping was added to create handlers (same as the generated stub).
        if (!item.contains("tenant_id"))       { item["tenant_id"] = "default"; }
        if (!item.contains("organization_id")) { item["organization_id"] = "default"; }
        // Tenant isolation (WR-03, un-deferred for the identity routes per
        // review): the list serves ONLY the caller's tenant — the same
        // missing-tenant-counts-as-default rule as the parent-domain list
        // handlers (restaurant_pos_handlers.cpp precedent).
        if (RowTenantId(item) != ctx.tenantId)
        {
            continue;
        }
        // Cursor pagination (scan order is key order = id order, so the
        // lexicographic comparison chains pages without gaps or repeats).
        // Type-safe id gate (WR-01): a record whose id key is missing or
        // holds a non-string (storable today via the generic update stub's
        // body merge) is malformed — the Dart User.fromJson checked contract
        // REQUIRES id, so it is skipped like any other malformed record
        // rather than listed or allowed to throw type_error.302.
        const auto idIt = item.find("id");
        if (idIt == item.end() || !idIt->is_string())
        {
            continue;
        }
        const std::string recordId = idIt->get<std::string>();
        if (!cursor.empty() && recordId <= cursor)
        {
            continue;
        }
        StripPasswordFields(item);
        // Heal records stored before the role_ids→roles agreement: their
        // role_ids/legacy role strings resolve at read time, so users
        // created before the fix still show their role.
        ResolveRolesFromRoleIds(item, &roleNames);
        NormalizeEmbeddedRoles(item);
        result.push_back(item);
    }

    const bool hasMore = result.size() > static_cast<size_t>(limit);
    if (hasMore)
    {
        result.erase(result.begin() + static_cast<long>(limit), result.end());
    }

    json response;
    response["data"] = result;
    json pagination;
    pagination["limit"] = limit;
    pagination["has_more"] = hasMore;
    if (hasMore && !result.empty())
    {
        // Next page starts strictly after the last id on this page. Only
        // emitted when there is a next page — absent means "end of list".
        const std::string nextCursor = result.back().value("id", std::string());
        if (!nextCursor.empty())
        {
            pagination["next_cursor"] = nextCursor;
        }
    }
    response["pagination"] = pagination;
    return response.dump();
}

// ============================================================================
// Users Get/Update Overrides (item routes)
//
// CR-01 (PR #46 review): GET/PATCH /api/v1/users/{userId} were still served
// by the generated stubs, which return the stored record verbatim — leaking
// password_hash/salt/iterations on the wire (T-o39-01) and emitting the
// legacy {name, permissions} embedded-roles shape that breaks the checked
// Dart Role.fromJson on single-user fetches. These overrides mirror the stub
// semantics (id from urlPath, KeyBuilder::Build, Get / merge+Put) and apply
// the same per-record contract fixes as users_list. The update path strips
// and normalizes a RESPONSE COPY only — the stored record keeps its password
// material or login breaks — and additionally refuses password_* keys from
// the request body, so the item routes cannot be used to inject or overwrite
// credential material either.
// ============================================================================

/// Path segment separator, matching the generated plugin's kPathSeparator.
static constexpr char kUsersPathSeparator = '/';

static std::string users_get(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermUsersRead))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:users:read permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    std::string value;
    if (!s_storage->Get(keyResult.value(), value))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }
    try
    {
        json item = json::parse(value);
        if (!item.contains("tenant_id"))       { item["tenant_id"] = "default"; }
        if (!item.contains("organization_id")) { item["organization_id"] = "default"; }
        // Tenant isolation: another tenant's row is indistinguishable from a
        // missing one — no cross-tenant oracle.
        if (RowTenantId(item) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        StripPasswordFields(item);
        NormalizeEmbeddedRoles(item);
        return item.dump();
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Stored record is malformed"}})";
    }
}

static std::string users_update(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& body)
{
    if (!CallerCan(ctx, kPermUsersWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:users:write permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    const std::string key = keyResult.value();
    std::string existing;
    if (!s_storage->Get(key, existing))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }

    try
    {
        json updated = json::parse(existing);
        if (!updated.contains("tenant_id"))       { updated["tenant_id"] = kRoleDefaultTenantId; }
        if (!updated.contains("organization_id")) { updated["organization_id"] = kRoleDefaultOrganizationId; }
        // Tenant isolation before any mutation — cross-tenant rows are
        // indistinguishable from missing ones.
        if (RowTenantId(updated) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }

        // Allowlist + type validation: exactly the UserUpdate contract
        // (email, display_name, person_id, role_ids). Everything else —
        // id, tenancy, roles, role, status, credential material,
        // timestamps — is server-owned and unpatchable here.
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedUserPatch(patch, allowed, validationError))
        {
            return InvalidRequestError(validationError);
        }

        // role_ids resolve through the roles store; the stored contract
        // embeds resolved roles, never ids.
        if (allowed.contains("role_ids"))
        {
            json roles;
            if (!ResolveRoleIds(allowed.at("role_ids"), roles, validationError))
            {
                return InvalidRequestError(validationError);
            }
            updated["roles"] = roles;
            allowed.erase("role_ids");
        }

        // Email moves the login index atomically with the record; the
        // index is also the uniqueness constraint (CONFLICT when the
        // target email already resolves to another user).
        const std::string oldEmail = updated.value("email", std::string());
        auto newIndexKey = EmailIndexKey(""); // default-constructed result
        bool emailMoves = false;
        std::vector<std::string> indexDeletes;
        if (allowed.contains("email"))
        {
            const std::string newEmail = allowed.at("email").get<std::string>();
            if (newEmail != oldEmail)
            {
                newIndexKey = EmailIndexKey(newEmail);
                if (!newIndexKey.has_value())
                {
                    return R"({"error":{"code":"INVALID_KEY","message":"Failed to build email index key"}})";
                }
                emailMoves = true;
                std::string owner;
                if (s_storage->Get(newIndexKey.value(), owner) && owner != id)
                {
                    return R"({"error":{"code":"CONFLICT","message":"A user with this email already exists"}})";
                }
                if (!oldEmail.empty())
                {
                    auto oldKey = EmailIndexKey(oldEmail);
                    if (oldKey.has_value())
                    {
                        indexDeletes.push_back(oldKey.value());
                    }
                }
            }
        }

        updated.update(allowed);
        updated["updated_at"] = GetCurrentTimestamp();

        std::vector<std::pair<std::string, std::string>> batchPuts{{key, updated.dump()}};
        if (emailMoves && newIndexKey.has_value())
        {
            batchPuts.emplace_back(newIndexKey.value(), id);
        }
        if (!s_storage->WriteBatch(batchPuts, indexDeletes))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to update entity"}})";
        }

        // Wire copy only — the stored record keeps its password material.
        // (Tenancy keys are guaranteed present: backfilled above, before
        // the tenant check — no re-backfill needed here.)
        json wire = updated;
        StripPasswordFields(wire);
        NormalizeEmbeddedRoles(wire);
        return wire.dump();
    }
    catch (const json::parse_error&)
    {
        return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})";
    }
}

// ============================================================================
// Users Delete Override
//
// The generated deleteUser stub had NO permission gate and NO tenant
// check — any authenticated caller could irreversibly delete any user in
// any tenant, including the seeded admin (g7m-review CR-01). Mirrors the
// other item routes: write permission, tenant match (NOT_FOUND on
// mismatch), and the login index row is deleted atomically with the
// record.
// ============================================================================

static std::string users_delete(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermUsersWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:users:write permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }
    try
    {
        json stored = json::parse(existing);
        if (RowTenantId(stored) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        std::vector<std::string> deletes{keyResult.value()};
        const std::string email = stored.value("email", std::string());
        if (!email.empty())
        {
            auto emailKey = EmailIndexKey(email);
            if (emailKey.has_value())
            {
                deletes.push_back(emailKey.value());
            }
        }
        // D-15c: the session record dies in the SAME batch as the user row
        // and the login index — administrative revocation is atomic with the
        // account removal, through the ONE session-mutation mechanism.
        if (s_sessionStore->RevokeWithUser(id, {}, deletes) != SessionMutationResult::Success)
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})";
        }
        return R"({"status":true})";
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Stored record is malformed"}})";
    }
}

// ============================================================================
// Roles Route Overrides
//
// Same hardening class as the users routes (g7m-review WR-06): the
// generated roles stubs had no permission gates and no tenant scoping,
// and deleting the canonical admin role would empty the Role screen and
// the user-form dropdown until restart.
// ============================================================================

static std::string roles_list(const RequestContext& ctx, const std::string& /*method*/, const std::string& /*urlPath*/, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermRolesRead))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:roles:read permission"}})";
    }
    auto scanResult = s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    json result = json::array();
    for (const auto& [k, v] : scanResult)
    {
        try
        {
            json item = json::parse(v);
            if (RowTenantId(item) != ctx.tenantId)
            {
                continue;
            }
            result.push_back(std::move(item));
        }
        catch (const json::exception&)
        {
            continue; // skip malformed rows rather than fail the whole list
        }
    }
    json response;
    response["data"] = result;
    return response.dump();
}

static std::string roles_get(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermRolesRead))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:roles:read permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    std::string value;
    if (!s_storage->Get(keyResult.value(), value))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }
    try
    {
        json item = json::parse(value);
        if (RowTenantId(item) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        return item.dump();
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Stored record is malformed"}})";
    }
}

/// Validate + allowlist a RoleCreate/RoleUpdate body (name, scope,
/// permissions — the spec contract); type-violations rejected.
static bool ValidatedRolePatch(const json& patch, json& allowed_out, std::string& error_out)
{
    allowed_out = json::object();
    if (patch.contains("name"))
    {
        if (!patch.at("name").is_string())
        {
            error_out = "name must be a string";
            return false;
        }
        allowed_out["name"] = patch.at("name");
    }
    if (patch.contains("scope"))
    {
        if (!patch.at("scope").is_string())
        {
            error_out = "scope must be a string";
            return false;
        }
        allowed_out["scope"] = patch.at("scope");
    }
    if (patch.contains("permissions"))
    {
        const json& perms = patch.at("permissions");
        if (!perms.is_array()
            || !std::all_of(perms.begin(), perms.end(),
                            [](const json& e) { return e.is_string(); }))
        {
            error_out = "permissions must be an array of strings";
            return false;
        }
        allowed_out["permissions"] = perms;
    }
    return true;
}

static std::string roles_create(const RequestContext& ctx, const std::string& /*method*/, const std::string& /*urlPath*/, const std::string& body)
{
    if (!CallerCan(ctx, kPermRolesWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:roles:write permission"}})";
    }
    try
    {
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedRolePatch(patch, allowed, validationError) || !allowed.contains("name"))
        {
            return std::string(R"({"error":{"code":"INVALID_REQUEST","message":")")
                + (allowed.contains("name") ? validationError : "name is required")
                + R"("}})";
        }
        const std::string id = GenerateUserUuid();
        json role = std::move(allowed);
        role["id"] = id;
        role["tenant_id"] = ctx.tenantId;
        role["organization_id"] = ctx.organizationId;
        role["created_at"] = GetCurrentTimestamp();
        role["updated_at"] = role["created_at"];

        auto keyResult = KeyBuilder::Build("identity", "roles", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
        }
        if (!s_storage->Put(keyResult.value(), role.dump()))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
        }
        return role.dump();
    }
    catch (const json::parse_error&)
    {
        return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})";
    }
}

static std::string roles_update(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& body)
{
    if (!CallerCan(ctx, kPermRolesWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:roles:write permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }
    try
    {
        json updated = json::parse(existing);
        if (RowTenantId(updated) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedRolePatch(patch, allowed, validationError))
        {
            return InvalidRequestError(validationError);
        }
        updated.update(allowed);
        updated["updated_at"] = GetCurrentTimestamp();
        if (!s_storage->Put(keyResult.value(), updated.dump()))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to update entity"}})";
        }
        return updated.dump();
    }
    catch (const json::parse_error&)
    {
        return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Request body fields have invalid types"}})";
    }
}

static std::string roles_delete(const RequestContext& ctx, const std::string& /*method*/, const std::string& urlPath, const std::string& /*body*/)
{
    if (!CallerCan(ctx, kPermRolesWrite))
    {
        return R"({"error":{"code":"FORBIDDEN","message":"Missing identity:roles:write permission"}})";
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    // The canonical admin role is infrastructural — the seeded admin
    // user embeds it and the seed re-creates it on restart, so deleting
    // it only breaks the running instance's Role screens.
    if (id == kAdminRoleId)
    {
        return R"({"error":{"code":"CONFLICT","message":"The canonical admin role cannot be deleted"}})";
    }
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
    }
    try
    {
        json stored = json::parse(existing);
        if (RowTenantId(stored) != ctx.tenantId)
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
    }
    catch (const json::exception&)
    {
        return R"({"error":{"code":"INVALID_REQUEST","message":"Stored record is malformed"}})";
    }
    if (!s_storage->Delete(keyResult.value()))
    {
        return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})";
    }
    return R"({"status":true})";
}

// ============================================================================
// Deployment-mode-gated seeds + secure production bootstrap (D-03)
// ============================================================================

/// Bootstrap completion marker key segments (P-05): the marker at
/// identity/bootstrap/completed is written IN THE SAME WriteBatch as the
/// administrator account, so deleting or renaming the admin and restarting
/// with the bootstrap credentials still supplied can never recreate it. The
/// marker — not email absence — is the completion gate.
static constexpr const char* kBootstrapMarkerEntity = "bootstrap";
static constexpr const char* kBootstrapMarkerId     = "completed";

/**
 * @brief      Build the authoritative canonical admin role row (P-02)
 *
 * The one identity/roles record shape every writer uses: the dev/test seed
 * and the production bootstrap write the same row when absent, so a freshly
 * bootstrapped administrator resolves live permissions exactly like a
 * seeded one.
 *
 * @return     The canonical admin role document
 */
static json CanonicalAdminRoleRow()
{
    json r;
    r["id"]              = kAdminRoleId;
    r["name"]            = kAdminRoleName;
    r["permissions"]     = json::array({kAdminWildcardPermission});
    r["tenant_id"]       = kRoleDefaultTenantId;
    r["organization_id"] = kRoleDefaultOrganizationId;
    r["created_at"]      = kRoleDefaultTimestamp;
    r["updated_at"]      = kRoleDefaultTimestamp;
    r["scope"]           = kRoleDefaultScope;
    return r;
}

/**
 * @brief      Validate a stored canonical admin role row before relying on it
 *
 * A row that does not parse, or that is missing any field the live
 * consumers (roles list, assignment resolution, permission flattening) and
 * the generated Dart client require, is corrupt: the caller fails the
 * bootstrap loudly rather than overwriting an existing role (P-02).
 *
 * @param      stored  Raw stored role document
 * @return     true when the row parses with every required field present
 */
static bool CanonicalRoleRowIsValid(const std::string& stored)
{
    try
    {
        json r = json::parse(stored);
        return r.is_object() && r.contains("id") && r.contains("name") &&
               r.contains("permissions") && r.at("permissions").is_array() &&
               r.contains("tenant_id") && r.contains("organization_id") &&
               r.contains("created_at") && r.contains("updated_at") &&
               r.contains("scope");
    }
    catch (const json::exception&)
    {
        return false;
    }
}

/**
 * @brief      Stamp the shared administrator credential/authorization fields
 *
 * One home for the record shape every password-capable writer in this file
 * produces: password material from a server-side hash, the wildcard admin
 * role assignment, active status, default tenancy. Neither the hash value
 * nor anything derived from it is ever logged.
 *
 * @param      u     User document to stamp (id/email/display_name already set)
 * @param      hash  Server-side password hash for the account
 */
static void StampAdminCredential(json& u, const PasswordHash& hash)
{
    u["role"]                = "admin";
    u["roles"]                = DefaultAdminRoles();
    u["status"]              = kUserStatusActive;
    u["tenant_id"]           = kRoleDefaultTenantId;
    u["organization_id"]      = kRoleDefaultOrganizationId;
    u["password_hash"]       = HexEncode(std::string(hash.hash.begin(), hash.hash.end()));
    u["password_salt"]        = HexEncode(std::string(hash.salt.begin(), hash.salt.end()));
    u["password_iterations"] = hash.iterations;
}

/**
 * @brief      One-time secure production administrator bootstrap (D-03/P-02/P-05)
 *
 * Runs ONLY in production mode; no fixture credentials are ever created
 * there. The administrator comes exclusively from the bootstrap credentials
 * the server entry point consumed from the environment and registered in
 * the locator — this path never reads the environment itself (B-C i).
 * Completion is gated by a marker key written atomically WITH the account,
 * so a restart after deletion cannot recreate a removed administrator, and
 * the canonical admin role row is written in the same transaction when
 * absent (production skips the dev/test seed, so without it the fresh admin
 * could never resolve live permissions).
 *
 * @param      locator  Service locator carrying the bootstrap credentials
 */
static void BootstrapProductionAdministrator(IServiceLocator& locator)
{
    // P-05 completion gate: the marker (not email absence) decides. Fail
    // closed on an unreadable state — no partial writes.
    auto markerKey = KeyBuilder::Build("identity", kBootstrapMarkerEntity, kBootstrapMarkerId);
    if (!markerKey.has_value())
    {
        SPDLOG_ERROR("Failed to build the bootstrap completion marker key");
        return;
    }
    std::string markerValue;
    const ReadResult markerProbe = s_storage->TryGet(markerKey.value(), markerValue);
    if (markerProbe == ReadResult::Found)
    {
        return;
    }
    if (markerProbe == ReadResult::Error)
    {
        SPDLOG_ERROR("Bootstrap completion marker unreadable — skipping administrator bootstrap");
        return;
    }

    // Credentials come from the locator only (B-C i): the server entry
    // point consumed the environment and cleared it before plugin init. The
    // entry point already logged the one informational line when they are
    // absent, so the no-credentials case stays silent here.
    auto* bootstrapEmail    = locator.GetService<std::string>(Fnv1a("AdminBootstrapEmail"));
    auto* bootstrapPassword = locator.GetService<std::string>(Fnv1a("AdminBootstrapPassword"));
    if (bootstrapEmail == nullptr || bootstrapPassword == nullptr ||
        bootstrapEmail->empty() || bootstrapPassword->empty())
    {
        return;
    }

    // A user already at the bootstrap email without the marker (the
    // marker-lost case): name the conflict and skip — never overwrite.
    auto emailKey = EmailIndexKey(*bootstrapEmail);
    if (!emailKey.has_value())
    {
        SPDLOG_ERROR("Failed to build the bootstrap email index key");
        return;
    }
    std::string existingId;
    const ReadResult emailProbe = s_storage->TryGet(emailKey.value(), existingId);
    if (emailProbe == ReadResult::Found)
    {
        SPDLOG_ERROR("Bootstrap skipped: a user already exists at the bootstrap email");
        return;
    }
    if (emailProbe == ReadResult::Error)
    {
        SPDLOG_ERROR("Bootstrap email index unreadable — skipping administrator bootstrap");
        return;
    }

    // P-02: the authoritative canonical admin role row must exist for the
    // fresh administrator to resolve live permissions. Validate an existing
    // row before relying on it; never overwrite one.
    auto roleKey = KeyBuilder::Build("identity", "roles", kAdminRoleId);
    if (!roleKey.has_value())
    {
        SPDLOG_ERROR("Failed to build the canonical admin role key");
        return;
    }
    bool writeRoleRow = false;
    std::string storedRole;
    const ReadResult roleProbe = s_storage->TryGet(roleKey.value(), storedRole);
    if (roleProbe == ReadResult::Error)
    {
        SPDLOG_ERROR("Canonical admin role row unreadable — skipping administrator bootstrap");
        return;
    }
    if (roleProbe == ReadResult::Found)
    {
        if (!CanonicalRoleRowIsValid(storedRole))
        {
            SPDLOG_ERROR("Canonical admin role row is corrupt — skipping administrator bootstrap");
            return;
        }
    }
    else
    {
        writeRoleRow = true;
    }

    // Server-side hash — this seed path is the only password-capable writer.
    const PasswordHash hash = HashPassword(*bootstrapPassword);
    if (hash.salt.empty())
    {
        SPDLOG_ERROR("Failed to hash the bootstrap password — skipping administrator bootstrap");
        return;
    }
    json u;
    u["id"]           = GenerateUserUuid();
    u["email"]        = *bootstrapEmail;
    u["display_name"] = *bootstrapEmail;
    StampAdminCredential(u, hash);
    u["created_at"] = GetCurrentTimestamp();
    u["updated_at"] = GetCurrentTimestamp();
    auto userKey = KeyBuilder::Build("identity", "users", u["id"].get<std::string>());
    if (!userKey.has_value())
    {
        SPDLOG_ERROR("Failed to build the bootstrap user key");
        return;
    }

    // ONE atomic transaction (P-02 + P-05): account + email index + (role
    // row when absent) + completion marker succeed or fail together. A
    // false batch result leaves all of them absent.
    std::vector<std::pair<std::string, std::string>> puts{
        {userKey.value(), u.dump()},
        {emailKey.value(), u["id"].get<std::string>()},
        {markerKey.value(), GetCurrentTimestamp()}};
    if (writeRoleRow)
    {
        puts.emplace_back(roleKey.value(), CanonicalAdminRoleRow().dump());
    }
    if (!s_storage->WriteBatch(puts, {}))
    {
        SPDLOG_ERROR("Failed to bootstrap administrator account");
        return;
    }
    SPDLOG_INFO("Bootstrapped administrator account");
    if (writeRoleRow)
    {
        SPDLOG_INFO("Bootstrapped canonical admin role");
    }
}

/**
 * @brief      Seed the dev/test identity fixtures (D-03)
 *
 * Runs ONLY in Development/Test mode — the explicit authorization for
 * fixture credentials. Production never calls this: it creates no known
 * credentials (the administrator comes exclusively from the secure
 * bootstrap). Every write's result is checked and no log line carries a
 * credential value or a credential-bearing identifier.
 */
static void SeedDevelopmentFixtures()
{
    // Seed admin if DB empty
    if (s_storage->Scan(KeyBuilder::MakePrefix("identity", "users")).empty())
    {
        auto hr = HashPassword("admin");
        if (!hr.salt.empty())
        {
            json u; u["id"]="admin-00000000000000000000000000000001"; u["email"]="admin";
            u["display_name"]="Admin";
            StampAdminCredential(u, hr);
            u["created_at"]="2026-01-01T00:00:00Z"; u["updated_at"]="2026-01-01T00:00:00Z";
            auto uk = KeyBuilder::Build("identity","users",u["id"].get<std::string>());
            auto ek = KeyBuilder::Build("identity","users_by_email","admin");
            if (uk.has_value() && ek.has_value())
            {
                if (s_storage->WriteBatch({{uk.value(),u.dump()},{ek.value(),u["id"].get<std::string>()}},{}))
                {
                    SPDLOG_INFO("Seeded admin user (email: {})", u["email"].get<std::string>());
                }
                else
                {
                    SPDLOG_ERROR("Failed to seed the admin user fixture");
                }
            }
        }
    }

    // Seed touch-pos PIN quick-login user if absent. Seeded independently of
    // the empty-DB check so existing dev databases get it too.
    //
    // Phase 25 SCAF-01 handoff (owner directive): this fixture's PHYSICAL
    // RELOCATION to its owning product module is Phase 25's scoped work —
    // do not front-run it here. This phase's deliverable is the mode gate
    // (dev/test only) and the never-log rule; the fixture stays in the
    // scaffold until the touch-pos setup applier receives it.
    {
        std::string existingPinUser;
        auto pk = KeyBuilder::Build("identity", "users_by_email", "pin_user_0000@touchpos.local");
        if (pk.has_value() && !s_storage->Get(pk.value(), existingPinUser))
        {
            auto hr = HashPassword("pin_0000");
            if (!hr.salt.empty())
            {
                json u; u["id"]=GenerateUserUuid(); u["email"]="pin_user_0000@touchpos.local";
                u["display_name"]="Pin User";
                StampAdminCredential(u, hr);
                u["created_at"]="2026-01-01T00:00:00Z"; u["updated_at"]="2026-01-01T00:00:00Z";
                auto uk = KeyBuilder::Build("identity","users",u["id"].get<std::string>());
                auto ek = KeyBuilder::Build("identity","users_by_email","pin_user_0000@touchpos.local");
                if (uk.has_value() && ek.has_value())
                {
                    if (s_storage->WriteBatch({{uk.value(),u.dump()},{ek.value(),u["id"].get<std::string>()}},{}))
                    {
                        // The fixture's EMAIL CONTAINS the PIN value, so
                        // logging it would leak the credential (P-05) —
                        // identifiers only, never the email or the PIN.
                        SPDLOG_INFO("Seeded touch-pos PIN user (dev/test fixture)");
                    }
                    else
                    {
                        SPDLOG_ERROR("Failed to seed the touch-pos PIN user fixture");
                    }
                }
            }
        }
    }

    // Seed the canonical admin role for the admin Role List screen. Nothing
    // else populates the identity/roles prefix (dev.json seeds restaurant
    // fixtures only), so GET /api/v1/roles returned {"data":[]} and the
    // screen rendered empty. Seeded independently of the empty-users check
    // (PIN-user precedent above) so existing dev databases get the role on
    // the next server start; guarded by a prefix-empty check plus a Get
    // probe so repeated starts add nothing.
    {
        auto rk = KeyBuilder::Build("identity", "roles", kAdminRoleId);
        std::string existingRole;
        if (rk.has_value() && !s_storage->Get(rk.value(), existingRole) &&
            s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles")).empty())
        {
            if (s_storage->Put(rk.value(), CanonicalAdminRoleRow().dump()))
            {
                SPDLOG_INFO("Seeded admin role (id: {}, scope: tenant, permission: *:*)", kAdminRoleId);
            }
            else
            {
                SPDLOG_ERROR("Failed to seed the canonical admin role");
            }
        }
    }
}

// ============================================================================
// init_identity_overrides — called from generated Initialize()
// ============================================================================

void init_identity_overrides(PluginManager* pm, IServiceLocator& locator)
{
    s_storage = locator.GetService<IStorageEngine>(Fnv1a("StorageEngine"));
    auto* s = locator.GetService<std::string>(Fnv1a("JwtSecret"));
    if (s) s_jwtSecret = *s;
    if (!s_storage) return;

    // P-04 store lifetime: rebind the session-mutation mechanism to the
    // registered engine — ONE instance, shared by every session mutation;
    // test fixtures re-init it the same way on every init call.
    s_sessionStore.emplace(*s_storage);

    // D-03: deployment mode is resolved from the locator exactly like the
    // JWT secret — never from the environment here. An absent service means
    // Production (fail-safe: the seed path never authorizes itself).
    DeploymentMode mode = DeploymentMode::Production;
    if (auto* registeredMode = locator.GetService<DeploymentMode>(Fnv1a("DeploymentMode")))
    {
        mode = *registeredMode;
    }

    if (mode == DeploymentMode::Production)
    {
        BootstrapProductionAdministrator(locator);
    }
    else
    {
        SeedDevelopmentFixtures();
    }

    pm->RegisterHandler("POST", "/api/v1/auth/login",    "auth_login",         auth_login,         "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("POST", "/api/v1/auth/logout",   "auth_logout",        auth_logout,        "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("GET",  "/api/v1/auth/me",       "auth_getCurrentUser",auth_getCurrentUser,"Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("POST", "/api/v1/auth/refresh",  "auth_refreshToken",  auth_refreshToken,  "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("POST", "/api/v1/users",         "users_create",       users_create,       "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("GET",  "/api/v1/users",         "users_list",         users_list,         "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("GET",  "/api/v1/users/{userId}", "users_get",        users_get,          "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("PATCH", "/api/v1/users/{userId}", "users_update",    users_update,       "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("DELETE", "/api/v1/users/{userId}", "users_delete",   users_delete,       "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("GET",  "/api/v1/roles",         "roles_list",         roles_list,         "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("POST", "/api/v1/roles",         "roles_create",       roles_create,       "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("GET",  "/api/v1/roles/{roleId}", "roles_get",        roles_get,          "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("PATCH", "/api/v1/roles/{roleId}", "roles_update",    roles_update,       "Identity", kOverrideHandlerPriority);
    pm->RegisterHandler("DELETE", "/api/v1/roles/{roleId}", "roles_delete",   roles_delete,       "Identity", kOverrideHandlerPriority);
}
