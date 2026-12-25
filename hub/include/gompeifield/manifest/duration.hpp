#pragma once

#include <chrono>
#include <optional>
#include <string_view>

namespace gompeifield::manifest {

// Parses a manifest duration ("500ms", "15s", "2m"). Returns nullopt for
// anything else, including values that would overflow.
std::optional<std::chrono::milliseconds> parseDuration(std::string_view text);

}  // namespace gompeifield::manifest
