/**
 * @file       test_id_time.cpp
 * @brief      Unit tests for the shared id / UTC-time helper
 * @date       2026-12-10
 * @author     GeniusVentures
 */
#include "base/IdTime.hpp"

#include <chrono>
#include <cstdint>
#include <string>

#include <gtest/gtest.h>

namespace
{

/// A time point at an exact epoch-second boundary.
std::chrono::system_clock::time_point AtEpochSeconds(const std::int64_t seconds)
{
    return std::chrono::system_clock::time_point{} +
           std::chrono::seconds{seconds};
}

TEST(IdTimeTest, FormatUtc_Epoch)
{
    EXPECT_EQ(gnus::base::FormatUtc(AtEpochSeconds(0)), "1970-01-01T00:00:00Z");
}

// February 29th (2024 is a leap year) must land on the right civil date.
TEST(IdTimeTest, FormatUtc_LeapDay)
{
    EXPECT_EQ(gnus::base::FormatUtc(AtEpochSeconds(1709164800)),
              "2024-02-29T00:00:00Z");
}

TEST(IdTimeTest, FormatUtc_YearBoundary)
{
    EXPECT_EQ(gnus::base::FormatUtc(AtEpochSeconds(1735689599)),
              "2024-12-31T23:59:59Z");
    EXPECT_EQ(gnus::base::FormatUtc(AtEpochSeconds(1735689600)),
              "2025-01-01T00:00:00Z");
}

TEST(IdTimeTest, GenerateUuid_MatchesV4Pattern)
{
    for (int i = 0; i < 32; ++i)
    {
        const std::string id = gnus::base::GenerateUuid();
        ASSERT_EQ(id.size(), 36u);
        // Canonical 8-4-4-4-12 hyphen placement.
        EXPECT_EQ(id[8], '-');
        EXPECT_EQ(id[13], '-');
        EXPECT_EQ(id[18], '-');
        EXPECT_EQ(id[23], '-');
        // Lowercase hex only outside the hyphens.
        std::string hex;
        for (const char c : id)
        {
            if (c != '-')
            {
                hex += c;
            }
        }
        EXPECT_EQ(hex.size(), 32u);
        EXPECT_EQ(hex.find_first_not_of("0123456789abcdef"),
                  std::string::npos);
        // Version nibble is 4; variant nibble is 8, 9, a or b.
        EXPECT_EQ(id[14], '4');
        const char variant = id[19];
        EXPECT_TRUE(variant == '8' || variant == '9' || variant == 'a' ||
                    variant == 'b')
            << "variant nibble was '" << variant << "'";
    }
    // Fresh randomness per call.
    EXPECT_NE(gnus::base::GenerateUuid(), gnus::base::GenerateUuid());
}

TEST(IdTimeTest, UtcNow_ShapesAsIso8601Utc)
{
    const std::string stamp = gnus::base::UtcNow();
    ASSERT_EQ(stamp.size(), 20u);
    EXPECT_EQ(stamp[4], '-');
    EXPECT_EQ(stamp[7], '-');
    EXPECT_EQ(stamp[10], 'T');
    EXPECT_EQ(stamp[13], ':');
    EXPECT_EQ(stamp[16], ':');
    EXPECT_EQ(stamp.back(), 'Z');
}

} // namespace
