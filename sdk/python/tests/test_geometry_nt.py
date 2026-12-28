import math

import ntcore
import pytest
from wpiutil import wpistruct

from gompeifield import ManifestInfo, Nt, SdkError
from gompeifield.geometry import Pose2d, Pose3d, Rotation3d, Translation3d

from .conftest import MANIFEST


def test_pose2d_packs_like_wpilib_and_the_cpp_sdk() -> None:
    data = wpistruct.pack(Pose2d.of(1.5, -2.25, math.pi / 2))
    assert len(data) == 24
    assert data[:8] == bytes.fromhex("000000000000f83f")  # 1.5, little-endian
    back = wpistruct.unpack(Pose2d, data)
    assert (back.translation.x, back.translation.y) == (1.5, -2.25)
    assert wpistruct.getTypeName(Pose3d) == "Pose3d"
    assert wpistruct.getSize(Pose3d) == 56


def test_rotation3d_from_yaw() -> None:
    r = Rotation3d.from_roll_pitch_yaw(0, 0, math.pi / 2)
    assert r.q.w == pytest.approx(math.cos(math.pi / 4))
    assert r.q.z == pytest.approx(math.sin(math.pi / 4))
    back = wpistruct.unpack(Pose3d, wpistruct.pack(Pose3d(Translation3d(1, 2, 3), r)))
    assert back.translation.z == 3


@pytest.fixture
def nt():
    info = ManifestInfo.load(MANIFEST)
    instance = ntcore.NetworkTableInstance.create()
    yield instance, Nt(instance, info.id, info.publishes, info.subscribes)
    ntcore.NetworkTableInstance.destroy(instance)


def test_publishes_only_what_the_manifest_declares(nt) -> None:
    instance, wrapper = nt
    counter = wrapper.publish_int("counter")
    counter.set(3)
    assert instance.getIntegerTopic("/GompeiField/sdk-test/counter").getEntry(0).get() == 3
    pose = wrapper.publish_struct("pose", Pose2d)
    poses = wrapper.publish_struct_array("poses", Pose3d)
    names = wrapper.publish("names", "string[]")
    assert instance.getTopic("/GompeiField/sdk-test/pose").getTypeString() == "struct:Pose2d"
    assert instance.getTopic("/GompeiField/sdk-test/poses").getTypeString() == "struct:Pose3d[]"
    version = wrapper.subscribe_int("/GompeiField/hub/field/version")
    del pose, poses, names, version

    with pytest.raises(SdkError, match="/GompeiField/sdk-test/undeclared"):
        wrapper.publish_int("undeclared")
    with pytest.raises(SdkError):
        wrapper.publish_double("counter")  # declared as int
    with pytest.raises(SdkError):
        wrapper.publish_struct("pose", Pose3d)  # declared as Pose2d
    with pytest.raises(SdkError):
        wrapper.subscribe_int("counter")  # not a subscription


def test_schemas_match_wpilib_and_single_field_structs_round_trip() -> None:
    from gompeifield.geometry import Rotation2d

    nested: list[str] = []
    wpistruct.forEachNested(Pose3d, lambda name, schema: nested.append(f"{name}={schema}"))
    assert nested == [
        "struct:Translation3d=double x;double y;double z",
        "struct:Quaternion=double w;double x;double y;double z",
        "struct:Rotation3d=Quaternion q",
        "struct:Pose3d=Translation3d translation;Rotation3d rotation",
    ]
    assert wpistruct.unpack(Rotation2d, wpistruct.pack(Rotation2d(0.25))) == Rotation2d(0.25)
    assert wpistruct.unpack(Pose2d, wpistruct.pack(Pose2d.of(1, 2, 3))) == Pose2d.of(1.0, 2.0, 3.0)


def test_packs_into_a_buffer() -> None:
    pose = Pose2d.of(1.5, -2.25, 0.5)
    buffer = bytearray(24)
    Pose2d.WPIStruct.packInto(pose, buffer)
    assert bytes(buffer) == wpistruct.pack(pose)


def test_has_every_basic_type(nt) -> None:
    instance, _ = nt
    topics = {"/t/d": "double", "/t/b": "boolean", "/t/s": "string", "/t/a": "double[]"}
    wrapper = Nt(instance, "t", topics, topics)
    assert wrapper.instance is instance
    d = wrapper.subscribe_double("/t/d", 0.5)
    b = wrapper.subscribe_boolean("/t/b", True)
    s = wrapper.subscribe_string("/t/s", "none")
    a = wrapper.subscribe("/t/a", "double[]")
    assert (d.get(), b.get(), s.get()) == (0.5, True, "none")
    publishers = (
        wrapper.publish_double("/t/d"),
        wrapper.publish_boolean("/t/b"),
        wrapper.publish_string("/t/s"),
        wrapper.publish("/t/a", "double[]"),
    )
    publishers[0].set(1.5)
    publishers[1].set(False)
    publishers[2].set("some")
    publishers[3].setDoubleArray([1.0, 2.0])
    assert (d.get(), b.get(), s.get()) == (1.5, False, "some")
    assert list(a.getDoubleArray([])) == [1.0, 2.0]
