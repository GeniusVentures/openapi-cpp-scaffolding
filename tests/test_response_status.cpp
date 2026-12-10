/**
 * @file       test_response_status.cpp
 * @brief      Unit tests for routed-result wire-status resolution
 * @date       2026-12-10
 * @author     GeniusVentures
 */
#include "base/ResponseStatus.hpp"

#include <string>

#include <gtest/gtest.h>

namespace
{

const char *const kEnvelope =
    R"({"error":{"code":"NOT_FOUND","message":"Job not found"}})";

// An error envelope overrides a declared 201: HTTP 200, body kept.
TEST(ResponseStatusTest, EnvelopeWithDeclared201_Rides200WithBody)
{
    const gnus::http::WireResponse wire =
        gnus::http::ResolveWireResponse(201u, kEnvelope);
    EXPECT_EQ(wire.status, 200u);
    EXPECT_FALSE(wire.clearBody);
    EXPECT_FALSE(wire.clearContentType);
}

// An envelope beats a declared 204 too: the failure keeps its body.
TEST(ResponseStatusTest, EnvelopeWithDeclared204_Rides200WithBody)
{
    const gnus::http::WireResponse wire =
        gnus::http::ResolveWireResponse(204u, kEnvelope);
    EXPECT_EQ(wire.status, 200u);
    EXPECT_FALSE(wire.clearBody);
    EXPECT_FALSE(wire.clearContentType);
}

// A successful 204 goes out with no body and no Content-Type.
TEST(ResponseStatusTest, Declared204_ClearsBodyAndContentType)
{
    const gnus::http::WireResponse wire =
        gnus::http::ResolveWireResponse(204u, R"({"deleted":true})");
    EXPECT_EQ(wire.status, 204u);
    EXPECT_TRUE(wire.clearBody);
    EXPECT_TRUE(wire.clearContentType);
}

// A non-envelope 201 stays 201 with its body.
TEST(ResponseStatusTest, Declared201NoEnvelope_Stays201WithBody)
{
    const gnus::http::WireResponse wire =
        gnus::http::ResolveWireResponse(201u, R"({"id":"x"})");
    EXPECT_EQ(wire.status, 201u);
    EXPECT_FALSE(wire.clearBody);
    EXPECT_FALSE(wire.clearContentType);
}

TEST(ResponseStatusTest, IsErrorEnvelope_OnlyErrorShapeMatches)
{
    EXPECT_TRUE(gnus::http::IsErrorEnvelope(kEnvelope));
    EXPECT_FALSE(gnus::http::IsErrorEnvelope(""));
    EXPECT_FALSE(gnus::http::IsErrorEnvelope("not json"));
    EXPECT_FALSE(gnus::http::IsErrorEnvelope(R"({"error":"flat"})"));
    EXPECT_FALSE(gnus::http::IsErrorEnvelope(R"({"error":{"code":7}})"));
    EXPECT_FALSE(gnus::http::IsErrorEnvelope(R"({"data":[]})"));
}

} // namespace
