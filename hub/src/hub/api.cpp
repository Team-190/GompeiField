// Control API (api/openapi.yaml): HTTP routes and the WebSocket channel.

#include <httplib.h>

#include <algorithm>
#include <charconv>
#include <system_error>

#include "gompeifield/embedded/field_config_schema.hpp"
#include "gompeifield/util/time.hpp"
#include "gompeifield/version.hpp"
#include "hub_impl.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;
using httplib::Request;
using httplib::Response;
using jsoncons::json;
using supervisor::ToolState;

// --- Connection -------------------------------------------------------------

bool Connection::send(const json& message) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (ws_ == nullptr || !ws_->is_open()) {
    return false;  // LCOV_EXCL_LINE: a race with the other end closing
  }
  return ws_->send(message.to_string());
}

void Connection::close(const std::string& reason) {
  const std::lock_guard<std::mutex> lock(mutex_);
  // LCOV_EXCL_BR_LINE: a race with the other end closing
  if (ws_ != nullptr && ws_->is_open()) {
    ws_->close(httplib::ws::CloseStatus::PolicyViolation, reason);
  }
}

void Connection::detach() {
  const std::lock_guard<std::mutex> lock(mutex_);
  ws_ = nullptr;
}

namespace {

constexpr const char* kJson = "application/json";
constexpr std::size_t kMaxBodyBytes = 1U << 20U;

void sendJson(Response& res, const json& body, int status = 200) {
  res.status = status;
  res.set_content(body.to_string(), kJson);
}

void problem(Response& res, int status, const std::string& title, const std::string& detail = {},
             const std::vector<util::SchemaIssue>* issues = nullptr) {
  json body(jsoncons::json_object_arg);
  body["type"] = "about:blank";
  body["title"] = title;
  body["status"] = status;
  if (!detail.empty()) {
    body["detail"] = detail;
  }
  if (issues != nullptr) {
    json errors(jsoncons::json_array_arg);
    for (const auto& issue : *issues) {
      json entry(jsoncons::json_object_arg);
      entry["path"] = issue.path;
      entry["message"] = issue.message;
      errors.push_back(std::move(entry));
    }
    body["errors"] = std::move(errors);
  }
  res.status = status;
  res.set_content(body.to_string(), "application/problem+json");
}

std::optional<json> parseBody(const Request& req, Response& res, bool allowEmpty = false) {
  if (req.body.empty()) {
    if (allowEmpty) {
      return json(jsoncons::json_object_arg);
    }
    problem(res, 400, "Bad Request", "a JSON request body is required");
    return std::nullopt;
  }
  const auto type = req.get_header_value("Content-Type");
  if (type.rfind(kJson, 0) != 0) {
    problem(res, 415, "Unsupported Media Type", "send Content-Type: application/json");
    return std::nullopt;
  }
  try {
    return json::parse(req.body);
  } catch (const std::exception& e) {
    problem(res, 400, "Bad Request", std::string("body isn't valid JSON: ") + e.what());
    return std::nullopt;
  }
}

std::string bearerToken(const Request& req) {
  const auto header = req.get_header_value("Authorization");
  constexpr std::string_view kPrefix = "Bearer ";
  if (header.size() > kPrefix.size() && header.compare(0, kPrefix.size(), kPrefix) == 0) {
    return header.substr(kPrefix.size());
  }
  return {};
}

std::optional<std::int64_t> parseInt(std::string_view text) {
  // Accept an ETag-style quoted value too ("3").
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
    text = text.substr(1, text.size() - 2);
  }
  std::int64_t value = 0;
  const auto* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(text.data(), end, value);
  if (ec != std::errc() || ptr != end) {
    return std::nullopt;
  }
  return value;
}

std::string timeSyncSource() {
#ifdef _WIN32
  return "w32time";
#else
  std::error_code ec;
  if (fs::exists("/run/chrony", ec) || fs::exists("/var/run/chrony", ec)) {
    return "chrony";  // LCOV_EXCL_LINE: depends on the machine running the tests
  }
  return "none";
#endif
}

bool isUp(ToolState state) { return state == ToolState::kRunning || state == ToolState::kDegraded; }

}  // namespace

// --- JSON views -------------------------------------------------------------

