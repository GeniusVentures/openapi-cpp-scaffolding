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
#include "identity_plugin.hpp"
#include "singleton/PluginRegistration.hpp"
#include "singleton/IServiceLocator.hpp"
#include "singleton/fnv1a.hpp"
#include "identity/auth_utils.hpp"
#include "identity/SessionStore.hpp"
// The Restaurant spec owns the POS capability vocabulary; the generated header
// exists wherever the build supplies that spec (always in the parent build)
// and the POS role seeding below compiles out without it.
#if __has_include("pos_capabilities.hpp")
#include "pos_capabilities.hpp"
#endif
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
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <map>
#include <mutex>
#include <optional>
#include <set>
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

/// Sane upper bound for a stored password_iterations value (G1-01): no hash
/// this codebase mints exceeds it, so a row claiming more (or a non-integer
/// or non-positive count) is corrupt — honoring it would pin the
/// single-threaded server inside PBKDF2 long past any request budget.
static constexpr int kMaxPasswordIterations = 1000000;

/**
 * @brief      Parse a stored user row's credential fields, fail-closed
 *
 * A-17 containment (G1-01): the reads below throw json::type_error on a
 * type-violating stored row (storable via the generic update stub's body
 * merge). The parse is contained HERE — a corrupt row yields an empty
 * PasswordHash whose salt fails VerifyPassword's size guard — instead of an
 * exception escaping a noexcept boundary into std::terminate.
 *
 * G1-01 residual: password_iterations must be a JSON INTEGER inside
 * [1, kMaxPasswordIterations] — value()'s truncating numeric conversion
 * turned a fractional count (e.g. 100000.5) into the minted count, so a
 * corrupt row could still verify against a valid hash. Only a MISSING key
 * falls back to PasswordHash's default count.
 */
static PasswordHash BuildStoredHashOf(const json& u,
                                      const char*   hashField,
                                      const char*   saltField,
                                      const char*   iterationsField)
{
    try
    {
        PasswordHash s;
        if (!u.contains(hashField) || !u.contains(saltField)) return s;
        auto hb = HexDecode(u[hashField].get<std::string>());
        auto sb = HexDecode(u[saltField].get<std::string>());
        s.hash.assign(hb.begin(), hb.end()); s.salt.assign(sb.begin(), sb.end());
        if (!u.contains(iterationsField)) return s;
        // Narrow through int64 BEFORE the range check so an oversized
        // unsigned count can only land out of range (negative on every
        // two's-complement toolchain), never wrap back into [1, max].
        const json& iterations = u[iterationsField];
        if (!iterations.is_number_integer())
        {
            return PasswordHash{};
        }
        const std::int64_t stored = iterations.get<std::int64_t>();
        if (stored < 1 || stored > static_cast<std::int64_t>(kMaxPasswordIterations))
        {
            return PasswordHash{};
        }
        s.iterations = static_cast<int>(stored);
        return s;
    }
    catch (const json::exception&)
    {
        return PasswordHash{};
    }
}

static PasswordHash BuildStoredHash(const json& u)
{
    return BuildStoredHashOf(u, "password_hash", "password_salt", "password_iterations");
}

static PasswordHash BuildStoredPinHash(const json& u)
{
    return BuildStoredHashOf(u, "pin_hash", "pin_salt", "pin_iterations");
}

static void StripPasswordFields(json& u) noexcept
{
    u.erase("password_hash");
    u.erase("password_salt");
    u.erase("password_iterations");
    u.erase("pin_hash");
    u.erase("pin_salt");
    u.erase("pin_iterations");
    u.erase("pin_index_token");
}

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

// Final convergence (23.2): the grant test's ONE authoritative
// implementation is auth_utils' public HasPermission (the PR #9 lineage's
// permission check, consumed by the parent domains through
// SessionHasPosCapability). The 23.2-05 interim placement in
// singleton/IPlugin.hpp (CallerCan) is superseded and removed — identity,
// archive and tunnel call sites below all compile against the shared
// auth_utils definition; the wildcard constant lives once
// (kAdminWildcardPermission).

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

// ============================================================================
// Typed handler result factories
// ============================================================================
//
// Each business error code is paired with its ResultCategory here, at the
// identity owner. The JSON envelope bytes are identical to the string-handler
// contract this file returned before the typed migration.

/// IN-02: error envelopes are built through nlohmann so a client-supplied
/// string inside the message (an unknown role id, a rejected field) cannot
/// inject a second code pair — a value crafted as x","code":"UNAUTHORIZED
/// used to be concatenated raw and re-status the response 401 through the
/// body mapper.
static std::string ErrorEnvelope(const char* code, const std::string& message)
{
    return json{{"error", {{"code", code}, {"message", message}}}}.dump();
}

static std::string ErrorEnvelope(const char* code, const std::string& message, const json& details)
{
    return json{{"error", {{"code", code}, {"message", message}, {"details", details}}}}.dump();
}

static HandlerResult InvalidRequestResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::InvalidArgument, ErrorEnvelope("INVALID_REQUEST", message));
}

static HandlerResult ParseErrorResult()
{
    return HandlerResult::Failure(ResultCategory::InvalidArgument, ErrorEnvelope("PARSE_ERROR", "Invalid JSON body"));
}

static HandlerResult UnauthorizedResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::Unauthenticated, ErrorEnvelope("UNAUTHORIZED", message));
}

static HandlerResult InvalidCredentialsResult()
{
    return HandlerResult::Failure(ResultCategory::Unauthenticated,
                                  ErrorEnvelope("INVALID_CREDENTIALS", "Invalid email or password"));
}

static HandlerResult InvalidTokenResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::Unauthenticated, ErrorEnvelope("INVALID_TOKEN", message));
}

static HandlerResult TokenMintFailedResult()
{
    return HandlerResult::Failure(ResultCategory::InternalError,
                                  ErrorEnvelope("TOKEN_MINT_FAILED", "Failed to create token"));
}

static HandlerResult ForbiddenResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::PermissionDenied, ErrorEnvelope("FORBIDDEN", message));
}

static HandlerResult NotFoundResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::NotFound, ErrorEnvelope("NOT_FOUND", message));
}

/// INVALID_KEY with the invalid-entity-ID meaning — a missing resource.
static HandlerResult InvalidKeyEntityIdResult()
{
    return HandlerResult::Failure(ResultCategory::NotFound, ErrorEnvelope("INVALID_KEY", "Invalid entity ID"));
}

/// INVALID_KEY with the key-build-failure meaning — a server-side fault.
static HandlerResult InvalidKeyBuildFailedResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::InternalError, ErrorEnvelope("INVALID_KEY", message));
}

static HandlerResult ConflictResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::Conflict, ErrorEnvelope("CONFLICT", message));
}

/// A duplicate email: CONFLICT's category and message, with a code of its
/// own so a client can point at the email field instead of reading text.
static HandlerResult EmailInUseResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::Conflict, ErrorEnvelope("EMAIL_IN_USE", message));
}

static HandlerResult StorageErrorResult(const std::string& message)
{
    return HandlerResult::Failure(ResultCategory::InternalError, ErrorEnvelope("STORAGE_ERROR", message));
}

/// Shared post-validation refresh denial envelope (no state oracle).
static HandlerResult InvalidRefreshTokenResult()
{
    static constexpr const char* kInvalidRefreshEnvelope =
        R"({"error":{"code":"INVALID_TOKEN","message":"Refresh token is no longer valid"}})";
    return HandlerResult::Failure(ResultCategory::Unauthenticated, kInvalidRefreshEnvelope);
}

// ============================================================================
// PIN sign-in: the server-owned attempt limit and the PIN index
// ============================================================================

static constexpr int       kPinMaxAttempts = 5;
static constexpr long long kPinLockSeconds = 60;
static constexpr size_t    kPinLength      = 4;

/// The one site-wide attempt record. ponytail: site-wide until devices are
/// enrolled with their own identities; then the counter moves to a
/// per-device record keyed by that identity — the storage shape does not
/// change.
struct PinLoginState
{
    int       attempts         = 0;
    long long lockedUntilEpoch = 0;
    bool      present          = false;
};

/// Serializes every PIN-state read-modify-write (taken after s_roleMutationMutex).
static std::mutex s_pinMutex;

static auto PinStateKey() -> decltype(KeyBuilder::Build("identity", "pin_login_state", "site"))
{
    return KeyBuilder::Build("identity", "pin_login_state", "site");
}

/// The index token of a PIN is a secret-keyed digest, so the keyspace never
/// carries a PIN. ponytail: whoever holds the database AND the secret can
/// enumerate the 10 000 tokens; rotating the secret invalidates every
/// index key.
static std::string PinIndexToken(const std::string& pin)
{
    return Sha256Hex("identity:pin_index:v1:" + s_jwtSecret + pin);
}

static auto PinIndexKey(const std::string& pin)
    -> decltype(KeyBuilder::Build("identity", "users_by_pin", pin))
{
    return KeyBuilder::Build("identity", "users_by_pin", PinIndexToken(pin));
}

static bool IsValidPin(const std::string& pin) noexcept
{
    if (pin.size() != kPinLength) { return false; }
    for (const char c : pin)
    {
        if (c < '0' || c > '9') { return false; }
    }
    return true;
}

static long long NowEpoch() noexcept
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

/// RFC 3339 UTC stamp by calendar arithmetic — no shared tm state, so
/// concurrent lock answers are safe.
static std::string UtcStamp(long long epochSeconds) noexcept
{
    long long days = epochSeconds / 86400;
    long long secs = epochSeconds % 86400;
    if (secs < 0) { secs += 86400; --days; }
    days += 719468;
    const long long era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long y = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const int year = static_cast<int>(y + (m <= 2));
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02u:%02u:%02uZ",
                  year, m, d, static_cast<unsigned>(secs / 3600),
                  static_cast<unsigned>((secs / 60) % 60), static_cast<unsigned>(secs % 60));
    return buffer;
}

/// Requires s_pinMutex. An unreadable or corrupt record fails closed.
static bool TryReadPinStateLocked(PinLoginState& state)
{
    state = PinLoginState{};
    const auto key = PinStateKey();
    if (!key.has_value()) { return false; }
    std::string stored;
    const ReadResult probe = s_storage->TryGet(key.value(), stored);
    if (probe == ReadResult::NotFound) { return true; }
    if (probe != ReadResult::Found) { return false; }
    try
    {
        const json record = json::parse(stored);
        if (!record.is_object() || !record.contains("attempts") || !record.contains("locked_until") ||
            !record.at("attempts").is_number_integer() || !record.at("locked_until").is_number_integer())
        {
            return false;
        }
        const long long attempts = record.at("attempts").get<long long>();
        state.lockedUntilEpoch = record.at("locked_until").get<long long>();
        // Only the two shapes the writer produces: a count below the limit
        // with no lock, or the limit with a lock. Anything else never came
        // from SpendPinAttemptLocked and fails closed.
        const bool counting = attempts >= 0 && attempts < kPinMaxAttempts && state.lockedUntilEpoch == 0;
        const bool armed = attempts == kPinMaxAttempts && state.lockedUntilEpoch > 0;
        if (!counting && !armed)
        {
            return false;
        }
        state.attempts = static_cast<int>(attempts);
        state.present  = true;
        return true;
    }
    catch (const json::exception&)
    {
        return false;
    }
}

