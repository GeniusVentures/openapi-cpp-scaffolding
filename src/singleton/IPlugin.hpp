/**
 * @file       IPlugin.hpp
 * @brief      Plugin interface extending IComponent with lifecycle management
 * @date       2026-05-25
 * @author     Kenneth L. Hurley
 */
#ifndef IPLUGIN_HPP
#define IPLUGIN_HPP

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "singleton/IComponent.hpp"

class IServiceLocator;

///
/// Per-request context carrying identity and tenant information.
/// Populated by authentication middleware before handler dispatch.
///
struct RequestContext
{
    std::string tenantId;
    std::string organizationId;
    std::string userId;
    std::string locationId;
    bool        authenticated = false;
    std::string queryString;   ///< Raw query string after '?', empty when absent
    std::string idempotencyKey;  ///< Idempotency-Key header value, empty when absent
    std::vector<std::string> permissions;  ///< Flattened role permissions ({domain}:{action}) from the token's perms claim
    std::string sessionId;   ///< Session discriminator from the token's sid claim (32-hex, minted per login) — the session record's session_id it must match (D-15)
    std::string tokenType;   ///< Credential type from the token's typ claim ("access"/"refresh"); empty on pre-claim tokens
};

///
/// The ONE shared grant test every plugin's handlers call (23.2-05 D-06):
/// true when the caller's flattened permission list contains the requested
/// {domain}:{action} EXACTLY, or the exact admin wildcard "*:*". An empty
/// permission list grants nothing.
///
/// @param ctx         Request context carrying the caller's flattened grants
/// @param permission  Required {domain}:{action} string
/// @return true when the caller holds the exact permission or the wildcard
///
inline bool CallerCan(const RequestContext& ctx, const std::string& permission)
{
    constexpr const char* kWildcardPermission = "*:*";
    for (const std::string& granted : ctx.permissions)
    {
        if (granted == permission || granted == kWildcardPermission)
        {
            return true;
        }
    }
    return false;
}

///
/// Function signature for plugin request handlers.
/// Accepts the request context, HTTP method, URL path, and raw JSON body string.
/// Returns a raw JSON response string.
///
using HandlerFn = std::function<std::string(const RequestContext& ctx,
                                            const std::string& method,
                                            const std::string& urlPath,
                                            const std::string& body)>;

///
/// Interface for loadable plugins.
/// Plugins are discovered via dlopen, self-register via constructor attribute,
/// and are initialized by PluginManager in priority order.
///
class IPlugin : public IComponent
{
public:
    ~IPlugin() override = default;

    ///
    /// Priority determines initialization order (lower number = earlier).
    /// Multiple plugins may share the same priority.
    ///
    virtual unsigned int GetPriority() const noexcept = 0;

    ///
    /// URL paths this plugin handles. Used by LoadAllPlugins for registration.
    ///
    virtual const std::vector<std::string>& GetUrlPaths() const noexcept = 0;

    ///
    /// Called after all plugins are loaded. Register handlers and begin work.
    /// The service locator provides access to PluginManager and other services.
    /// @param manager  Service locator for accessing server services.
    ///
    virtual bool Initialize(IServiceLocator& manager) noexcept = 0;

    ///
    /// Graceful stop. Cease accepting new work, drain in-flight.
    ///
    virtual bool Shutdown() noexcept = 0;

    ///
    /// Release resources after shutdown is complete.
    /// All registered handlers for this plugin are removed by PluginManager.
    ///
    virtual bool DeInit() noexcept = 0;
};

#endif // IPLUGIN_HPP
