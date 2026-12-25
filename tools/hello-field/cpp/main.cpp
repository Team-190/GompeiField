// hello-field (C++): the example GompeiField tool. It publishes a counter and
// a fake robot driving a circle around the middle of the field, has one
// action, and follows config changes live. Start new tools from this file.
//
// The hub starts it with the GOMPEIFIELD_* environment, in the directory that
// holds gompeifield-tool.toml. To try it without a hub, see
// sdk/cpp/include/gompeifield/sdk/testing/fake_hub.hpp.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <numbers>

#include "gompeifield/sdk/geometry.hpp"
#include "gompeifield/sdk/tool.hpp"

namespace sdk = gompeifield::sdk;
using namespace std::chrono_literals;

namespace {

constexpr double kFieldCenterX = 8.27;  // meters, 2026 field
constexpr double kFieldCenterY = 4.035;
constexpr double kAngularSpeed = 0.5;  // rad/s around the circle

std::chrono::nanoseconds periodFor(double hz) {
  return std::chrono::nanoseconds(static_cast<long long>(1e9 / hz));
}

int run() {
  auto tool = sdk::Tool::fromEnv();

  // Everything here is touched only from SDK callbacks, which run one at a
  // time, so it needs no locking.
  std::int64_t count = 0;
  double rateHz = 10;
  double radius = 2;
  std::int64_t fieldVersion = -1;
  auto started = std::chrono::steady_clock::now();

  auto counter = tool.nt().publishInt("counter");
  auto pose = tool.nt().publishStruct<sdk::Pose2d>("pose");
  auto field = tool.nt().subscribeInt("/GompeiField/hub/field/version", -1);

  auto tick = tool.every(periodFor(rateHz), [&] {
    counter.Set(++count);
    const double t =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    const double angle = kAngularSpeed * t;
    pose.Set(sdk::Pose2d::of(kFieldCenterX + radius * std::cos(angle),
                             kFieldCenterY + radius * std::sin(angle),
                             angle + std::numbers::pi / 2));  // facing along the circle
    if (const auto version = field.Get(); version != fieldVersion) {
      fieldVersion = version;
      tool.log().info("field config version",
                      sdk::json::parse("{\"version\":" + std::to_string(version) + "}"));
    }
  });

  tool.onConfigure([&](const sdk::json& config, const sdk::json&) {
    rateHz = config.get_value_or<double>("publish_rate_hz", 10);
    radius = config.get_value_or<double>("fake_pose_radius_m", 2);
    tick.setPeriod(periodFor(rateHz));
    tool.log().info("configured",
                    sdk::json::parse("{\"publish_rate_hz\":" + std::to_string(rateHz) +
                                     ",\"fake_pose_radius_m\":" + std::to_string(radius) + "}"));
  });

  tool.action("reset-counter", [&](const sdk::json&) {
    sdk::json data(jsoncons::json_object_arg);
    data["previous"] = count;
    count = 0;
    counter.Set(count);
    return sdk::ActionResult::success("counter reset", std::move(data));
  });

  tool.onShutdown([&] {
    tool.log().info("shutting down", sdk::json::parse("{\"count\":" + std::to_string(count) + "}"));
  });

  return tool.run();
}

}  // namespace

int main() {
  try {
    return run();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "hello-field: %s\n", e.what());
    return sdk::kExitFailure;
  }
}
