// fieldradio: sets up and watches the field's OpenWrt router. What it does is
// in core/ (Controller); this connects it to the hub.

#include <chrono>
#include <cstdio>
#include <exception>

#include "gompeifield/fieldradio/controller.hpp"
#include "gompeifield/sdk/tool.hpp"

namespace sdk = gompeifield::sdk;
namespace fieldradio = gompeifield::fieldradio;
using namespace std::chrono_literals;

namespace {

sdk::ActionResult answer(const fieldradio::Outcome& outcome) {
  return {outcome.ok, outcome.message, outcome.data};
}

int run() {
  auto tool = sdk::Tool::fromEnv();
  fieldradio::Controller controller(tool.dataDir(),
                                    [&](const std::string& line) { tool.log().info(line); });

  auto routerUp = tool.nt().publishBoolean("router/up");
  auto routerStatus = tool.nt().publishString("router/status");
  auto networkStatus = tool.nt().publishString("network/status");
  auto pendingChanges = tool.nt().publishInt("network/pending_changes");
  auto uplinkUp = tool.nt().publishBoolean("uplink/up");
  auto uplinkAddress = tool.nt().publishString("uplink/address");
  auto download = tool.nt().publishDouble("uplink/download_mbps");
  auto upload = tool.nt().publishDouble("uplink/upload_mbps");
  auto clients = tool.nt().publishInt("clients/count");
  auto robotRadio = tool.nt().publishBoolean("robot/radio");
  auto robotController = tool.nt().publishBoolean("robot/controller");

  const auto publish = [&] {
    const auto& now = controller.snapshot();
    routerUp.Set(now.routerUp);
    routerStatus.Set(now.routerStatus);
    networkStatus.Set(now.networkStatus);
    pendingChanges.Set(now.pendingChanges);
    uplinkUp.Set(now.uplink.up);
    uplinkAddress.Set(now.uplink.address);
    download.Set(now.downloadMbps);
    upload.Set(now.uploadMbps);
    clients.Set(now.clients);
    robotRadio.Set(now.robotRadio);
    robotController.Set(now.robotController);
    tool.setHealth(now.problem.empty() ? sdk::Health::kOk : sdk::Health::kDegraded, now.problem);
  };

  tool.onConfigure([&](const sdk::json& config, const sdk::json& field) {
    controller.configure(config, field);
    publish();
  });
  tool.every(1s, [&] {
    controller.tick();
    publish();
  });

  tool.action("apply-network", [&](const sdk::json& params) {
    return answer(controller.applyNetwork(params.get_value_or<bool>("preview", false)));
  });
  tool.action("backup-router", [&](const sdk::json&) { return answer(controller.backup()); });
  tool.action("restore-router", [&](const sdk::json& params) {
    return answer(controller.restore(params.get_value_or<std::string>("backup", "")));
  });
  tool.action("test-uplink", [&](const sdk::json&) { return answer(controller.testUplink()); });

  return tool.run();
}

}  // namespace

int main() {
  try {
    return run();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "fieldradio: %s\n", e.what());
    return sdk::kExitFailure;
  }
}
