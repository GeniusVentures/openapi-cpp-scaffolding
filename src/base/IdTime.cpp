/**
 * @file       IdTime.cpp
 * @brief      Portable identifier and UTC timestamp helpers
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#include "base/IdTime.hpp"

#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>

namespace gnus::base
{
namespace
{

constexpr std::size_t kUuidHexLength = 32;
constexpr std::size_t kVersionNibbleIndex = 12;
constexpr std::size_t kVariantNibbleIndex = 16;
constexpr char kHexChars[] = "0123456789abcdef";
constexpr std::int64_t kSecondsPerDay = 86400;

///
/// Division truncated toward negative infinity, so day 0 is 1970-01-01
/// and pre-epoch seconds map to negative day counts correctly.
///
constexpr std::int64_t FloorDiv(const std::int64_t value,
                                const std::int64_t divisor) noexcept
{
    const std::int64_t quotient = value / divisor;
    const std::int64_t remainder = value % divisor;
    return (remainder != 0 && ((remainder < 0) != (divisor < 0)))
               ? (quotient - 1)
               : quotient;
}

///
/// Day count since 1970-01-01 to a civil date (Howard Hinnant's
/// civil_from_days). Proleptic Gregorian, valid across the int64 second
/// range the clock can produce.
///
void CivilFromDays(const std::int64_t days, std::int64_t& year,
                   unsigned& month, unsigned& day) noexcept
{
    const std::int64_t shifted = days + 719468;
    const std::int64_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    const unsigned dayOfEra =
        static_cast<unsigned>(shifted - era * 146097); // [0, 146096]
    const unsigned yearOfEra =
        (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) /
        365; // [0, 399]
    const std::int64_t eraYear =
        static_cast<std::int64_t>(yearOfEra) + era * 400;
    const unsigned dayOfYear =
        dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100); // [0, 365]
    const unsigned monthPattern = (5 * dayOfYear + 2) / 153;             // [0, 11]
    day = dayOfYear - (153 * monthPattern + 2) / 5 + 1;                  // [1, 31]
    month = (monthPattern < 10) ? (monthPattern + 3) : (monthPattern - 9); // [1, 12]
    year = (month <= 2) ? (eraYear + 1) : eraYear;
}

} // namespace

std::string GenerateUuid()
{
    static thread_local std::mt19937 rng(std::random_device{}());
    static thread_local std::uniform_int_distribution<int> dist(0, 15);

    std::string id;
    id.reserve(kUuidHexLength);
    for (std::size_t i = 0; i < kUuidHexLength; ++i)
    {
        id += kHexChars[static_cast<std::size_t>(dist(rng))];
    }
    // UUID v4 shape: version nibble fixed, variant nibble in 8..b.
    id[kVersionNibbleIndex] = '4';
    id[kVariantNibbleIndex] = kHexChars[8 + (dist(rng) & 0x3)];
    return id;
}

std::string FormatUtc(const std::chrono::system_clock::time_point when)
{
    const std::int64_t seconds = std::chrono::duration_cast<std::chrono::seconds>(
                                     when.time_since_epoch())
                                     .count();
    const std::int64_t days = FloorDiv(seconds, kSecondsPerDay);
    const std::int64_t daySeconds = seconds - days * kSecondsPerDay;

    std::int64_t year = 0;
    unsigned month = 0;
    unsigned day = 0;
    CivilFromDays(days, year, month, day);
    const unsigned hour = static_cast<unsigned>(daySeconds / 3600);
    const unsigned minute = static_cast<unsigned>((daySeconds % 3600) / 60);
    const unsigned second = static_cast<unsigned>(daySeconds % 60);

    std::ostringstream oss;
    oss << std::setfill('0') << std::setw(4) << year << '-' << std::setw(2)
        << month << '-' << std::setw(2) << day << 'T' << std::setw(2) << hour
        << ':' << std::setw(2) << minute << ':' << std::setw(2) << second
        << 'Z';
    return oss.str();
}

std::string UtcNow()
{
    return FormatUtc(std::chrono::system_clock::now());
}

} // namespace gnus::base
