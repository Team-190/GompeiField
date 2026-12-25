"""NT4 for tools. Every publisher and subscriber is checked against the
manifest's [[nt.publishes]] / [[nt.subscribes]]. Topics are relative to
/GompeiField/<tool-id>/ unless they start with '/'.

The NT4 client starts once the hub accepts the tool's registration, so
nothing reaches the server before then; values set earlier are sent when it
connects."""

from __future__ import annotations

import ntcore
from wpiutil import wpistruct

from ._errors import SdkError
from ._manifest import resolve_topic


class Nt:
    def __init__(
        self,
        instance: ntcore.NetworkTableInstance,
        tool_id: str,
        publishes: dict[str, str],
        subscribes: dict[str, str],
    ) -> None:
        self._instance = instance
        self._tool_id = tool_id
        self._publishes = dict(publishes)
        self._subscribes = dict(subscribes)

    @property
    def instance(self) -> ntcore.NetworkTableInstance:
        """The tool's own NT instance, for anything not covered here."""
        return self._instance

    def _check(self, declared: dict[str, str], topic: str, type_: str, section: str) -> str:
        name = resolve_topic(self._tool_id, topic)
        if name not in declared:
            raise SdkError(f"{name} isn't in the manifest's [[{section}]]; declare it there first")
        if declared[name] != type_:
            raise SdkError(f"{name} is declared as {declared[name]!r} in [[{section}]], not {type_!r}")
        return name

    def check_publish(self, topic: str, type_: str) -> str:
        return self._check(self._publishes, topic, type_, "nt.publishes")

    def check_subscribe(self, topic: str, type_: str) -> str:
        return self._check(self._subscribes, topic, type_, "nt.subscribes")

    # Publishers
    def publish_int(self, topic: str) -> ntcore.IntegerPublisher:
        return self._instance.getIntegerTopic(self.check_publish(topic, "int")).publish()

    def publish_double(self, topic: str) -> ntcore.DoublePublisher:
        return self._instance.getDoubleTopic(self.check_publish(topic, "double")).publish()

    def publish_boolean(self, topic: str) -> ntcore.BooleanPublisher:
        return self._instance.getBooleanTopic(self.check_publish(topic, "boolean")).publish()

    def publish_string(self, topic: str) -> ntcore.StringPublisher:
        return self._instance.getStringTopic(self.check_publish(topic, "string")).publish()

    def publish_struct(self, topic: str, struct_type: type) -> ntcore.StructPublisher:
        name = self.check_publish(topic, "struct:" + wpistruct.getTypeName(struct_type))
        return self._instance.getStructTopic(name, struct_type).publish()

    def publish_struct_array(self, topic: str, struct_type: type) -> ntcore.StructArrayPublisher:
        name = self.check_publish(topic, "struct:" + wpistruct.getTypeName(struct_type) + "[]")
        return self._instance.getStructArrayTopic(name, struct_type).publish()

    def publish(self, topic: str, type_: str) -> ntcore.GenericPublisher:
        """Any manifest type (arrays, json, raw, ...), as ntcore's generic publisher."""
        return self._instance.getTopic(self.check_publish(topic, type_)).genericPublish(type_)

    # Subscribers
    def subscribe_int(self, topic: str, default: int = 0) -> ntcore.IntegerSubscriber:
        return self._instance.getIntegerTopic(self.check_subscribe(topic, "int")).subscribe(default)

    def subscribe_double(self, topic: str, default: float = 0.0) -> ntcore.DoubleSubscriber:
        return self._instance.getDoubleTopic(self.check_subscribe(topic, "double")).subscribe(default)

    def subscribe_boolean(self, topic: str, default: bool = False) -> ntcore.BooleanSubscriber:
        return self._instance.getBooleanTopic(self.check_subscribe(topic, "boolean")).subscribe(default)

    def subscribe_string(self, topic: str, default: str = "") -> ntcore.StringSubscriber:
        return self._instance.getStringTopic(self.check_subscribe(topic, "string")).subscribe(default)

    def subscribe(self, topic: str, type_: str) -> ntcore.GenericSubscriber:
        return self._instance.getTopic(self.check_subscribe(topic, type_)).genericSubscribe(type_)