json Hub::Impl::toolSummary(const ToolRuntime& tool) const {
  json out(jsoncons::json_object_arg);
  const auto& m = tool.tool->manifest;
  out["id"] = m.id;
  out["name"] = m.name;
  out["version"] = m.version;
  out["state"] = std::string(supervisor::toString(tool.supervisor->state()));
  if (!tool.supervisor->reason().empty()) {
    out["reason"] = tool.supervisor->reason();
  }
  out["restarts_in_window"] = tool.supervisor->crashesInWindow();
  out["source"] = tool.source == ToolSource::kBundle ? "bundle" : "folder";
  return out;
}

json Hub::Impl::hubInfo() const {
  json out(jsoncons::json_object_arg);
  out["version"] = kVersion;
  json sdks(jsoncons::json_array_arg);
  for (const char* sdk : kSupportedSdkVersions) {
    sdks.push_back(sdk);
  }
  out["sdk_versions"] = std::move(sdks);
  out["nt4_port"] = options.ntPort;
  out["field_version"] = field->version();
  json timeSync(jsoncons::json_object_arg);
  timeSync["source"] = timeSyncSource();
  timeSync["estimated_error_ms"] = json::null();  // measured from Stage 1 (Ground Truth)
  out["time_sync"] = std::move(timeSync);
  json tlsInfo(jsoncons::json_object_arg);
  tlsInfo["enabled"] = tlsEnabled;
  tlsInfo["fingerprint_sha256"] = tlsEnabled ? json(tlsFingerprint) : json::null();
  out["tls"] = std::move(tlsInfo);
  out["max_bundle_bytes"] = options.maxBundleBytes;
  return out;
}

// --- WebSocket --------------------------------------------------------------

namespace {

std::optional<supervisor::HeartbeatStatus> parseHeartbeatStatus(const std::string& text) {
  if (text == "ok") {
    return supervisor::HeartbeatStatus::kOk;
  }
  if (text == "degraded") {
    return supervisor::HeartbeatStatus::kDegraded;
  }
  if (text == "error") {
    return supervisor::HeartbeatStatus::kError;
  }
  return std::nullopt;
}

}  // namespace

