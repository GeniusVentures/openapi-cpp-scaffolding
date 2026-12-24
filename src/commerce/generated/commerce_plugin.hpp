/**
 * @file       commerce_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Commerce
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from commerce_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef COMMERCE_PLUGIN_HPP
#define COMMERCE_PLUGIN_HPP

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
/// Auto-generated plugin class for Commerce.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class CommercePlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/invoices", "/api/v1/invoices/{invoiceId}", "/api/v1/orders", "/api/v1/orders/{orderId}", "/api/v1/orders/{orderId}/lines", "/api/v1/orders/{orderId}/lines/{lineId}", "/api/v1/payments", "/api/v1/payments/attempts/{attemptId}", "/api/v1/payments/intents", "/api/v1/payments/tender-preview", "/api/v1/payments/unresolved", "/api/v1/payments/webhooks", "/api/v1/payments/{paymentId}"}))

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
/// CRUD handler for listInvoices — list invoices entities
///
    virtual HandlerResult listInvoices(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("commerce", "invoices");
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
/// CRUD handler for createInvoice — create a new invoices entity
///
    virtual HandlerResult createInvoice(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateInvoiceRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "invoices", id);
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
/// CRUD handler for getInvoice — get a single invoices entity
///
    virtual HandlerResult getInvoice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "invoices", id);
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
/// CRUD handler for updateInvoice — update an existing invoices entity
///
    virtual HandlerResult updateInvoice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "invoices", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateInvoiceRequestSchema, requestBody, false);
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
/// CRUD handler for deleteInvoice — delete a invoices entity
///
    virtual HandlerResult deleteInvoice(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "invoices", id);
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
/// CRUD handler for listOrders — list orders entities
///
    virtual HandlerResult listOrders(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("commerce", "orders");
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
/// CRUD handler for createOrder — create a new orders entity
///
    virtual HandlerResult createOrder(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateOrderRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "orders", id);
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
/// CRUD handler for getOrder — get a single orders entity
///
    virtual HandlerResult getOrder(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "orders", id);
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
/// CRUD handler for updateOrder — update an existing orders entity
///
    virtual HandlerResult updateOrder(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "orders", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateOrderRequestSchema, requestBody, false);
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
/// CRUD handler for deleteOrder — delete a orders entity
///
    virtual HandlerResult deleteOrder(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "orders", id);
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
/// Fallback handler for addOrderLine — operation type not recognized
///
    virtual HandlerResult addOrderLine(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        return HandlerResult::Failure(ResultCategory::NotFound,
            R"({"error":{"code":"INVALID_PATH","message":"Operation not supported"}})");
    }

///
/// CRUD handler for updateOrderLine — update an existing lines entity
///
    virtual HandlerResult updateOrderLine(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "lines", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateOrderLineRequestSchema, requestBody, false);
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
/// CRUD handler for removeOrderLine — delete a lines entity
///
    virtual HandlerResult removeOrderLine(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "lines", id);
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
        return HandlerResult::Ok(R"({"deleted":true})");
    }

///
/// CRUD handler for listPayments — list payments entities
///
    virtual HandlerResult listPayments(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("commerce", "payments");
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
/// CRUD handler for createPayment — create a new payments entity
///
    virtual HandlerResult createPayment(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreatePaymentRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "payments", id);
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
/// CRUD handler for getPaymentAttempt — get a single attempts entity
///
    virtual HandlerResult getPaymentAttempt(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "attempts", id);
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
/// CRUD handler for commitTender — create a new intents entity
///
    virtual HandlerResult commitTender(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCommitTenderRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "intents", id);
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

///
/// CRUD handler for previewTender — create a new tender-preview entity
///
    virtual HandlerResult previewTender(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kPreviewTenderRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "tender-preview", id);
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

///
/// CRUD handler for listUnresolvedPaymentAttempts — list unresolved entities
///
    virtual HandlerResult listUnresolvedPaymentAttempts(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("commerce", "unresolved");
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
/// CRUD handler for receivePaymentWebhook — create a new webhooks entity
///
    virtual HandlerResult receivePaymentWebhook(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kReceivePaymentWebhookRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("commerce", "webhooks", id);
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

///
/// CRUD handler for getPayment — get a single payments entity
///
    virtual HandlerResult getPayment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "payments", id);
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
/// CRUD handler for updatePayment — update an existing payments entity
///
    virtual HandlerResult updatePayment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "payments", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdatePaymentRequestSchema, requestBody, false);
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
/// CRUD handler for deletePayment — delete a payments entity
///
    virtual HandlerResult deletePayment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("commerce", "payments", id);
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
        pm->RegisterTypedHandler("GET", "/api/v1/invoices", "listInvoices",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listInvoices(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/invoices", "createInvoice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createInvoice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/invoices/{invoiceId}", "getInvoice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getInvoice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/invoices/{invoiceId}", "updateInvoice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateInvoice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/invoices/{invoiceId}", "deleteInvoice",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteInvoice(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/orders", "listOrders",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listOrders(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/orders", "createOrder",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createOrder(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/orders/{orderId}", "getOrder",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getOrder(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/orders/{orderId}", "updateOrder",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateOrder(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/orders/{orderId}", "deleteOrder",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteOrder(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/orders/{orderId}/lines", "addOrderLine",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return addOrderLine(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/orders/{orderId}/lines/{lineId}", "updateOrderLine",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateOrderLine(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/orders/{orderId}/lines/{lineId}", "removeOrderLine",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return removeOrderLine(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/payments", "listPayments",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listPayments(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/payments", "createPayment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createPayment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/payments/attempts/{attemptId}", "getPaymentAttempt",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getPaymentAttempt(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/payments/intents", "commitTender",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return commitTender(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/payments/tender-preview", "previewTender",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return previewTender(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/payments/unresolved", "listUnresolvedPaymentAttempts",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listUnresolvedPaymentAttempts(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/payments/webhooks", "receivePaymentWebhook",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return receivePaymentWebhook(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/payments/{paymentId}", "getPayment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getPayment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/payments/{paymentId}", "updatePayment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updatePayment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/payments/{paymentId}", "deletePayment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deletePayment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of createInvoice from the spec, checked before anything is stored
    static constexpr const char* kCreateInvoiceRequestSchema = R"json({"type":"object","required":["customer_id","status","total"],"properties":{"customer_id":{"type":"string"},"status":{"type":"string","enum":["draft","sent","partially_paid","paid","void","overdue"]},"issued_at":{"type":"string","format":"date-time"},"due_at":{"type":"string","format":"date-time"},"total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"balance_due":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of updateInvoice from the spec, checked before anything is stored
    static constexpr const char* kUpdateInvoiceRequestSchema = R"json({"type":"object","properties":{"customer_id":{"type":"string"},"status":{"type":"string","enum":["draft","sent","partially_paid","paid","void","overdue"]},"issued_at":{"type":"string","format":"date-time"},"due_at":{"type":"string","format":"date-time"},"total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"balance_due":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of createOrder from the spec, checked before anything is stored
    static constexpr const char* kCreateOrderRequestSchema = R"json({"type":"object","required":["status","channel","fulfillment_type","total"],"properties":{"customer_id":{"type":"string","nullable":true},"status":{"type":"string","enum":["draft","pending","confirmed","in_progress","ready","fulfilled","cancelled","refunded"]},"table_id":{"type":"string","nullable":true},"tab_name":{"type":"string"},"channel":{"type":"string","enum":["pos","web","mobile","api","marketplace"]},"fulfillment_type":{"type":"string","enum":["pickup","delivery","dine_in","ship","service"]},"subtotal":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"discount_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tip_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"lines":{"type":"array","items":{"type":"object","required":["product_id","quantity","unit_price","line_total"],"properties":{"id":{"type":"string"},"product_id":{"type":"string"},"description":{"type":"string"},"quantity":{"type":"number"},"unit_price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"discount_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"line_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"modifiers":{"type":"array","items":{"type":"object"}},"seat":{"type":"integer","nullable":true}}}},"payment_status":{"type":"string","enum":["unpaid","partially_paid","paid","closed"]}}})json";

    /// Request schema of updateOrder from the spec, checked before anything is stored
    static constexpr const char* kUpdateOrderRequestSchema = R"json({"type":"object","properties":{"customer_id":{"type":"string","nullable":true},"status":{"type":"string","enum":["draft","pending","confirmed","in_progress","ready","fulfilled","cancelled","refunded"]},"channel":{"type":"string","enum":["pos","web","mobile","api","marketplace"]},"fulfillment_type":{"type":"string","enum":["pickup","delivery","dine_in","ship","service"]},"subtotal":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"discount_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tip_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"lines":{"type":"array","items":{"type":"object","required":["product_id","quantity","unit_price","line_total"],"properties":{"id":{"type":"string"},"product_id":{"type":"string"},"description":{"type":"string"},"quantity":{"type":"number"},"unit_price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"discount_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"line_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"modifiers":{"type":"array","items":{"type":"object"}},"seat":{"type":"integer","nullable":true}}}},"payment_status":{"type":"string","enum":["unpaid","partially_paid","paid","closed"]}}})json";

    /// Request schema of updateOrderLine from the spec, checked before anything is stored
    static constexpr const char* kUpdateOrderLineRequestSchema = R"json({"type":"object","required":["revision"],"properties":{"revision":{"type":"integer"},"product_id":{"type":"string"},"description":{"type":"string"},"quantity":{"type":"number"},"unit_price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"modifiers":{"type":"array","items":{"type":"object"}},"discount_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"tax_total":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of createPayment from the spec, checked before anything is stored
    static constexpr const char* kCreatePaymentRequestSchema = R"json({"type":"object","required":["provider","method","status","amount"],"properties":{"order_id":{"type":"string","nullable":true},"invoice_id":{"type":"string","nullable":true},"provider":{"type":"string"},"method":{"type":"string","enum":["card","cash","ach","wallet","gift_card","house_account","comp","other"]},"status":{"type":"string","enum":["requires_action","authorized","captured","failed","voided","refunded"]},"amount":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"provider_reference":{"type":"string"}}})json";

    /// Request schema of commitTender from the spec, checked before anything is stored
    static constexpr const char* kCommitTenderRequestSchema = R"json({"type":"object","required":["order_id","expected_revision","method","tendered","expected_accepted","expected_captured","expected_remaining_balance"],"properties":{"order_id":{"type":"string"},"expected_revision":{"type":"integer"},"method":{"type":"string","enum":["cash","card","gift_card","house_account"]},"provider_reference":{"type":"string"},"tendered":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"expected_accepted":{"type":"boolean"},"expected_captured":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"expected_remaining_balance":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"expected_tip":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"expected_change":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of previewTender from the spec, checked before anything is stored
    static constexpr const char* kPreviewTenderRequestSchema = R"json({"type":"object","required":["order_id","revision","method","tendered"],"properties":{"order_id":{"type":"string"},"revision":{"type":"integer"},"method":{"type":"string","enum":["cash","card","gift_card","house_account"]},"provider_reference":{"type":"string"},"tendered":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of receivePaymentWebhook from the spec, checked before anything is stored
    static constexpr const char* kReceivePaymentWebhookRequestSchema = R"json({"type":"object","required":["provider","webhook_id","event_type","amount","occurred_at"],"properties":{"provider":{"type":"string"},"webhook_id":{"type":"string"},"event_type":{"type":"string"},"attempt_id":{"type":"string","nullable":true},"idempotency_key":{"type":"string","nullable":true},"provider_reference":{"type":"string","nullable":true},"amount":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"occurred_at":{"type":"string","format":"date-time"}}})json";

    /// Request schema of updatePayment from the spec, checked before anything is stored
    static constexpr const char* kUpdatePaymentRequestSchema = R"json({"type":"object","properties":{"order_id":{"type":"string","nullable":true},"invoice_id":{"type":"string","nullable":true},"provider":{"type":"string"},"method":{"type":"string","enum":["card","cash","ach","wallet","gift_card","other"]},"status":{"type":"string","enum":["requires_action","authorized","captured","failed","voided","refunded"]},"amount":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"provider_reference":{"type":"string"}}})json";

    ~CommercePlugin() override = default;

    std::string GetName() override { return "Commerce"; }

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

#endif // COMMERCE_PLUGIN_HPP
