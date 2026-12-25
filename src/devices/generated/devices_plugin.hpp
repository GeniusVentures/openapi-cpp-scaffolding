/**
 * @file       devices_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Devices
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from devices_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef DEVICES_PLUGIN_HPP
#define DEVICES_PLUGIN_HPP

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
/// Auto-generated plugin class for Devices.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class DevicesPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/devices", "/api/v1/devices/{deviceId}", "/api/v1/devices/{deviceId}/commands"}))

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
/// CRUD handler for listDevices — list devices entities
///
    virtual HandlerResult listDevices(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("devices", "devices");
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
/// CRUD handler for createDevice — create a new devices entity
///
    virtual HandlerResult createDevice(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateDeviceRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("devices", "devices", id);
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
/// CRUD handler for getDevice — get a single devices entity
///
    virtual HandlerResult getDevice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("devices", "devices", id);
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
/// CRUD handler for updateDevice — update an existing devices entity
///
    virtual HandlerResult updateDevice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("devices", "devices", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateDeviceRequestSchema, requestBody, false);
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
/// CRUD handler for deleteDevice — delete a devices entity
///
    virtual HandlerResult deleteDevice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("devices", "devices", id);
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

///
/// Fallback handler for sendDeviceCommand — operation type not recognized
///
    virtual HandlerResult sendDeviceCommand(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        return HandlerResult::Failure(ResultCategory::NotFound,
            R"({"error":{"code":"INVALID_PATH","message":"Operation not supported"}})");
    }

    virtual void RegisterStubHandlers(PluginManager* pm)
    {
        pm->RegisterTypedHandler("GET", "/api/v1/devices", "listDevices",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listDevices(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/devices", "createDevice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createDevice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/devices/{deviceId}", "getDevice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getDevice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/devices/{deviceId}", "updateDevice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateDevice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/devices/{deviceId}", "deleteDevice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteDevice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/devices/{deviceId}/commands", "sendDeviceCommand",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return sendDeviceCommand(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of createDevice from the spec, checked before anything is stored
    static constexpr const char* kCreateDeviceRequestSchema = R"json({"type":"object","required":["name","type","status"],"properties":{"name":{"type":"string"},"type":{"type":"string","enum":["printer","kds","scanner","cash_drawer","tablet","scale","display","sensor","other"]},"status":{"type":"string","enum":["online","offline","disabled","error"]},"local_node_id":{"type":"string","nullable":true},"capabilities":{"type":"array","items":{"type":"string"}}}})json";

    /// Request schema of updateDevice from the spec, checked before anything is stored
    static constexpr const char* kUpdateDeviceRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"type":{"type":"string","enum":["printer","kds","scanner","cash_drawer","tablet","scale","display","sensor","other"]},"status":{"type":"string","enum":["online","offline","disabled","error"]},"local_node_id":{"type":"string","nullable":true},"capabilities":{"type":"array","items":{"type":"string"}}}})json";

    ~DevicesPlugin() override = default;

    std::string GetName() override { return "Devices"; }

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

#endif // DEVICES_PLUGIN_HPP
