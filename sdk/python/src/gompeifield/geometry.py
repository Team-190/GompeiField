"""Field geometry types that publish as WPILib structs (struct:Pose2d, ...),
with WPILib's type names, schemas and byte layout, so AdvantageScope shows
them on its 2D and 3D fields. Meters and radians, WPILib field coordinates.
Tools that use robotpy-wpimath can publish wpimath.geometry types instead;
it's the same on the wire.

The struct descriptors are written out here rather than made with
wpiutil.wpistruct.make_wpistruct: its generated unpack is wrong for structs
with a single field (Rotation2d, Rotation3d), and this way the schema strings
match WPILib and the C++ SDK exactly.
"""

from __future__ import annotations

import dataclasses
import math
import struct
from collections.abc import Callable
from typing import Any, TypeVar

from wpiutil import wpistruct
from wpiutil.wpistruct.desc import StructDescriptor

__all__ = [
    "Translation2d",
    "Rotation2d",
    "Pose2d",
    "Translation3d",
    "Quaternion",
    "Rotation3d",
    "Pose3d",
]

T = TypeVar("T")

# A field is a double (None) or a nested struct type.
_Fields = list[tuple[str, type | None]]


def _wpistruct(name: str, fields: _Fields) -> Callable[[type[T]], type[T]]:
    def wrap(cls: type[T]) -> type[T]:
        fmt = "<" + "".join("d" if t is None else f"{wpistruct.getSize(t)}s" for _, t in fields)
        layout = struct.Struct(fmt)
        nested = [t for _, t in fields if t is not None]

        def to_values(v: Any) -> list[Any]:
            return [
                float(getattr(v, f)) if t is None else wpistruct.pack(getattr(v, f)) for f, t in fields
            ]

        def pack(v: Any) -> bytes:
            return layout.pack(*to_values(v))

        def pack_into(v: Any, buffer: Any) -> None:
            layout.pack_into(buffer, 0, *to_values(v))

        def unpack(data: Any) -> Any:
            raw = layout.unpack(bytes(data))
            return cls(*(r if t is None else wpistruct.unpack(t, r) for r, (_, t) in zip(raw, fields)))

        def for_each_nested(fn: Callable[[str, str], None]) -> None:
            for t in nested:
                wpistruct.forEachNested(t, fn)

        cls.WPIStruct = StructDescriptor(  # type: ignore[attr-defined]
            typename=name,
            schema=";".join(f"{'double' if t is None else wpistruct.getTypeName(t)} {f}" for f, t in fields),
            size=layout.size,
            pack=pack,
            packInto=pack_into,
            unpack=unpack,
            forEachNested=for_each_nested if nested else None,
        )
        return cls

    return wrap


@_wpistruct("Translation2d", [("x", None), ("y", None)])
@dataclasses.dataclass
class Translation2d:
    x: float = 0.0
    y: float = 0.0


@_wpistruct("Rotation2d", [("value", None)])
@dataclasses.dataclass
class Rotation2d:
    value: float = 0.0  # radians


@_wpistruct("Pose2d", [("translation", Translation2d), ("rotation", Rotation2d)])
@dataclasses.dataclass
class Pose2d:
    translation: Translation2d = dataclasses.field(default_factory=Translation2d)
    rotation: Rotation2d = dataclasses.field(default_factory=Rotation2d)

    @classmethod
    def of(cls, x: float, y: float, radians: float) -> Pose2d:
        return cls(Translation2d(x, y), Rotation2d(radians))


@_wpistruct("Translation3d", [("x", None), ("y", None), ("z", None)])
@dataclasses.dataclass
class Translation3d:
    x: float = 0.0
    y: float = 0.0
    z: float = 0.0


@_wpistruct("Quaternion", [("w", None), ("x", None), ("y", None), ("z", None)])
@dataclasses.dataclass
class Quaternion:
    w: float = 1.0
    x: float = 0.0
    y: float = 0.0
    z: float = 0.0


@_wpistruct("Rotation3d", [("q", Quaternion)])
@dataclasses.dataclass
class Rotation3d:
    q: Quaternion = dataclasses.field(default_factory=Quaternion)

    @classmethod
    def from_roll_pitch_yaw(cls, roll: float, pitch: float, yaw: float) -> Rotation3d:
        """Extrinsic roll, pitch, yaw (X, Y, Z), as wpimath's Rotation3d(roll, pitch, yaw)."""
        cr, sr = math.cos(roll / 2), math.sin(roll / 2)
        cp, sp = math.cos(pitch / 2), math.sin(pitch / 2)
        cy, sy = math.cos(yaw / 2), math.sin(yaw / 2)
        return cls(
            Quaternion(
                cr * cp * cy + sr * sp * sy,
                sr * cp * cy - cr * sp * sy,
                cr * sp * cy + sr * cp * sy,
                cr * cp * sy - sr * sp * cy,
            )
        )


@_wpistruct("Pose3d", [("translation", Translation3d), ("rotation", Rotation3d)])
@dataclasses.dataclass
class Pose3d:
    translation: Translation3d = dataclasses.field(default_factory=Translation3d)
    rotation: Rotation3d = dataclasses.field(default_factory=Rotation3d)
