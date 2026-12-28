// A tool's declarative panel (decision D4): its widgets on a 4-column grid,
// each bound to one of the tool's NT topics or actions.

import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import '../../api/types.dart';
import '../../nt/nt4_client.dart';
import '../../nt/poses.dart';
import '../../state/hub_connection.dart';
import '../tool_screen.dart';
import 'field_painter.dart';
import 'graph_painter.dart';

class PanelView extends StatelessWidget {
  const PanelView({super.key, required this.connection, required this.tool, required this.panel});
  final HubConnection connection;
  final ToolDetail tool;
  final Panel panel;

  static const columns = 4;
  static const gap = 12.0;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, constraints) {
      final unit = (constraints.maxWidth - 32 - gap * (columns - 1)) / columns;
      return SingleChildScrollView(
        padding: const EdgeInsets.all(16),
        child: Wrap(
          spacing: gap,
          runSpacing: gap,
          children: [
            for (final (i, w) in panel.widgets.indexed)
              SizedBox(
                key: ValueKey('widget:${panel.id}:$i'),
                width: unit * w.width + gap * (w.width - 1),
                child: _card(context, w),
              ),
          ],
        ),
      );
    },
  );

  Widget _card(BuildContext context, PanelWidget w) {
    final title = w.label ?? (w.kind == WidgetKind.action ? tool.action(w.action ?? '')?.label : w.topic) ?? '';
    final Widget body = switch (w.kind) {
      WidgetKind.action => switch (tool.action(w.action ?? '')) {
        final a? => Align(
          alignment: Alignment.centerLeft,
          child: ActionButton(connection: connection, tool: tool, action: a, label: w.label),
        ),
        null => const Text('unknown action'),
      },
      _ => _TopicWidget(connection: connection, tool: tool, widget: w),
    };
    return Card.outlined(
      margin: EdgeInsets.zero,
      child: Padding(
        padding: const EdgeInsets.all(12),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            if (w.kind != WidgetKind.action) Text(title, style: Theme.of(context).textTheme.labelLarge),
            if (w.kind != WidgetKind.action) const SizedBox(height: 8),
            body,
          ],
        ),
      ),
    );
  }
}

// Holds the topic subscribed while it's on screen.
class _TopicWidget extends StatefulWidget {
  const _TopicWidget({required this.connection, required this.tool, required this.widget});
  final HubConnection connection;
  final ToolDetail tool;
  final PanelWidget widget;

  @override
  State<_TopicWidget> createState() => _TopicWidgetState();
}

class _TopicWidgetState extends State<_TopicWidget> {
  NtClient? _nt;
  NtTopic? _topic;

  @override
  void initState() {
    super.initState();
    widget.connection.addListener(_attach);
    _attach();
  }

  void _attach() {
    final nt = widget.connection.nt;
    if (nt == null || identical(nt, _nt)) return;
    _detach();
    _nt = nt;
    final name = widget.tool.resolveTopic(widget.widget.topic ?? '');
    final keep = Duration(milliseconds: (widget.widget.windowS * 1000).round());
    setState(() => _topic = nt.acquire(name, keep: keep));
  }

  void _detach() {
    final topic = _topic;
    if (topic != null) _nt?.release(topic);
    _topic = null;
  }

  @override
  void dispose() {
    widget.connection.removeListener(_attach);
    _detach();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final topic = _topic;
    if (topic == null) return const Text('—');
    final w = widget.widget;
    final type = widget.tool.typeOf(w.topic ?? '') ?? topic.type ?? '';
    return ListenableBuilder(
      listenable: topic,
      builder: (context, _) {
        final value = topic.latest?.value;
        final theme = Theme.of(context);
        switch (w.kind) {
          case WidgetKind.value:
            return Text(
              value == null ? '—' : '${formatValue(value)}${w.unit == null ? '' : ' ${w.unit}'}',
              key: const ValueKey('value'),
              style: theme.textTheme.headlineMedium,
            );
          case WidgetKind.boolean:
            final on = value == true;
            return Row(
              children: [
                Icon(
                  Icons.circle,
                  color: value == null ? theme.disabledColor : (on ? Colors.green : theme.colorScheme.error),
                ),
                const SizedBox(width: 8),
                Text(value == null ? '—' : (on ? 'true' : 'false'), key: const ValueKey('value')),
              ],
            );
          case WidgetKind.graph:
            return SizedBox(
              height: 160,
              child: CustomPaint(
                painter: GraphPainter(
                  samples: List.of(topic.history),
                  window: Duration(milliseconds: (w.windowS * 1000).round()),
                  now: DateTime.now(),
                  color: theme.colorScheme.primary,
                  axisColor: theme.colorScheme.outlineVariant,
                  textStyle: theme.textTheme.bodySmall!,
                  unit: w.unit,
                ),
                size: Size.infinite,
              ),
            );
          case WidgetKind.field:
            final poses = decodePoses(type, value);
            return Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                AspectRatio(
                  aspectRatio: FieldPainter.length / FieldPainter.width,
                  child: CustomPaint(
                    painter: FieldPainter(
                      poses: poses,
                      lineColor: theme.colorScheme.outline,
                      robotColor: theme.colorScheme.primary,
                    ),
                  ),
                ),
                const SizedBox(height: 4),
                Text(
                  poses.isEmpty
                      ? '—'
                      : poses
                            .map(
                              (p) =>
                                  '(${p.x.toStringAsFixed(2)}, ${p.y.toStringAsFixed(2)}) ${(p.heading * 180 / math.pi).toStringAsFixed(0)}°',
                            )
                            .join('   '),
                  key: const ValueKey('value'),
                  style: theme.textTheme.bodySmall,
                ),
              ],
            );
          // coverage:ignore-start drawn above but the switch needs it
          case WidgetKind.action:
            return const SizedBox.shrink();
          // coverage:ignore-end
        }
      },
    );
  }
}

String formatValue(Object? value) => switch (value) {
  final double d when d == d.roundToDouble() && d.abs() < 1e12 => d.toStringAsFixed(1),
  final double d => d.toStringAsFixed(3),
  final List<Object?> l => '[${l.map(formatValue).join(', ')}]',
  _ => '$value',
};
