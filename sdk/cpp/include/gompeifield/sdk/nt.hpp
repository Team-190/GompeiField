#pragma once

// NT4 for tools. Every publisher and subscriber is checked against the
// manifest's [[nt.publishes]] / [[nt.subscribes]], so a tool can't publish a
// topic it didn't declare (the contract tests check the same thing from the
// outside). Topics are relative to /GompeiField/<tool-id>/ unless they start
// with '/'.
//
// The NT4 client starts once the hub accepts the tool's registration, so
// nothing reaches the server before then; values set earlier are sent when it
// connects.

#include <networktables/BooleanTopic.h>
#include <networktables/DoubleTopic.h>
#include <networktables/GenericEntry.h>
#include <networktables/IntegerTopic.h>
#include <networktables/NetworkTableInstance.h>
#include <networktables/StringTopic.h>
#include <networktables/StructArrayTopic.h>
#include <networktables/StructTopic.h>
#include <wpi/struct/Struct.h>

#include <map>
#include <string>
#include <string_view>

namespace gompeifield::sdk {

class Nt {
 public:
  Nt(nt::NetworkTableInstance instance, std::string toolId,
     std::map<std::string, std::string> publishes, std::map<std::string, std::string> subscribes);

  nt::IntegerPublisher publishInt(std::string_view topic);
  nt::DoublePublisher publishDouble(std::string_view topic);
  nt::BooleanPublisher publishBoolean(std::string_view topic);
  nt::StringPublisher publishString(std::string_view topic);
  // Any manifest type (arrays, json, raw, ...), as ntcore's generic publisher.
  nt::GenericPublisher publish(std::string_view topic, std::string_view type);

  template <wpi::StructSerializable T>
  nt::StructPublisher<T> publishStruct(std::string_view topic) {
    const auto name = checkPublish(topic, structType<T>(false));
    return instance_.GetStructTopic<T>(name).Publish();
  }
  template <wpi::StructSerializable T>
  nt::StructArrayPublisher<T> publishStructArray(std::string_view topic) {
    const auto name = checkPublish(topic, structType<T>(true));
    return instance_.GetStructArrayTopic<T>(name).Publish();
  }

  nt::IntegerSubscriber subscribeInt(std::string_view topic, std::int64_t defaultValue = 0);
  nt::DoubleSubscriber subscribeDouble(std::string_view topic, double defaultValue = 0);
  nt::BooleanSubscriber subscribeBoolean(std::string_view topic, bool defaultValue = false);
  nt::StringSubscriber subscribeString(std::string_view topic, std::string_view defaultValue = {});
  nt::GenericSubscriber subscribe(std::string_view topic, std::string_view type);

  // The tool's own NT instance, for anything not covered above.
  [[nodiscard]] nt::NetworkTableInstance instance() const { return instance_; }

  // Throws SdkError unless `topic` (resolved) is in the manifest with `type`.
  std::string checkPublish(std::string_view topic, std::string_view type) const;
  std::string checkSubscribe(std::string_view topic, std::string_view type) const;

 private:
  template <typename T>
  static std::string structType(bool array) {
    return "struct:" + std::string(wpi::Struct<T>::GetTypeName()) + (array ? "[]" : "");
  }

  nt::NetworkTableInstance instance_;
  std::string toolId_;
  std::map<std::string, std::string> publishes_;
  std::map<std::string, std::string> subscribes_;
};

}  // namespace gompeifield::sdk
