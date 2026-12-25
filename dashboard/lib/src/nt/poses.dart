// WPILib struct values the field widget draws. Layouts match
// wpi::Struct<Pose2d> (x, y, rotation: 3 doubles) and wpi::Struct<Pose3d>
// (x, y, z, then quaternion w, x, y, z: 7 doubles), little-endian; arrays are
// the values back to back.

import 'dart:math' as math;
import 'dart:typed_data';

class FieldPose {
  const FieldPose(this.x, this.y, this.heading);
  final double x; // meters
  final double y;
  final double heading; // radians, CCW from +x

  @override
  bool operator ==(Object other) => other is FieldPose && other.x == x && other.y == y && other.heading == heading;

  @override
  int get hashCode => Object.hash(x, y, heading);

  @override
  String toString() => 'FieldPose(${x.toStringAsFixed(3)}, ${y.toStringAsFixed(3)}, ${heading.toStringAsFixed(3)})';
}

bool isPoseType(String type) =>
    type == 'struct:Pose2d' || type == 'struct:Pose3d' || type == 'struct:Pose2d[]' || type == 'struct:Pose3d[]';

// The poses in a value of one of the pose types; empty if it doesn't fit.
List<FieldPose> decodePoses(String type, Object? value) {
  if (value is! Uint8List) {
    return const [];
  }
  final pose3d = type.startsWith('struct:Pose3d');
  final size = pose3d ? 56 : 24;
  final array = type.endsWith('[]');
  if (value.length % size != 0 || (!array && value.length != size)) {
    return const [];
  }
  final data = ByteData.sublistView(value);
  double d(int offset) => data.getFloat64(offset, Endian.little);
  return [
    for (var o = 0; o < value.length; o += size)
      if (pose3d)
        FieldPose(d(o), d(o + 8), _yaw(d(o + 24), d(o + 32), d(o + 40), d(o + 48)))
      else
        FieldPose(d(o), d(o + 8), d(o + 16)),
  ];
}

double _yaw(double w, double x, double y, double z) => math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z));

Uint8List encodePose2d(List<FieldPose> poses) {
  final data = ByteData(24 * poses.length);
  for (var i = 0; i < poses.length; i++) {
    data
      ..setFloat64(i * 24, poses[i].x, Endian.little)
      ..setFloat64(i * 24 + 8, poses[i].y, Endian.little)
      ..setFloat64(i * 24 + 16, poses[i].heading, Endian.little);
  }
  return data.buffer.asUint8List();
}
