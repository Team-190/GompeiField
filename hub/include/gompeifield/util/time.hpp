#pragma once

#include <chrono>
#include <string>

namespace gompeifield::util {

// UTC time as RFC 3339 with milliseconds: "2026-12-24T18:04:05.123Z".
// Fixed width, so these strings sort in time order.
std::string formatRfc3339(std::chrono::system_clock::time_point time);
std::string nowRfc3339();

}  // namespace gompeifield::util

#include <optional>
#include <string_view>

namespace gompeifield::util {

// Parses RFC 3339 date-times ("2026-12-24T18:04:05Z", "...05.5+01:00").
// Returns nullopt for anything else.
std::optional<std::chrono::system_clock::time_point> parseRfc3339(std::string_view text);

}  // namespace gompeifield::util
