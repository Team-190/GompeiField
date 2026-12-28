#include "gompeifield/manifest/manifest.hpp"

#include <algorithm>
#include <fstream>
#include <jsoncons_ext/jsonschema/jsonschema.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <toml++/toml.hpp>
#include <utility>

#include "gompeifield/embedded/manifest_schema.hpp"
#include "gompeifield/manifest/duration.hpp"
#include "gompeifield/manifest/toml_to_json.hpp"

namespace gompeifield::manifest {

namespace jsonschema = jsoncons::jsonschema;
using jsoncons::json;

struct ManifestLoader::Impl {
  explicit Impl(jsonschema::json_schema<json> compiled) : schema(std::move(compiled)) {}
  jsonschema::json_schema<json> schema;
};

namespace {

std::shared_ptr<const ManifestLoader::Impl> compileSchema(std::string_view schemaJson) {
  try {
    return std::make_shared<const ManifestLoader::Impl>(
        jsonschema::make_json_schema(json::parse(schemaJson)));
  } catch (const std::exception& e) {
    throw std::invalid_argument(std::string("invalid manifest schema: ") + e.what());
  }
}

std::vector<std::string> stringArray(const json& value) {
  std::vector<std::string> out;
  for (const auto& item : value.array_range()) {
    out.push_back(item.as<std::string>());
  }
  return out;
}

std::vector<NtTopic> topicArray(const json& value) {
  std::vector<NtTopic> out;
  for (const auto& item : value.array_range()) {
    out.push_back({item["topic"].as<std::string>(), item["type"].as<std::string>()});
  }
  return out;
}

const json* find(const json& object, std::string_view key) {
  if (!object.is_object() || !object.contains(key)) {
    return nullptr;
  }
  return &object.at(key);
}

RestartPolicy parseRestart(const std::string& text) {
  if (text == "always") {
    return RestartPolicy::kAlways;
  }
  if (text == "never") {
    return RestartPolicy::kNever;
  }
  return RestartPolicy::kOnFailure;
}

// Ids inside a list of objects (actions, streams, panels) must be unique.
void checkUniqueIds(const json& doc, std::string_view arrayPath,
                    const std::vector<std::string>& keys, std::string_view idField,
                    std::vector<Issue>& issues) {
  const json* node = &doc;
  for (const auto& key : keys) {
    node = find(*node, key);
    if (node == nullptr) {
      return;
    }
  }
  std::set<std::string> seen;
  std::size_t index = 0;
  for (const auto& item : node->array_range()) {
    const auto id = item[std::string(idField)].as<std::string>();
    if (!seen.insert(id).second) {
      issues.push_back(
          {std::string(arrayPath) + "/" + std::to_string(index) + "/" + std::string(idField),
           "duplicate " + std::string(idField) + " \"" + id + "\""});
    }
    ++index;
  }
}

}  // namespace

std::string_view toString(RestartPolicy policy) {
  switch (policy) {
    case RestartPolicy::kOnFailure:
      return "on-failure";
    case RestartPolicy::kAlways:
      return "always";
    case RestartPolicy::kNever:
      return "never";
  }
  return "on-failure";  // LCOV_EXCL_LINE: every policy is handled above
}

std::string resolveTopic(const Manifest& manifest, const NtTopic& topic) {
  if (!topic.topic.empty() && topic.topic.front() == '/') {
    return topic.topic;
  }
  return "/GompeiField/" + manifest.id + "/" + topic.topic;
}

std::string LoadResult::describe(std::string_view sourceName) const {
  std::ostringstream out;
  for (const auto& issue : issues) {
    out << sourceName << ": " << (issue.path.empty() ? "(document)" : issue.path) << ": "
        << issue.message << "\n";
  }
  return out.str();
}

ManifestLoader::ManifestLoader() : impl_(compileSchema(embedded::manifest_schema())) {}

ManifestLoader::ManifestLoader(std::string_view schemaJson) : impl_(compileSchema(schemaJson)) {}

namespace {

// Which NT types each widget kind can show (decision D4).
bool widgetShows(std::string_view kind, std::string_view type) {
  if (kind == "value") {
    return type == "int" || type == "double" || type == "float" || type == "boolean" ||
           type == "string";
  }
  if (kind == "boolean") {
    return type == "boolean";
  }
  if (kind == "graph") {
    return type == "int" || type == "double" || type == "float";
  }
  // LCOV_EXCL_BR_LINE: the schema only allows these kinds
  if (kind == "field") {
    return type == "struct:Pose2d" || type == "struct:Pose3d" || type == "struct:Pose2d[]" ||
           type == "struct:Pose3d[]";
  }
  return false;  // LCOV_EXCL_LINE: the schema only allows these kinds
}

// Panels draw only what the tool itself declares: its own published topics,
// with a type the widget can show, and its own actions.
void checkPanels(const Manifest& m, const jsoncons::json& doc, std::vector<Issue>& issues) {
  if (!doc.contains("ui") || !doc["ui"].contains("panels")) {
    return;
  }
  std::set<std::string> actions;
  if (doc.contains("actions")) {
    for (const auto& action : doc["actions"].array_range()) {
      actions.insert(action["id"].as<std::string>());
    }
  }
  std::size_t p = 0;
  for (const auto& panel : doc["ui"]["panels"].array_range()) {
    std::size_t w = 0;
    for (const auto& widget : panel["widgets"].array_range()) {
      const auto where = "/ui/panels/" + std::to_string(p) + "/widgets/" + std::to_string(w);
      const auto kind = widget["kind"].as<std::string>();
      if (kind == "action") {
        const auto action = widget["action"].as<std::string>();
        if (actions.count(action) == 0) {
          issues.push_back({where + "/action", "no action '" + action + "' in [[actions]]"});
        }
      } else {
        const auto topic = widget["topic"].as<std::string>();
        const NtTopic wanted{topic, ""};
        const auto full = resolveTopic(m, wanted);
        const auto found =
            std::find_if(m.publishes.begin(), m.publishes.end(),
                         [&](const NtTopic& t) { return resolveTopic(m, t) == full; });
        if (found == m.publishes.end()) {
          issues.push_back({where + "/topic", "topic " + full + " isn't in nt.publishes"});
        } else if (!widgetShows(kind, found->type)) {
          issues.push_back({where + "/topic", "a " + kind + " widget can't show " + full +
                                                  " (type " + found->type + ")"});
        }
      }
      ++w;
    }
    ++p;
  }
}

}  // namespace

LoadResult ManifestLoader::loadFile(const std::filesystem::path& path) const {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return {std::nullopt, {{"", "can't open " + path.string()}}};
  }
  std::ostringstream text;
  text << in.rdbuf();
  return loadString(text.str());
}