static bool IsPinLocked(const PinLoginState& state) noexcept
{
    return NowEpoch() < state.lockedUntilEpoch;
}

static std::string PinStateRecord(const PinLoginState& state)
{
    return json{{"attempts", state.attempts}, {"locked_until", state.lockedUntilEpoch}}.dump();
}

static HandlerResult InvalidPinResult(int attemptsRemaining)
{
    const json details = {{"attempts_remaining", attemptsRemaining}};
    return HandlerResult::Failure(ResultCategory::Unauthenticated,
                                  ErrorEnvelope("INVALID_PIN", "Invalid PIN", details));
}

/// Formatted from the STORED epoch, so every contender denied by one lock
/// sees a byte-identical body.
static HandlerResult PinLockedResult(const PinLoginState& state)
{
    const json details = {{"attempts_remaining", 0}, {"locked_until", UtcStamp(state.lockedUntilEpoch)}};
    return HandlerResult::Failure(ResultCategory::Unauthenticated,
                                  ErrorEnvelope("PIN_LOCKED", "Too many incorrect PIN attempts", details));
}

/// Requires s_pinMutex. Spends one attempt from the given record; the fifth
/// writes the lock in the same Put. An expired lock resets the counter first.
static HandlerResult SpendPinAttemptLocked(PinLoginState state)
{
    if (IsPinLocked(state))
    {
        return PinLockedResult(state);
    }
    if (state.lockedUntilEpoch != 0)
    {
        state.attempts = 0;
        state.lockedUntilEpoch = 0;
    }
    state.present = true;
    ++state.attempts;
    if (state.attempts >= kPinMaxAttempts)
    {
        state.lockedUntilEpoch = NowEpoch() + kPinLockSeconds;
    }
    if (!s_storage->Put(PinStateKey().value(), PinStateRecord(state)))
    {
        return StorageErrorResult("Failed to store entity");
    }
    return state.lockedUntilEpoch != 0 ? PinLockedResult(state)
                                        : InvalidPinResult(kPinMaxAttempts - state.attempts);
}

/// Requires s_pinMutex. Spends one attempt from the stored record.
static HandlerResult SpendPinAttemptLocked()
{
    PinLoginState state;
    if (!TryReadPinStateLocked(state))
    {
        return StorageErrorResult("Failed to store entity");
    }
    return SpendPinAttemptLocked(state);
}

/// One home for the stored password material: the hex-encoded PBKDF2 fields.
static void StampPasswordFields(json& u, const PasswordHash& hash)
{
    u["password_hash"]       = HexEncode(std::string(hash.hash.begin(), hash.hash.end()));
    u["password_salt"]       = HexEncode(std::string(hash.salt.begin(), hash.salt.end()));
    u["password_iterations"] = hash.iterations;
}

/// One home for the stored PIN material: PBKDF2 fields plus the index token.
static void StampPinFields(json& u, const PasswordHash& hash, const std::string& pin)
{
    u["pin_hash"]        = HexEncode(std::string(hash.hash.begin(), hash.hash.end()));
    u["pin_salt"]        = HexEncode(std::string(hash.salt.begin(), hash.salt.end()));
    u["pin_iterations"]  = hash.iterations;
    u["pin_index_token"] = PinIndexToken(pin);
}

/**
 * @brief      Allowlist + type-validate a user create/update body
 *
 * Copies ONLY the UserCreate/UserUpdate contract fields (email,
 * display_name, person_id, role_ids, status) into allowed_out, rejecting
 * type violations and a status outside the UserStatus enum: the generated
 * Dart User.fromJson checked-converts email/display_name as required
 * strings and status as the enum, so persisting anything else would
 * permanently break the admin list parse (the WR-01 lesson, re-applied to
 * the allowlist itself).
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
    if (patch.contains("status"))
    {
        const std::string status = patch.at("status").is_string()
                                       ? patch.at("status").get<std::string>()
                                       : std::string();
        if (status != kUserStatusInvited && status != kUserStatusActive
            && status != kUserStatusDisabled && status != kUserStatusLocked)
        {
            error_out = "status must be one of invited, active, disabled, locked";
            return false;
        }
        allowed_out["status"] = status;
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

// ============================================================================
// Role-assignment authority gate (23.2-05 — A-02/A-03, P-01 scope-aware)
// ============================================================================
//
// Role writing is privilege delegation: users_create/users_update hand a
// principal the stored roles whose permissions flatten into its next token
// (A-02 — ResolveRoleIds copied any stored role with no caller context),
// and roles_create/roles_update mint the stored roles themselves (A-03 —
// ValidatedRolePatch accepted any string array). ONE gate owns the rule
// set for all four writers — no parallel authorization mechanism:
//   target scope  — the target row's tenant must be the caller's; a
//                   cross-tenant target keeps the established NOT_FOUND
//                   envelope (B-G: never FORBIDDEN, never both);
//   role ownership— each assigned role's LIVE record must belong to the
//                   caller's tenant, and a role of another organization
//                   cannot be delegated unless the caller holds the exact
//                   wildcard (an empty organization id is legal ownership
//                   — the writers stamp it from an organization-less
//                   context);
//   scope         — the effective role's scope must be one of the CONTRACT
//                   vocabulary below (absent, malformed or unsupported =
//                   the grant's scope cannot be established -> deny, never
//                   a grant at an assumed scope), and an organization-
//                   scoped grant with an EMPTY organization id is equally
//                   unestablishable -> deny;
//   ceiling       — every permission carried by the assigned/effective
//                   role must be held by the caller as an EXACT
//                   ctx.permissions string, or the caller holds the exact
//                   "*:*" (a users-write-only caller cannot grant
//                   identity:roles:write, and "*:*" itself is never in a
//                   non-wildcard caller's list);
//   provenance    — the caller's authority for each delegated permission
//                   is established from the caller's OWN live role
//                   assignments (live records with their scopes): a live
//                   caller role must carry the permission AND its
//                   established scope must cover the grant's scope.
//                   Provenance that cannot be established denies (a
//                   location-scoped caller cannot mint an organization-
//                   scoped role even with a zero permission delta).
// The exact-string wildcard caller ("*:*" — the seeded administrator) is
// the one exemption from the caller-side rules (ceiling, organization,
// scope establishment, provenance); the tenant rules never exempt anyone.

/// RoleScope values — the CONTRACT's FULL scope vocabulary
/// (identity_openapi.json): "tenant" included; the canonical admin role's
/// own scope is a legal grant scope.
static constexpr const char* kRoleScopeTenant        = "tenant";
static constexpr const char* kRoleScopeOrganization = "organization";
static constexpr const char* kRoleScopeLocation     = "location";

/// Scope coverage ranks: tenant covers organization covers location. An
/// unsupported or absent value establishes nothing.
static constexpr int kScopeRankUnsupported  = -1;
static constexpr int kScopeRankLocation     = 0;
static constexpr int kScopeRankOrganization = 1;
static constexpr int kScopeRankTenant       = 2;

/// The gate's single denial message. One generic message for every rule:
/// the denial reason is not a caller oracle.
static constexpr const char* kAssignmentDeniedMessage = "Insufficient authority for this role assignment";

/**
 * @brief      Rank a scope value by delegation coverage (tenant > organization
 *             > location); anything else establishes nothing
 *
 * @param      scope  Scope value from a stored role record
 * @return     the coverage rank, or kScopeRankUnsupported for an absent,
 *             malformed or unsupported value
 */
static int ScopeRank(const std::string& scope) noexcept
{
    if (scope == kRoleScopeTenant)       { return kScopeRankTenant; }
    if (scope == kRoleScopeOrganization) { return kScopeRankOrganization; }
    if (scope == kRoleScopeLocation)     { return kScopeRankLocation; }
    return kScopeRankUnsupported;
}

/**
 * @brief      json string array -> vector<string> (non-string entries skipped)
 */
static std::vector<std::string> ToStringVector(const json& array) noexcept
{
    std::vector<std::string> out;
    if (!array.is_array())
    {
        return out;
    }
    for (const auto& entry : array)
    {
        if (entry.is_string())
        {
            out.push_back(entry.get<std::string>());
        }
    }
    return out;
}

/**
 * @brief      Union of the permissions carried by an array of role records
 *             (the users writers' resolved roles) — the delegated set the
 *             users writers hand to the assignment gate
 */
static std::vector<std::string> UnionRolePermissions(const json& rolesArray) noexcept
{
    std::vector<std::string> delegated;
    if (!rolesArray.is_array())
    {
        return delegated;
    }
    for (const auto& role : rolesArray)
    {
        if (!role.is_object())
        {
            continue;
        }
        for (const std::string& permission :
             ToStringVector(role.value("permissions", json::array())))
        {
            if (std::find(delegated.begin(), delegated.end(), permission)
                == delegated.end())
            {
                delegated.push_back(permission);
            }
        }
    }
    return delegated;
}

/**
 * @brief      Canonical-admin identity compare AFTER normalization (A-03)
 *
 * KeyBuilder::StripHyphens maps a hyphenated spelling of the canonical id
 * to the same storage key, so the admin-role protection must compare the
 * NORMALIZED forms of both sides — the raw compare let a hyphenated variant
 * through to the same row.
 *
 * @param      requestedId  The id from the request path
 * @return     true when the requested id names the canonical admin role
 */
static bool IsCanonicalAdminRoleId(const std::string& requestedId) noexcept
{
    return KeyBuilder::StripHyphens(requestedId)
        == KeyBuilder::StripHyphens(std::string(kAdminRoleId));
}

