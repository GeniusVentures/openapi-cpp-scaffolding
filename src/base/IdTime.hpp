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
/// Generate a random identifier: 32 lowercase hex characters with the
/// UUID v4 version and variant nibbles set, so the value satisfies
/// format: uuid for strict clients (hyphen-free by storage-key
/// convention). Thread-safe.
/// @return A fresh v4-shaped hex identifier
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
