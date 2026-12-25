#pragma once

// Persistent, versioned config documents.
//
// ToolConfigStore: one per tool, at <data-dir>/tools/<id>/config.json as
//   {"version": N, "config": {...}}. The hub assigns versions; a PUT may pass
//   the version it's based on (If-Match) and gets kStale if that's old.
// FieldConfigStore: the shared field config at <data-dir>/field.json. The
//   version lives in the document and must be the current version + 1.
//
// Both validate before anything is stored, write atomically, and are safe to
// use from several threads.

#include <cstdint>
#include <filesystem>
#include <jsoncons/json.hpp>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "gompeifield/util/json_schema.hpp"

namespace gompeifield::hub {

struct VersionedConfig {
  std::int64_t version = 1;
  jsoncons::json config;

  [[nodiscard]] jsoncons::json toJson() const;
};

enum class PutStatus { kOk, kStale, kInvalid, kIoError };

struct PutResult {
  PutStatus status = PutStatus::kOk;
  std::vector<util::SchemaIssue> issues;  // kInvalid
  std::string error;                      // kStale / kIoError detail
};

class ToolConfigStore {
 public:
  ToolConfigStore(std::filesystem::path file, util::JsonSchema schema, jsoncons::json defaults);

  // Reads the stored config. A missing file means the defaults at version 1.
  // A stored config that no longer passes the schema (say, after a tool
  // update) is kept aside as config.json.invalid and the defaults are used,
  // at the next version; the returned warning says so. Empty means fine.
  std::string load();

  [[nodiscard]] VersionedConfig current() const;
  PutResult put(const jsoncons::json& config, std::optional<std::int64_t> ifMatch);

 private:
  std::filesystem::path file_;
  util::JsonSchema schema_;
  jsoncons::json defaults_;
  mutable std::mutex mutex_;
  VersionedConfig current_;
};

class FieldConfigStore {
 public:
  // Uses the field config schema compiled into the hub.
  explicit FieldConfigStore(std::filesystem::path file);

  // A minimal valid config used when there's no field.json yet.
  static jsoncons::json defaultConfig();

  // Empty on success; otherwise why the stored file was ignored.
  std::string load();

  [[nodiscard]] jsoncons::json current() const;
  [[nodiscard]] std::int64_t version() const;
  // kStale when document.version isn't current + 1.
  PutResult put(const jsoncons::json& document);

 private:
  std::filesystem::path file_;
  util::JsonSchema schema_;
  mutable std::mutex mutex_;
  jsoncons::json current_;
};

}  // namespace gompeifield::hub