/**
 * @brief      The ONE role-assignment authority gate (A-02/A-03, P-01)
 *
 * Evaluates a privilege delegation against the caller's authority. Called
 * by users_create/users_update (role assignment through ResolveRoleIds)
 * and roles_create/roles_update (the POST-PATCH effective role: merged
 * stored + patch, so a scope-only change with no permission delta is
 * still evaluated). Runs BEFORE any storage mutation in every writer — a
 * denial leaves the user record and the email index byte-identical.
 *
 * Two call shapes share this one rule set:
 *   users writers pass the assigned roleIds — each role's LIVE stored
 *   record (tenant, organization, scope, permissions) is loaded and
 *   evaluated per role (the LIVE record is where scope is established; a
 *   flattened permission string carries no scope provenance);
 *   roles writers pass an EMPTY roleIds vector with the POST-PATCH
 *   effective role's fields (grantedPermissions, effectiveRoleScope,
 *   effectiveRoleOrganizationId) — the record does not exist yet
 *   (create) or differs from the stored row (update), so the caller
 *   supplies the merged shape.
 *
 * The seeded wildcard administrator (exact "*:*" in ctx.permissions) is
 * exempt from the caller-side rules; the tenant rules apply to everyone.
 *
 * @param      ctx                            Caller request context
 * @param      targetTenantId                  Tenant of the target row (users: the user being patched; roles: the role row; create paths: the ctx-stamped tenant)
 * @param      roleIds                         users writers: the assigned role ids; roles writers: empty
 * @param      grantedPermissions              roles writers: the POST-PATCH effective role's permissions; users writers: the resolved union (the live records stay authoritative)
 * @param      effectiveRoleScope              roles writers: the POST-PATCH effective role's scope; users writers: empty (per-role scopes come from the live records)
 * @param      effectiveRoleOrganizationId    roles writers: the POST-PATCH effective role's organization; users writers: empty
 *
 * @return     nullopt when the delegation is allowed; otherwise the denial
 *             result to return verbatim (NOT_FOUND for a cross-tenant
 *             target — the established contract class; the generic
 *             FORBIDDEN envelope for every authority denial)
 */
