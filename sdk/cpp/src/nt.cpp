#include "gompeifield/sdk/nt.hpp"

#include "gompeifield/sdk/errors.hpp"
#include "gompeifield/sdk/manifest.hpp"

namespace gompeifield::sdk {

Nt::Nt(nt::NetworkTableInstance instance, std::string toolId,
       std::map<std::string, std::string> publishes, std::map<std::string, std::string> subscribes)
    : instance_(instance),
      toolId_(std::move(toolId)),
      publishes_(std::move(publishes)),
      subscribes_(std::move(subscribes)) {}

namespace {

std::string check(const std::map<std::string, std::string>& declared, const std::string& name,
                  std::string_view type, const char* section) {
  const auto it = declared.find(name);
  if (it == declared.end()) {
    throw SdkError(name + " isn't in the manifest's [[" + section + "]]; declare it there first");
  }
  if (it->second != type) {
    throw SdkError(name + " is declared as '" + it->second + "' in [[" + section + "]], not '" +
                   std::string(type) + "'");
  }
  return name;
}

}  // namespace

std::string Nt::checkPublish(std::string_view topic, std::string_view type) const {
  return check(publishes_, resolveTopic(toolId_, topic), type, "nt.publishes");
}

std::string Nt::checkSubscribe(std::string_view topic, std::string_view type) const {
  return check(subscribes_, resolveTopic(toolId_, topic), type, "nt.subscribes");
}

nt::IntegerPublisher Nt::publishInt(std::string_view topic) {
  return instance_.GetIntegerTopic(checkPublish(topic, "int")).Publish();
}
nt::DoublePublisher Nt::publishDouble(std::string_view topic) {
  return instance_.GetDoubleTopic(checkPublish(topic, "double")).Publish();
}
nt::BooleanPublisher Nt::publishBoolean(std::string_view topic) {
  return instance_.GetBooleanTopic(checkPublish(topic, "boolean")).Publish();
}
nt::StringPublisher Nt::publishString(std::string_view topic) {
  return instance_.GetStringTopic(checkPublish(topic, "string")).Publish();
}
nt::GenericPublisher Nt::publish(std::string_view topic, std::string_view type) {
  return instance_.GetTopic(checkPublish(topic, type)).GenericPublish(type);
}

nt::IntegerSubscriber Nt::subscribeInt(std::string_view topic, std::int64_t defaultValue) {
  return instance_.GetIntegerTopic(checkSubscribe(topic, "int")).Subscribe(defaultValue);
}
nt::DoubleSubscriber Nt::subscribeDouble(std::string_view topic, double defaultValue) {
  return instance_.GetDoubleTopic(checkSubscribe(topic, "double")).Subscribe(defaultValue);
}
nt::BooleanSubscriber Nt::subscribeBoolean(std::string_view topic, bool defaultValue) {
  return instance_.GetBooleanTopic(checkSubscribe(topic, "boolean")).Subscribe(defaultValue);
}
nt::StringSubscriber Nt::subscribeString(std::string_view topic, std::string_view defaultValue) {
  return instance_.GetStringTopic(checkSubscribe(topic, "string")).Subscribe(defaultValue);
}
nt::GenericSubscriber Nt::subscribe(std::string_view topic, std::string_view type) {
  return instance_.GetTopic(checkSubscribe(topic, type)).GenericSubscribe(type);
}

}  // namespace gompeifield::sdk
