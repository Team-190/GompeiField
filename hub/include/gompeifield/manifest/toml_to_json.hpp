#pragma once

#include <jsoncons/json.hpp>
#include <toml++/toml.hpp>

namespace gompeifield::manifest {

// Converts a parsed TOML document to JSON so it can be checked with JSON
// Schema (decision D3). Dates and times become RFC 3339-style strings.
jsoncons::json tomlToJson(const toml::table& table);

}  // namespace gompeifield::manifest
