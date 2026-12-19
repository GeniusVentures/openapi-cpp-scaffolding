/**
 * @file       http_status_for_result.hpp
 * @brief      Typed handler result to HTTP status mapping for the response pipeline
 * @date       2026-12-19
 *
 * The transport adapter's sole status classifier. Typed results are mapped
 * by switching on their transport-independent category and success variant —
 * never by parsing the serialized body. Legacy string handlers (the
 * deprecated HandlerFn channel) still delegate to HttpStatusForBody through
 * the IsLegacy() branch.
 */
#pragma once

#include <boost/beast/http/status.hpp>

#include "base/http_error_status.hpp"
#include "singleton/HandlerResult.hpp"

namespace genius::os
{

///
/// Map a typed handler result to the HTTP status for the response.
///
/// Legacy results delegate to the unchanged body-based compatibility channel.
/// Typed results switch on the category/variant enumerators only; an unknown
/// category or variant fails closed to 500 internal_server_error.
///
/// STAGED TABLE (S-A/S-B, behavior-preserving): only Unauthenticated (401)
/// and PermissionDenied (403) refine the legacy 200 default; every other
/// failure category and every success variant maps to 200. Conflict -> 200 is
/// behavior-preserving for the scaffold because no scaffold handler emits
/// IDEMPOTENCY_KEY_REUSED (legacy handlers keep their 409 mapping through
/// HttpStatusForBody). The final contract table lands in S-C.
///
/// \param result  Handler result produced by PluginManager::RouteTyped
/// \return        The HTTP status the response pipeline should send
///
inline boost::beast::http::status HttpStatusForResult(const HandlerResult& result)
{
    if (result.IsLegacy())
    {
        return HttpStatusForBody(result.GetBody());
    }

    if (result.GetCategory() == ResultCategory::Success)
    {
        switch (result.GetSuccessVariant())
        {
        case SuccessVariant::Ok:
        case SuccessVariant::Created:
        case SuccessVariant::Accepted:
        case SuccessVariant::NoContent:
            return boost::beast::http::status::ok;
        default:
            return boost::beast::http::status::internal_server_error;
        }
    }

    switch (result.GetCategory())
    {
    case ResultCategory::Unauthenticated:
        return boost::beast::http::status::unauthorized;
    case ResultCategory::PermissionDenied:
        return boost::beast::http::status::forbidden;
    case ResultCategory::InvalidArgument:
    case ResultCategory::NotFound:
    case ResultCategory::Conflict:
    case ResultCategory::Unprocessable:
    case ResultCategory::ResourceExhausted:
    case ResultCategory::InternalError:
    case ResultCategory::Unavailable:
        return boost::beast::http::status::ok;
    case ResultCategory::Success:
    default:
        return boost::beast::http::status::internal_server_error;
    }
}

}  // namespace genius::os
