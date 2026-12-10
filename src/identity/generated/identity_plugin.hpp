/**
 * @file       identity_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Identity
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from identity_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef IDENTITY_PLUGIN_HPP
#define IDENTITY_PLUGIN_HPP

#include "base/IdTime.hpp"
#include "base/RowAccess.hpp"
#include "model/SpecConstants.hpp"
#include "singleton/IPlugin.hpp"
#include "singleton/PluginRegistration.hpp"
#include "singleton/PluginManager.hpp"
#include "storage/IStorageEngine.hpp"
#include "storage/KeyBuilder.hpp"
#include "nlohmann/json.hpp"

#include <string>

using json = nlohmann::json;
using namespace gnus::hash;

///
/// Auto-generated plugin class for Identity.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class IdentityPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/auth/login", "/api/v1/auth/logout", "/api/v1/auth/me", "/api/v1/auth/refresh", "/api/v1/roles", "/api/v1/roles/{roleId}", "/api/v1/users", "/api/v1/users/{userId}"}))

protected:
///
/// CRUD handler for login — create a new login entity
///
    virtual std::string login(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        try
        {
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, IdentitySpec::kLoginRequestFields);
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("identity", "login", id);
            if (!keyResult.has_value())
            {
                return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
            }
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(requestData, IdentitySpec::kTokenResponseFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for logout — create a new logout entity
///
    virtual std::string logout(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        try
        {
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, gnus::base::kNoFields);
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("identity", "logout", id);
            if (!keyResult.has_value())
            {
                return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
            }
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(requestData, gnus::base::kNoFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// Fallback handler for getCurrentUser — operation not supported; fails closed
///
    virtual std::string getCurrentUser(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& /*body*/)
    {
        return R"({"error":{"code":"INVALID_PATH","message":"Operation not supported"}})";
    }

///
/// CRUD handler for refreshToken — create a new refresh entity
///
    virtual std::string refreshToken(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        try
        {
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, IdentitySpec::kRefreshTokenRequestFields);
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("identity", "refresh", id);
            if (!keyResult.has_value())
            {
                return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
            }
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(requestData, IdentitySpec::kTokenResponseFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for listRoles — list roles entities of the caller's tenant
///
    virtual std::string listRoles(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string prefix = KeyBuilder::MakePrefix("identity", "roles");
        auto scanResult = m_storage->Scan(prefix);

        json items = json::array();
        for (const auto& [k, v] : scanResult)
        {
            auto item = gnus::base::ParseRow(v);
            if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
            {
                continue;
            }
            // Backfill multi-tenant fields for records created before
            // tenant stamping was added to create handlers.
            if (!item->contains("tenant_id"))
            {
                (*item)["tenant_id"] = "default";
            }
            if (!item->contains("organization_id"))
            {
                (*item)["organization_id"] = "default";
            }
            items.push_back(gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kRoleFields));
        }
        json response;
        response["data"] = items;
        json pagination;
        pagination["limit"] = IdentitySpec::kListRolesLimitDefault;
        pagination["has_more"] = false;
        response["pagination"] = pagination;
        return gnus::base::ProjectDeclaredFields(response, IdentitySpec::kRolePageFields).dump();
    }

///
/// CRUD handler for createRole — create a new roles entity
///
    virtual std::string createRole(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        try
        {
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, IdentitySpec::kRoleCreateFields);
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("identity", "roles", id);
            if (!keyResult.has_value())
            {
                return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
            }
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(requestData, IdentitySpec::kRoleFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for getRole — get a single roles entity of the caller's tenant
///
    virtual std::string getRole(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "roles", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string value;
        if (!m_storage->Get(key, value))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(value);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        if (!item->contains("tenant_id")) { (*item)["tenant_id"] = "default"; }
        if (!item->contains("organization_id")) { (*item)["organization_id"] = "default"; }
        return gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kRoleFields).dump();
    }

///
/// CRUD handler for updateRole — update an existing roles entity of the caller's tenant
///
    virtual std::string updateRole(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "roles", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }

        try
        {
            json patch = json::parse(body);
            if (!patch.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            gnus::base::MergeDeclaredFields(*item, patch, IdentitySpec::kRoleUpdateFields);
            (*item)["updated_at"] = gnus::base::UtcNow();

            if (!m_storage->Put(key, item->dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to update entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kRoleFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for deleteRole — delete a roles entity of the caller's tenant
///
    virtual std::string deleteRole(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "roles", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one;
        // another tenant's row is never removed.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }

        if (!m_storage->Delete(key))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})";
        }
        return R"({"deleted":true})";
    }

///
/// CRUD handler for listUsers — list users entities of the caller's tenant
///
    virtual std::string listUsers(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string prefix = KeyBuilder::MakePrefix("identity", "users");
        auto scanResult = m_storage->Scan(prefix);

        json items = json::array();
        for (const auto& [k, v] : scanResult)
        {
            auto item = gnus::base::ParseRow(v);
            if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
            {
                continue;
            }
            // Backfill multi-tenant fields for records created before
            // tenant stamping was added to create handlers.
            if (!item->contains("tenant_id"))
            {
                (*item)["tenant_id"] = "default";
            }
            if (!item->contains("organization_id"))
            {
                (*item)["organization_id"] = "default";
            }
            items.push_back(gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kUserFields));
        }
        json response;
        response["data"] = items;
        json pagination;
        pagination["limit"] = IdentitySpec::kListUsersLimitDefault;
        pagination["has_more"] = false;
        response["pagination"] = pagination;
        return gnus::base::ProjectDeclaredFields(response, IdentitySpec::kUserPageFields).dump();
    }

///
/// CRUD handler for createUser — create a new users entity
///
    virtual std::string createUser(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        try
        {
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, IdentitySpec::kUserCreateFields);
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("identity", "users", id);
            if (!keyResult.has_value())
            {
                return R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})";
            }
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(requestData, IdentitySpec::kUserFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for getUser — get a single users entity of the caller's tenant
///
    virtual std::string getUser(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "users", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string value;
        if (!m_storage->Get(key, value))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(value);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        if (!item->contains("tenant_id")) { (*item)["tenant_id"] = "default"; }
        if (!item->contains("organization_id")) { (*item)["organization_id"] = "default"; }
        return gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kUserFields).dump();
    }

///
/// CRUD handler for updateUser — update an existing users entity of the caller's tenant
///
    virtual std::string updateUser(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "users", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }

        try
        {
            json patch = json::parse(body);
            if (!patch.is_object())
            {
                return R"({"error":{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}})";
            }
            gnus::base::MergeDeclaredFields(*item, patch, IdentitySpec::kUserUpdateFields);
            (*item)["updated_at"] = gnus::base::UtcNow();

            if (!m_storage->Put(key, item->dump()))
            {
                return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to update entity"}})";
            }
            return gnus::base::ProjectDeclaredFields(*item, IdentitySpec::kUserFields).dump();
        }
        catch (const json::parse_error&)
        {
            return R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})";
        }
    }

