import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../state/hub_connection.dart';
import 'common.dart';

// The tool's recent logs, then new lines live from the event stream.
class LogsView extends StatefulWidget {
  const LogsView({super.key, required this.connection, required this.toolId});
  final HubConnection connection;
  final String toolId;

  static const maxLines = 2000;

  @override
  State<LogsView> createState() => _LogsViewState();
}

class _LogsViewState extends State<LogsView> {
  final List<LogLine> _lines = [];
  final _scroll = ScrollController();
  StreamSubscription<ToolLog>? _live;
  LogLevel _min = LogLevel.debug;
  bool _follow = true;
  String? _error;

  @override
  void initState() {
    super.initState();
    _live = widget.connection.logs.where((l) => l.toolId == widget.toolId).listen((l) => _add([l.line]));
    unawaited(_load());
  }

  @override
  void dispose() {
    unawaited(_live?.cancel());
    _scroll.dispose();
    super.dispose();
  }

  Future<void> _load() async {
    try {
      final lines = await widget.connection.api.logs(widget.toolId, limit: 500);
      if (!mounted) return;
      setState(() {
        _lines.clear();
        _error = null;
      });
      _add(lines);
    } on ApiError catch (e) {
      if (mounted) setState(() => _error = e.message);
    }
  }

  void _add(List<LogLine> lines) {
    if (!mounted) return; // coverage:ignore-line both callers stop first
    setState(() {
      _lines.addAll(lines);
      if (_lines.length > LogsView.maxLines) _lines.removeRange(0, _lines.length - LogsView.maxLines);
    });
    if (_follow) {
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (_scroll.hasClients) _scroll.jumpTo(_scroll.position.maxScrollExtent);
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final shown = _lines.where((l) => l.level.index >= _min.index).toList();
    final scheme = Theme.of(context).colorScheme;
    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 12, 16, 4),
          child: Row(
            children: [
              SegmentedButton<LogLevel>(
                segments: [for (final l in LogLevel.values) ButtonSegment(value: l, label: Text(l.name))],
                selected: {_min},
                showSelectedIcon: false,
                onSelectionChanged: (s) => setState(() => _min = s.first),
              ),
              const Spacer(),
              FilterChip(
                label: const Text('Follow'),
                selected: _follow,
                onSelected: (v) => setState(() => _follow = v),
              ),
              IconButton(tooltip: 'Reload', icon: const Icon(Icons.refresh), onPressed: _load),
            ],
          ),
        ),
        if (_error != null) Text(_error!, style: TextStyle(color: scheme.error)),
        Expanded(
          child: SelectionArea(
            child: ListView.builder(
              key: const ValueKey('logs'),
              controller: _scroll,
              padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
              itemCount: shown.length,
              itemBuilder: (context, i) {
                final l = shown[i];
                final color = switch (l.level) {
                  LogLevel.error => scheme.error,
                  LogLevel.warn => Colors.amber.shade800,
                  LogLevel.debug => scheme.outline,
                  LogLevel.info => null,
                };
                final time = l.time?.toLocal().toIso8601String().substring(11, 23) ?? '';
                final fields = l.fields.isEmpty
                    ? ''
                    : '  ${prettyJson(l.fields).replaceAll('\n', ' ').replaceAll(RegExp(r'\s+'), ' ')}';
                return Text(
                  '$time  ${l.level.name.padRight(5)}  ${l.stream == null || l.stream == 'sdk' ? '' : '[${l.stream}] '}${l.message}$fields',
                  style: TextStyle(fontFamily: 'monospace', fontSize: 12.5, color: color),
                );
              },
            ),
          ),
        ),
      ],
    );
  }
}
