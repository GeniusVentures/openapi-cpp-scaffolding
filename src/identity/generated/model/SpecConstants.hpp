/**
 * @file       SpecConstants.hpp
 * @brief      Auto-generated spec-derived constants for AI-Native Business OS API - Identity
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from identity_openapi.json
 *
 * One source of truth for values the plugin stubs and the domain
 * services share: schema vocabularies, schema field and
 * required-field lists, and list query bounds, all read from the
 * spec at generation time.
 */

#ifndef IDENTITY_SPEC_CONSTANTS_HPP
#define IDENTITY_SPEC_CONSTANTS_HPP

#include <array>
#include <cstdint>
#include <string_view>

namespace IdentitySpec
{

/// ErrorResponse fields (components.schemas.ErrorResponse.properties)
inline constexpr std::array<std::string_view, 1> kErrorResponseFields = { "error" };

/// ErrorResponse required fields (components.schemas.ErrorResponse.required)
inline constexpr std::array<std::string_view, 1> kErrorResponseRequired = { "error" };

/// LoginRequest fields (components.schemas.LoginRequest.properties)
inline constexpr std::array<std::string_view, 3> kLoginRequestFields = { "email", "password", "mfa_code" };

/// LoginRequest required fields (components.schemas.LoginRequest.required)
inline constexpr std::array<std::string_view, 2> kLoginRequestRequired = { "email", "password" };

/// Pagination fields (components.schemas.Pagination.properties)
inline constexpr std::array<std::string_view, 5> kPaginationFields = { "limit", "cursor", "next_cursor", "has_more", "total" };

/// Pagination required fields (components.schemas.Pagination.required)
inline constexpr std::array<std::string_view, 2> kPaginationRequired = { "limit", "has_more" };

/// RefreshTokenRequest fields (components.schemas.RefreshTokenRequest.properties)
inline constexpr std::array<std::string_view, 1> kRefreshTokenRequestFields = { "refresh_token" };

/// RefreshTokenRequest required fields (components.schemas.RefreshTokenRequest.required)
inline constexpr std::array<std::string_view, 1> kRefreshTokenRequestRequired = { "refresh_token" };

/// Role fields (components.schemas.Role.properties)
inline constexpr std::array<std::string_view, 11> kRoleFields = { "id", "tenant_id", "organization_id", "location_id", "created_at", "updated_at", "deleted_at", "metadata", "name", "scope", "permissions" };

/// Role required fields (components.schemas.Role.required)
inline constexpr std::array<std::string_view, 7> kRoleRequired = { "id", "tenant_id", "organization_id", "created_at", "updated_at", "name", "scope" };

/// RoleCreate fields (components.schemas.RoleCreate.properties)
inline constexpr std::array<std::string_view, 3> kRoleCreateFields = { "name", "scope", "permissions" };

/// RoleCreate required fields (components.schemas.RoleCreate.required)
inline constexpr std::array<std::string_view, 2> kRoleCreateRequired = { "name", "scope" };

/// RolePage fields (components.schemas.RolePage.properties)
inline constexpr std::array<std::string_view, 2> kRolePageFields = { "data", "pagination" };

/// RolePage required fields (components.schemas.RolePage.required)
inline constexpr std::array<std::string_view, 2> kRolePageRequired = { "data", "pagination" };

/// RoleUpdate fields (components.schemas.RoleUpdate.properties)
inline constexpr std::array<std::string_view, 3> kRoleUpdateFields = { "name", "scope", "permissions" };

/// TokenResponse fields (components.schemas.TokenResponse.properties)
inline constexpr std::array<std::string_view, 6> kTokenResponseFields = { "access_token", "refresh_token", "token_type", "expires_in", "user", "permissions" };

/// TokenResponse required fields (components.schemas.TokenResponse.required)
inline constexpr std::array<std::string_view, 5> kTokenResponseRequired = { "access_token", "token_type", "expires_in", "user", "permissions" };

/// User fields (components.schemas.User.properties)
inline constexpr std::array<std::string_view, 14> kUserFields = { "id", "tenant_id", "organization_id", "location_id", "created_at", "updated_at", "deleted_at", "metadata", "email", "display_name", "status", "person_id", "roles", "last_login_at" };

/// User required fields (components.schemas.User.required)
inline constexpr std::array<std::string_view, 8> kUserRequired = { "id", "tenant_id", "organization_id", "created_at", "updated_at", "email", "display_name", "status" };

/// UserCreate fields (components.schemas.UserCreate.properties)
inline constexpr std::array<std::string_view, 4> kUserCreateFields = { "email", "display_name", "person_id", "role_ids" };

/// UserCreate required fields (components.schemas.UserCreate.required)
inline constexpr std::array<std::string_view, 2> kUserCreateRequired = { "email", "display_name" };

/// UserPage fields (components.schemas.UserPage.properties)
inline constexpr std::array<std::string_view, 2> kUserPageFields = { "data", "pagination" };

/// UserPage required fields (components.schemas.UserPage.required)
inline constexpr std::array<std::string_view, 2> kUserPageRequired = { "data", "pagination" };

/// UserUpdate fields (components.schemas.UserUpdate.properties)
inline constexpr std::array<std::string_view, 4> kUserUpdateFields = { "email", "display_name", "person_id", "role_ids" };

/// listRoles limit bounds (paths./api/v1/roles.get.parameters)
inline constexpr std::uint64_t kListRolesLimitDefault = 50; inline constexpr std::uint64_t kListRolesLimitMin = 1; inline constexpr std::uint64_t kListRolesLimitMax = 250;

/// listUsers limit bounds (paths./api/v1/users.get.parameters)
inline constexpr std::uint64_t kListUsersLimitDefault = 50; inline constexpr std::uint64_t kListUsersLimitMin = 1; inline constexpr std::uint64_t kListUsersLimitMax = 250;

} // namespace IdentitySpec

#endif // IDENTITY_SPEC_CONSTANTS_HPP