///
/// CRUD handler for deleteUser — delete a users entity of the caller's tenant
///
    virtual std::string deleteUser(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)
    {
        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("identity", "users", id);
        if (!keyResult.has_value())
        {
            return R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})";
        }
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one;
        // another tenant's row is never removed.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {
            return R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})";
        }

        if (!m_storage->Delete(key))
        {
            return R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})";
        }
        return R"({"deleted":true})";
    }

    virtual void RegisterStubHandlers(PluginManager* pm)
    {
        pm->RegisterHandler("POST", "/api/v1/auth/login", "login",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return login(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("POST", "/api/v1/auth/logout", "logout",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return logout(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority, 204u);
        pm->RegisterHandler("GET", "/api/v1/auth/me", "getCurrentUser",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getCurrentUser(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("POST", "/api/v1/auth/refresh", "refreshToken",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return refreshToken(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("GET", "/api/v1/roles", "listRoles",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listRoles(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("POST", "/api/v1/roles", "createRole",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createRole(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority, 201u);
        pm->RegisterHandler("GET", "/api/v1/roles/{roleId}", "getRole",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getRole(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("PATCH", "/api/v1/roles/{roleId}", "updateRole",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateRole(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("DELETE", "/api/v1/roles/{roleId}", "deleteRole",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteRole(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority, 204u);
        pm->RegisterHandler("GET", "/api/v1/users", "listUsers",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listUsers(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("POST", "/api/v1/users", "createUser",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createUser(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority, 201u);
        pm->RegisterHandler("GET", "/api/v1/users/{userId}", "getUser",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getUser(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("PATCH", "/api/v1/users/{userId}", "updateUser",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateUser(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterHandler("DELETE", "/api/v1/users/{userId}", "deleteUser",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteUser(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority, 204u);
    }

public:
    ~IdentityPlugin() override = default;

    std::string GetName() override { return "Identity"; }

    bool Initialize(IServiceLocator& manager) noexcept override
    {
        auto* pm = manager.GetService<PluginManager>(Fnv1a("PluginManager"));
        if (pm == nullptr) { return false; }
        m_storage = manager.GetService<IStorageEngine>(Fnv1a("StorageEngine"));
        if (m_storage == nullptr) { return false; }
        RegisterStubHandlers(pm);
        return true;
    }

    bool Shutdown() noexcept override
    {
        return true;
    }

    bool DeInit() noexcept override
    {
        return true;
    }
};

#endif // IDENTITY_PLUGIN_HPP
