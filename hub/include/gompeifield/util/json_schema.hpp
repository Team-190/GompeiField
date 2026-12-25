#pragma once

// JSON Schema 2020-12 validation (jsoncons) behind a small interface, used for
// tool configs, action parameters and the field config.

#include <jsoncons/json.hpp>
#include <memory>
#include <string>
#include <vector>

namespace gompeifield::util {

struct SchemaIssue {
  std::string path;  // JSON Pointer into the instance
  std::string message;
};

class JsonSchema {
 public:
  // Throws std::invalid_argument if `schema` isn't a usable schema.
  explicit JsonSchema(const jsoncons::json& schema);
  static JsonSchema parse(std::string_view schemaText);

  [[nodiscard]] std::vector<SchemaIssue> validate(const jsoncons::json& instance) const;
  [[nodiscard]] bool accepts(const jsoncons::json& instance) const {
    return validate(instance).empty();
  }

  struct Impl;

 private:
  std::shared_ptr<const Impl> impl_;
};

}  // namespace gompeifield::util
