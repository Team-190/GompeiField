#include "gompeifield/hub/config_store.hpp"

#include <system_error>

#include "gompeifield/embedded/field_config_schema.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;

jsoncons::json VersionedConfig::toJson() const {
  jsoncons::json out(jsoncons::json_object_arg);
  out["version"] = version;
  out["config"] = config;
  return out;
}

namespace {

bool save(const fs::path& file, const jsoncons::json& doc, std::string& error) {
  std::string text;
  doc.dump_pretty(text);
  text.push_back('\n');
  return util::writeFileAtomic(file, text, &error);
}

}  // namespace

ToolConfigStore::ToolConfigStore(fs::path file, util::JsonSchema schema, jsoncons::json defaults)
    : file_(std::move(file)), schema_(std::move(schema)), defaults_(std::move(defaults)) {
  current_ = {1, defaults_};
}

std::string ToolConfigStore::load() {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto text = util::readFile(file_);
  if (!text) {
    current_ = {1, defaults_};
    return {};
  }
  std::string problem;
  std::int64_t storedVersion = 0;
  try {
    const auto doc = jsoncons::json::parse(*text);
    storedVersion = doc.at("version").as<std::int64_t>();
    const auto& config = doc.at("config");
    if (storedVersion < 1) {
      problem = "version must be at least 1";
    } else if (const auto issues = schema_.validate(config); !issues.empty()) {
      problem = "stored config no longer passes the tool's schema (" +
                (issues[0].path.empty() ? std::string("/") : issues[0].path) + ": " +
                issues[0].message + ")";
    } else {
      current_ = {storedVersion, config};
      return {};
    }
  } catch (const std::exception& e) {
    problem = std::string("can't parse: ") + e.what();
  }
  std::error_code ec;
  auto aside = file_;
  aside += ".invalid";
  fs::rename(file_, aside, ec);
  current_ = {std::max<std::int64_t>(storedVersion, 0) + 1, defaults_};
  std::string error;
  save(file_, current_.toJson(), error);
  return file_.string() + ": " + problem + "; using the defaults (old file kept as " +
         aside.filename().string() + ")";
}

VersionedConfig ToolConfigStore::current() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

PutResult ToolConfigStore::put(const jsoncons::json& config, std::optional<std::int64_t> ifMatch) {
  const std::lock_guard<std::mutex> lock(mutex_);
  PutResult result;
  if (ifMatch && *ifMatch != current_.version) {
    result.status = PutStatus::kStale;
    result.error = "config is at version " + std::to_string(current_.version) + ", not " +
                   std::to_string(*ifMatch);
    return result;
  }
  result.issues = schema_.validate(config);
  if (!result.issues.empty()) {
    result.status = PutStatus::kInvalid;
    return result;
  }
  const VersionedConfig next{current_.version + 1, config};
  if (!save(file_, next.toJson(), result.error)) {
    result.status = PutStatus::kIoError;
    return result;
  }
  current_ = next;
  return result;
}

FieldConfigStore::FieldConfigStore(fs::path file)
    : file_(std::move(file)),
      schema_(util::JsonSchema::parse(embedded::field_config_schema())),
      current_(defaultConfig()) {}

jsoncons::json FieldConfigStore::defaultConfig() {
  return jsoncons::json::parse(R"({
    "version": 1,
    "field": {"season": 2026, "tag_layout": {"builtin": "2026-rebuilt-welded"}},
    "teams": []
  })");
}

std::string FieldConfigStore::load() {
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto text = util::readFile(file_);
  if (!text) {
    current_ = defaultConfig();
    return {};
  }
  try {
    auto doc = jsoncons::json::parse(*text);
    if (const auto issues = schema_.validate(doc); !issues.empty()) {
      current_ = defaultConfig();
      return file_.string() + ": doesn't pass the field config schema (" +
             (issues[0].path.empty() ? std::string("/") : issues[0].path) + ": " +
             issues[0].message + "); using the default field config";
    }
    current_ = std::move(doc);
    return {};
  } catch (const std::exception& e) {
    current_ = defaultConfig();
    return file_.string() + ": can't parse (" + e.what() + "); using the default field config";
  }
}

jsoncons::json FieldConfigStore::current() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return current_;
}

std::int64_t FieldConfigStore::version() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return current_["version"].as<std::int64_t>();
}

PutResult FieldConfigStore::put(const jsoncons::json& document) {
  const std::lock_guard<std::mutex> lock(mutex_);
  PutResult result;
  result.issues = schema_.validate(document);
  if (!result.issues.empty()) {
    result.status = PutStatus::kInvalid;
    return result;
  }
  const auto expected = current_["version"].as<std::int64_t>() + 1;
  if (document["version"].as<std::int64_t>() != expected) {
    result.status = PutStatus::kStale;
    result.error = "field config version must be " + std::to_string(expected);
    return result;
  }
  if (!save(file_, document, result.error)) {
    result.status = PutStatus::kIoError;
    return result;
  }
  current_ = document;
  return result;
}

}  // namespace gompeifield::hub
