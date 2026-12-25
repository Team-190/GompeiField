#pragma once

// The hub's config file (TOML), for installs where a service manager starts
// the hub: `gompeifieldd run --config <file>`. Every key is optional and
// matches a `run` option; options given on the command line win.
//
//   tools_dirs = ["/usr/lib/gompeifield/tools", "/var/lib/gompeifield/local-tools"]
//   data_dir   = "/var/lib/gompeifield"
//   bind       = "0.0.0.0"
//   http_port  = 5800
//   nt_port    = 5810
//   tls        = true
//   tls_cert   = "..."        # with tls_key; default: made in <data_dir>/tls
//   tls_key    = "..."
//   mdns       = true
//   autostart  = true
//   bundles_dir = "..."       # default: <data_dir>/bundles
//   python      = "/usr/bin/python3"   # runs tools with runtime = "python"
//   python_path = ["/usr/lib/gompeifield/python"]
//
// Paths may use ${NAME} for an environment variable (${ProgramData} on
// Windows) and are relative to the config file's directory.

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "gompeifield/hub/hub.hpp"

namespace gompeifield::hub {

// Applies the file to `options`. Returns an error message (naming the file
// and key) if the file can't be read or has a bad or unknown key.
std::optional<std::string> loadHubConfig(const std::filesystem::path& file, HubOptions& options);

// Same, from text; `baseDir` is where relative paths start. For tests.
std::optional<std::string> parseHubConfig(
    std::string_view text, const std::filesystem::path& baseDir, HubOptions& options,
    const std::function<std::optional<std::string>(const std::string&)>& getenv);

}  // namespace gompeifield::hub
