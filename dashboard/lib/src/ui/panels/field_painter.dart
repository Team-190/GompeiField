import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../../nt/poses.dart';

// A top-down field with robots at the given poses, blue alliance wall on the
// left, +x right and +y up (WPILib field coordinates).
class FieldPainter extends CustomPainter {
  FieldPainter({required this.poses, required this.lineColor, required this.robotColor});

  static const length = 16.541; // m
  static const width = 8.069;
  static const robot = 0.9; // m, bumper to bumper

  final List<FieldPose> poses;
  final Color lineColor;
  final Color robotColor;

  @override
  void paint(Canvas canvas, Size size) {
    final scale = math.min(size.width / length, size.height / width);
    Offset at(double x, double y) => Offset(x * scale, size.height - y * scale);
    final line = Paint()
      ..color = lineColor
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.5;
    canvas.drawRect(Rect.fromPoints(at(0, 0), at(length, width)), line);
    canvas.drawLine(at(length / 2, 0), at(length / 2, width), line);
    canvas.drawRect(Rect.fromPoints(at(0, 0), at(0.15, width)), Paint()..color = Colors.blue.withValues(alpha: 0.6));
    canvas.drawRect(
      Rect.fromPoints(at(length - 0.15, 0), at(length, width)),
      Paint()..color = Colors.red.withValues(alpha: 0.6),
    );

    final body = Paint()..color = robotColor.withValues(alpha: 0.85);
    final heading = Paint()
      ..color = Colors.white
      ..strokeWidth = 2;
    for (final p in poses) {
      canvas
        ..save()
        ..translate(at(p.x, p.y).dx, at(p.x, p.y).dy)
        ..rotate(-p.heading);
      final half = robot * scale / 2;
      canvas
        ..drawRect(Rect.fromCenter(center: Offset.zero, width: half * 2, height: half * 2), body)
        ..drawLine(Offset.zero, Offset(half, 0), heading)
        ..restore();
    }
  }

  @override
  bool shouldRepaint(FieldPainter old) =>
      old.poses != poses || old.lineColor != lineColor || old.robotColor != robotColor;
}