LoadResult ManifestLoader::loadString(std::string_view tomlText) const {
  LoadResult result;

  // 1. TOML syntax.
  toml::table table;
  try {
    table = toml::parse(tomlText);
  } catch (const toml::parse_error& e) {
    std::ostringstream message;
    message << "TOML syntax error at line " << e.source().begin.line << ", column "
            << e.source().begin.column << ": " << e.description();
    result.issues.push_back({"", message.str()});
    return result;
  }
  const json doc = tomlToJson(table);

  // 2. Schema (shape, types, patterns).
  impl_->schema.validate(doc, [&result](const jsonschema::validation_message& msg) {
    result.issues.push_back({msg.instance_location().string(), msg.message()});
    return jsonschema::walk_state::advance;
  });
  if (!result.issues.empty()) {
    return result;
  }

  // 3. Fields. The schema guarantees these exist with the right types.
  Manifest m;
  const json& tool = doc.at("tool");
  const json& run = doc.at("run");
  m.id = tool.at("id").as<std::string>();
  m.name = tool.at("name").as<std::string>();
  m.version = tool.at("version").as<std::string>();
  m.sdkVersion = tool.at("sdk_version").as<std::string>();
  m.platforms = stringArray(run.at("platforms"));
  for (const auto& member : run.at("entrypoint").object_range()) {
    m.entrypoints.emplace(std::string(member.key()), member.value().as<std::string>());
  }
  if (const json* args = find(run, "args")) {
    m.args = stringArray(*args);
  }
  if (const json* runtime = find(run, "runtime")) {
    m.pythonRuntime = runtime->as<std::string>() == "python";
  }
  if (const json* restart = find(run, "restart")) {
    m.restart = parseRestart(restart->as<std::string>());
  }
  if (const json* requires_ = find(doc, "requires")) {
    if (const json* deps = find(*requires_, "depends_on")) {
      m.dependsOn = stringArray(*deps);
    }
  }
  if (const json* nt = find(doc, "nt")) {
    if (const json* pubs = find(*nt, "publishes")) {
      m.publishes = topicArray(*pubs);
    }
    if (const json* subs = find(*nt, "subscribes")) {
      m.subscribes = topicArray(*subs);
    }
  }

  // 4. Checks the schema can't express.
  const auto timeout = [&](std::string_view key, std::chrono::milliseconds& out) {
    if (const json* value = find(run, key)) {
      if (auto parsed = parseDuration(value->as<std::string>())) {
        out = *parsed;
      } else {
        result.issues.push_back({"/run/" + std::string(key), "duration out of range"});
      }
    }
  };
  timeout("startup_timeout", m.startupTimeout);
  timeout("shutdown_timeout", m.shutdownTimeout);

  const std::set<std::string> platforms(m.platforms.begin(), m.platforms.end());
  for (const auto& platform : m.platforms) {
    if (!m.entrypoints.contains(platform)) {
      result.issues.push_back(
          {"/run/entrypoint", "platform \"" + platform + "\" is listed but has no entrypoint"});
    }
  }
  for (const auto& [platform, path] : m.entrypoints) {
    if (!platforms.contains(platform)) {
      result.issues.push_back(
          {"/run/entrypoint/" + platform,
           "entrypoint for \"" + platform + "\", which run.platforms doesn't list"});
    }
  }

  for (std::size_t i = 0; i < m.dependsOn.size(); ++i) {
    if (m.dependsOn[i] == m.id) {
      result.issues.push_back(
          {"/requires/depends_on/" + std::to_string(i), "a tool can't depend on itself"});
    }
  }

  std::set<std::string> published;
  for (std::size_t i = 0; i < m.publishes.size(); ++i) {
    const auto full = resolveTopic(m, m.publishes[i]);
    if (!published.insert(full).second) {
      result.issues.push_back(
          {"/nt/publishes/" + std::to_string(i) + "/topic", "topic " + full + " is listed twice"});
    }
    if (full.rfind("/GompeiField/" + m.id + "/", 0) != 0) {
      result.issues.push_back({"/nt/publishes/" + std::to_string(i) + "/topic",
                               "tools may only publish under /GompeiField/" + m.id + "/"});
    }
  }

  checkUniqueIds(doc, "/actions", {"actions"}, "id", result.issues);
  checkUniqueIds(doc, "/streams", {"streams"}, "name", result.issues);
  checkUniqueIds(doc, "/ui/panels", {"ui", "panels"}, "id", result.issues);
  checkPanels(m, doc, result.issues);

  if (result.issues.empty()) {
    m.json = doc;
    result.manifest = std::move(m);
  }
  return result;
}

}  // namespace gompeifield::manifest
