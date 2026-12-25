#include "gompeifield/util/json_schema.hpp"

#include <jsoncons_ext/jsonschema/jsonschema.hpp>
#include <stdexcept>
#include <utility>

namespace gompeifield::util {

namespace jsonschema = jsoncons::jsonschema;

struct JsonSchema::Impl {
  explicit Impl(jsonschema::json_schema<jsoncons::json> compiled) : schema(std::move(compiled)) {}
  jsonschema::json_schema<jsoncons::json> schema;
};

JsonSchema::JsonSchema(const jsoncons::json& schema) {
  try {
    impl_ = std::make_shared<const Impl>(jsonschema::make_json_schema(schema));
  } catch (const std::exception& e) {
    throw std::invalid_argument(std::string("invalid JSON Schema: ") + e.what());
  }
}

JsonSchema JsonSchema::parse(std::string_view schemaText) {
  jsoncons::json schema;
  try {
    schema = jsoncons::json::parse(schemaText);
  } catch (const std::exception& e) {
    throw std::invalid_argument(std::string("schema isn't valid JSON: ") + e.what());
  }
  return JsonSchema(schema);
}

std::vector<SchemaIssue> JsonSchema::validate(const jsoncons::json& instance) const {
  std::vector<SchemaIssue> issues;
  impl_->schema.validate(instance, [&issues](const jsonschema::validation_message& msg) {
    issues.push_back({msg.instance_location().string(), msg.message()});
    return jsonschema::walk_state::advance;
  });
  return issues;
}

}  // namespace gompeifield::util
