#pragma once

// Field geometry types that publish as WPILib structs (struct:Pose2d,
// struct:Pose3d, ...), with the same type names and schemas as WPILib's own,
// so AdvantageScope shows them on its 2D and 3D fields. Units are meters and
// radians, field coordinates as WPILib defines them. Tools that use wpimath
// can publish frc::Pose2d instead; it's the same on the wire.

#include <wpi/struct/Struct.h>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace gompeifield::sdk {

struct Translation2d {
  double x = 0;
  double y = 0;
};

struct Rotation2d {
  double radians = 0;
};

struct Pose2d {
  Translation2d translation;
  Rotation2d rotation;

  static Pose2d of(double x, double y, double radians) { return {{x, y}, {radians}}; }
};

struct Translation3d {
  double x = 0;
  double y = 0;
  double z = 0;
};

struct Quaternion {
  double w = 1;
  double x = 0;
  double y = 0;
  double z = 0;
};

struct Rotation3d {
  Quaternion q;

  // Extrinsic roll, pitch, yaw (X, Y, Z), as frc::Rotation3d(roll, pitch, yaw).
  static Rotation3d fromRollPitchYaw(double roll, double pitch, double yaw) {
    const double cr = std::cos(roll / 2), sr = std::sin(roll / 2);
    const double cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
    const double cy = std::cos(yaw / 2), sy = std::sin(yaw / 2);
    return {{cr * cp * cy + sr * sp * sy, sr * cp * cy - cr * sp * sy, cr * sp * cy + sr * cp * sy,
             cr * cp * sy - sr * sp * cy}};
  }
};

struct Pose3d {
  Translation3d translation;
  Rotation3d rotation;
};

namespace detail {
inline void packDouble(std::span<uint8_t> data, std::size_t offset, double value) {
  const auto bits = std::bit_cast<std::uint64_t>(value);
  for (std::size_t i = 0; i < 8; ++i) {
    data[offset + i] = static_cast<uint8_t>(bits >> (8 * i));  // little-endian, as NT4 structs are
  }
}
inline double unpackDouble(std::span<const uint8_t> data, std::size_t offset) {
  std::uint64_t bits = 0;
  for (std::size_t i = 0; i < 8; ++i) {
    bits |= static_cast<std::uint64_t>(data[offset + i]) << (8 * i);
  }
  return std::bit_cast<double>(bits);
}
}  // namespace detail

}  // namespace gompeifield::sdk