namespace {

void runToolChannel(Hub::Impl& hub, httplib::ws::WebSocket& ws,
                    const std::shared_ptr<Connection>& connection, const std::string& toolId) {
  std::string expectedSha;
  {
    const std::lock_guard<std::mutex> lock(hub.stateMutex);
    const auto found = hub.tools.find(toolId);
    if (found == hub.tools.end()) {
      // LCOV_EXCL_START: a race with the tool being removed
      connection->close("tool '" + toolId + "' was removed");
      return;
      // LCOV_EXCL_STOP
    }
    expectedSha = found->second->tool->manifestSha256;
  }
  const auto reject = [&](const std::string& why) {
    hub.toolLog(toolId, LogLevel::kError, LogSource::kHub, "control channel rejected: " + why);
    connection->close(why);
  };

  bool registered = false;
  std::string text;
  // LCOV_EXCL_BR_LINE: a safety net, a stopped tool has closed its channel
  while (!hub.toolsStopped) {
    const auto result = ws.read(text);
    if (result == httplib::ws::ReadResult::Timeout) {
      continue;
    }
    if (result == httplib::ws::ReadResult::Fail) {
      break;
    }
    if (result == httplib::ws::ReadResult::Binary) {
      hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub, "ignored a binary message");
      continue;
    }
    json message;
    try {
      message = json::parse(text);
    } catch (const std::exception& e) {
      hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                  std::string("ignored a message that isn't JSON: ") + e.what());
      continue;
    }
    if (!message.is_object()) {
      hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                  "ignored a message that isn't a JSON object");
      continue;
    }
    const auto type = message.get_value_or<std::string>("type", "");

    if (type == "register") {
      const auto id = message.get_value_or<std::string>("tool_id", "");
      const auto sha = message.get_value_or<std::string>("manifest_sha256", "");
      const auto sdk = message.get_value_or<std::string>("sdk_version", "");
      if (id != toolId) {
        reject("tool_id '" + id + "' doesn't match this launch's token (" + toolId + ")");
        break;
      }
      if (sha != expectedSha) {
        reject(
            "manifest_sha256 doesn't match the installed manifest; reinstall the tool or restart "
            "the hub");
        break;
      }
      bool supported = false;
      for (const char* version : kSupportedSdkVersions) {
        // LCOV_EXCL_BR_LINE: there is only one version so far
        supported = supported || sdk == version;
      }
      if (!supported) {
        reject("sdk_version '" + sdk + "' isn't supported by this hub");
        break;
      }
      Event event{Event::Kind::kRegister, toolId};
      event.connection = connection;
      if (message.contains("streams") && message["streams"].is_array()) {
        for (const auto& stream : message["streams"].array_range()) {
          if (stream.is_string()) {
            event.streams.push_back(stream.as<std::string>());
          }
        }
      }
      hub.post(std::move(event));
      registered = true;
      continue;
    }
    if (!registered) {
      reject("send register first");
      break;
    }
    if (type == "heartbeat") {
      const auto status = parseHeartbeatStatus(message.get_value_or<std::string>("status", ""));
      if (!status) {
        hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub, "heartbeat with an unknown status");
        continue;
      }
      Event event{Event::Kind::kHeartbeat, toolId};
      event.connection = connection;
      event.status = *status;
      event.reason = message.get_value_or<std::string>("reason", "");
      hub.post(std::move(event));
    } else if (type == "log") {
      // The spec (WsLog) requires a level and a string message. A line with
      // a bad level or bad fields is still worth keeping; one without a
      // message isn't. Each slip gets a note, as the SDKs' fake hubs report.
      if (!message.contains("message") || !message["message"].is_string()) {
        hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                    "ignored a log message without a string 'message'");
        continue;
      }
      const std::string levelText = message.contains("level") && message["level"].is_string()
                                        ? message["level"].as<std::string>()
                                        : std::string();
      const auto level = parseLogLevel(levelText);
      if (!level) {
        hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                    levelText.empty()
                        ? "log message without a level (kept as info)"
                        : "log message with an unknown level '" + levelText + "' (kept as info)");
      }
      json fields = json::null();
      if (message.contains("fields")) {
        if (message["fields"].is_object()) {
          fields = message["fields"];
        } else {
          hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                      "log message with 'fields' that isn't an object (fields dropped)");
        }
      }
      hub.toolLog(toolId, level.value_or(LogLevel::kInfo), LogSource::kSdk,
                  message["message"].as<std::string>(), std::move(fields));
    } else if (type == "action.result") {
      const auto callId = message.get_value_or<std::string>("call_id", "");
      json answer = message.contains("result") ? message["result"] : json::null();
      const bool wellFormed = answer.is_object() && answer.contains("ok") && answer["ok"].is_bool();
      bool waiting = false;
      {
        const std::lock_guard<std::mutex> lock(hub.callsMutex);
        const auto it = hub.calls.find(callId);
        // LCOV_EXCL_BR_LINE: call ids are random, so no other tool knows one
        if (it != hub.calls.end() && it->second->toolId == toolId && !it->second->done) {
          waiting = true;
          it->second->done = true;
          CallOutcome outcome;
          outcome.delivered = true;
          outcome.result = std::move(answer);
          it->second->promise.set_value(std::move(outcome));
          hub.calls.erase(it);
        }
      }
      if (!waiting) {
        // Most often an answer that came after the hub's action timeout.
        hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                    "ignored an action result for call '" + callId +
                        "', which isn't waiting (timed out, or never made)");
      } else if (!wellFormed) {
        // The caller gets a 502; this says why, in the tool's own log.
        hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                    "action result for call '" + callId + "' has no boolean 'ok'");
      }
    } else {
      hub.toolLog(toolId, LogLevel::kWarn, LogSource::kHub,
                  "ignored a message of unknown type '" + type + "'");
    }
  }
  Event event{Event::Kind::kDisconnected, toolId};
  event.connection = connection;
  hub.post(std::move(event));
}

void runSubscriberChannel(Hub::Impl& hub, httplib::ws::WebSocket& ws,
                          const std::shared_ptr<Connection>& connection) {
  {
    const std::lock_guard<std::mutex> lock(hub.subscribersMutex);
    hub.subscribers.insert(connection);
  }
  std::string text;
  // LCOV_EXCL_BR_LINE: the hub closes the connection when it stops
  while (!hub.stopping) {
    const auto result = ws.read(text);
    if (result == httplib::ws::ReadResult::Fail) {
      break;
    }
    // Dashboard clients only listen; anything they send is ignored.
  }
  const std::lock_guard<std::mutex> lock(hub.subscribersMutex);
  hub.subscribers.erase(connection);
}

}  // namespace

