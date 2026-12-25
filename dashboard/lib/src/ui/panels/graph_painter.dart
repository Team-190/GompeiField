import 'package:material_ui/material_ui.dart';

// A number over the last `window`, autoscaled.
class GraphPainter extends CustomPainter {
  GraphPainter({
    required this.samples,
    required this.window,
    required this.now,
    required this.color,
    required this.axisColor,
    required this.textStyle,
    this.unit,
  });

  final List<(DateTime, double)> samples;
  final Duration window;
  final DateTime now;
  final Color color;
  final Color axisColor;
  final TextStyle textStyle;
  final String? unit;

  @override
  void paint(Canvas canvas, Size size) {
    final start = now.subtract(window);
    final shown = samples.where((s) => !s.$1.isBefore(start)).toList();
    final axis = Paint()
      ..color = axisColor
      ..strokeWidth = 1;
    canvas.drawLine(Offset(0, size.height), Offset(size.width, size.height), axis);
    if (shown.isEmpty) return;
    var lo = shown.first.$2;
    var hi = lo;
    for (final s in shown) {
      if (s.$2 < lo) lo = s.$2;
      if (s.$2 > hi) hi = s.$2;
    }
    if (hi - lo < 1e-9) {
      hi += 0.5;
      lo -= 0.5;
    }
    final span = window.inMicroseconds.toDouble();
    Offset at((DateTime, double) s) => Offset(
      size.width * (s.$1.difference(start).inMicroseconds / span),
      size.height * (1 - (s.$2 - lo) / (hi - lo)),
    );
    final path = Path()..moveTo(at(shown.first).dx, at(shown.first).dy);
    for (final s in shown.skip(1)) {
      final p = at(s);
      path.lineTo(p.dx, p.dy);
    }
    canvas.drawPath(
      path,
      Paint()
        ..color = color
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2,
    );
    void label(String text, Offset offset) {
      final tp = TextPainter(
        text: TextSpan(text: text, style: textStyle),
        textDirection: TextDirection.ltr,
      )..layout();
      tp.paint(canvas, offset);
    }

    final suffix = unit == null ? '' : ' $unit';
    label('${_short(hi)}$suffix', const Offset(2, 0));
    label('${_short(lo)}$suffix', Offset(2, size.height - 16));
  }

  static String _short(double v) => v.abs() >= 100 ? v.toStringAsFixed(0) : v.toStringAsFixed(2);

  @override
  bool shouldRepaint(GraphPainter old) => true;
}