template <>
struct wpi::Struct<gompeifield::sdk::Translation2d> {
  static constexpr std::string_view GetTypeName() { return "Translation2d"; }
  static constexpr size_t GetSize() { return 16; }
  static constexpr std::string_view GetSchema() { return "double x;double y"; }
  static gompeifield::sdk::Translation2d Unpack(std::span<const uint8_t> data) {
    using gompeifield::sdk::detail::unpackDouble;
    return {unpackDouble(data, 0), unpackDouble(data, 8)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Translation2d& value) {
    gompeifield::sdk::detail::packDouble(data, 0, value.x);
    gompeifield::sdk::detail::packDouble(data, 8, value.y);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Rotation2d> {
  static constexpr std::string_view GetTypeName() { return "Rotation2d"; }
  static constexpr size_t GetSize() { return 8; }
  static constexpr std::string_view GetSchema() { return "double value"; }
  static gompeifield::sdk::Rotation2d Unpack(std::span<const uint8_t> data) {
    return {gompeifield::sdk::detail::unpackDouble(data, 0)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Rotation2d& value) {
    gompeifield::sdk::detail::packDouble(data, 0, value.radians);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Pose2d> {
  static constexpr std::string_view GetTypeName() { return "Pose2d"; }
  static constexpr size_t GetSize() { return 24; }
  static constexpr std::string_view GetSchema() {
    return "Translation2d translation;Rotation2d rotation";
  }
  static gompeifield::sdk::Pose2d Unpack(std::span<const uint8_t> data) {
    return {wpi::UnpackStruct<gompeifield::sdk::Translation2d, 0>(data),
            wpi::UnpackStruct<gompeifield::sdk::Rotation2d, 16>(data)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Pose2d& value) {
    wpi::PackStruct<0>(data, value.translation);
    wpi::PackStruct<16>(data, value.rotation);
  }
  static void ForEachNested(std::invocable<std::string_view, std::string_view> auto fn) {
    wpi::ForEachStructSchema<gompeifield::sdk::Translation2d>(fn);
    wpi::ForEachStructSchema<gompeifield::sdk::Rotation2d>(fn);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Translation3d> {
  static constexpr std::string_view GetTypeName() { return "Translation3d"; }
  static constexpr size_t GetSize() { return 24; }
  static constexpr std::string_view GetSchema() { return "double x;double y;double z"; }
  static gompeifield::sdk::Translation3d Unpack(std::span<const uint8_t> data) {
    using gompeifield::sdk::detail::unpackDouble;
    return {unpackDouble(data, 0), unpackDouble(data, 8), unpackDouble(data, 16)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Translation3d& value) {
    gompeifield::sdk::detail::packDouble(data, 0, value.x);
    gompeifield::sdk::detail::packDouble(data, 8, value.y);
    gompeifield::sdk::detail::packDouble(data, 16, value.z);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Quaternion> {
  static constexpr std::string_view GetTypeName() { return "Quaternion"; }
  static constexpr size_t GetSize() { return 32; }
  static constexpr std::string_view GetSchema() { return "double w;double x;double y;double z"; }
  static gompeifield::sdk::Quaternion Unpack(std::span<const uint8_t> data) {
    using gompeifield::sdk::detail::unpackDouble;
    return {unpackDouble(data, 0), unpackDouble(data, 8), unpackDouble(data, 16),
            unpackDouble(data, 24)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Quaternion& value) {
    gompeifield::sdk::detail::packDouble(data, 0, value.w);
    gompeifield::sdk::detail::packDouble(data, 8, value.x);
    gompeifield::sdk::detail::packDouble(data, 16, value.y);
    gompeifield::sdk::detail::packDouble(data, 24, value.z);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Rotation3d> {
  static constexpr std::string_view GetTypeName() { return "Rotation3d"; }
  static constexpr size_t GetSize() { return 32; }
  static constexpr std::string_view GetSchema() { return "Quaternion q"; }
  static gompeifield::sdk::Rotation3d Unpack(std::span<const uint8_t> data) {
    return {wpi::UnpackStruct<gompeifield::sdk::Quaternion, 0>(data)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Rotation3d& value) {
    wpi::PackStruct<0>(data, value.q);
  }
  static void ForEachNested(std::invocable<std::string_view, std::string_view> auto fn) {
    wpi::ForEachStructSchema<gompeifield::sdk::Quaternion>(fn);
  }
};

template <>
struct wpi::Struct<gompeifield::sdk::Pose3d> {
  static constexpr std::string_view GetTypeName() { return "Pose3d"; }
  static constexpr size_t GetSize() { return 56; }
  static constexpr std::string_view GetSchema() {
    return "Translation3d translation;Rotation3d rotation";
  }
  static gompeifield::sdk::Pose3d Unpack(std::span<const uint8_t> data) {
    return {wpi::UnpackStruct<gompeifield::sdk::Translation3d, 0>(data),
            wpi::UnpackStruct<gompeifield::sdk::Rotation3d, 24>(data)};
  }
  static void Pack(std::span<uint8_t> data, const gompeifield::sdk::Pose3d& value) {
    wpi::PackStruct<0>(data, value.translation);
    wpi::PackStruct<24>(data, value.rotation);
  }
  static void ForEachNested(std::invocable<std::string_view, std::string_view> auto fn) {
    wpi::ForEachStructSchema<gompeifield::sdk::Translation3d>(fn);
    wpi::ForEachStructSchema<gompeifield::sdk::Rotation3d>(fn);
  }
};

static_assert(wpi::StructSerializable<gompeifield::sdk::Pose2d>);
static_assert(wpi::StructSerializable<gompeifield::sdk::Pose3d>);