// --- Routes -----------------------------------------------------------------

void Hub::Impl::setUpRoutes() {
  auto& svr = *server;
  // One limit covers the whole server, so it's the bundle limit, and every
  // other route is held to kMaxBodyBytes before its body is read.
  svr.set_payload_max_length(std::max<std::size_t>(kMaxBodyBytes, options.maxBundleBytes));
  svr.set_pre_routing_handler([this](const Request& req, Response& res) {
    const bool bundle = req.method == "POST" && req.path == "/api/v1/tools";
    const std::uint64_t limit = bundle ? options.maxBundleBytes : kMaxBodyBytes;
    if (req.get_header_value_u64("Content-Length") > limit) {
      problem(res, 413, "Content Too Large",
              std::string(bundle ? "bundles" : "request bodies") + " are limited to " +
                  std::to_string(limit) + " bytes");
      return httplib::Server::HandlerResponse::Handled;
    }
    if (bundle) {
      return httplib::Server::HandlerResponse::Unhandled;
    }
    if (req.get_header_value("Transfer-Encoding").find("chunked") != std::string::npos) {
      problem(res, 411, "Length Required", "send a Content-Length");
      return httplib::Server::HandlerResponse::Handled;
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });

  const auto authorized = [this](const Request& req, Response& res) {
    if (sessions.check(sessionCookie(req.get_header_value("Cookie")))) {
      return true;
    }
    problem(res, 401, "Unauthorized", "log in with the field password (POST /api/v1/session)");
    return false;
  };

  // Runs for every request, and for WebSocket upgrades before the switch:
  // a tool presenting a bad token gets a plain 401.
  svr.set_pre_request_handler([this](const Request& req, Response& res) {
    if (req.path == "/api/v1/ws") {
      const auto token = bearerToken(req);
      if (!req.get_header_value("Authorization").empty() && !tokens.toolFor(token)) {
        problem(res, 401, "Unauthorized", "unknown or expired tool token");
        return httplib::Server::HandlerResponse::Handled;
      }
    }
    return httplib::Server::HandlerResponse::Unhandled;
  });

  svr.set_error_handler([](const Request&, Response& res) {
    if (res.body.empty()) {
      problem(res, res.status, httplib::status_message(res.status));
    }
  });

  svr.set_exception_handler([this](const Request& req, Response& res, std::exception_ptr ep) {
    // LCOV_EXCL_START: a safety net, no handler throws
    std::string what = "unknown error";
    try {
      if (ep) {
        std::rethrow_exception(ep);
      }
    } catch (const std::exception& e) {
      what = e.what();
    } catch (...) {
    }
    log(LogLevel::kError, req.method + " " + req.path + ": " + what);
    problem(res, 500, "Internal Server Error", what);
    // LCOV_EXCL_STOP
  });

  svr.Get("/api/v1/hub", [this](const Request&, Response& res) { sendJson(res, hubInfo()); });

  svr.Post("/api/v1/session", [this](const Request& req, Response& res) {
    const auto body = parseBody(req, res);
    if (!body) {
      return;
    }
    if (!body->is_object() || !body->contains("password") || !(*body)["password"].is_string()) {
      problem(res, 400, "Bad Request", "body must be {\"password\": \"...\"}");
      return;
    }
    const auto record = readPasswordFile(options.dataDir / "auth.json");
    if (!record) {
      problem(res, 401, "Unauthorized",
              "no field password is set; run 'gompeifieldd set-password' on the hub");
      return;
    }
    if (!verifyPassword(*record, (*body)["password"].as<std::string>())) {
      std::this_thread::sleep_for(options.failedLoginDelay);
      problem(res, 401, "Unauthorized", "wrong password");
      return;
    }
    res.set_header("Set-Cookie", "gf_session=" + sessions.create() +
                                     "; HttpOnly; SameSite=Strict; Path=/" +
                                     (tlsEnabled ? "; Secure" : ""));
    res.status = 204;
  });

  // Lets the dashboard check that its session cookie is still good, and
  // whether the hub has a field password at all.
  svr.Get("/api/v1/session", [this](const Request& req, Response& res) {
    json out(jsoncons::json_object_arg);
    out["authenticated"] = sessions.check(sessionCookie(req.get_header_value("Cookie")));
    out["password_set"] = readPasswordFile(options.dataDir / "auth.json").has_value();
    sendJson(res, out);
  });

  svr.Delete("/api/v1/session", [this](const Request& req, Response& res) {
    sessions.revoke(sessionCookie(req.get_header_value("Cookie")));
    res.set_header("Set-Cookie", "gf_session=; Max-Age=0; HttpOnly; SameSite=Strict; Path=/");
    res.status = 204;
  });

  svr.Get("/api/v1/tools", [this](const Request&, Response& res) {
    json list(jsoncons::json_array_arg);
    const std::lock_guard<std::mutex> lock(stateMutex);
    for (const auto& [id, tool] : tools) {
      list.push_back(toolSummary(*tool));
    }
    sendJson(res, list);
  });

  // Waits for the loop thread to act on a request (install, rollback, remove)
  // and answers with what it decided.
  const auto ask = [this](Event event, Response& res) {
    auto promise = std::make_shared<std::promise<LoopReply>>();
    auto future = promise->get_future();
    event.reply = promise;
    post(std::move(event));
    if (future.wait_for(std::chrono::seconds(30)) != std::future_status::ready) {
      // LCOV_EXCL_START: needs the hub to hang for 30 s
      problem(res, 503, "Service Unavailable", "the hub didn't get to the request in time");
      return;
      // LCOV_EXCL_STOP
    }
    const auto reply = future.get();
    if (reply.status >= 400) {
      problem(res, reply.status, reply.title, reply.detail);
    } else if (reply.status == 204) {
      res.status = 204;
    } else {
      sendJson(res, reply.body, reply.status);
    }
  };

  svr.Post("/api/v1/tools", [this, authorized, ask](const Request& req, Response& res) {
    if (!authorized(req, res)) {
      return;
    }
    const auto type = req.get_header_value("Content-Type");
    if (type.rfind("application/octet-stream", 0) != 0 && type.rfind("application/zip", 0) != 0) {
      problem(res, 415, "Unsupported Media Type",
              "send the .gftool file as Content-Type: application/octet-stream");
      return;
    }
    if (req.body.empty()) {
      problem(res, 400, "Bad Request", "the request body must be the .gftool file");
      return;
    }
    if (stopping) {
      problem(res, 409, "Conflict", "the hub is shutting down");
      return;
    }
    auto staged = bundles->stage(req.body, loader, platform::platformName());
    if (!staged.staged) {
      std::vector<util::SchemaIssue> issues;
      for (const auto& issue : staged.issues) {
        issues.push_back({issue.path, issue.message});
      }
      problem(res, 422, "Unprocessable Content", "the bundle can't be installed", &issues);
      return;
    }
    Event event{Event::Kind::kInstall, staged.staged->tool.manifest.id};
    event.staged = std::make_shared<BundleStore::Staged>(std::move(*staged.staged));
    ask(std::move(event), res);
  });

  svr.Post(R"(/api/v1/tools/([a-z0-9-]+)/rollback)",
           [authorized, ask](const Request& req, Response& res) {
             if (authorized(req, res)) {
               ask(Event{Event::Kind::kRollback, req.matches[1]}, res);
             }
           });

  svr.Delete(R"(/api/v1/tools/([a-z0-9-]+))", [authorized, ask](const Request& req, Response& res) {
    if (authorized(req, res)) {
      ask(Event{Event::Kind::kRemove, req.matches[1]}, res);
    }
  });

  svr.Get(R"(/api/v1/tools/([a-z0-9-]+))", [this](const Request& req, Response& res) {
    const std::lock_guard<std::mutex> lock(stateMutex);
    const auto it = tools.find(req.matches[1]);
    if (it == tools.end()) {
      problem(res, 404, "Not Found", "no tool '" + std::string(req.matches[1]) + "'");
      return;
    }
    const auto& tool = *it->second;
    auto detail = toolSummary(tool);
    detail["manifest"] = tool.tool->manifest.json;
    detail["dir"] = tool.tool->dir.string();
    json previous = json::null();
    if (tool.source == ToolSource::kBundle) {
      if (const auto installed = bundles->versions(tool.tool->manifest.id);
          installed && installed->previous) {
        // Folders are <version>-<sha8>.
        previous = installed->previous->substr(0, installed->previous->rfind('-'));
      }
    }
    detail["previous_version"] = std::move(previous);
    detail["last_rollback"] = tool.lastRollback;
    detail["upgrading"] = tool.pending.has_value() || tool.removeWhenStopped;
    detail["on_probation"] = tool.onProbation;
    // LCOV_EXCL_BR_LINE: a race with the process ending
    detail["pid"] = tool.process && tool.process->running() ? json(tool.pid) : json::null();
    json streams(jsoncons::json_array_arg);
    for (const auto& stream : tool.streams) {
      streams.push_back(stream);
    }
    detail["streams"] = std::move(streams);
    sendJson(res, detail);
  });

  // What a handler needs of a tool, copied under the lock: an upgrade swaps
  // the installed tool and its config store as a whole, so these stay valid
  // (and consistent with each other) for the whole request.
  struct ToolView {
    std::shared_ptr<ToolRuntime> runtime;
    std::shared_ptr<const InstalledTool> tool;
    std::shared_ptr<ToolConfigStore> config;
  };
  const auto findTool = [this](const Request& req, Response& res) -> std::optional<ToolView> {
    const std::lock_guard<std::mutex> lock(stateMutex);
    const auto it = tools.find(req.matches[1]);
    if (it == tools.end()) {
      problem(res, 404, "Not Found", "no tool '" + std::string(req.matches[1]) + "'");
      return std::nullopt;
    }
    return ToolView{it->second, it->second->tool, it->second->config};
  };

  svr.Get(R"(/api/v1/tools/([a-z0-9-]+)/config/schema)",
          [findTool](const Request& req, Response& res) {
            if (const auto tool = findTool(req, res)) {
              sendJson(res, tool->tool->configSchemaJson);
            }
          });

  svr.Get(R"(/api/v1/tools/([a-z0-9-]+)/config)", [findTool](const Request& req, Response& res) {
    if (const auto tool = findTool(req, res)) {
      const auto current = tool->config->current();
      res.set_header("ETag", "\"" + std::to_string(current.version) + "\"");
      sendJson(res, current.toJson());
    }
  });

  svr.Put(R"(/api/v1/tools/([a-z0-9-]+)/config)",
          [this, findTool, authorized](const Request& req, Response& res) {
            if (!authorized(req, res)) {
              return;
            }
            const auto tool = findTool(req, res);
            if (!tool) {
              return;
            }
            std::optional<std::int64_t> ifMatch;
            if (req.has_header("If-Match")) {
              ifMatch = parseInt(req.get_header_value("If-Match"));
              if (!ifMatch) {
                problem(res, 400, "Bad Request", "If-Match must be a config version number");
                return;
              }
            }
            const auto body = parseBody(req, res);
            if (!body) {
              return;
            }
            const auto result = tool->config->put(*body, ifMatch);
            switch (result.status) {
              case PutStatus::kOk: {
                const auto current = tool->config->current();
                const std::string id = req.matches[1];
                post(Event{Event::Kind::kConfigChanged, id});
                json data(jsoncons::json_object_arg);
                data["version"] = current.version;
                broadcast("config.changed", id, data);
                res.set_header("ETag", "\"" + std::to_string(current.version) + "\"");
                sendJson(res, current.toJson());
                return;
              }
              case PutStatus::kStale:
                problem(res, 412, "Precondition Failed", result.error);
                return;
              case PutStatus::kInvalid:
                problem(res, 422, "Unprocessable Content", "config doesn't pass the tool's schema",
                        &result.issues);
                return;
              case PutStatus::kIoError:
                problem(res, 500, "Internal Server Error", result.error);
                return;
            }
          });

  svr.Post(R"(/api/v1/tools/([a-z0-9-]+)/(start|stop|restart|enable|disable))",
           [this, authorized](const Request& req, Response& res) {
             if (!authorized(req, res)) {
               return;
             }
             const std::string id = req.matches[1];
             const std::string action = req.matches[2];
             const std::lock_guard<std::mutex> lock(stateMutex);
             const auto it = tools.find(id);
             if (it == tools.end()) {
               problem(res, 404, "Not Found", "no tool '" + id + "'");
               return;
             }
             const auto state = it->second->supervisor->state();
             if ((action == "start" || action == "restart") && state == ToolState::kDisabled) {
               problem(res, 409, "Conflict", "tool is disabled; enable it first");
               return;
             }
             if (stopping) {
               problem(res, 409, "Conflict", "the hub is shutting down");
               return;
             }
             if (it->second->pending || it->second->removeWhenStopped) {
               problem(res, 409, "Conflict",
                       "tool '" + id + "' is being upgraded, rolled back or removed");
               return;
             }
             Event event{Event::Kind::kLifecycle, id};
             event.action = action;
             post(std::move(event));
             sendJson(res, toolSummary(*it->second), 202);
           });

  svr.Post(R"(/api/v1/tools/([a-z0-9-]+)/actions/([a-z0-9]+(?:-[a-z0-9]+)*))",
           [this, findTool, authorized](const Request& req, Response& res) {
             if (!authorized(req, res)) {
               return;
             }
             const auto tool = findTool(req, res);
             if (!tool) {
               return;
             }
             const std::string id = req.matches[1];
             const std::string action = req.matches[2];
             const auto schema = tool->tool->actionParams.find(action);
             if (schema == tool->tool->actionParams.end()) {
               problem(res, 404, "Not Found", "tool '" + id + "' has no action '" + action + "'");
               return;
             }
             const auto params = parseBody(req, res, /*allowEmpty=*/true);
             if (!params) {
               return;
             }
             if (const auto issues = schema->second.validate(*params); !issues.empty()) {
               problem(res, 422, "Unprocessable Content",
                       "parameters don't pass the action's schema", &issues);
               return;
             }
             std::shared_ptr<Connection> connection;
             {
               const std::lock_guard<std::mutex> lock(stateMutex);
               if (isUp(tool->runtime->supervisor->state())) {
                 connection = tool->runtime->connection;
               }
             }
             if (!connection) {
               problem(res, 409, "Conflict", "tool '" + id + "' isn't running");
               return;
             }
             const std::string callId = std::to_string(nextCallId++);
             auto call = std::make_shared<PendingCall>();
             call->toolId = id;
             auto future = call->promise.get_future();
             {
               const std::lock_guard<std::mutex> lock(callsMutex);
               calls.emplace(callId, call);
             }
             json message(jsoncons::json_object_arg);
             message["type"] = "action.call";
             message["call_id"] = callId;
             message["action"] = action;
             message["params"] = *params;
             // LCOV_EXCL_START: a race with the tool disconnecting
             if (!connection->send(message)) {
               const std::lock_guard<std::mutex> lock(callsMutex);
               calls.erase(callId);
               problem(res, 409, "Conflict", "tool '" + id + "' isn't connected");
               return;
             }
             // LCOV_EXCL_STOP
             if (future.wait_for(options.actionTimeout) != std::future_status::ready) {
               const std::lock_guard<std::mutex> lock(callsMutex);
               calls.erase(callId);
               problem(res, 504, "Gateway Timeout",
                       "tool '" + id + "' didn't answer within " +
                           std::to_string(options.actionTimeout.count()) + " ms");
               return;
             }
             const auto outcome = future.get();
             if (!outcome.delivered) {
               problem(res, 409, "Conflict", "tool '" + id + "' went away before answering");
               return;
             }
             if (!outcome.result.is_object() || !outcome.result.contains("ok") ||
                 !outcome.result["ok"].is_bool()) {
               problem(res, 502, "Bad Gateway", "tool sent a malformed action result");
               return;
             }
             sendJson(res, outcome.result);
           });

  svr.Get(R"(/api/v1/tools/([a-z0-9-]+)/logs)",
          [this, findTool](const Request& req, Response& res) {
            if (!findTool(req, res)) {
              return;
            }
            LogQuery query;
            if (req.has_param("since")) {
              query.since = util::parseRfc3339(req.get_param_value("since"));
              if (!query.since) {
                problem(res, 400, "Bad Request", "since must be an RFC 3339 date-time");
                return;
              }
            }
            if (req.has_param("level")) {
              const auto level = parseLogLevel(req.get_param_value("level"));
              if (!level) {
                problem(res, 400, "Bad Request", "level must be debug, info, warn or error");
                return;
              }
              query.minLevel = *level;
            }
            if (req.has_param("limit")) {
              const auto limit = parseInt(req.get_param_value("limit"));
              if (!limit || *limit < 1 || *limit > 10000) {
                problem(res, 400, "Bad Request", "limit must be 1 to 10000");
                return;
              }
              query.limit = static_cast<std::size_t>(*limit);
            }
            json list(jsoncons::json_array_arg);
            for (const auto& line : logs->query(req.matches[1], query)) {
              list.push_back(line.toJson());
            }
            sendJson(res, list);
          });

  svr.Get("/api/v1/field/schema", [](const Request&, Response& res) {
    sendJson(res, json::parse(embedded::field_config_schema()));
  });

  svr.Get("/api/v1/field",
          [this](const Request&, Response& res) { sendJson(res, field->current()); });

  svr.Put("/api/v1/field", [this, authorized](const Request& req, Response& res) {
    if (!authorized(req, res)) {
      return;
    }
    const auto body = parseBody(req, res);
    if (!body) {
      return;
    }
    const auto result = field->put(*body);
    switch (result.status) {
      case PutStatus::kOk: {
        post(Event{Event::Kind::kFieldChanged, ""});
        json data(jsoncons::json_object_arg);
        data["version"] = field->version();
        broadcast("field.changed", "", data);
        sendJson(res, field->current());
        return;
      }
      case PutStatus::kStale:
        problem(res, 409, "Conflict", result.error);
        return;
      case PutStatus::kInvalid:
        problem(res, 422, "Unprocessable Content", "field config doesn't pass the schema",
                &result.issues);
        return;
      case PutStatus::kIoError:
        problem(res, 500, "Internal Server Error", result.error);
        return;
    }
  });

  const auto recordingJson = [](const std::optional<fs::path>& file, bool active) {
    json out(jsoncons::json_object_arg);
    out["active"] = active;
    out["file"] = file ? json(file->filename().string()) : json::null();
    return out;
  };

  svr.Get("/api/v1/recording", [this, recordingJson](const Request&, Response& res) {
    const auto file = nt.recordingFile();
    sendJson(res, recordingJson(file, file.has_value()));
  });

  svr.Post("/api/v1/recording/start",
           [this, authorized, recordingJson](const Request& req, Response& res) {
             if (!authorized(req, res)) {
               return;
             }
             std::string error;
             const auto file = nt.startRecording(options.dataDir / "recordings", &error);
             if (!file) {
               problem(res, 409, "Conflict", error);
               return;
             }
             log(LogLevel::kInfo, "recording to " + file->string());
             sendJson(res, recordingJson(file, true));
           });

  svr.Post("/api/v1/recording/stop",
           [this, authorized, recordingJson](const Request& req, Response& res) {
             if (!authorized(req, res)) {
               return;
             }
             const auto file = nt.stopRecording();
             if (file) {
               log(LogLevel::kInfo, "recording saved to " + file->string());
             }
             sendJson(res, recordingJson(file, false));
           });

  // The dashboard is a desktop app (decision D4); a browser just gets a note.
  svr.Get("/", [](const Request&, Response& res) {
    res.set_content(
        "GompeiField hub. Use the GompeiField dashboard app; the API is under /api/v1.\n",
        "text/plain; charset=utf-8");
  });

  svr.WebSocket("/api/v1/ws", [this](const Request& req, httplib::ws::WebSocket& ws) {
    auto connection = std::make_shared<Connection>(ws);
    ws.set_read_timeout(1, 0);  // so handlers notice the hub stopping
    const auto token = bearerToken(req);
    if (!token.empty()) {
      // LCOV_EXCL_BR_LINE: a race with the tool ending: checked above
      if (const auto toolId = tokens.toolFor(token)) {
        runToolChannel(*this, ws, connection, *toolId);
      }
    } else {
      runSubscriberChannel(*this, ws, connection);
    }
    connection->detach();
  });
}

}  // namespace gompeifield::hub
