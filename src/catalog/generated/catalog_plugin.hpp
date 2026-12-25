/**
 * @file       catalog_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Catalog
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from catalog_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef CATALOG_PLUGIN_HPP
#define CATALOG_PLUGIN_HPP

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
/// Auto-generated plugin class for Catalog.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class CatalogPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/products", "/api/v1/products/{productId}", "/api/v1/services", "/api/v1/services/{serviceId}"}))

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
/// CRUD handler for listProducts — list products entities
///
    virtual HandlerResult listProducts(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("catalog", "products");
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
/// CRUD handler for createProduct — create a new products entity
///
    virtual HandlerResult createProduct(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateProductRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("catalog", "products", id);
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
/// CRUD handler for getProduct — get a single products entity
///
    virtual HandlerResult getProduct(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "products", id);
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
/// CRUD handler for updateProduct — update an existing products entity
///
    virtual HandlerResult updateProduct(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "products", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateProductRequestSchema, requestBody, false);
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
/// CRUD handler for deleteProduct — delete a products entity
///
    virtual HandlerResult deleteProduct(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "products", id);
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
/// CRUD handler for listServices — list services entities
///
    virtual HandlerResult listServices(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("catalog", "services");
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
/// CRUD handler for createService — create a new services entity
///
    virtual HandlerResult createService(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateServiceRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("catalog", "services", id);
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
/// CRUD handler for getService — get a single services entity
///
    virtual HandlerResult getService(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "services", id);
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
/// CRUD handler for updateService — update an existing services entity
///
    virtual HandlerResult updateService(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "services", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateServiceRequestSchema, requestBody, false);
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
/// CRUD handler for deleteService — delete a services entity
///
    virtual HandlerResult deleteService(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("catalog", "services", id);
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
        pm->RegisterTypedHandler("GET", "/api/v1/products", "listProducts",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listProducts(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/products", "createProduct",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createProduct(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/products/{productId}", "getProduct",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getProduct(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/products/{productId}", "updateProduct",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateProduct(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/products/{productId}", "deleteProduct",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteProduct(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/services", "listServices",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listServices(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/services", "createService",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createService(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/services/{serviceId}", "getService",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getService(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/services/{serviceId}", "updateService",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateService(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/services/{serviceId}", "deleteService",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteService(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of createProduct from the spec, checked before anything is stored
    static constexpr const char* kCreateProductRequestSchema = R"json({"type":"object","required":["name","type","status","price"],"properties":{"name":{"type":"string"},"sku":{"type":"string"},"type":{"type":"string","enum":["physical","digital","service","menu_item","bundle"]},"description":{"type":"string"},"status":{"type":"string","enum":["draft","active","archived"]},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_category_id":{"type":"string","nullable":true},"image":{"type":"object","required":["id","url"],"properties":{"id":{"type":"string"},"url":{"type":"string"},"mime_type":{"type":"string"},"size_bytes":{"type":"integer"},"checksum":{"type":"string","nullable":true}}}}})json";

    /// Request schema of updateProduct from the spec, checked before anything is stored
    static constexpr const char* kUpdateProductRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"sku":{"type":"string"},"type":{"type":"string","enum":["physical","digital","service","menu_item","bundle"]},"description":{"type":"string"},"status":{"type":"string","enum":["draft","active","archived"]},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_category_id":{"type":"string","nullable":true},"image":{"type":"object","required":["id","url"],"properties":{"id":{"type":"string"},"url":{"type":"string"},"mime_type":{"type":"string"},"size_bytes":{"type":"integer"},"checksum":{"type":"string","nullable":true}}}}})json";

    /// Request schema of createService from the spec, checked before anything is stored
    static constexpr const char* kCreateServiceRequestSchema = R"json({"type":"object","required":["name","duration_minutes","price"],"properties":{"name":{"type":"string"},"description":{"type":"string"},"duration_minutes":{"type":"integer"},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","inactive"]}}})json";

    /// Request schema of updateService from the spec, checked before anything is stored
    static constexpr const char* kUpdateServiceRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"description":{"type":"string"},"duration_minutes":{"type":"integer"},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","inactive"]}}})json";

    ~CatalogPlugin() override = default;

    std::string GetName() override { return "Catalog"; }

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

#endif // CATALOG_PLUGIN_HPP
