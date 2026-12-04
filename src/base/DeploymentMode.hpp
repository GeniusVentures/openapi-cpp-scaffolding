/**
 * @file       DeploymentMode.hpp
 * @brief      Explicit server-side runtime deployment mode (D-03)
 * @date       2026-12-04
 * @author     Kenneth L. Hurley
 */
#ifndef DEPLOYMENTMODE_HPP
#define DEPLOYMENTMODE_HPP

#include <optional>
#include <string_view>

///
/// Runtime deployment mode (D-03). Explicit configuration only — the mode is
/// NEVER inferred from build type, hostname, network address or platform.
/// Missing configuration defaults to Production (fail-safe); an invalid
/// configuration rejects startup.
///
enum class DeploymentMode
{
    Production,   ///< No fixture seeds; administrator creation only via the
                  ///< secure GENIUS_ADMIN_* bootstrap
    Development, ///< Development fixtures are authorized
    Test          ///< Test fixtures are authorized
};

///
/// Parse a GENIUS_DEPLOYMENT_MODE value into a DeploymentMode.
/// @param  value  The raw configuration value (may be nullptr — a missing
///                variable)
/// @return Production when value is nullptr or empty (missing configuration
///         defaults to production — fail-safe); the matching mode for the
///         exact lowercase strings "production", "development", "test";
///         std::nullopt for ANYTHING else (invalid configuration).
///
inline std::optional<DeploymentMode> ParseDeploymentMode(const char* value) noexcept
{
    if (value == nullptr || value[0] == '\0')
    {
        return DeploymentMode::Production;
    }
    if (std::string_view(value) == "production")
    {
        return DeploymentMode::Production;
    }
    if (std::string_view(value) == "development")
    {
        return DeploymentMode::Development;
    }
    if (std::string_view(value) == "test")
    {
        return DeploymentMode::Test;
    }
    return std::nullopt;
}

#endif // DEPLOYMENTMODE_HPP
