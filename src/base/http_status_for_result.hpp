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
/// Final contract table: Success Ok 200, Created 201, Accepted 202,
/// NoContent 204; InvalidArgument 400, Unauthenticated 401, PermissionDenied
/// 403, NotFound 404, Conflict 409, Unprocessable 422, ResourceExhausted 429,
/// InternalError 500, Unavailable 503.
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
            return boost::beast::http::status::ok;
        case SuccessVariant::Created:
            return boost::beast::http::status::created;
        case SuccessVariant::Accepted:
            return boost::beast::http::status::accepted;
        case SuccessVariant::NoContent:
            return boost::beast::http::status::no_content;
        default:
            return boost::beast::http::status::internal_server_error;
        }
    }

    switch (result.GetCategory())
    {
    case ResultCategory::InvalidArgument:
        return boost::beast::http::status::bad_request;
    case ResultCategory::Unauthenticated:
        return boost::beast::http::status::unauthorized;
    case ResultCategory::PermissionDenied:
        return boost::beast::http::status::forbidden;
    case ResultCategory::NotFound:
        return boost::beast::http::status::not_found;
    case ResultCategory::Conflict:
        return boost::beast::http::status::conflict;
    case ResultCategory::Unprocessable:
        return boost::beast::http::status::unprocessable_entity;
    case ResultCategory::ResourceExhausted:
        return boost::beast::http::status::too_many_requests;
    case ResultCategory::InternalError:
        return boost::beast::http::status::internal_server_error;
    case ResultCategory::Unavailable:
        return boost::beast::http::status::service_unavailable;
    case ResultCategory::Success:
    default:
        return boost::beast::http::status::internal_server_error;
    }
}

}  // namespace genius::os
