/**
 * @file       test_handler_result.cpp
 * @brief      Typed handler result contract tests — categories, success
 *             variants, legacy compatibility, typed registration/dispatch
 * @date       2026-12-19
 */

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

#include <boost/beast/http/status.hpp>

#include "base/http_error_status.hpp"
#include "base/http_status_for_result.hpp"
#include "singleton/HandlerResult.hpp"
#include "singleton/PluginManager.hpp"

/// Test accessor for the fail-closed unknown-enumerator branches; friendship
/// is declared in HandlerResult.hpp so the public factories stay the only
/// construction path in production code.
struct HandlerResultTestAccess
{
    static HandlerResult WithVariant(HandlerResult result, SuccessVariant variant)
    {
        result.m_success = variant;
        return result;
    }
};

namespace
{

using genius::os::HttpStatusForBody;
using genius::os::HttpStatusForResult;
using Status = boost::beast::http::status;

constexpr std::uint8_t kUnknownEnumerator = 255;

// ============================================================================
// Typed status mapping — zero body parsing on the typed path
// ============================================================================

TEST(HandlerResultStatus, DecoySuccessBodiesStayOk)
{
    // Success bodies carrying error-like fields must never be parsed for
    // status on the typed path: the category was already known to the
    // producer.
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok(R"({"error":{"code":"INVALID_TOKEN","message":"decoy"}})")),
              Status::ok);
    EXPECT_EQ(
        HttpStatusForResult(HandlerResult::Ok(R"({"error":{"code":"IDEMPOTENCY_KEY_REUSED","message":"decoy"}})")),
        Status::ok);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok(R"({"error":{"code":"FORBIDDEN","message":"decoy"}})")),
              Status::ok);
}

TEST(HandlerResultStatus, NonJsonAndEmptySuccessBodiesStayOk)
{
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok("not json at all")), Status::ok);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok("<html>body</html>")), Status::ok);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok("")), Status::ok);
}

TEST(HandlerResultStatus, SuccessVariantsMapToDeclaredStatuses)
{
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Ok("{}")), Status::ok);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Created("{}")), Status::created);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Accepted("{}")), Status::accepted);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::NoContent()), Status::no_content);
    EXPECT_TRUE(HandlerResult::NoContent().GetBody().empty());
}

TEST(HandlerResultStatus, FailureCategoriesMapToContractStatuses)
{
    const std::string envelope = R"({"error":{"code":"X","message":"y"}})";
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::InvalidArgument, envelope)),
              Status::bad_request);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::Unauthenticated, envelope)),
              Status::unauthorized);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::PermissionDenied, envelope)),
              Status::forbidden);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::NotFound, envelope)), Status::not_found);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::Conflict, envelope)), Status::conflict);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::Unprocessable, envelope)),
              Status::unprocessable_entity);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::ResourceExhausted, envelope)),
              Status::too_many_requests);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::InternalError, envelope)),
              Status::internal_server_error);
    EXPECT_EQ(HttpStatusForResult(HandlerResult::Failure(ResultCategory::Unavailable, envelope)),
              Status::service_unavailable);
}

TEST(HandlerResultStatus, MultipleBusinessCodesShareOneCategory)
{
    const HandlerResult invalidRequest = HandlerResult::Failure(
        ResultCategory::InvalidArgument, R"({"error":{"code":"INVALID_REQUEST","message":"Email is required"}})");
    const HandlerResult parseError = HandlerResult::Failure(
        ResultCategory::InvalidArgument, R"({"error":{"code":"PARSE_ERROR","message":"Invalid JSON body"}})");
    EXPECT_EQ(HttpStatusForResult(invalidRequest), Status::bad_request);
    EXPECT_EQ(HttpStatusForResult(parseError), Status::bad_request);

    const HandlerResult notFound = HandlerResult::Failure(
        ResultCategory::NotFound, R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})");
    const HandlerResult invalidKey = HandlerResult::Failure(
        ResultCategory::NotFound, R"({"error":{"code":"INVALID_KEY","message":"Invalid entity ID"}})");
    EXPECT_EQ(HttpStatusForResult(notFound), Status::not_found);
    EXPECT_EQ(HttpStatusForResult(invalidKey), Status::not_found);

    const HandlerResult storageError = HandlerResult::Failure(
        ResultCategory::InternalError, R"({"error":{"code":"STORAGE_ERROR","message":"Failed to store entity"}})");
    const HandlerResult tokenMintFailed = HandlerResult::Failure(
        ResultCategory::InternalError, R"({"error":{"code":"TOKEN_MINT_FAILED","message":"Failed to create token"}})");
    EXPECT_EQ(HttpStatusForResult(storageError), Status::internal_server_error);
    EXPECT_EQ(HttpStatusForResult(tokenMintFailed), Status::internal_server_error);
}