static std::optional<HandlerResult> CheckRoleAssignmentAuthority(const RequestContext& ctx,
                                                                 const std::string& targetTenantId,
                                                                 const std::vector<std::string>& roleIds,
                                                                 const std::vector<std::string>& grantedPermissions,
                                                                 const std::string& effectiveRoleScope,
                                                                 const std::string& effectiveRoleOrganizationId)
{
    // (1) Target scope: a cross-tenant target keeps the established
    // NOT_FOUND envelope — the contract every tenant-checked path already
    // answers (B-G: pick NOT_FOUND, never FORBIDDEN, never both).
    if (targetTenantId != ctx.tenantId)
    {
        return NotFoundResult("Entity not found");
    }

    const bool wildcardCaller = HasPermission(ctx, kAdminWildcardPermission);

    // (2) The grants being evaluated.
    struct Grant
    {
        std::string              scope;
        std::string              organizationId;
        std::vector<std::string> permissions;
    };
    std::vector<Grant> grants;
    if (!roleIds.empty())
    {
        for (const std::string& roleId : roleIds)
        {
            auto key = KeyBuilder::Build("identity", "roles", roleId);
            std::string stored;
            if (!key.has_value() || !s_storage->Get(key.value(), stored))
            {
                // An unresolvable role bind is denied (unknown ids are
                // rejected upstream; this is the belt).
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
            json record;
            try
            {
                record = json::parse(stored);
            }
            catch (const json::exception&)
            {
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
            // Role ownership — tenant: a foreign-tenant role bind is denied
            // for every caller (the users_create stamp-without-compare
            // defect).
            if (record.value("tenant_id", std::string()) != ctx.tenantId)
            {
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
            // Role ownership — organization: a role of another organization
            // cannot be delegated unless the caller holds the exact
            // wildcard. An empty organization id is legal ownership.
            const std::string recordOrg =
                record.value("organization_id", std::string());
            if (!wildcardCaller && !recordOrg.empty()
                && recordOrg != ctx.organizationId)
            {
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
            grants.push_back(Grant{record.value("scope", std::string()),
                                   recordOrg,
                                   ToStringVector(record.value("permissions", json::array()))});
        }
    }
    else
    {
        // roles writers: organization ownership applies to the effective
        // role exactly as it does to an assigned record.
        if (!wildcardCaller && !effectiveRoleOrganizationId.empty()
            && effectiveRoleOrganizationId != ctx.organizationId)
        {
            return ForbiddenResult(kAssignmentDeniedMessage);
        }
        grants.push_back(Grant{effectiveRoleScope, effectiveRoleOrganizationId,
                               grantedPermissions});
    }

    // The seeded wildcard administrator is the established authority for
    // everything — the caller-side rules below do not apply.
    if (wildcardCaller)
    {
        return std::nullopt;
    }

    // (3) Scope establishment (B-G): the grant's scope must be one of the
    // CONTRACT vocabulary; absent, malformed or unsupported is
    // unestablishable -> deny. An organization-scoped grant with an EMPTY
    // organization id is equally unestablishable.
    for (const Grant& grant : grants)
    {
        if (grant.scope != kRoleScopeTenant
            && grant.scope != kRoleScopeOrganization
            && grant.scope != kRoleScopeLocation)
        {
            return ForbiddenResult(kAssignmentDeniedMessage);
        }
        if (grant.scope == kRoleScopeOrganization && grant.organizationId.empty())
        {
            return ForbiddenResult(kAssignmentDeniedMessage);
        }
    }

    // (4) Delegation ceiling: every permission carried by the grant must be
    // held by the caller as an EXACT flattened string — through the ONE
    // public grant test (wildcard callers already returned at step 2, so
    // HasPermission here is exact-match-or-nothing).
    for (const Grant& grant : grants)
    {
        for (const std::string& permission : grant.permissions)
        {
            if (!HasPermission(ctx, permission))
            {
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
        }
    }

    // (5) Caller-side provenance (B-G): resolve the caller's OWN live role
    // assignments — a live caller role carrying the permission whose
    // established scope covers the grant's scope. Unestablishable -> deny.
    auto callerKey = KeyBuilder::Build("identity", "users", ctx.userId);
    std::string callerStored;
    if (ctx.userId.empty() || !callerKey.has_value()
        || !s_storage->Get(callerKey.value(), callerStored))
    {
        return ForbiddenResult(kAssignmentDeniedMessage);
    }
    json callerUser;
    try
    {
        callerUser = json::parse(callerStored);
    }
    catch (const json::exception&)
    {
        return ForbiddenResult(kAssignmentDeniedMessage);
    }
    const auto callerRoleIds = CollectRoleIds(callerUser);
    // The caller's live authority: (scope rank, permissions) per live role
    // record. A missing role record contributes nothing; a corrupt one
    // fails closed.
    std::vector<std::pair<int, std::vector<std::string>>> callerAuthority;
    for (const std::string& roleId : callerRoleIds)
    {
        auto key = KeyBuilder::Build("identity", "roles", roleId);
        std::string stored;
        if (!key.has_value() || !s_storage->Get(key.value(), stored))
        {
            continue;
        }
        json record;
        try
        {
            record = json::parse(stored);
        }
        catch (const json::exception&)
        {
            return ForbiddenResult(kAssignmentDeniedMessage);
        }
        callerAuthority.emplace_back(
            ScopeRank(record.value("scope", std::string())),
            ToStringVector(record.value("permissions", json::array())));
    }

    for (const Grant& grant : grants)
    {
        const int grantRank = ScopeRank(grant.scope);
        for (const std::string& permission : grant.permissions)
        {
            bool established = false;
            for (const auto& authority : callerAuthority)
            {
                if (authority.first >= grantRank
                    && std::find(authority.second.begin(), authority.second.end(),
                                 permission) != authority.second.end())
                {
                    established = true;
                    break;
                }
            }
            if (!established)
            {
                return ForbiddenResult(kAssignmentDeniedMessage);
            }
        }
    }
    return std::nullopt;
}

static std::string LegacyRoleId(const std::string& name); // defined below (Deterministic legacy role id)

/**
 * @brief      Backfill the Role contract's required keys on user["roles"] in place
 *
 * For each element of user["roles"] (when it is an array), missing keys are
 * backfilled with deterministic values: id reuses the shared admin-role id
 * constant when name=="admin" (else the name-derived LegacyRoleId — G1-03:
 * never a per-read uuid mint, which gave the same stored record a new id on
 * every read), tenant_id and organization_id default to "default",
 * created_at/updated_at to the epoch constant, scope to "tenant". Existing
 * name/permissions pass through untouched so the embedded display shape is
 * stable across reads. Users without a roles array (or with non-object
 * entries) are left as-is.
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
            // G1-03: deterministic, name-derived id — the sibling path's own
            // LegacyRoleId remedy. A non-string or absent name reads as empty
            // (a throwing value() would escape this noexcept helper) and
            // derives the empty-name id; GenerateUserUuid is never called on
            // this read path.
            const std::string roleName = (role.contains("name") && role.at("name").is_string())
                                             ? role.at("name").get<std::string>()
                                             : std::string();
            role["id"] = roleName == kAdminRoleName ? std::string(kAdminRoleId)
                                                    : LegacyRoleId(roleName);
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
static RoleNameIndex LoadRoleNameIndex(const std::string& tenantId)
{
    RoleNameIndex index;
    const auto rows = s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    for (const auto& [k, v] : rows)
    {
        try
        {
            json record = json::parse(v);
            if (!record.is_object() || !record.contains("name") ||
                !record.at("name").is_string() || RowTenantId(record) != tenantId)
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
                            RowTenantId(parsed) == RowTenantId(user) && parsed.at("name").is_string() &&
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
 * refresh), the single writer of the identity/refresh_tokens/ records (D-02).
 *
 * @param      userId    User the credential belongs to (record key + sub claim)
 * @param      tenantId  Tenant claim (from the current user document)
 * @param      orgId     Organization claim (from the current user document)
 * @param      sessionId Session discriminator carried as the sid claim and stored in the record
 * @param      tokenOut  Output — the minted refresh credential (empty on failure)
 * @param      recordOut Output — the built session record (valid only on success)
 *
 * @return     nullopt on success; the typed failure result on failure
 */
static std::optional<HandlerResult> IssueRefreshToken(const std::string& userId,
                                                      const std::string& tenantId,
                                                      const std::string& orgId,
                                                      const std::string& sessionId,
                                                      std::string& tokenOut,
                                                      json& recordOut)
{
    tokenOut = CreateRefreshToken(s_jwtSecret, userId, tenantId, orgId, kRefreshTokenExpirySeconds, sessionId);
    if (tokenOut.empty())
    {
        return TokenMintFailedResult();
    }

    recordOut["session_id"]     = sessionId;
    recordOut["refresh_digest"] = Sha256Hex(tokenOut);
    recordOut["updated_at"]     = GetCurrentTimestamp();
    return std::nullopt;
}

// ============================================================================
// Auth Handlers
// ============================================================================

// 23.2-04 (A-05): the stale-embed flatten (FlattenRolePermissions) is
// RETIRED from authorization use. The mint paths resolve permissions through
// the ONE live-resolution owner in auth_utils (ResolveLivePermissions),
// which reads the LIVE identity/roles records — the user-doc embeds are
// display data only. Coverage intent is preserved: first-seen deduplicated
// merging of role permissions now lives in LivePermissionsFromRoleIds
// (auth_utils.cpp).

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

enum class SessionMintStatus { Ok, CommitDenied, MintFailed, StorageError };

struct SessionMintResult
{
    SessionMintStatus status;
    std::string       body;
};

/// The one mint path shared by the password and PIN sign-ins: live-role
/// permissions, the access + rotating refresh pair, and the serialized
/// session commit (D-02, latest-login-wins).
static SessionMintResult MintSession(const std::string& userId, const json& user)
{
    const std::string sessionId = GenerateSessionId();
    if (sessionId.empty())
    {
        return {SessionMintStatus::MintFailed, {}};
    }
    const std::string tenantId = user.value("tenant_id", "");
    const std::string orgId    = user.value("organization_id", "");
    std::vector<std::string> permissions = ResolveLivePermissions(user, *s_storage);
    std::string tok = CreateJwtToken(s_jwtSecret, userId, tenantId, orgId, kTokenExpirySeconds, permissions, sessionId);
    if (tok.empty())
    {
        return {SessionMintStatus::MintFailed, {}};
    }
    std::string refreshTok;
    json sessionRecord;
    if (IssueRefreshToken(userId, tenantId, orgId, sessionId, refreshTok, sessionRecord))
    {
        return {SessionMintStatus::MintFailed, {}};
    }
    const SessionMutationResult committed = s_sessionStore->ReplaceSession(userId, sessionRecord);
    if (committed == SessionMutationResult::NoMatch)
    {
        return {SessionMintStatus::CommitDenied, {}};
    }
    if (committed == SessionMutationResult::StorageError)
    {
        return {SessionMintStatus::StorageError, {}};
    }
    json u = user;
    StripPasswordFields(u);
    NormalizeEmbeddedRoles(u);
    json r; r["access_token"]=tok; r["refresh_token"]=refreshTok; r["token_type"]="Bearer"; r["expires_in"]=kTokenExpirySeconds; r["user"]=u; r["permissions"]=permissions;
    return {SessionMintStatus::Ok, r.dump()};
}

static HandlerResult
auth_login(const RequestContext& /*ctx*/, const std::string& /*m*/, const std::string& /*p*/, const std::string& body)
{
    try {
        json req = json::parse(body);
        if (!req.contains("email") || !req.contains("password"))
            return InvalidRequestResult("Email and password are required");
        std::string email = req["email"].get<std::string>();
        std::string pass  = req["password"].get<std::string>();

        std::string userId;
        // A-20: login resolves through the SAME normalized identity the
        // index writes use — EmailIndexKey (one home for the rule). The
        // verbatim concatenation missed the hyphen-stripped index row for
        // any email containing a hyphen.
        auto loginEmailKey = EmailIndexKey(email);
        std::string userStr;
        bool accountFound = false;
        // P-03 (G1-02): a read failure is never absence — TryGet separates a
        // storage fault from a missing account, exactly like the refresh
        // path. Only NotFound falls through to the equal-work dummy branch;
        // an Error answers STORAGE_ERROR instead of masquerading as bad
        // credentials (and skipping the KDF work).
        if (loginEmailKey.has_value()) {
            const ReadResult indexProbe = s_storage->TryGet(loginEmailKey.value(), userId);
            if (indexProbe == ReadResult::Error) {
                return StorageErrorResult("Failed to store entity");
            }
            if (indexProbe == ReadResult::Found) {
                auto ukr = KeyBuilder::Build("identity", "users", userId);
                if (ukr.has_value()) {
                    const ReadResult userProbe = s_storage->TryGet(ukr.value(), userStr);
                    if (userProbe == ReadResult::Error) {
                        return StorageErrorResult("Failed to store entity");
                    }
                    accountFound = (userProbe == ReadResult::Found);
                }
            }
        }

        // A-19/WR-11/IN-05 (equal-work discipline): BOTH branches flow
        // through ONE PBKDF2 path. A missing account verifies against the
        // fixed dummy hash — a non-credential literal that exists so the
        // KDF work matches the wrong-password branch — and the dummy
        // result is discarded (the work is the point, never the outcome).
        // The byte-identical INVALID_CREDENTIALS envelope answers both, so
        // neither the response body nor the work performed reveals whether
        // the account exists.
        json u = accountFound ? json::parse(userStr) : json::object();
        const bool passwordOk = VerifyPassword(
            pass, accountFound ? BuildStoredHash(u) : DummyVerificationHash());
        if (!accountFound || !passwordOk)
            return InvalidCredentialsResult();

        // A-04 (disabled half): only an active account may sign in. The gate
        // sits AFTER the PBKDF2 work and answers with the byte-identical
        // INVALID_CREDENTIALS envelope — no account-status oracle in the
        // body and no timing split (the equal-work discipline). The same
        // precondition is revalidated inside the serialized commit (P-11).
        if (u.value("status", std::string()) != kUserStatusActive)
            return InvalidCredentialsResult();

        const SessionMintResult minted = MintSession(userId, u);
        switch (minted.status)
        {
        case SessionMintStatus::Ok:
            return HandlerResult::Ok(minted.body);
        case SessionMintStatus::CommitDenied:
            return InvalidCredentialsResult();
        case SessionMintStatus::MintFailed:
            return TokenMintFailedResult();
        case SessionMintStatus::StorageError:
            return StorageErrorResult("Failed to store entity");
        }
        return TokenMintFailedResult();
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
}

/**
 * @brief      PIN sign-in (issue 101): one server-owned attempt limit
 *
 * Five wrong PINs stop PIN sign-in for the whole site for kPinLockSeconds;
 * the counter and the lock live in ONE record under s_pinMutex, so a reload
 * or a second device changes nothing. A malformed PIN spends nothing. Every
 * denial — wrong PIN, unknown PIN, disabled account, a vanished account at
 * the serialized commit — answers the byte-identical INVALID_PIN envelope
 * with the remaining attempts, and the fifth answers PIN_LOCKED with the
 * lock's end. A correct PIN clears the counter before the mint; a commit
 * the session store refuses puts it back and spends, a failed mint leaves
 * it cleared. One hold of the mutex spans that decision, the mint and the
 * spend, so competing PIN requests decide in turn. Email and password
 * sign-in is untouched.
 */
static HandlerResult
auth_pin_login(const RequestContext& /*ctx*/, const std::string& /*m*/, const std::string& /*p*/, const std::string& body)
{
    try
    {
        const json req = json::parse(body);
        if (!req.is_object() || !req.contains("pin") || !req.at("pin").is_string())
            return InvalidRequestResult("PIN is required");
        const std::string pin = req.at("pin").get<std::string>();
        if (!IsValidPin(pin))
            return InvalidRequestResult("PIN must be 4 digits");

        // A locked site answers before any PIN work: no index read, no
        // KDF, nothing spent.
        {
            std::lock_guard<std::mutex> pinLock(s_pinMutex);
            PinLoginState state;
            if (!TryReadPinStateLocked(state))
                return StorageErrorResult("Failed to store entity");
            if (IsPinLocked(state))
                return PinLockedResult(state);
        }

        auto indexKey = PinIndexKey(pin);
        if (!indexKey.has_value())
            return StorageErrorResult("Failed to store entity");
        std::string ownerId;
        const ReadResult indexProbe = s_storage->TryGet(indexKey.value(), ownerId);
        if (indexProbe == ReadResult::Error)
            return StorageErrorResult("Failed to store entity");

        bool accountFound = false;
        json user;
        if (indexProbe == ReadResult::Found)
        {
            auto userKey = KeyBuilder::Build("identity", "users", ownerId);
            if (!userKey.has_value())
                return StorageErrorResult("Failed to store entity");
            std::string userStr;
            const ReadResult userProbe = s_storage->TryGet(userKey.value(), userStr);
            if (userProbe == ReadResult::Error)
                return StorageErrorResult("Failed to store entity");
            accountFound = (userProbe == ReadResult::Found);
            if (accountFound)
            {
                // A corrupt row answers like a wrong PIN and spends an
                // attempt (A-17 deny path, uniform with every other denial).
                user = json::parse(userStr, nullptr, false);
                accountFound = user.is_object();
            }
        }

        // Equal work for an absent PIN and a wrong one (A-19).
        const bool pinOk = VerifyPassword(pin, accountFound ? BuildStoredPinHash(user) : DummyVerificationHash());
        // A status that is not a string is a denial, never a 400 that skips the count.
        const json status = accountFound ? user.value("status", json()) : json();
        if (!accountFound || !pinOk || !status.is_string() || status.get<std::string>() != kUserStatusActive)
        {
            std::lock_guard<std::mutex> pinLock(s_pinMutex);
            return SpendPinAttemptLocked();
        }

        // One hold from the decision through the mint: no other PIN request
        // lands between the clear and a refused commit's spend.
        std::lock_guard<std::mutex> pinLock(s_pinMutex);
        PinLoginState state;
        if (!TryReadPinStateLocked(state))
            return StorageErrorResult("Failed to store entity");
        if (IsPinLocked(state))
            return PinLockedResult(state);
        // The row was verified outside the mutex. A rotation or a removal
        // commits its index change under this same mutex, so a PIN that no
        // longer maps to this user is a wrong PIN.
        std::string ownerNow;
        const ReadResult ownerProbe = s_storage->TryGet(indexKey.value(), ownerNow);
        if (ownerProbe == ReadResult::Error)
            return StorageErrorResult("Failed to store entity");
        if (ownerProbe != ReadResult::Found || ownerNow != ownerId)
            return SpendPinAttemptLocked();
        // The counter dies before the mint, so a failed clear refuses
        // without a session.
        if (state.present && !s_storage->Delete(PinStateKey().value()))
            return StorageErrorResult("Failed to store entity");

        const SessionMintResult minted = MintSession(ownerId, user);
        switch (minted.status)
        {
        case SessionMintStatus::Ok:
            return HandlerResult::Ok(minted.body);
        case SessionMintStatus::CommitDenied:
            // The account vanished or was disabled between the check and
            // the serialized commit — indistinguishable from a wrong PIN,
            // and it counts together with the failures before the clear.
            return SpendPinAttemptLocked(state);
        case SessionMintStatus::MintFailed:
            return TokenMintFailedResult();
        case SessionMintStatus::StorageError:
            return StorageErrorResult("Failed to store entity");
        }
        return TokenMintFailedResult();
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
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
static HandlerResult auth_logout(const RequestContext& ctx, const std::string&, const std::string&, const std::string&)
{
    if (ctx.userId.empty())
        return UnauthorizedResult("No authenticated user");

    switch (s_sessionStore->RevokeIfSessionMatches(ctx.userId, ctx.sessionId))
    {
        case SessionMutationResult::Success:
            // Idempotent: covers the genuinely-absent record too.
            return HandlerResult::NoContent();
        case SessionMutationResult::NoMatch:
            // Superseded (or sid-less pre-upgrade token): reveal nothing,
            // touch nothing — the successor's session survives.
            return HandlerResult::NoContent();
        case SessionMutationResult::StorageError:
        default:
            return StorageErrorResult("Failed to delete entity");
    }
}

static HandlerResult
auth_getCurrentUser(const RequestContext& ctx, const std::string&, const std::string&, const std::string&)
{
    if (ctx.userId.empty())
        return UnauthorizedResult("No authenticated user");
    auto ukr = KeyBuilder::Build("identity", "users", ctx.userId);
    if (!ukr.has_value())
        return NotFoundResult("Invalid user ID");
    std::string userStr;
    if (!s_storage->Get(ukr.value(), userStr))
        return NotFoundResult("User not found");
    // A-17 (handler half): a corrupt stored record answers the existing
    // error envelope — the parse is contained here, and the dispatch
    // boundary is the belt.
    json u;
    try
    {
        u = json::parse(userStr);
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
    }
    StripPasswordFields(u);
    NormalizeEmbeddedRoles(u);
    return HandlerResult::Ok(u.dump());
}

static HandlerResult
auth_refreshToken(const RequestContext&, const std::string&, const std::string&, const std::string& body)
{
    // All post-validation denials share ONE envelope — absent, superseded,
    // legacy-record and disabled-account refreshes are indistinguishable (no
    // state oracle).
    try {
        json req = json::parse(body);
        // D-03: the wire field is refresh_token; the legacy token field no
        // longer exists on this handler.
        if (!req.contains("refresh_token") || !req["refresh_token"].is_string() || req["refresh_token"].get<std::string>().empty())
            return InvalidRequestResult("Refresh token is required");
        std::string presented = req["refresh_token"].get<std::string>();

        // D-04: STRICT validation — zero leeway; the stored latest-wins record
        // is the single validity notion.
        RequestContext ctx;
        if (!ValidateJwtToken(presented, s_jwtSecret, ctx, 0))
            return InvalidTokenResult("Token is invalid or expired");

        // A-07/IN-06: only a refresh-typed credential may rotate — an access
        // token is a capability for API calls, never a refresh credential.
        if (ctx.tokenType != kTokenTypeRefresh)
            return InvalidTokenResult("Token is invalid or expired");

        // A-04 (disabled half): the account must be active BEFORE any
        // mutation — a denied refresh consumes nothing. An unreadable user
        // row is a STORAGE_ERROR (a read failure is never absence, P-03); a
        // missing, corrupt or non-active account is the shared denial
        // envelope above.
        auto ukr = KeyBuilder::Build("identity", "users", ctx.userId);
        if (!ukr.has_value())
            return InvalidRefreshTokenResult();
        std::string userStr;
        const ReadResult userProbe = s_storage->TryGet(ukr.value(), userStr);
        if (userProbe == ReadResult::Error)
            return StorageErrorResult("Failed to store entity");
        if (userProbe == ReadResult::NotFound)
            return InvalidRefreshTokenResult();
        json u;
        try { u = json::parse(userStr); }
        catch (const json::exception&)
        {
            return InvalidRefreshTokenResult();
        }
        if (u.value("status", std::string()) != kUserStatusActive)
            return InvalidRefreshTokenResult();

        // The stored record's session_id — rotation PRESERVES the session (a
        // device refreshing must not evict itself, D-15). A record without a
        // session_id (pre-upgrade plaintext shape) is rejected on read: the
        // credential is revoked and the client must re-login once (A-08/A-15).
        auto rrKey = KeyBuilder::Build("identity", "refresh_tokens", ctx.userId);
        if (!rrKey.has_value())
            return InvalidRefreshTokenResult();
        std::string recordStr;
        const ReadResult recordProbe = s_storage->TryGet(rrKey.value(), recordStr);
        if (recordProbe == ReadResult::Error)
            return StorageErrorResult("Failed to store entity");
        if (recordProbe == ReadResult::NotFound)
            return InvalidRefreshTokenResult();
        json record;
        try { record = json::parse(recordStr); }
        catch (const json::exception&)
        {
            return InvalidRefreshTokenResult();
        }
        const std::string sessionId = record.value("session_id", std::string());
        if (sessionId.empty())
            return InvalidRefreshTokenResult();

        // A-05: re-resolve the user's CURRENT roles from the LIVE role
        // records through the ONE live-resolution owner — never carry the
        // old credential's perms claim and never the user doc's embedded
        // snapshots, so a revoked role dies at the next refresh (and, with
        // the middleware's per-request re-resolution, at the next
        // authenticated request).
        std::vector<std::string> permissions = ResolveLivePermissions(u, *s_storage);

        // P-04 mint-before-commit: ONE complete candidate pair (preserved sid,
        // fresh jti) is minted BEFORE the serialized mutation, and only
        // RotateIfDigestMatches can install the candidate's digest — so the
        // persisted digest always matches the credential this response
        // returns, and every failure leaves the previous digest intact.
        std::string nw = CreateJwtToken(s_jwtSecret, ctx.userId, u.value("tenant_id", ctx.tenantId), u.value("organization_id", ctx.organizationId), kTokenExpirySeconds, permissions, sessionId);
        if (nw.empty())
            return TokenMintFailedResult();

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
            return InvalidRefreshTokenResult();
        }
        if (rotation == SessionMutationResult::StorageError)
        {
            // The previous digest is intact — the client can retry with the
            // same refresh credential (the P-04 no-strand contract).
            return StorageErrorResult("Failed to store entity");
        }

        StripPasswordFields(u);
        NormalizeEmbeddedRoles(u);
        json r; r["access_token"]=nw; r["refresh_token"]=candidateRefresh; r["token_type"]="Bearer"; r["expires_in"]=kTokenExpirySeconds; r["user"]=u; r["permissions"]=permissions;
        return HandlerResult::Ok(r.dump());
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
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

using IdentityPuts = std::vector<std::pair<std::string, std::string>>;
static std::mutex s_roleMutationMutex;
static bool AppendPosDefaults(IdentityPuts& puts, const std::string& tenant, const std::string& pendingName);

/**
 * @brief      Create a user with contract-required defaults
 *
 * Injects the fields the generic CRUD handler cannot: status defaults to
 * active when the body omits it (required by the User response schema),
 * display_name falls back to email. Tenant/organization come from the
 * request context.
 *
 * The route is write-gated, and the body passes an allowlist + type
 * validation before anything is stored: exactly the UserCreate contract
 * fields survive, so credential material and tenancy are server-owned
 * and cannot be pre-set by a caller. role_ids resolve through the roles
 * store into the embedded roles array (unknown ids rejected) — the
 * contract stores roles, never raw ids.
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
static HandlerResult users_create(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& /*urlPath*/,
                                  const std::string& body)
{
    if (!HasPermission(ctx, kPermUsersWrite))
    {
        return ForbiddenResult("Missing identity:users:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    try
    {
        json requestData = json::parse(body);
        if (!requestData.is_object())
        {
            return InvalidRequestResult("Request body must be a JSON object");
        }
        if (!requestData.contains("email"))
        {
            return InvalidRequestResult("Email is required");
        }
        // Allowlist + type validation: exactly the UserCreate contract
        // (email, display_name, person_id, role_ids, status). Everything
        // else — roles, credential material, tenancy — is server-owned
        // and silently dropped.
        json allowed;
        std::string validationError;
        if (!ValidatedUserPatch(requestData, allowed, validationError))
        {
            return InvalidRequestResult(validationError);
        }
        if (!allowed.contains("email"))
        {
            return InvalidRequestResult("Email is required");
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
                return InvalidRequestResult(validationError);
            }
            // 23.2-05: role assignment is privilege delegation — the ONE
            // assignment gate (target scope, role ownership, scope
            // establishment, ceiling, caller provenance) runs before any
            // write, so a denial leaves nothing behind. The create path
            // stamps the target tenant from the caller's context.
            if (auto assignmentDenial = CheckRoleAssignmentAuthority(ctx,
                                                                     ctx.tenantId,
                                                                     ToStringVector(allowed.at("role_ids")),
                                                                     UnionRolePermissions(roles),
                                                                     std::string(),
                                                                     std::string()))
            {
                return *assignmentDenial;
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
        user["status"] = allowed.value("status", std::string(kUserStatusActive));
        user["roles"] = roles;
        user["created_at"] = GetCurrentTimestamp();
        user["updated_at"] = user["created_at"];

        auto keyResult = KeyBuilder::Build("identity", "users", id);
        if (!keyResult.has_value())
        {
            return InvalidKeyBuildFailedResult("Failed to build storage key");
        }
        auto emailKey = EmailIndexKey(email);
        if (!emailKey.has_value())
        {
            return InvalidKeyBuildFailedResult("Failed to build email index key");
        }
        // Uniqueness: the login index IS the email uniqueness constraint.
        std::string existingId;
        if (s_storage->Get(emailKey.value(), existingId))
        {
            return EmailInUseResult("A user with this email already exists");
        }
        IdentityPuts puts = {{keyResult.value(), user.dump()}, {emailKey.value(), id}};
        if (!AppendPosDefaults(puts, ctx.tenantId, {}) || !s_storage->WriteBatch(puts, {}))
        {
            return StorageErrorResult("Failed to store entity");
        }
        // Uniform wire contract: no password material (none exists on a
        // created user — password-set is a separate flow), normalized roles.
        json wire = user;
        StripPasswordFields(wire);
        NormalizeEmbeddedRoles(wire);
        return HandlerResult::Created(wire.dump());
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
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

static constexpr unsigned int kListDefaultLimit = 50;
// The contract's maximum for ?limit on every list route.
static constexpr unsigned int kListMaxLimit     = 250;

/// Parsed ?limit=&cursor= query of a paginated list route.
struct ListPageQuery
{
    unsigned int limit  = kListDefaultLimit;
    std::string  cursor;
};

/**
 * @brief      Parse the limit/cursor query parameters of a list route
 *
 * A non-numeric or non-positive limit keeps the default; a numeric one
 * caps at the max limit. cursor is the opaque continuation token — the
 * next_cursor of a previous page.
 */
static ListPageQuery ParseListPageQuery(const std::string& queryString)
{
    ListPageQuery page;
    const size_t limitPos = queryString.find("limit=");
    if (limitPos != std::string::npos)
    {
        const size_t valuePos = limitPos + 6; // strlen("limit=")
        const size_t endPos   = queryString.find('&', valuePos);
        const std::string value = queryString.substr(
            valuePos, endPos == std::string::npos ? std::string::npos : endPos - valuePos);
        try
        {
            const long parsed = std::stol(value);
            if (parsed > 0)
            {
                page.limit = static_cast<unsigned int>(std::min<long>(parsed, kListMaxLimit));
            }
        }
        catch (const std::exception&)
        {
            // Non-numeric limit — keep the default.
        }
    }

    // Opaque continuation token: the id of the last row served on the
    // previous page. Records at or before it were already delivered.
    const size_t cursorPos = queryString.find("cursor=");
    if (cursorPos != std::string::npos)
    {
        const size_t valuePos = cursorPos + 7; // strlen("cursor=")
        const size_t endPos   = queryString.find('&', valuePos);
        page.cursor = queryString.substr(
            valuePos, endPos == std::string::npos ? std::string::npos : endPos - valuePos);
    }
    return page;
}

/**
 * @brief      Trim rows to one page and wrap them in the pagination envelope
 *
 * Emits {"data": rows, "pagination": {limit, has_more[, next_cursor]}} —
 * next_cursor only when there is a next page.
 */
static std::string MakeListPageResponse(json& rows, unsigned int limit)
{
    const bool hasMore = rows.size() > static_cast<size_t>(limit);
    if (hasMore)
    {
        rows.erase(rows.begin() + static_cast<long>(limit), rows.end());
    }

    json response;
    response["data"] = rows;
    json pagination;
    pagination["limit"] = limit;
    pagination["has_more"] = hasMore;
    if (hasMore && !rows.empty())
    {
        // Next page starts strictly after the last id on this page. Only
        // emitted when there is a next page — absent means "end of list".
        const std::string nextCursor = rows.back().value("id", std::string());
        if (!nextCursor.empty())
        {
            pagination["next_cursor"] = nextCursor;
        }
    }
    response["pagination"] = pagination;
    return response.dump();
}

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
static HandlerResult users_list(const RequestContext& ctx,
                                const std::string& /*method*/,
                                const std::string& /*urlPath*/,
                                const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermUsersRead))
    {
        return ForbiddenResult("Missing identity:users:read permission");
    }
    const ListPageQuery page = ParseListPageQuery(ctx.queryString);

    auto scanResult = s_storage->Scan(KeyBuilder::MakePrefix("identity", "users"));

    // One roles scan per request, not one per legacy-role user row.
    const RoleNameIndex roleNames = LoadRoleNameIndex(ctx.tenantId);

    json result = json::array();
    for (const auto& [k, v] : scanResult)
    {
        json item;
        try
        {
            item = json::parse(v);
            // Backfill multi-tenant fields for records created before tenant
            // stamping was added to create handlers (same as the generated stub).
            if (!item.contains("tenant_id"))       { item["tenant_id"] = "default"; }
            if (!item.contains("organization_id")) { item["organization_id"] = "default"; }
            // Tenant isolation (WR-03, un-deferred for the identity routes per
            // review): the list serves ONLY the caller's tenant — the same
            // missing-tenant-counts-as-default rule as the parent-domain list
            // handlers (restaurant_pos_handlers.cpp precedent). The
            // RowTenantId read stays INSIDE this per-record try (G1-05): it
            // throws on a type-violating tenant_id, and one bad row is
            // skipped per the documented contract instead of aborting the
            // whole list.
            if (RowTenantId(item) != ctx.tenantId)
            {
                continue;
            }
        }
        catch (const json::exception&)
        {
            continue; // skip malformed records rather than fail the whole list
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
        if (!page.cursor.empty() && recordId <= page.cursor)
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

    return HandlerResult::Ok(MakeListPageResponse(result, page.limit));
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

static HandlerResult users_get(const RequestContext& ctx,
                               const std::string& /*method*/,
                               const std::string& urlPath,
                               const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermUsersRead))
    {
        return ForbiddenResult("Missing identity:users:read permission");
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    std::string value;
    if (!s_storage->Get(keyResult.value(), value))
    {
        return NotFoundResult("Entity not found");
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
            return NotFoundResult("Entity not found");
        }
        StripPasswordFields(item);
        NormalizeEmbeddedRoles(item);
        return HandlerResult::Ok(item.dump());
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
    }
}

static HandlerResult users_update(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& urlPath,
                                  const std::string& body)
{
    if (!HasPermission(ctx, kPermUsersWrite))
    {
        return ForbiddenResult("Missing identity:users:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    std::lock_guard<std::mutex> pinLock(s_pinMutex);
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    const std::string key = keyResult.value();
    std::string existing;
    if (!s_storage->Get(key, existing))
    {
        return NotFoundResult("Entity not found");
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
            return NotFoundResult("Entity not found");
        }

        // Allowlist + type validation: exactly the UserUpdate contract
        // (email, display_name, person_id, role_ids, status). Everything
        // else — id, tenancy, roles, role, credential material,
        // timestamps — is server-owned and unpatchable here.
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedUserPatch(patch, allowed, validationError))
        {
            return InvalidRequestResult(validationError);
        }

        // A caller cannot deactivate their own account: a status other
        // than active may not sign in or refresh, so the refusal answers
        // CONFLICT like the canonical admin role guard, writing nothing.
        if (allowed.contains("status") && id == ctx.userId
            && allowed.at("status").get<std::string>() != kUserStatusActive)
        {
            return ConflictResult("You cannot deactivate your own account");
        }

        // role_ids resolve through the roles store; the stored contract
        // embeds resolved roles, never ids.
        if (allowed.contains("role_ids"))
        {
            json roles;
            if (!ResolveRoleIds(allowed.at("role_ids"), roles, validationError))
            {
                return InvalidRequestResult(validationError);
            }
            // 23.2-05: the ONE assignment gate before any mutation — a
            // denial leaves the user record and the email index
            // byte-identical. A cross-tenant target keeps the NOT_FOUND
            // envelope the path already answers (checked above; the gate
            // enforces the same rule uniformly).
            if (auto assignmentDenial = CheckRoleAssignmentAuthority(ctx,
                                                                     RowTenantId(updated),
                                                                     ToStringVector(allowed.at("role_ids")),
                                                                     UnionRolePermissions(roles),
                                                                     std::string(),
                                                                     std::string()))
            {
                return *assignmentDenial;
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
                    return InvalidKeyBuildFailedResult("Failed to build email index key");
                }
                emailMoves = true;
                std::string owner;
                if (s_storage->Get(newIndexKey.value(), owner) && owner != id)
                {
                    return EmailInUseResult("A user with this email already exists");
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
            return StorageErrorResult("Failed to update entity");
        }

        // Wire copy only — the stored record keeps its password material.
        // (Tenancy keys are guaranteed present: backfilled above, before
        // the tenant check — no re-backfill needed here.)
        json wire = updated;
        StripPasswordFields(wire);
        NormalizeEmbeddedRoles(wire);
        return HandlerResult::Ok(wire.dump());
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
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

static HandlerResult users_delete(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& urlPath,
                                  const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermUsersWrite))
    {
        return ForbiddenResult("Missing identity:users:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    std::lock_guard<std::mutex> pinLock(s_pinMutex);
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return NotFoundResult("Entity not found");
    }
    try
    {
        json stored = json::parse(existing);
        if (RowTenantId(stored) != ctx.tenantId)
        {
            return NotFoundResult("Entity not found");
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
        // The PIN index dies with the row (issue 101) — the same batch.
        const std::string pinToken = stored.value("pin_index_token", std::string());
        if (!pinToken.empty())
        {
            auto pinKey = KeyBuilder::Build("identity", "users_by_pin", pinToken);
            if (pinKey.has_value())
            {
                deletes.push_back(pinKey.value());
            }
        }
        // D-15c: the session record dies in the SAME batch as the user row
        // and the login index — administrative revocation is atomic with the
        // account removal, through the ONE session-mutation mechanism.
        if (s_sessionStore->RevokeWithUser(id, {}, deletes) != SessionMutationResult::Success)
        {
            return StorageErrorResult("Failed to delete entity");
        }
        return HandlerResult::NoContent();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
    }
}

// ============================================================================
// Users Set PIN Override
//
// The one operation that writes PIN material (issue 101): users:write plus
// the same assignment authority as a role change — the caller may only
// manage a user whose live grants do not exceed the caller's own. The row
// and its PIN index move in one batch; the index is the uniqueness
// constraint.
// ============================================================================

static HandlerResult users_set_pin(const RequestContext& ctx,
                                   const std::string& /*method*/,
                                   const std::string& urlPath,
                                   const std::string& body)
{
    if (!HasPermission(ctx, kPermUsersWrite))
    {
        return ForbiddenResult("Missing identity:users:write permission");
    }
    static constexpr size_t kPinRouteSuffixLength = 4; // "/pin"
    const std::string userPath = urlPath.substr(0, urlPath.size() - kPinRouteSuffixLength);
    const std::string id = userPath.substr(userPath.rfind(kUsersPathSeparator) + 1);

    auto keyResult = KeyBuilder::Build("identity", "users", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    const std::string key = keyResult.value();

    std::string pin;
    try
    {
        const json req = json::parse(body);
        if (!req.is_object() || !req.contains("pin") || !req.at("pin").is_string())
            return InvalidRequestResult("PIN is required");
        pin = req.at("pin").get<std::string>();
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
    if (!IsValidPin(pin))
    {
        return InvalidRequestResult("PIN must be 4 digits");
    }

    // The KDF runs outside every lock.
    const PasswordHash pinHash = HashPassword(pin);
    if (pinHash.salt.empty())
    {
        return StorageErrorResult("Failed to update entity");
    }

    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    std::lock_guard<std::mutex> pinLock(s_pinMutex);
    std::string existing;
    const ReadResult targetProbe = s_storage->TryGet(key, existing);
    if (targetProbe == ReadResult::Error)
    {
        return StorageErrorResult("Failed to update entity");
    }
    if (targetProbe != ReadResult::Found)
    {
        return NotFoundResult("Entity not found");
    }
    try
    {
        json updated = json::parse(existing);
        if (RowTenantId(updated) != ctx.tenantId)
        {
            return NotFoundResult("Entity not found");
        }
        // An unreadable live role is a storage fault, never a grant decision.
        std::vector<std::string> liveGrants;
        if (!TryResolveLivePermissions(updated, *s_storage, liveGrants))
        {
            return StorageErrorResult("Failed to update entity");
        }
        if (auto denial = CheckRoleAssignmentAuthority(ctx,
                                                       RowTenantId(updated),
                                                       CollectRoleIds(updated),
                                                       UnionRolePermissions(updated.value("roles", json::array())),
                                                       std::string(),
                                                       std::string()))
        {
            return *denial;
        }

        auto indexKey = PinIndexKey(pin);
        if (!indexKey.has_value())
        {
            return InvalidKeyBuildFailedResult("Failed to build the PIN index key");
        }
        std::string owner;
        const ReadResult indexProbe = s_storage->TryGet(indexKey.value(), owner);
        if (indexProbe == ReadResult::Error)
        {
            return StorageErrorResult("Failed to update entity");
        }
        if (indexProbe == ReadResult::Found && owner != id)
        {
            return ConflictResult("PIN is already in use");
        }

        const std::string oldToken = updated.value("pin_index_token", std::string());
        StampPinFields(updated, pinHash, pin);
        updated["updated_at"] = GetCurrentTimestamp();

        std::vector<std::string> indexDeletes;
        if (!oldToken.empty() && oldToken != updated["pin_index_token"].get<std::string>())
        {
            auto oldKey = KeyBuilder::Build("identity", "users_by_pin", oldToken);
            if (oldKey.has_value())
            {
                indexDeletes.push_back(oldKey.value());
            }
        }
        if (!s_storage->WriteBatch({{key, updated.dump()}, {indexKey.value(), id}}, indexDeletes))
        {
            return StorageErrorResult("Failed to update entity");
        }
        return HandlerResult::NoContent();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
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

static HandlerResult roles_list(const RequestContext& ctx,
                                const std::string& /*method*/,
                                const std::string& /*urlPath*/,
                                const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermRolesRead))
    {
        return ForbiddenResult("Missing identity:roles:read permission");
    }
    const ListPageQuery page = ParseListPageQuery(ctx.queryString);
    auto scanResult = s_storage->Scan(KeyBuilder::MakePrefix("identity", "roles"));
    json result = json::array();
    for (const auto& [k, v] : scanResult)
    {
        json item;
        try
        {
            item = json::parse(v);
            if (RowTenantId(item) != ctx.tenantId)
            {
                continue;
            }
        }
        catch (const json::exception&)
        {
            continue; // skip malformed rows rather than fail the whole list
        }
        // Type-safe id gate: a record whose id key is missing or holds a
        // non-string is malformed — the Dart Role.fromJson checked contract
        // REQUIRES id, and the cursor comparison needs the string.
        const auto idIt = item.find("id");
        if (idIt == item.end() || !idIt->is_string())
        {
            continue;
        }
        const std::string recordId = idIt->get<std::string>();
        // Cursor pagination (scan order is key order = id order, so the
        // lexicographic comparison chains pages without gaps or repeats).
        if (!page.cursor.empty() && recordId <= page.cursor)
        {
            continue;
        }
        result.push_back(std::move(item));
    }
    return HandlerResult::Ok(MakeListPageResponse(result, page.limit));
}

static HandlerResult roles_get(const RequestContext& ctx,
                               const std::string& /*method*/,
                               const std::string& urlPath,
                               const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermRolesRead))
    {
        return ForbiddenResult("Missing identity:roles:read permission");
    }
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    std::string value;
    if (!s_storage->Get(keyResult.value(), value))
    {
        return NotFoundResult("Entity not found");
    }
    try
    {
        json item = json::parse(value);
        if (RowTenantId(item) != ctx.tenantId)
        {
            return NotFoundResult("Entity not found");
        }
        return HandlerResult::Ok(item.dump());
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
    }
}

/// Validate + allowlist a RoleCreate/RoleUpdate body (name, scope,
/// permissions — the spec contract); type violations and a scope outside
/// the contract's vocabulary are rejected.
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
        const std::string scope = patch.at("scope").get<std::string>();
        if (ScopeRank(scope) == kScopeRankUnsupported)
        {
            error_out = std::string("scope must be one of ") + kRoleScopeTenant + ", "
                        + kRoleScopeOrganization + ", " + kRoleScopeLocation;
            return false;
        }
        allowed_out["scope"] = scope;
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

static HandlerResult roles_create(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& /*urlPath*/,
                                  const std::string& body)
{
    if (!HasPermission(ctx, kPermRolesWrite))
    {
        return ForbiddenResult("Missing identity:roles:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    try
    {
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedRolePatch(patch, allowed, validationError))
        {
            return InvalidRequestResult(validationError);
        }
        // The contract requires both on create; a PATCH may omit either.
        if (!allowed.contains("name") || !allowed.contains("scope"))
        {
            return InvalidRequestResult(!allowed.contains("name") ? "name is required" : "scope is required");
        }
        const std::string id = GenerateUserUuid();
        json role = std::move(allowed);
        role["id"] = id;
        role["tenant_id"] = ctx.tenantId;
        role["organization_id"] = ctx.organizationId;
        role["created_at"] = GetCurrentTimestamp();
        role["updated_at"] = role["created_at"];

        // 23.2-05: the ONE assignment gate on the record being minted —
        // the new role IS the POST-PATCH effective role (A-03: the
        // ceiling over its full permission set, the scope/organization
        // rules over its own fields). Runs before the row is written.
        if (auto assignmentDenial =
                CheckRoleAssignmentAuthority(ctx,
                                             ctx.tenantId,
                                             std::vector<std::string>(),
                                             ToStringVector(role.value("permissions", json::array())),
                                             role.value("scope", std::string()),
                                             role.value("organization_id", std::string())))
        {
            return *assignmentDenial;
        }

        if (const auto refusal = genius::os::CheckRequestSchema(IdentityPlugin::kCreateRoleRequestSchema, patch, false))
        {
            return InvalidRequestResult(*refusal);
        }

        auto keyResult = KeyBuilder::Build("identity", "roles", id);
        if (!keyResult.has_value())
        {
            return InvalidKeyBuildFailedResult("Failed to build storage key");
        }
        IdentityPuts puts = {{keyResult.value(), role.dump()}};
        if (!AppendPosDefaults(puts, ctx.tenantId, role.at("name").get<std::string>()) ||
            !s_storage->WriteBatch(puts, {}))
        {
            return StorageErrorResult("Failed to store entity");
        }
        return HandlerResult::Created(role.dump());
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
}

static HandlerResult roles_update(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& urlPath,
                                  const std::string& body)
{
    if (!HasPermission(ctx, kPermRolesWrite))
    {
        return ForbiddenResult("Missing identity:roles:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    // A-03: the canonical admin role is infrastructural — modifiable by no
    // caller, and the identity compare happens AFTER normalization so a
    // hyphenated spelling of the canonical id cannot reach the same row.
    if (IsCanonicalAdminRoleId(id))
    {
        return ConflictResult("The canonical admin role cannot be modified");
    }
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return NotFoundResult("Entity not found");
    }
    try
    {
        json updated = json::parse(existing);
        if (RowTenantId(updated) != ctx.tenantId)
        {
            return NotFoundResult("Entity not found");
        }
        json patch = json::parse(body);
        json allowed;
        std::string validationError;
        if (!ValidatedRolePatch(patch, allowed, validationError))
        {
            return InvalidRequestResult(validationError);
        }
        updated.update(allowed);
        updated["updated_at"] = GetCurrentTimestamp();
        // 23.2-05: the ONE assignment gate on the POST-PATCH effective
        // role (merged stored + patch) — a scope-only change with no
        // permission delta is still an expansion and is evaluated. Runs
        // before the row is written, so a denial leaves it byte-identical.
        if (auto assignmentDenial =
                CheckRoleAssignmentAuthority(ctx,
                                             RowTenantId(updated),
                                             std::vector<std::string>(),
                                             ToStringVector(updated.value("permissions", json::array())),
                                             updated.value("scope", std::string()),
                                             updated.value("organization_id", std::string())))
        {
            return *assignmentDenial;
        }
        if (const auto refusal = genius::os::CheckRequestSchema(IdentityPlugin::kUpdateRoleRequestSchema, patch, false))
        {
            return InvalidRequestResult(*refusal);
        }
        if (!s_storage->Put(keyResult.value(), updated.dump()))
        {
            return StorageErrorResult("Failed to update entity");
        }
        return HandlerResult::Ok(updated.dump());
    }
    catch (const json::parse_error&)
    {
        return ParseErrorResult();
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Request body fields have invalid types");
    }
}

static HandlerResult roles_delete(const RequestContext& ctx,
                                  const std::string& /*method*/,
                                  const std::string& urlPath,
                                  const std::string& /*body*/)
{
    if (!HasPermission(ctx, kPermRolesWrite))
    {
        return ForbiddenResult("Missing identity:roles:write permission");
    }
    std::lock_guard<std::mutex> lock(s_roleMutationMutex);
    const std::string id = urlPath.substr(urlPath.rfind(kUsersPathSeparator) + 1);
    // The canonical admin role is infrastructural — the seeded admin
    // user embeds it and the seed re-creates it on restart, so deleting
    // it only breaks the running instance's Role screens. A-03: the
    // compare is the NORMALIZED identity (a hyphenated spelling of the
    // canonical id reaches the same storage key and must trip the same
    // protection).
    if (IsCanonicalAdminRoleId(id))
    {
        return ConflictResult("The canonical admin role cannot be deleted");
    }
    auto keyResult = KeyBuilder::Build("identity", "roles", id);
    if (!keyResult.has_value())
    {
        return InvalidKeyEntityIdResult();
    }
    std::string existing;
    if (!s_storage->Get(keyResult.value(), existing))
    {
        return NotFoundResult("Entity not found");
    }
    try
    {
        json stored = json::parse(existing);
        if (RowTenantId(stored) != ctx.tenantId)
        {
            return NotFoundResult("Entity not found");
        }
    }
    catch (const json::exception&)
    {
        return InvalidRequestResult("Stored record is malformed");
    }
    if (!s_storage->Delete(keyResult.value()))
    {
        return StorageErrorResult("Failed to delete entity");
    }
    return HandlerResult::NoContent();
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

/// The id of a seeded POS role of a tenant (floor, manager) — one home for
/// the rule, so the PIN fixture resolves the same record the seeder writes.
static std::string PosRoleId(const std::string& name, const std::string& tenantId)
{
    return name + "role" + HexEncode(tenantId);
}

#if __has_include("pos_capabilities.hpp")
// An empty tenant selects startup backfill. Runtime provisioning only seeds a
// tenant's first identity transaction, so admin deletions survive until restart.
static bool AppendPosDefaults(IdentityPuts& puts, const std::string& tenant, const std::string& pendingName)
{
    std::map<std::string, std::set<std::string>> names;
    std::set<std::string> bindings;
    IdentityPuts rows;
    for (const std::string entity : {"roles", "users"})
    {
        if (s_storage->TryScan(KeyBuilder::MakePrefix("identity", entity), rows) != ScanResult::Complete)
        {
            return false;
        }
        for (const auto& entry : rows)
        {
            // One malformed row of any tenant must not block every tenant's
            // provisioning; skip it like the other scans in this file do.
            const auto row = json::parse(entry.second, nullptr, false);
            if (!row.is_object() || (row.contains("tenant_id") && !row.at("tenant_id").is_string()) ||
                (entity == "roles" && (!row.contains("name") || !row.at("name").is_string())))
            {
                SPDLOG_WARN("Skipping malformed identity {} row {}", entity, entry.first);
                continue;
            }
            auto& existing = names[RowTenantId(row)];
            if (entity == "roles")
            {
                existing.insert(row.at("name").get<std::string>());
            }
            else
            {
                for (const auto& id : CollectRoleIds(row))
                {
                    bindings.insert(KeyBuilder::StripHyphens(id));
                }
            }
        }
    }
    if (tenant.empty())
    {
        names.try_emplace(kRoleDefaultTenantId);
    }
    else if (names.count(tenant) != 0)
    {
        return true;
    }
    else
    {
        names.clear();
        names[tenant].insert(pendingName);
    }

    for (const auto& [tenantId, existing] : names)
    {
        json permissions = json::array({pos::POS_TABLE_SERVICE, pos::POS_QUICK_ORDER,
                                        pos::POS_PAYMENT_TERMINAL, pos::POS_VIEW_CHECKS});
        for (const std::string name : {"floor", "manager"})
        {
            if (name == "manager")
            {
                permissions.push_back(pos::POS_VIEW_REPORTS);
                permissions.push_back(pos::POS_CUSTOM_ITEM);
            }
            const auto id = PosRoleId(name, tenantId);
            const auto key = KeyBuilder::Build("identity", "roles", id);
            if (!key.has_value())
            {
                return false;
            }
            std::string stored;
            const auto probe = s_storage->TryGet(key.value(), stored);
            if (probe == ReadResult::Error)
            {
                return false;
            }
            // Restoring a deleted ID must never grant a dangling membership.
            if (probe == ReadResult::Found || existing.count(name) || bindings.count(id))
            {
                continue;
            }
            auto role = CanonicalAdminRoleRow();
            role["id"] = id;
            role["name"] = name;
            role["tenant_id"] = tenantId;
            role["permissions"] = permissions;
            puts.emplace_back(key.value(), role.dump());
        }
    }
    return true;
}

static void SeedPosDefaults()
{
    IdentityPuts puts;
    if (!AppendPosDefaults(puts, {}, {}) || (!puts.empty() && !s_storage->WriteBatch(puts, {})))
    {
        SPDLOG_ERROR("Failed to provision POS roles");
    }
}

#else

// No POS vocabulary in this build: provisioning appends nothing.
static bool AppendPosDefaults(IdentityPuts&, const std::string&, const std::string&)
{
    return true;
}

static void SeedPosDefaults() {}

#endif  // __has_include("pos_capabilities.hpp")

// ============================================================================
// Touch-pos PIN fixture reconcile (Development/Test only)
//
// Phase 25 SCAF-01 handoff (owner directive): this fixture's PHYSICAL
// RELOCATION to its owning product module is Phase 25's scoped work — do
// not front-run it here. Its material is one PIN (hash, salt, iterations,
// index token) behind the server sign-in of issue 101; the pre-101 derived
// email/password pair is replaced by a random value nobody knows, so an old
// build's ordinary sign-in fails INVALID_CREDENTIALS instead of bypassing the
// attempt limit. The fixture's EMAIL CONTAINS the PIN value: identifiers only
// in log lines — never the email or the PIN (P-05).
// ============================================================================

static constexpr const char* kPinFixtureEmail          = "pin_user_0000@touchpos.local";
static constexpr const char* kPinFixturePin            = "0000";
/// The pre-101 derived password; its presence on a row marks the pair to retire.
static constexpr const char* kPinFixtureLegacyPassword = "pin_0000";
static constexpr const char* kPinFixtureTimestamp      = "2026-01-01T00:00:00Z";

/// One idempotent reconcile on every Development/Test start: a fresh row is
/// created, a pre-101 row is brought to the issue 101 shape, a current row is
/// left byte-identical. Everything lands in ONE batch, so a failed write
/// leaves nothing behind.
static void ReconcilePinFixture()
{
    std::lock_guard<std::mutex> pinLock(s_pinMutex);
    try
    {
        auto emailKey = EmailIndexKey(kPinFixtureEmail);
        if (!emailKey.has_value())
        {
            SPDLOG_ERROR("Touch-pos PIN fixture: unusable email index key");
            return;
        }
        std::string id;
        const ReadResult emailProbe = s_storage->TryGet(emailKey.value(), id);
        if (emailProbe == ReadResult::Error)
        {
            SPDLOG_ERROR("Touch-pos PIN fixture: email index unreadable");
            return;
        }
        const bool emailIndexMissing = (emailProbe == ReadResult::NotFound);
        if (emailIndexMissing)
        {
            id = GenerateUserUuid();
        }

        auto userKey = KeyBuilder::Build("identity", "users", id);
        if (!userKey.has_value())
        {
            SPDLOG_ERROR("Touch-pos PIN fixture: unusable user key");
            return;
        }

        bool freshRow = emailIndexMissing;
        json u;
        if (!freshRow)
        {
            std::string stored;
            const ReadResult userProbe = s_storage->TryGet(userKey.value(), stored);
            if (userProbe == ReadResult::Error)
            {
                SPDLOG_ERROR("Touch-pos PIN fixture: user row unreadable");
                return;
            }
            freshRow = (userProbe == ReadResult::NotFound);
            if (!freshRow)
            {
                u = json::parse(stored, nullptr, false);
                if (!u.is_object())
                {
                    SPDLOG_ERROR("Touch-pos PIN fixture: user row malformed");
                    return;
                }
            }
        }

        bool needsWrite = freshRow;
        if (freshRow)
        {
            u["id"]              = id;
            u["email"]           = kPinFixtureEmail;
            u["display_name"]    = "Pin User";
            u["roles"]           = json::array();
            u["status"]          = kUserStatusActive;
            u["tenant_id"]       = kRoleDefaultTenantId;
            u["organization_id"] = kRoleDefaultOrganizationId;
            u["created_at"]      = kPinFixtureTimestamp;
            u["updated_at"]      = kPinFixtureTimestamp;
        }
        if (!u.contains("status"))
        {
            // A pre-101 row carries no status; the fixture is an active account.
            u["status"] = kUserStatusActive;
            needsWrite  = true;
        }
        if (!u.contains("pin_hash") || !u.contains("pin_index_token"))
        {
            const PasswordHash pinHash = HashPassword(kPinFixturePin);
            if (pinHash.salt.empty())
            {
                SPDLOG_ERROR("Touch-pos PIN fixture: PIN hashing failed");
                return;
            }
            StampPinFields(u, pinHash, kPinFixturePin);
            needsWrite = true;
        }
        if (freshRow || VerifyPassword(kPinFixtureLegacyPassword, BuildStoredHash(u)))
        {
            // A random value nobody knows: the ordinary sign-in is closed for
            // this fixture from here on.
            const std::string secret = GenerateSessionId();
            if (secret.empty())
            {
                SPDLOG_ERROR("Touch-pos PIN fixture: random generation failed");
                return;
            }
            const PasswordHash password = HashPassword(secret);
            if (password.salt.empty())
            {
                SPDLOG_ERROR("Touch-pos PIN fixture: password hashing failed");
                return;
            }
            StampPasswordFields(u, password);
            needsWrite = true;
        }
        const std::vector<std::string> roleIds = CollectRoleIds(u);
        if (freshRow || std::find(roleIds.begin(), roleIds.end(), std::string(kAdminRoleId)) != roleIds.end())
        {
            // The fixture's grant set is the seeded manager role of its tenant.
            // A missing or malformed role record leaves it role-less — never admin.
            auto roleKey = KeyBuilder::Build("identity", "roles", PosRoleId("manager", RowTenantId(u)));
            std::string storedRole;
            const ReadResult roleProbe = roleKey.has_value()
                                             ? s_storage->TryGet(roleKey.value(), storedRole)
                                             : ReadResult::Error;
            const json manager = (roleProbe == ReadResult::Found)
                                     ? json::parse(storedRole, nullptr, false)
                                     : json();
            if (manager.is_object() && manager.contains("id") && manager.at("id").is_string())
            {
                u["roles"] = json::array({manager});
            }
            else
            {
                u["roles"] = json::array();
                SPDLOG_ERROR("Touch-pos PIN fixture: manager role missing; seeded without a role");
            }
            u.erase("role_ids");
            u.erase("role");
            needsWrite = true;
        }
        if (!needsWrite)
        {
            return;
        }

        // The index is the uniqueness constraint: a token another user already
        // holds means the fixture's PIN is taken, so nothing is written.
        auto pinKey = KeyBuilder::Build("identity", "users_by_pin",
                                        u.value("pin_index_token", std::string()));
        std::string owner;
        const ReadResult indexProbe = pinKey.has_value()
                                          ? s_storage->TryGet(pinKey.value(), owner)
                                          : ReadResult::Error;
        if (indexProbe == ReadResult::Error || (indexProbe == ReadResult::Found && owner != id))
        {
            SPDLOG_ERROR("Touch-pos PIN fixture: PIN index unavailable");
            return;
        }

        IdentityPuts puts;
        puts.emplace_back(userKey.value(), u.dump());
        if (emailIndexMissing)
        {
            puts.emplace_back(emailKey.value(), id);
        }
        puts.emplace_back(pinKey.value(), id);
        if (!s_storage->WriteBatch(puts, {}))
        {
            SPDLOG_ERROR("Failed to seed the touch-pos PIN user fixture");
            return;
        }
        SPDLOG_INFO("Seeded touch-pos PIN user (dev/test fixture)");
    }
    catch (const json::exception&)
    {
        SPDLOG_ERROR("Touch-pos PIN fixture: stored row is malformed");
    }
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
    StampPasswordFields(u, hash);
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

    // Seed the canonical admin role for the admin Role List screen. Nothing
    // else populates the identity/roles prefix (dev.json seeds restaurant
    // fixtures only), so GET /api/v1/roles returned {"data":[]} and the
    // screen rendered empty. Seeded independently of the empty-users check
    // so existing dev databases get the role on the next server start;
    // guarded by a prefix-empty check plus a Get probe so repeated starts
    // add nothing.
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
    SeedPosDefaults();
    ReconcilePinFixture();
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
        SeedPosDefaults();
    }
    else
    {
        SeedDevelopmentFixtures();
    }

    pm->RegisterTypedHandler(
        "POST", "/api/v1/auth/login", "auth_login", auth_login, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "POST", "/api/v1/auth/logout", "auth_logout", auth_logout, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "GET", "/api/v1/auth/me", "auth_getCurrentUser", auth_getCurrentUser, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "POST", "/api/v1/auth/refresh", "auth_refreshToken", auth_refreshToken, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "POST", "/api/v1/auth/pin-login", "auth_pin_login", auth_pin_login, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "POST", "/api/v1/users", "users_create", users_create, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler("GET", "/api/v1/users", "users_list", users_list, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "GET", "/api/v1/users/{userId}", "users_get", users_get, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "PATCH", "/api/v1/users/{userId}", "users_update", users_update, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "DELETE", "/api/v1/users/{userId}", "users_delete", users_delete, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "PUT", "/api/v1/users/{userId}/pin", "users_set_pin", users_set_pin, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler("GET", "/api/v1/roles", "roles_list", roles_list, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "POST", "/api/v1/roles", "roles_create", roles_create, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "GET", "/api/v1/roles/{roleId}", "roles_get", roles_get, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "PATCH", "/api/v1/roles/{roleId}", "roles_update", roles_update, "Identity", kOverrideHandlerPriority);
    pm->RegisterTypedHandler(
        "DELETE", "/api/v1/roles/{roleId}", "roles_delete", roles_delete, "Identity", kOverrideHandlerPriority);
}
