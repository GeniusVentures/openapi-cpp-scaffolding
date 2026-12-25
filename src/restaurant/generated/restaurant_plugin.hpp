/**
 * @file       restaurant_plugin.hpp
 * @brief      Auto-generated OOP plugin wrapper for AI-Native Business OS API - Restaurant
 * @date       auto-generated
 *
 * DO NOT EDIT — regenerated from restaurant_openapi.json
 *
 * Handler stubs are protected virtual instance methods. Storage is
 * a protected instance member (m_storage). Initialize() delegates
 * handler registration to the overridable RegisterStubHandlers().
 */

#ifndef RESTAURANT_PLUGIN_HPP
#define RESTAURANT_PLUGIN_HPP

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
/// Auto-generated plugin class for Restaurant.
/// Derive from this class to override individual handlers without
/// editing this generated file.
///
class RestaurantPlugin : public IPlugin
{
protected:
    static constexpr unsigned int kDefaultPluginPriority  = 100;
    static constexpr unsigned int kDefaultPaginationLimit = 50;
    static constexpr unsigned int kUuidHexLength         = 32;
    static constexpr uint8_t      kHexDigitMax           = 15;
    static constexpr char         kPathSeparator         = '/';

    IStorageEngine* m_storage = nullptr;

    REGISTER_PLUGIN(kDefaultPluginPriority, ({"/api/v1/restaurant/checks", "/api/v1/restaurant/checks/{checkId}", "/api/v1/restaurant/checks/{checkId}/lines/{lineId}", "/api/v1/restaurant/delivery-assignments", "/api/v1/restaurant/delivery-assignments/{deliveryAssignmentId}", "/api/v1/restaurant/ingredients", "/api/v1/restaurant/ingredients/{ingredientId}", "/api/v1/restaurant/kds/board", "/api/v1/restaurant/kitchen-tickets", "/api/v1/restaurant/kitchen-tickets/{kitchenTicketId}", "/api/v1/restaurant/menu-categories", "/api/v1/restaurant/menu-categories/{menuCategoryId}", "/api/v1/restaurant/menu-items", "/api/v1/restaurant/menu-items/{menuItemId}", "/api/v1/restaurant/menus", "/api/v1/restaurant/menus/{restaurantMenuId}", "/api/v1/restaurant/modifier-groups", "/api/v1/restaurant/modifier-groups/{modifierGroupId}", "/api/v1/restaurant/pos/capabilities", "/api/v1/restaurant/recipes", "/api/v1/restaurant/recipes/{recipeId}", "/api/v1/restaurant/riders", "/api/v1/restaurant/riders/{riderId}", "/api/v1/restaurant/tables", "/api/v1/restaurant/tables/{tableId}", "/api/v1/restaurant/tables/{tableId}/seat"}))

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
/// CRUD handler for getCheckByOrder — list checks entities
///
    virtual HandlerResult getCheckByOrder(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "checks");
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
/// CRUD handler for openCheck — create a new checks entity
///
    virtual HandlerResult openCheck(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kOpenCheckRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "checks", id);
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
/// CRUD handler for getCheck — get a single checks entity
///
    virtual HandlerResult getCheck(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "checks", id);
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
/// CRUD handler for updateCheckLine — update an existing lines entity
///
    virtual HandlerResult updateCheckLine(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "lines", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateCheckLineRequestSchema, requestBody, false);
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
/// CRUD handler for listDeliveryAssignments — list delivery-assignments entities
///
    virtual HandlerResult listDeliveryAssignments(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "delivery-assignments");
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
/// CRUD handler for createDeliveryAssignment — create a new delivery-assignments entity
///
    virtual HandlerResult createDeliveryAssignment(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateDeliveryAssignmentRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "delivery-assignments", id);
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
/// CRUD handler for getDeliveryAssignment — get a single delivery-assignments entity
///
    virtual HandlerResult getDeliveryAssignment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "delivery-assignments", id);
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
/// CRUD handler for updateDeliveryAssignment — update an existing delivery-assignments entity
///
    virtual HandlerResult updateDeliveryAssignment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "delivery-assignments", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateDeliveryAssignmentRequestSchema, requestBody, false);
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
/// CRUD handler for deleteDeliveryAssignment — delete a delivery-assignments entity
///
    virtual HandlerResult deleteDeliveryAssignment(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "delivery-assignments", id);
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
/// CRUD handler for listIngredients — list ingredients entities
///
    virtual HandlerResult listIngredients(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "ingredients");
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
/// CRUD handler for createIngredient — create a new ingredients entity
///
    virtual HandlerResult createIngredient(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateIngredientRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "ingredients", id);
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
/// CRUD handler for getIngredient — get a single ingredients entity
///
    virtual HandlerResult getIngredient(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "ingredients", id);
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
/// CRUD handler for updateIngredient — update an existing ingredients entity
///
    virtual HandlerResult updateIngredient(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "ingredients", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateIngredientRequestSchema, requestBody, false);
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
/// CRUD handler for deleteIngredient — delete a ingredients entity
///
    virtual HandlerResult deleteIngredient(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "ingredients", id);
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
/// CRUD handler for getKitchenBoard — list board entities
///
    virtual HandlerResult getKitchenBoard(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "board");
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
/// CRUD handler for listKitchenTickets — list kitchen-tickets entities
///
    virtual HandlerResult listKitchenTickets(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "kitchen-tickets");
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
/// CRUD handler for createKitchenTicket — create a new kitchen-tickets entity
///
    virtual HandlerResult createKitchenTicket(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateKitchenTicketRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "kitchen-tickets", id);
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
/// CRUD handler for getKitchenTicket — get a single kitchen-tickets entity
///
    virtual HandlerResult getKitchenTicket(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "kitchen-tickets", id);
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
/// CRUD handler for updateKitchenTicket — update an existing kitchen-tickets entity
///
    virtual HandlerResult updateKitchenTicket(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "kitchen-tickets", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateKitchenTicketRequestSchema, requestBody, false);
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
/// CRUD handler for deleteKitchenTicket — delete a kitchen-tickets entity
///
    virtual HandlerResult deleteKitchenTicket(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "kitchen-tickets", id);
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
/// CRUD handler for listMenuCategorys — list menu-categories entities
///
    virtual HandlerResult listMenuCategorys(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "menu-categories");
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
/// CRUD handler for createMenuCategory — create a new menu-categories entity
///
    virtual HandlerResult createMenuCategory(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateMenuCategoryRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "menu-categories", id);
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
/// CRUD handler for getMenuCategory — get a single menu-categories entity
///
    virtual HandlerResult getMenuCategory(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-categories", id);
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
/// CRUD handler for updateMenuCategory — update an existing menu-categories entity
///
    virtual HandlerResult updateMenuCategory(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-categories", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateMenuCategoryRequestSchema, requestBody, false);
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
/// CRUD handler for deleteMenuCategory — delete a menu-categories entity
///
    virtual HandlerResult deleteMenuCategory(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-categories", id);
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
/// CRUD handler for listMenuItems — list menu-items entities
///
    virtual HandlerResult listMenuItems(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "menu-items");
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
/// CRUD handler for createMenuItem — create a new menu-items entity
///
    virtual HandlerResult createMenuItem(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateMenuItemRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "menu-items", id);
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
/// CRUD handler for getMenuItem — get a single menu-items entity
///
    virtual HandlerResult getMenuItem(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-items", id);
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
/// CRUD handler for updateMenuItem — update an existing menu-items entity
///
    virtual HandlerResult updateMenuItem(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-items", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateMenuItemRequestSchema, requestBody, false);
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
/// CRUD handler for deleteMenuItem — delete a menu-items entity
///
    virtual HandlerResult deleteMenuItem(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menu-items", id);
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
/// CRUD handler for listRestaurantMenus — list menus entities
///
    virtual HandlerResult listRestaurantMenus(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "menus");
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
/// CRUD handler for createRestaurantMenu — create a new menus entity
///
    virtual HandlerResult createRestaurantMenu(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateRestaurantMenuRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "menus", id);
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
/// CRUD handler for getRestaurantMenu — get a single menus entity
///
    virtual HandlerResult getRestaurantMenu(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menus", id);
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
/// CRUD handler for updateRestaurantMenu — update an existing menus entity
///
    virtual HandlerResult updateRestaurantMenu(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menus", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateRestaurantMenuRequestSchema, requestBody, false);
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
/// CRUD handler for deleteRestaurantMenu — delete a menus entity
///
    virtual HandlerResult deleteRestaurantMenu(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "menus", id);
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
/// CRUD handler for listModifierGroups — list modifier-groups entities
///
    virtual HandlerResult listModifierGroups(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "modifier-groups");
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
/// CRUD handler for createModifierGroup — create a new modifier-groups entity
///
    virtual HandlerResult createModifierGroup(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateModifierGroupRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "modifier-groups", id);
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
/// CRUD handler for getModifierGroup — get a single modifier-groups entity
///
    virtual HandlerResult getModifierGroup(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "modifier-groups", id);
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
/// CRUD handler for updateModifierGroup — update an existing modifier-groups entity
///
    virtual HandlerResult updateModifierGroup(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "modifier-groups", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateModifierGroupRequestSchema, requestBody, false);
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
/// CRUD handler for deleteModifierGroup — delete a modifier-groups entity
///
    virtual HandlerResult deleteModifierGroup(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "modifier-groups", id);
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
/// CRUD handler for getPosCapabilities — list capabilities entities
///
    virtual HandlerResult getPosCapabilities(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "capabilities");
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
/// CRUD handler for listRecipes — list recipes entities
///
    virtual HandlerResult listRecipes(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "recipes");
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
/// CRUD handler for createRecipe — create a new recipes entity
///
    virtual HandlerResult createRecipe(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateRecipeRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "recipes", id);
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
/// CRUD handler for getRecipe — get a single recipes entity
///
    virtual HandlerResult getRecipe(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "recipes", id);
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
/// CRUD handler for updateRecipe — update an existing recipes entity
///
    virtual HandlerResult updateRecipe(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "recipes", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateRecipeRequestSchema, requestBody, false);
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
/// CRUD handler for deleteRecipe — delete a recipes entity
///
    virtual HandlerResult deleteRecipe(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "recipes", id);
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
/// CRUD handler for listRiders — list riders entities
///
    virtual HandlerResult listRiders(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "riders");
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
/// CRUD handler for createRider — create a new riders entity
///
    virtual HandlerResult createRider(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateRiderRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "riders", id);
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
/// CRUD handler for getRider — get a single riders entity
///
    virtual HandlerResult getRider(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "riders", id);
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
/// CRUD handler for updateRider — update an existing riders entity
///
    virtual HandlerResult updateRider(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "riders", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateRiderRequestSchema, requestBody, false);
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
/// CRUD handler for deleteRider — delete a riders entity
///
    virtual HandlerResult deleteRider(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "riders", id);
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
/// CRUD handler for listTables — list tables entities
///
    virtual HandlerResult listTables(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string prefix = KeyBuilder::MakePrefix("restaurant", "tables");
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
/// CRUD handler for createTable — create a new tables entity
///
    virtual HandlerResult createTable(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)
    {
        try
        {
            json requestData = json::parse(body);
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kCreateTableRequestSchema, requestData, true);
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

            auto keyResult = KeyBuilder::Build("restaurant", "tables", id);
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
/// CRUD handler for getTable — get a single tables entity
///
    virtual HandlerResult getTable(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "tables", id);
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
/// CRUD handler for updateTable — update an existing tables entity
///
    virtual HandlerResult updateTable(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "tables", id);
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
            const std::optional<std::string> refusal = genius::os::CheckRequestSchema(kUpdateTableRequestSchema, requestBody, false);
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
/// CRUD handler for deleteTable — delete a tables entity
///
    virtual HandlerResult deleteTable(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)
    {
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("restaurant", "tables", id);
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
/// Fallback handler for seatTable — operation type not recognized
///
    virtual HandlerResult seatTable(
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
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/checks", "getCheckByOrder",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getCheckByOrder(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/checks", "openCheck",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return openCheck(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/checks/{checkId}", "getCheck",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getCheck(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/checks/{checkId}/lines/{lineId}", "updateCheckLine",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateCheckLine(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/delivery-assignments", "listDeliveryAssignments",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listDeliveryAssignments(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/delivery-assignments", "createDeliveryAssignment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createDeliveryAssignment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/delivery-assignments/{deliveryAssignmentId}", "getDeliveryAssignment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getDeliveryAssignment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/delivery-assignments/{deliveryAssignmentId}", "updateDeliveryAssignment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateDeliveryAssignment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/delivery-assignments/{deliveryAssignmentId}", "deleteDeliveryAssignment",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteDeliveryAssignment(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/ingredients", "listIngredients",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listIngredients(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/ingredients", "createIngredient",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createIngredient(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/ingredients/{ingredientId}", "getIngredient",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getIngredient(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/ingredients/{ingredientId}", "updateIngredient",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateIngredient(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/ingredients/{ingredientId}", "deleteIngredient",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteIngredient(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/kds/board", "getKitchenBoard",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getKitchenBoard(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/kitchen-tickets", "listKitchenTickets",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listKitchenTickets(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/kitchen-tickets", "createKitchenTicket",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createKitchenTicket(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/kitchen-tickets/{kitchenTicketId}", "getKitchenTicket",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getKitchenTicket(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/kitchen-tickets/{kitchenTicketId}", "updateKitchenTicket",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateKitchenTicket(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/kitchen-tickets/{kitchenTicketId}", "deleteKitchenTicket",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteKitchenTicket(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menu-categories", "listMenuCategorys",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listMenuCategorys(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/menu-categories", "createMenuCategory",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createMenuCategory(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menu-categories/{menuCategoryId}", "getMenuCategory",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getMenuCategory(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/menu-categories/{menuCategoryId}", "updateMenuCategory",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateMenuCategory(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/menu-categories/{menuCategoryId}", "deleteMenuCategory",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteMenuCategory(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menu-items", "listMenuItems",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listMenuItems(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/menu-items", "createMenuItem",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createMenuItem(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menu-items/{menuItemId}", "getMenuItem",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getMenuItem(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/menu-items/{menuItemId}", "updateMenuItem",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateMenuItem(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/menu-items/{menuItemId}", "deleteMenuItem",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteMenuItem(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menus", "listRestaurantMenus",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listRestaurantMenus(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/menus", "createRestaurantMenu",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createRestaurantMenu(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/menus/{restaurantMenuId}", "getRestaurantMenu",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getRestaurantMenu(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/menus/{restaurantMenuId}", "updateRestaurantMenu",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateRestaurantMenu(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/menus/{restaurantMenuId}", "deleteRestaurantMenu",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteRestaurantMenu(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/modifier-groups", "listModifierGroups",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listModifierGroups(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/modifier-groups", "createModifierGroup",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createModifierGroup(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/modifier-groups/{modifierGroupId}", "getModifierGroup",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getModifierGroup(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/modifier-groups/{modifierGroupId}", "updateModifierGroup",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateModifierGroup(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/modifier-groups/{modifierGroupId}", "deleteModifierGroup",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteModifierGroup(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/pos/capabilities", "getPosCapabilities",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getPosCapabilities(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/recipes", "listRecipes",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listRecipes(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/recipes", "createRecipe",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createRecipe(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/recipes/{recipeId}", "getRecipe",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getRecipe(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/recipes/{recipeId}", "updateRecipe",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateRecipe(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/recipes/{recipeId}", "deleteRecipe",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteRecipe(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/riders", "listRiders",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listRiders(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/riders", "createRider",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createRider(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/riders/{riderId}", "getRider",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getRider(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/riders/{riderId}", "updateRider",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateRider(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/riders/{riderId}", "deleteRider",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteRider(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/tables", "listTables",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return listTables(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/tables", "createTable",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return createTable(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("GET", "/api/v1/restaurant/tables/{tableId}", "getTable",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return getTable(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("PATCH", "/api/v1/restaurant/tables/{tableId}", "updateTable",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return updateTable(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("DELETE", "/api/v1/restaurant/tables/{tableId}", "deleteTable",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return deleteTable(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
        pm->RegisterTypedHandler("POST", "/api/v1/restaurant/tables/{tableId}/seat", "seatTable",
            [this](const RequestContext& ctx, const std::string& m, const std::string& p, const std::string& b) {
                return seatTable(ctx, m, p, b);
            }, GetName(), kStubHandlerPriority);
    }

public:
    /// Request schema of openCheck from the spec, checked before anything is stored
    static constexpr const char* kOpenCheckRequestSchema = R"json({"type":"object","required":["order_id","lines"],"properties":{"order_id":{"type":"string"},"table_id":{"type":"string","nullable":true},"lines":{"type":"array","items":{"type":"object","required":["line","line_kind"],"properties":{"line":{"type":"object","required":["line_id"],"properties":{"line_id":{"type":"string"}}},"line_kind":{"type":"string","enum":["standard","custom"]},"name":{"type":"string"},"unit_price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"quantity":{"type":"number"},"seat":{"type":"integer","nullable":true},"note":{"type":"string","nullable":true},"hold":{"type":"boolean"},"course":{"type":"integer","nullable":true},"sent":{"type":"boolean"}}}},"status":{"type":"string","enum":["open","sent","paid","closed"]},"payment_status":{"type":"string","enum":["unpaid","partially_paid","paid"]}}})json";

    /// Request schema of updateCheckLine from the spec, checked before anything is stored
    static constexpr const char* kUpdateCheckLineRequestSchema = R"json({"type":"object","required":["expected_revision"],"properties":{"expected_revision":{"type":"integer"},"line_kind":{"type":"string","enum":["standard","custom"]},"name":{"type":"string"},"unit_price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"quantity":{"type":"number"},"seat":{"type":"integer","nullable":true},"note":{"type":"string","nullable":true},"hold":{"type":"boolean"},"course":{"type":"integer","nullable":true}}})json";

    /// Request schema of createDeliveryAssignment from the spec, checked before anything is stored
    static constexpr const char* kCreateDeliveryAssignmentRequestSchema = R"json({"type":"object","required":["order_id","status"],"properties":{"order_id":{"type":"string"},"rider_id":{"type":"string","nullable":true},"status":{"type":"string","enum":["unassigned","assigned","picked_up","en_route","delivered","failed","cancelled"]},"pickup_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"dropoff_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"estimated_delivery_at":{"type":"string","nullable":true,"format":"date-time"}}})json";

    /// Request schema of updateDeliveryAssignment from the spec, checked before anything is stored
    static constexpr const char* kUpdateDeliveryAssignmentRequestSchema = R"json({"type":"object","properties":{"order_id":{"type":"string"},"rider_id":{"type":"string","nullable":true},"status":{"type":"string","enum":["unassigned","assigned","picked_up","en_route","delivered","failed","cancelled"]},"pickup_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"dropoff_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"estimated_delivery_at":{"type":"string","nullable":true,"format":"date-time"}}})json";

    /// Request schema of createIngredient from the spec, checked before anything is stored
    static constexpr const char* kCreateIngredientRequestSchema = R"json({"type":"object","required":["name","unit"],"properties":{"inventory_item_id":{"type":"string"},"name":{"type":"string"},"unit":{"type":"string"},"cost":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of updateIngredient from the spec, checked before anything is stored
    static constexpr const char* kUpdateIngredientRequestSchema = R"json({"type":"object","properties":{"inventory_item_id":{"type":"string"},"name":{"type":"string"},"unit":{"type":"string"},"cost":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}}}})json";

    /// Request schema of createKitchenTicket from the spec, checked before anything is stored
    static constexpr const char* kCreateKitchenTicketRequestSchema = R"json({"type":"object","required":["order_id","station","status"],"properties":{"order_id":{"type":"string"},"table_id":{"type":"string","nullable":true},"station":{"type":"string"},"status":{"type":"string","enum":["queued","preparing","ready","served","cancelled"]},"priority":{"type":"string","enum":["normal","rush"]},"items":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"quantity":{"type":"number"},"menu_item_id":{"type":"string"},"line_id":{"type":"string"},"note":{"type":"string"},"seat":{"type":"integer","nullable":true},"modifiers":{"type":"array","items":{"type":"object","required":["name"],"properties":{"name":{"type":"string"},"quantity":{"type":"number"}}}},"hold":{"type":"boolean"},"course":{"type":"integer","nullable":true}}}},"reason_code":{"type":"string","enum":["kitchen_error"],"nullable":true}}})json";

    /// Request schema of updateKitchenTicket from the spec, checked before anything is stored
    static constexpr const char* kUpdateKitchenTicketRequestSchema = R"json({"type":"object","properties":{"order_id":{"type":"string"},"table_id":{"type":"string","nullable":true},"station":{"type":"string"},"status":{"type":"string","enum":["queued","preparing","ready","served","cancelled"]},"priority":{"type":"string","enum":["normal","rush"]},"items":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"quantity":{"type":"number"},"menu_item_id":{"type":"string"},"line_id":{"type":"string"},"note":{"type":"string"},"seat":{"type":"integer","nullable":true},"modifiers":{"type":"array","items":{"type":"object","required":["name"],"properties":{"name":{"type":"string"},"quantity":{"type":"number"}}}},"hold":{"type":"boolean"},"course":{"type":"integer","nullable":true}}}},"reason_code":{"type":"string","enum":["kitchen_error"],"nullable":true}}})json";

    /// Request schema of createMenuCategory from the spec, checked before anything is stored
    static constexpr const char* kCreateMenuCategoryRequestSchema = R"json({"type":"object","required":["menu_id","name"],"properties":{"menu_id":{"type":"string"},"name":{"type":"string"},"sort_order":{"type":"integer"},"status":{"type":"string","enum":["active","inactive"]}}})json";

    /// Request schema of updateMenuCategory from the spec, checked before anything is stored
    static constexpr const char* kUpdateMenuCategoryRequestSchema = R"json({"type":"object","properties":{"menu_id":{"type":"string"},"name":{"type":"string"},"sort_order":{"type":"integer"},"status":{"type":"string","enum":["active","inactive"]}}})json";

    /// Request schema of createMenuItem from the spec, checked before anything is stored
    static constexpr const char* kCreateMenuItemRequestSchema = R"json({"type":"object","required":["category_id","name","price","status"],"properties":{"category_id":{"type":"string"},"product_id":{"type":"string","nullable":true},"name":{"type":"string"},"description":{"type":"string"},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","sold_out","inactive"]},"allergens":{"type":"array","items":{"type":"string"}},"modifier_group_ids":{"type":"array","items":{"type":"string"}}}})json";

    /// Request schema of updateMenuItem from the spec, checked before anything is stored
    static constexpr const char* kUpdateMenuItemRequestSchema = R"json({"type":"object","properties":{"category_id":{"type":"string"},"product_id":{"type":"string","nullable":true},"name":{"type":"string"},"description":{"type":"string"},"price":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","sold_out","inactive"]},"allergens":{"type":"array","items":{"type":"string"}},"modifier_group_ids":{"type":"array","items":{"type":"string"}}}})json";

    /// Request schema of createRestaurantMenu from the spec, checked before anything is stored
    static constexpr const char* kCreateRestaurantMenuRequestSchema = R"json({"type":"object","required":["name","status"],"properties":{"name":{"type":"string"},"status":{"type":"string","enum":["draft","active","archived"]},"location_ids":{"type":"array","items":{"type":"string"}},"availability":{"type":"object"}}})json";

    /// Request schema of updateRestaurantMenu from the spec, checked before anything is stored
    static constexpr const char* kUpdateRestaurantMenuRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"status":{"type":"string","enum":["draft","active","archived"]},"location_ids":{"type":"array","items":{"type":"string"}},"availability":{"type":"object"}}})json";

    /// Request schema of createModifierGroup from the spec, checked before anything is stored
    static constexpr const char* kCreateModifierGroupRequestSchema = R"json({"type":"object","required":["name"],"properties":{"name":{"type":"string"},"min_selected":{"type":"integer"},"max_selected":{"type":"integer"},"required":{"type":"boolean"},"modifiers":{"type":"array","items":{"type":"object","required":["id","tenant_id","organization_id","created_at","updated_at","name","price_delta"],"properties":{"id":{"type":"string"},"tenant_id":{"type":"string"},"organization_id":{"type":"string"},"location_id":{"type":"string","nullable":true},"created_at":{"type":"string","format":"date-time"},"updated_at":{"type":"string","format":"date-time"},"deleted_at":{"type":"string","nullable":true,"format":"date-time"},"metadata":{"type":"object"},"name":{"type":"string"},"price_delta":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","inactive"]}}}}}})json";

    /// Request schema of updateModifierGroup from the spec, checked before anything is stored
    static constexpr const char* kUpdateModifierGroupRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"min_selected":{"type":"integer"},"max_selected":{"type":"integer"},"required":{"type":"boolean"},"modifiers":{"type":"array","items":{"type":"object","required":["id","tenant_id","organization_id","created_at","updated_at","name","price_delta"],"properties":{"id":{"type":"string"},"tenant_id":{"type":"string"},"organization_id":{"type":"string"},"location_id":{"type":"string","nullable":true},"created_at":{"type":"string","format":"date-time"},"updated_at":{"type":"string","format":"date-time"},"deleted_at":{"type":"string","nullable":true,"format":"date-time"},"metadata":{"type":"object"},"name":{"type":"string"},"price_delta":{"type":"object","required":["amount","currency"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"status":{"type":"string","enum":["active","inactive"]}}}}}})json";

    /// Request schema of createRecipe from the spec, checked before anything is stored
    static constexpr const char* kCreateRecipeRequestSchema = R"json({"type":"object","required":["menu_item_id","ingredients"],"properties":{"menu_item_id":{"type":"string"},"ingredients":{"type":"array","items":{"type":"object","required":["ingredient_id","quantity","unit"],"properties":{"ingredient_id":{"type":"string"},"quantity":{"type":"number"},"unit":{"type":"string"}}}}}})json";

    /// Request schema of updateRecipe from the spec, checked before anything is stored
    static constexpr const char* kUpdateRecipeRequestSchema = R"json({"type":"object","properties":{"menu_item_id":{"type":"string"},"ingredients":{"type":"array","items":{"type":"object","required":["ingredient_id","quantity","unit"],"properties":{"ingredient_id":{"type":"string"},"quantity":{"type":"number"},"unit":{"type":"string"}}}}}})json";

    /// Request schema of createRider from the spec, checked before anything is stored
    static constexpr const char* kCreateRiderRequestSchema = R"json({"type":"object","required":["person_id","status"],"properties":{"person_id":{"type":"string"},"status":{"type":"string","enum":["available","busy","offline","disabled"]},"current_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"vehicle_type":{"type":"string"}}})json";

    /// Request schema of updateRider from the spec, checked before anything is stored
    static constexpr const char* kUpdateRiderRequestSchema = R"json({"type":"object","properties":{"person_id":{"type":"string"},"status":{"type":"string","enum":["available","busy","offline","disabled"]},"current_location":{"type":"object","required":["latitude","longitude"],"properties":{"latitude":{"type":"number"},"longitude":{"type":"number"}}},"vehicle_type":{"type":"string"}}})json";

    /// Request schema of createTable from the spec, checked before anything is stored
    static constexpr const char* kCreateTableRequestSchema = R"json({"type":"object","required":["name","capacity","status"],"properties":{"name":{"type":"string"},"section":{"type":"string"},"capacity":{"type":"integer"},"status":{"type":"string","enum":["available","occupied","reserved","dirty","disabled"]},"asset_id":{"type":"string","nullable":true},"metadata":{"type":"object"},"pos_status":{"type":"string","enum":["empty","seated","linked","order_placed","order_served","ready_to_pay","payment_pending"]}}})json";

    /// Request schema of updateTable from the spec, checked before anything is stored
    static constexpr const char* kUpdateTableRequestSchema = R"json({"type":"object","properties":{"name":{"type":"string"},"section":{"type":"string"},"capacity":{"type":"integer"},"status":{"type":"string","enum":["available","occupied","reserved","dirty","disabled"]},"asset_id":{"type":"string","nullable":true},"metadata":{"type":"object"},"pos_status":{"type":"string","enum":["empty","seated","linked","order_placed","order_served","ready_to_pay","payment_pending"]}}})json";

    ~RestaurantPlugin() override = default;

    std::string GetName() override { return "Restaurant"; }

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

#endif // RESTAURANT_PLUGIN_HPP
