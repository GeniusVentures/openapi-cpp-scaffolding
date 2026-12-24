/**
 * @file       analytics_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Analytics
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from analytics_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef ANALYTICS_PLUGIN_HPP
#define ANALYTICS_PLUGIN_HPP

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
/// Auto-generated plugin class for Analytics.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class AnalyticsPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/analytics/query"}))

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
/// CRUD handler for analyticsQuery — create a new query entity
///
    virtual HandlerResult analyticsQuery(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kAnalyticsQueryRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("analytics", "query", id);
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
            return HandlerResult::Ok(requestData.dump());
        }
        catch (const json::parse_error&)
        {
            return HandlerResult::Failure(ResultCategory::InvalidArgument,
                R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})");
        }
    }

    virtual void RegisterStubHandlers(PluginManager* pm)
    {
        pm->RegisterTypedHandler("POST", "/api/v1/analytics/query", "analyticsQuery",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return analyticsQuery(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of analyticsQuery from the spec, checked before anything is stored
    static constexpr const char* kAnalyticsQueryRequestSchema = R"json({"type":"object","required":["metric"],"properties":{"metric":{"type":"string"},"dimensions":{"type":"array","items":{"type":"string"}},"filters":{"type":"object"},"time_range":{"type":"object","required":["starts_at","ends_at"],"properties":{"starts_at":{"type":"string","format":"date-time"},"ends_at":{"type":"string","format":"date-time"}}}}})json";

    ~AnalyticsPlugin() override = default;

    std::string GetName() override { return "Analytics"; }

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

#endif // ANALYTICS_PLUGIN_HPP