TEST(HandlerResultStatus, UnknownCategoryAndVariantFailClosed)
{
    const HandlerResult unknownCategory = HandlerResult::Failure(static_cast<ResultCategory>(kUnknownEnumerator), "{}");
    EXPECT_EQ(HttpStatusForResult(unknownCategory), Status::internal_server_error);

    const HandlerResult unknownVariant =
        HandlerResultTestAccess::WithVariant(HandlerResult::Ok("{}"), static_cast<SuccessVariant>(kUnknownEnumerator));
    EXPECT_EQ(HttpStatusForResult(unknownVariant), Status::internal_server_error);
}

TEST(HandlerResultStatus, FailureWithSuccessCategoryNeverYieldsSuccess)
{
#ifdef NDEBUG
    const HandlerResult normalized = HandlerResult::Failure(ResultCategory::Success, "{}");
    EXPECT_EQ(normalized.GetCategory(), ResultCategory::InternalError);
    EXPECT_EQ(HttpStatusForResult(normalized), Status::internal_server_error);
#else
    // Debug builds assert the programmer error before returning anything.
    EXPECT_DEBUG_DEATH(HandlerResult::Failure(ResultCategory::Success, "{}"), "");
#endif
}

// ============================================================================
// Legacy compatibility channel
// ============================================================================

TEST(HandlerResultLegacy, LegacyBodiesKeepBodyBasedStatusMapping)
{
    PluginManager pm;
    const std::string reused =
        R"({"error":{"code":"IDEMPOTENCY_KEY_REUSED","message":"Idempotency-Key reused with a different payload"}})";
    pm.RegisterHandler(
        "POST",
        "/api/legacy/reused",
        "reused",
        [reused](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return reused;
        },
        "Legacy",
        kOverrideHandlerPriority);
    pm.RegisterHandler(
        "GET",
        "/api/legacy/invalid-token",
        "invalid_token",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return R"({"error":{"code":"INVALID_TOKEN","message":"Token is invalid or expired"}})";
        },
        "Legacy",
        kOverrideHandlerPriority);
    pm.RegisterHandler(
        "GET",
        "/api/legacy/forbidden",
        "forbidden",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return R"({"error":{"code":"FORBIDDEN","message":"Denied"}})";
        },
        "Legacy",
        kOverrideHandlerPriority);
    pm.RegisterHandler(
        "GET",
        "/api/legacy/plain",
        "plain",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return "plain body";
        },
        "Legacy",
        kOverrideHandlerPriority);

    const HandlerResult reusedResult = pm.RouteTyped(RequestContext{}, "POST", "/api/legacy/reused", "{}");
    EXPECT_TRUE(reusedResult.IsLegacy());
    EXPECT_EQ(reusedResult.GetBody(), reused);
    EXPECT_EQ(HttpStatusForResult(reusedResult), Status::conflict);
    EXPECT_EQ(HttpStatusForBody(reused), Status::conflict);
    EXPECT_EQ(pm.Route(RequestContext{}, "POST", "/api/legacy/reused", "{}"), reused);

    EXPECT_EQ(HttpStatusForResult(pm.RouteTyped(RequestContext{}, "GET", "/api/legacy/invalid-token", "{}")),
              Status::unauthorized);
    EXPECT_EQ(HttpStatusForResult(pm.RouteTyped(RequestContext{}, "GET", "/api/legacy/forbidden", "{}")),
              Status::forbidden);
    EXPECT_EQ(HttpStatusForResult(pm.RouteTyped(RequestContext{}, "GET", "/api/legacy/plain", "{}")), Status::ok);
}

TEST(HandlerResultLegacy, EmptyLegacyBodyPreservesEmptyStringSentinel)
{
    PluginManager pm;
    pm.RegisterHandler(
        "GET",
        "/api/legacy/empty",
        "empty",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return "";
        },
        "Legacy",
        kStubHandlerPriority);

    const HandlerResult result = pm.RouteTyped(RequestContext{}, "GET", "/api/legacy/empty", "{}");
    EXPECT_TRUE(result.IsLegacy());
    EXPECT_TRUE(result.GetBody().empty());
    EXPECT_TRUE(pm.Route(RequestContext{}, "GET", "/api/legacy/empty", "{}").empty());
}

// ============================================================================
// Typed registration and dispatch parity
// ============================================================================

TEST(HandlerResultRouting, DirectPathMatchReturnsTypedResult)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "POST",
        "/api/typed/items",
        "create_item",
        [](const RequestContext&, const std::string&, const std::string&, const std::string& body) -> HandlerResult
        {
            return HandlerResult::Ok("{\"echo\":" + body + "}");
        },
        "Typed",
        kStubHandlerPriority);

    const HandlerResult result = pm.RouteTyped(RequestContext{}, "POST", "/api/typed/items", R"({"a":1})");
    EXPECT_FALSE(result.IsLegacy());
    EXPECT_EQ(result.GetCategory(), ResultCategory::Success);
    EXPECT_EQ(result.GetSuccessVariant(), SuccessVariant::Ok);
    EXPECT_EQ(result.GetBody(), R"({"echo":{"a":1}})");
    EXPECT_EQ(pm.Route(RequestContext{}, "POST", "/api/typed/items", R"({"a":1})"), R"({"echo":{"a":1}})");
}

