#include "gompeifield/hub/hub_config.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <toml++/toml.hpp>
#include <vector>

namespace gompeifield::hub {

namespace fs = std::filesystem;

namespace {

using Getenv = std::function<std::optional<std::string>(const std::string&)>;

// "${NAME}" -> the variable's value. Fails on an unset variable or an
// unclosed "${".
std::optional<std::string> expand(std::string_view text, const Getenv& getenv, std::string& error) {
  std::string out;
  std::size_t pos = 0;
  while (pos < text.size()) {
    const auto start = text.find("${", pos);
    if (start == std::string_view::npos) {
      out.append(text.substr(pos));
      break;
    }
    out.append(text.substr(pos, start - pos));
    const auto end = text.find('}', start + 2);
    if (end == std::string_view::npos) {
      error = "unclosed ${ in \"" + std::string(text) + "\"";
      return std::nullopt;
    }
    const std::string name(text.substr(start + 2, end - start - 2));
    const auto value = getenv(name);
    if (!value) {
      error = "environment variable " + name + " isn't set";
      return std::nullopt;
    }
    out += *value;
    pos = end + 1;
  }
  return out;
}

}  // namespace

std::optional<std::string> parseHubConfig(std::string_view text, const fs::path& baseDir,
                                          HubOptions& options, const Getenv& getenv) {
  toml::table table;
  try {
    table = toml::parse(text);
  } catch (const toml::parse_error& e) {
    std::ostringstream message;
    message << "line " << e.source().begin.line << ": " << e.description();
    return message.str();
  }

  std::string error;
  const auto path = [&](std::string_view key, const toml::node& node) -> std::optional<fs::path> {
    const auto* value = node.as_string();
    if (value == nullptr) {
      error = std::string(key) + ": must be a string";
      return std::nullopt;
    }
    const auto expanded = expand(value->get(), getenv, error);
    if (!expanded) {
      error = std::string(key) + ": " + error;
      return std::nullopt;
    }
    fs::path result(*expanded);
    return result.is_absolute() ? result : (baseDir / result).lexically_normal();
  };
  const auto port = [&](std::string_view key, const toml::node& node,
                        int min) -> std::optional<int> {
    const auto* value = node.as_integer();
    if (value == nullptr || value->get() < min || value->get() > 65535) {
      error = std::string(key) + ": must be a port number (" + std::to_string(min) + "-65535)";
      return std::nullopt;
    }
    return static_cast<int>(value->get());
  };
  const auto flag = [&](std::string_view key, const toml::node& node) -> std::optional<bool> {
    const auto* value = node.as_boolean();
    if (value == nullptr) {
      error = std::string(key) + ": must be true or false";
      return std::nullopt;
    }
    return value->get();
  };

  HubOptions result = options;
  for (const auto& [rawKey, node] : table) {
    const std::string_view key = rawKey.str();
    bool ok = true;
    if (key == "tools_dirs") {
      const auto* array = node.as_array();
      if (array == nullptr) {
        error = "tools_dirs: must be a list of paths";
        return error;
      }
      result.toolsDirs.clear();
      for (const auto& item : *array) {
        const auto dir = path(key, item);
        if (!dir) {
          return error;
        }
        result.toolsDirs.push_back(*dir);
      }
    } else if (key == "python_path") {
      const auto* array = node.as_array();
      if (array == nullptr) {
        error = "python_path: must be a list of paths";
        return error;
      }
      result.pythonPath.clear();
      for (const auto& item : *array) {
        const auto dir = path(key, item);
        if (!dir) {
          return error;
        }
        result.pythonPath.push_back(*dir);
      }
    } else if (key == "data_dir" || key == "tls_cert" || key == "tls_key" || key == "python" ||
               key == "bundles_dir") {
      const auto value = path(key, node);
      ok = value.has_value();
      if (ok) {
        (key == "data_dir"   ? result.dataDir
         : key == "tls_cert" ? result.tlsCert
         : key == "tls_key"  ? result.tlsKey
         : key == "python"   ? result.python
                             : result.bundlesDir) = *value;
      }
    } else if (key == "bind") {
      const auto* value = node.as_string();
      ok = value != nullptr;
      if (ok) {
        result.bindAddress = value->get();
      } else {
        error = "bind: must be a string";
      }
    } else if (key == "http_port" || key == "nt_port") {
      const auto value = port(key, node, key == "http_port" ? 0 : 1);
      ok = value.has_value();
      if (ok) {
        (key == "http_port" ? result.httpPort : result.ntPort) = *value;
      }
    } else if (key == "tls" || key == "mdns" || key == "autostart") {
      const auto value = flag(key, node);
      ok = value.has_value();
      if (ok) {
        (key == "tls" ? result.tls : key == "mdns" ? result.mdns : result.autostart) = *value;
      }
    } else {
      error = std::string(key) + ": unknown key";
      ok = false;
    }
    if (!ok) {
      return error;
    }
  }
  options = std::move(result);
  return std::nullopt;
}

std::optional<std::string> loadHubConfig(const fs::path& file, HubOptions& options) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return file.string() + ": can't read the hub config file";
  }
  std::ostringstream text;
  text << in.rdbuf();
  std::error_code ec;
  auto base = fs::absolute(file, ec).parent_path();
  const auto error = parseHubConfig(
      text.str(), base, options, [](const std::string& name) -> std::optional<std::string> {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): read once at startup
        const char* value = std::getenv(name.c_str());
        return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
      });
  if (error) {
    return file.string() + ": " + *error;
  }
  return std::nullopt;
}

}  // namespace gompeifield::hub
