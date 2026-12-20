/**
 * @file       HandlerResult.hpp
 * @brief      Transport-independent handler result — category, success variant, body
 * @date       2026-12-19
 *
 * A handler knows whether its work succeeded and, if so, which success shape
 * it produced (200/201/202/204); it also knows the category of any failure.
 * Keeping that classification on the handler result lets the HTTP transport
 * adapter map it to a status without re-parsing the serialized body. This
 * header deliberately depends only on the standard library: it crosses the
 * plugin dylib boundary and carries no HTTP, Boost, or JSON knowledge.
 */
#ifndef HANDLER_RESULT_HPP
#define HANDLER_RESULT_HPP

#include <cassert>
#include <cstdint>
#include <string>
#include <utility>

///
/// Semantic result category carried by a typed handler result.
/// Category-to-HTTP-status translation lives only in the transport adapter.
///
enum class ResultCategory : std::uint8_t
{
    Success = 0,
    InvalidArgument,
    Unauthenticated,
    PermissionDenied,
    NotFound,
    Conflict,
    Unprocessable,
    ResourceExhausted,
    InternalError,
    Unavailable,
};

///
/// Success response distinction established at the producing handler.
/// Only meaningful when the result category is Success.
///
enum class SuccessVariant : std::uint8_t
{
    Ok = 0,
    Created,
    Accepted,
    NoContent,
};

///
/// Transport-independent handler result: the semantic outcome (category and,
/// for success, variant) plus the serialized response body.
///
/// Built only through the static factories so a failure can never be
/// constructed with category Success and a NoContent result never carries a
/// body. LegacyBody() is the deprecated compatibility channel for the
/// unchanged std::string HandlerFn path: the transport adapter routes it
/// through the legacy body-based status mapping.
///
class HandlerResult
{
public:
    ///
    /// A successful response with the default 200 shape.
    /// @param body  Serialized response body
    ///
    static HandlerResult Ok(std::string body)
    {
        return HandlerResult(ResultCategory::Success, SuccessVariant::Ok, std::move(body), false);
    }

    ///
    /// A successful create response (201).
    /// @param body  Serialized response body
    ///
    static HandlerResult Created(std::string body)
    {
        return HandlerResult(ResultCategory::Success, SuccessVariant::Created, std::move(body), false);
    }

    ///
    /// A successful accepted response (202).
    /// @param body  Serialized response body
    ///
    static HandlerResult Accepted(std::string body)
    {
        return HandlerResult(ResultCategory::Success, SuccessVariant::Accepted, std::move(body), false);
    }

    ///
    /// A successful response with no content (204) and an empty body.
    ///
    static HandlerResult NoContent()
    {
        return HandlerResult(ResultCategory::Success, SuccessVariant::NoContent, std::string(), false);
    }

    ///
    /// A categorized failure carrying its error envelope verbatim.
    /// Failure(Success, ...) is a programmer error: asserted in debug builds
    /// and normalized to InternalError in release builds — never success.
    /// @param category  Semantic failure category
    /// @param body      Serialized error envelope
    ///
    static HandlerResult Failure(ResultCategory category, std::string body)
    {
        if (category == ResultCategory::Success)
        {
            assert(false && "HandlerResult::Failure requires a failure category");
            category = ResultCategory::InternalError;
        }
        return HandlerResult(category, SuccessVariant::Ok, std::move(body), false);
    }

    ///
    /// Deprecated compatibility channel for legacy string handlers only.
    /// Interpreted exclusively by the transport adapter's legacy branch.
    /// @param body  Body returned by the legacy HandlerFn
    ///
    static HandlerResult LegacyBody(std::string body)
    {
        return HandlerResult(ResultCategory::Success, SuccessVariant::Ok, std::move(body), true);
    }

    ///
    /// @return  Semantic result category (Success for a successful result)
    ///
    ResultCategory GetCategory() const noexcept
    {
        return m_category;
    }

    ///
    /// @return  Success variant (only meaningful when GetCategory() is Success)
    ///
    SuccessVariant GetSuccessVariant() const noexcept
    {
        return m_success;
    }

    ///
    /// @return  Serialized response body
    ///
    const std::string& GetBody() const noexcept
    {
        return m_body;
    }

    ///
    /// @return  true when this result came from a legacy string handler
    ///
    bool IsLegacy() const noexcept
    {
        return m_legacy;
    }

private:
    HandlerResult(ResultCategory category, SuccessVariant success, std::string body, bool legacy)
        : m_category(category)
        , m_success(success)
        , m_body(std::move(body))
        , m_legacy(legacy)
    {
    }

    ResultCategory m_category = ResultCategory::Success;
    SuccessVariant m_success = SuccessVariant::Ok;
    std::string m_body;
    bool m_legacy = false;

    /// Test accessor for the fail-closed unknown-enumerator branches; declared
    /// as a friend so the public factories stay the only construction path.
    friend struct HandlerResultTestAccess;
};

#endif  // HANDLER_RESULT_HPP