TEST(HandlerResultRouting, SamePathSamePriorityOverwrites)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "POST",
        "/api/typed/overwrite",
        "do_thing",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("first");
        },
        "Typed",
        kStubHandlerPriority);
    pm.RegisterTypedHandler(
        "POST",
        "/api/typed/overwrite",
        "do_thing",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("second");
        },
        "Typed",
        kStubHandlerPriority);

    EXPECT_EQ(pm.GetHandlerCount(), 1);
    EXPECT_EQ(pm.Route(RequestContext{}, "POST", "/api/typed/overwrite", "{}"), "second");
}

TEST(HandlerResultRouting, ReregisteredPatternHandlerWinsViaPatternRoute)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/items/{id}",
        "get_item",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("stale");
        },
        "Typed",
        kStubHandlerPriority);
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/items/{id}",
        "get_item",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("fresh");
        },
        "Typed",
        kStubHandlerPriority);

    EXPECT_EQ(pm.GetHandlerCount(), 1);
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/typed/items/item-42", "{}"), "fresh");
}

TEST(HandlerResultRouting, HighestPriorityHandlerWinsAcrossRegistrations)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/priority",
        "do_thing_v1",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("v1");
        },
        "Typed",
        100);
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/priority",
        "do_thing_v2",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("v2");
        },
        "Typed",
        200);

    EXPECT_EQ(pm.GetHandlerCount(), 2);
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/typed/priority", "{}"), "v2");
}

TEST(HandlerResultRouting, PatternMatchesConcreteIdAtStubPriority)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/things/{id}",
        "get_thing",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("thing");
        },
        "Typed",
        kStubHandlerPriority);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/typed/things/thing-1", "{}"), "thing");
    EXPECT_TRUE(pm.Route(RequestContext{}, "GET", "/api/typed/things/thing-1/extra", "{}").empty());
}

TEST(HandlerResultRouting, ExactMatchBeatsHigherPriorityPattern)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/exact",
        "exact",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("exact");
        },
        "Typed",
        kStubHandlerPriority);
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/{id}",
        "pattern",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Ok("pattern");
        },
        "Typed",
        kOverrideHandlerPriority);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/typed/exact", "{}"), "exact");
}

TEST(HandlerResultRouting, TypedAndLegacyHandlersSharePriorityDispatch)
{
    PluginManager pm;
    pm.RegisterHandler(
        "GET",
        "/api/typed/mixed",
        "legacy",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string
        {
            return "legacy";
        },
        "Legacy",
        kStubHandlerPriority);
    pm.RegisterTypedHandler(
        "GET",
        "/api/typed/mixed",
        "typed",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::Failure(ResultCategory::NotFound,
                                          R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})");
        },
        "Typed",
        kOverrideHandlerPriority);

    const HandlerResult result = pm.RouteTyped(RequestContext{}, "GET", "/api/typed/mixed", "{}");
    EXPECT_FALSE(result.IsLegacy());
    EXPECT_EQ(result.GetCategory(), ResultCategory::NotFound);
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/typed/mixed", "{}"),
              R"({"error":{"code":"NOT_FOUND","message":"Entity not found"}})");
}

TEST(HandlerResultRouting, NoMatchReturnsNotFoundWithEmptyBody)
{
    PluginManager pm;
    const HandlerResult result = pm.RouteTyped(RequestContext{}, "GET", "/api/typed/missing", "{}");
    EXPECT_FALSE(result.IsLegacy());
    EXPECT_EQ(result.GetCategory(), ResultCategory::NotFound);
    EXPECT_TRUE(result.GetBody().empty());
    EXPECT_EQ(HttpStatusForResult(result), Status::not_found);
    EXPECT_TRUE(pm.Route(RequestContext{}, "GET", "/api/typed/missing", "{}").empty());
}

TEST(HandlerResultRouting, NullHandlerRegistrationIsRejected)
{
    PluginManager pm;
    TypedHandlerFn emptyTyped;
    HandlerFn emptyLegacy;
    pm.RegisterTypedHandler("GET", "/api/typed/null", "null_typed", emptyTyped, "Typed", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/typed/null-legacy", "null_legacy", emptyLegacy, "Legacy", kStubHandlerPriority);
    EXPECT_EQ(pm.GetHandlerCount(), 0);
}

TEST(HandlerResultRouting, NoContentBodyIsEmptyAndRouteReturnsEmpty)
{
    PluginManager pm;
    pm.RegisterTypedHandler(
        "DELETE",
        "/api/typed/items/{id}",
        "delete_item",
        [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> HandlerResult
        {
            return HandlerResult::NoContent();
        },
        "Typed",
        kStubHandlerPriority);

    const HandlerResult result = pm.RouteTyped(RequestContext{}, "DELETE", "/api/typed/items/1", "");
    EXPECT_EQ(result.GetCategory(), ResultCategory::Success);
    EXPECT_EQ(result.GetSuccessVariant(), SuccessVariant::NoContent);
    EXPECT_TRUE(result.GetBody().empty());
    EXPECT_TRUE(pm.Route(RequestContext{}, "DELETE", "/api/typed/items/1", "").empty());
}

}  // namespace
