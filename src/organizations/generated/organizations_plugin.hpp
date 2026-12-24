/**
 * @file       organizations_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Organizations
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from organizations_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef ORGANIZATIONS_PLUGIN_HPP
#define ORGANIZATIONS_PLUGIN_HPP

#include "singleton/IPlugin.hpp"
#include "singleton/PluginRegistration.hpp"
#include "singleton/PluginManager.hpp"
#include "storage/IStorageEngine.hpp"
#include "storage/KeyBuilder.hpp"
#include "base/request_schema_check.hpp"
#include "nlohmann/json.hpp"

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>

using json = nlohmann::json;
using namespace gnus::hash;

///
/// Auto-generated plugin class for Organizations.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class OrganizationsPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/organizations", "/api/v1/organizations/{organizationId}"}))

    /// Generate a random UUID (32 hex characters, no hyphens)
    static std::string GenerateUuid()
    {
        static thread_local std::mt19937 rng(std::random_device{}());
        static thread_local std::uniform_int_distribution<uint8_t> dist(0, kHexDigitMax);
        static constexpr const char* kHexChars = "0123456789abcdef";

        std::string result;
        result.reserve(kUuidHexLength);
        for (unsigned int i = 0; i < kUuidHexLength; ++i)
        {
            result += kHexChars[dist(rng)];
        }
        return result;
    }

    /// Get current UTC timestamp in ISO 8601 format
    static std::string GetCurrentTimestamp()
    {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);
        std::ostringstream oss;
        oss << std::put_time(std::gmtime(&time), "%Y-%m-%dT%H:%M:%SZ");
        return oss.str();
    }

///
/// CRUD handler for listOrganizations — list organizations entities
///
    virtual HandlerResult listOrganizations(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("organizations", "organizations");
        auto scanResult = m_storage->Scan(prefix);

        json result = json::array();
        for (const auto& [k, v] : scanResult)
        {
            json item = json::parse(v);
            // Backfill multi-tenant fields for records created before
            // tenant stamping was added to create handlers.
            if (!item.contains("tenant_id"))
            {
                item["tenant_id"] = "default";
            }
            if (!item.contains("organization_id"))
            {
                item["organization_id"] = "default";
            }
            result.push_back(item);
        }
        json response;
        response["data"] = result;
        json pagination;
        pagination["limit"] = kDefaultPaginationLimit;
        pagination["has_more"] = false;
        response["pagination"] = pagination;
        return HandlerResult::Ok(response.dump());
    }

///
/// CRUD handler for createOrganization — create a new organizations entity
///
    virtual HandlerResult createOrganization(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateOrganizationRequestSchema, requestData, true);
            if (refusal)
            {
                return HandlerResult::Failure(ResultCategory::InvalidArgument,
                    json{{"error", {{"code", "INVALID_REQUEST"}, {"message", *refusal}}}}.dump());
            }
            std::string id = GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = GetCurrentTimestamp();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("organizations", "organizations", id);
            if (!keyResult.has_value())
            {
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({"error":{"code":"INVALID_KEY","message":"Failed to build storage key"}})");
            }
            std::string key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})");
            }
            return HandlerResult::Created(requestData.dump());
        }
        catch (const json::parse_error&)
        {
            return HandlerResult::Failure(ResultCategory::InvalidArgument,
                R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})");
        }
    }

///
/// CRUD handler for getOrganization — get a single organizations entity
///
    virtual HandlerResult getOrganization(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("organizations", "organizations", id);
        if (!keyResult.has_value())
        {
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})");
        }
        std::string key = keyResult.value();

        std::string value;
        switch (m_storage->TryGet(key, value))
        {
        case ReadResult::Found:
            break;
        case ReadResult::NotFound:
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})");
        case ReadResult::Error:
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({"error":{"code":"STORAGE_ERROR","message":"Failed to read entity"}})");
        }
        json item = json::parse(value);
        if (!item.contains("tenant_id")) { item["tenant_id"] = "default"; }
        if (!item.contains("organization_id")) { item["organization_id"] = "default"; }
        return HandlerResult::Ok(item.dump());
    }

///
/// CRUD handler for updateOrganization — update an existing organizations entity
///
    virtual HandlerResult updateOrganization(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("organizations", "organizations", id);
        if (!keyResult.has_value())
        {
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})");
        }
        std::string key = keyResult.value();

        std::string existing;
        switch (m_storage->TryGet(key, existing))
        {
        case ReadResult::Found:
            break;
        case ReadResult::NotFound:
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})");
        case ReadResult::Error:
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({"error":{"code":"STORAGE_ERROR","message":"Failed to read entity"}})");
        }

        try
        {
            json updated = json::parse(existing);
            json requestBody = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateOrganizationRequestSchema, requestBody, false);
            if (refusal)
            {
                return HandlerResult::Failure(ResultCategory::InvalidArgument,
                    json{{"error", {{"code", "INVALID_REQUEST"}, {"message", *refusal}}}}.dump());
            }
            updated.update(requestBody);
            updated["updated_at"] = GetCurrentTimestamp();

            if (!m_storage->Put(key, updated.dump()))
            {
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({"error":{"code":"STORAGE_ERROR","message":"Failed to update entity"}})");
            }
            return HandlerResult::Ok(updated.dump());
        }
        catch (const json::parse_error&)
        {
            return HandlerResult::Failure(ResultCategory::InvalidArgument,
                R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})");
        }
    }

///
/// CRUD handler for deleteOrganization — delete a organizations entity
///
    virtual HandlerResult deleteOrganization(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("organizations", "organizations", id);
        if (!keyResult.has_value())
        {
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})");
        }
        std::string key = keyResult.value();

        if (!m_storage->Delete(key))
        {
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({"error":{"code":"STORAGE_ERROR","message":"Failed to delete entity"}})");
        }
        return HandlerResult::NoContent();
    }

    virtual void RegisterStubHandlers(PluginManager* pm)
    {
        pm->RegisterTypedHandler("GET", "/api/v1/organizations", "listOrganizations",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listOrganizations(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/organizations", "createOrganization",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createOrganization(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/organizations/{organizationId}", "getOrganization",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getOrganization(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/organizations/{organizationId}", "updateOrganization",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateOrganization(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/organizations/{organizationId}", "deleteOrganization",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteOrganization(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of createOrganization from the spec, checked before anything is stored
    static constexpr const char* kCreateOrganizationRequestSchema = R"json({"type":"object","required":["name","industry"],"properties":{"name":{"type":"string"},"legal_name":{"type":"string"},"industry":{"type":"string"},"tax_id":{"type":"string"},"contact":{"type":"object","properties":{"email":{"type":"string","nullable":true},"phone":{"type":"string","nullable":true},"website":{"type":"string","nullable":true}}},"address":{"type":"object","required":["line1","city","country"],"properties":{"line1":{"type":"string"},"line2":{"type":"string","nullable":true},"city":{"type":"string"},"region":{"type":"string"},"postal_code":{"type":"string"},"country":{"type":"string"},"latitude":{"type":"number","nullable":true},"longitude":{"type":"number","nullable":true}}},"timezone":{"type":"string"},"locale":{"type":"string"},"default_currency":{"type":"string"}}})json";

    /// Request schema of updateOrganization from the spec, checked before anything is stored
    static constexpr const char* kUpdateOrganizationRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"legal_name":{"type":"string"},"industry":{"type":"string"},"tax_id":{"type":"string"},"contact":{"type":"object","properties":{"email":{"type":"string","nullable":true},"phone":{"type":"string","nullable":true},"website":{"type":"string","nullable":true}}},"address":{"type":"object","required":["line1","city","country"],"properties":{"line1":{"type":"string"},"line2":{"type":"string","nullable":true},"city":{"type":"string"},"region":{"type":"string"},"postal_code":{"type":"string"},"country":{"type":"string"},"latitude":{"type":"number","nullable":true},"longitude":{"type":"number","nullable":true}}},"timezone":{"type":"string"},"locale":{"type":"string"},"default_currency":{"type":"string"}}})json";

    ~OrganizationsPlugin() override = default;

    std::string GetName() override { return "Organizations"; }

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

#endif // ORGANIZATIONS_PLUGIN_HPP
