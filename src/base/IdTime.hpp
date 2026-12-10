/**
 * @file       IdTime.hpp
 * @brief      Portable identifier and UTC timestamp helpers
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#ifndef GNUS_BASE_IDTIME_HPP
#define GNUS_BASE_IDTIME_HPP

#include <chrono>
#include <string>

namespace gnus::base
{

///
/// Generate a random identifier in the canonical UUID v4 text form
/// (8-4-4-4-12 lowercase hex), so the value satisfies format: uuid.
/// Storage keys strip the hyphens; everywhere else the id travels
/// as-is. Thread-safe.
/// @return A fresh v4-shaped hyphenated identifier
///
std::string GenerateUuid();

///
/// Format a time point as a UTC ISO 8601 timestamp
/// (YYYY-MM-DDTHH:MM:SSZ). Pure arithmetic on the epoch count — no OS
/// time call, so it compiles and behaves identically on every platform
/// the scaffold supports.
/// @param  when  The time point to format
/// @return The ISO 8601 UTC string
///
std::string FormatUtc(std::chrono::system_clock::time_point when);

///
/// Current UTC time, formatted as ISO 8601 (YYYY-MM-DDTHH:MM:SSZ).
/// @return The timestamp string
///
std::string UtcNow();

} // namespace gnus::base

#endif // GNUS_BASE_IDTIME_HPP
