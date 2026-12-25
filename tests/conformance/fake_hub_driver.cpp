// gf_fake_hub_driver: runs the C++ SDK's FakeHub for the conformance tests,
// which drive it over stdin/stdout with one JSON object per line:
//
//   gf_fake_hub_driver <manifest>
//   -> {"env": {"GOMPEIFIELD_HUB_URL": ..., ...}}       on start
//   <- {"cmd": "wait_registration"}                      -> {"ok": true}
//   <- {"cmd": "set_config", "config": {...}}            -> {"ok": true}
//   <- {"cmd": "set_field", "field": {...}}              -> {"ok": true}
//   <- {"cmd": "call_action", "action": "...", "params": {...}}
//                                                        -> {"ok": true, "reply": {...} | null}
//   <- {"cmd": "shutdown"}                               -> {"ok": true}
//   <- {"cmd": "wait_disconnect"}                        -> {"ok": true}
//   <- {"cmd": "report"}  -> {"problems": [...], "logs": [...], "heartbeats": [...]}
//   <- {"cmd": "quit"}
//
// The Python FakeHub is driven the same way from inside the test, so both
// fakes and the real hub meet the same probe tool.

#include <iostream>
#include <string>

#include "gompeifield/sdk/testing/fake_hub.hpp"

namespace {

using gompeifield::sdk::testing::FakeHub;
using gompeifield::sdk::testing::json;

const char* levelName(gompeifield::sdk::LogLevel level) {
  switch (level) {
    case gompeifield::sdk::LogLevel::kDebug:
      return "debug";
    case gompeifield::sdk::LogLevel::kInfo:
      return "info";
    case gompeifield::sdk::LogLevel::kWarn:
      return "warn";
    case gompeifield::sdk::LogLevel::kError:
      return "error";
  }
  return "info";
}

void reply(const json& message) { std::cout << message.to_string() << "\n" << std::flush; }

json ok(bool value = true) {
  json out(jsoncons::json_object_arg);
  out["ok"] = value;
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: gf_fake_hub_driver <gompeifield-tool.toml>\n";
    return 2;
  }
  FakeHub hub({.manifest = argv[1]});
  const auto env = hub.environment();
  json vars(jsoncons::json_object_arg);
  vars["GOMPEIFIELD_HUB_URL"] = env.hubUrl;
  vars["GOMPEIFIELD_TOOL_ID"] = env.toolId;
  vars["GOMPEIFIELD_TOKEN"] = env.token;
  vars["GOMPEIFIELD_NT_SERVER"] = env.ntHost + ":" + std::to_string(env.ntPort);
  vars["GOMPEIFIELD_DATA_DIR"] = env.dataDir.string();
  vars["GOMPEIFIELD_LOG_LEVEL"] = levelName(env.logLevel);
  if (!env.hubCa.empty()) {
    vars["GOMPEIFIELD_HUB_CA"] = env.hubCa.string();
  }
  json start(jsoncons::json_object_arg);
  start["env"] = std::move(vars);
  reply(start);

  std::string line;
  while (std::getline(std::cin, line)) {
    const auto message = json::parse(line);
    const auto cmd = message["cmd"].as<std::string>();
    if (cmd == "wait_registration") {
      reply(ok(hub.waitForRegistration()));
    } else if (cmd == "set_config") {
      hub.setConfig(message["config"]);
      reply(ok());
    } else if (cmd == "set_field") {
      hub.setField(message["field"]);
      reply(ok());
    } else if (cmd == "call_action") {
      const auto answer =
          hub.callAction(message["action"].as<std::string>(),
                         message.get_value_or<json>("params", json(jsoncons::json_object_arg)));
      json out = ok();
      if (answer) {
        json result(jsoncons::json_object_arg);
        result["ok"] = answer->ok;
        result["message"] = answer->message;
        result["data"] = answer->data;
        out["reply"] = std::move(result);
      } else {
        out["reply"] = json::null();
      }
      reply(out);
    } else if (cmd == "shutdown") {
      hub.shutdown();
      reply(ok());
    } else if (cmd == "wait_disconnect") {
      reply(ok(hub.waitForDisconnect()));
    } else if (cmd == "report") {
      json out(jsoncons::json_object_arg);
      json problems(jsoncons::json_array_arg);
      for (const auto& problem : hub.problems()) {
        problems.push_back(problem);
      }
      json logs(jsoncons::json_array_arg);
      for (const auto& entry : hub.logs()) {
        json item(jsoncons::json_object_arg);
        item["level"] = entry.level;
        item["message"] = entry.message;
        item["fields"] = entry.fields;
        logs.push_back(std::move(item));
      }
      json beats(jsoncons::json_array_arg);
      for (const auto& beat : hub.heartbeats()) {
        beats.push_back(beat.status);
      }
      out["problems"] = std::move(problems);
      out["logs"] = std::move(logs);
      out["heartbeats"] = std::move(beats);
      reply(out);
    } else if (cmd == "quit") {
      return 0;
    } else {
      std::cerr << "gf_fake_hub_driver: unknown command " << cmd << "\n";
      return 2;
    }
  }
  return 0;
}
