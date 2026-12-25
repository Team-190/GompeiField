import 'dart:async';
import 'dart:convert';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../forms/model.dart';
import '../forms/schema_form.dart';
import '../state/hub_connection.dart';
import 'common.dart';
import 'logs_view.dart';
import 'panels/panel_view.dart';
import 'schema_editor.dart';

class ToolScreen extends StatefulWidget {
  const ToolScreen({super.key, required this.connection, required this.toolId});
  final HubConnection connection;
  final String toolId;

  @override
  State<ToolScreen> createState() => _ToolScreenState();
}

class _ToolScreenState extends State<ToolScreen> {
  ToolDetail? _detail;
  String? _error;
  int _seenRevision = -1;

  HubConnection get c => widget.connection;

  @override
  void initState() {
    super.initState();
    c.addListener(_onChange);
    unawaited(_load());
  }

  @override
  void dispose() {
    c.removeListener(_onChange);
    super.dispose();
  }

  void _onChange() {
    final rev = c.toolRevision[widget.toolId] ?? 0;
    if (rev != _seenRevision) unawaited(_load());
    setState(() {});
  }

  Future<void> _load() async {
    _seenRevision = c.toolRevision[widget.toolId] ?? 0;
    try {
      final detail = await c.api.tool(widget.toolId);
      if (mounted) {
        setState(() {
          _detail = detail;
          _error = null;
        });
      }
    } on ApiError catch (e) {
      if (mounted) setState(() => _error = e.status == 404 ? 'This tool was removed from the hub.' : e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    final detail = _detail;
    final summary = c.tools[widget.toolId] ?? (_error == null ? detail?.summary : null);
    if (detail == null || summary == null) {
      return Scaffold(
        appBar: AppBar(title: Text(widget.toolId)),
        body: Center(child: Text(_error ?? 'Loading…')),
      );
    }
    final tabs = <(String, Widget)>[
      ('Overview', _Overview(connection: c, detail: detail, summary: summary)),
      for (final panel in detail.panels) (panel.label, PanelView(connection: c, tool: detail, panel: panel)),
      ('Config', ToolConfigEditor(connection: c, toolId: detail.id)),
      ('Logs', LogsView(connection: c, toolId: detail.id)),
    ];
    return DefaultTabController(
      length: tabs.length,
      child: Scaffold(
        appBar: AppBar(
          title: Row(children: [Text(summary.name), const SizedBox(width: 12), StateChip(summary.state)]),
          bottom: TabBar(
            isScrollable: true,
            tabAlignment: TabAlignment.start,
            tabs: [for (final (label, _) in tabs) Tab(text: label)],
          ),
        ),
        body: TabBarView(physics: const NeverScrollableScrollPhysics(), children: [for (final (_, view) in tabs) view]),
      ),
    );
  }
}

class _Overview extends StatelessWidget {
  const _Overview({required this.connection, required this.detail, required this.summary});
  final HubConnection connection;
  final ToolDetail detail;
  final ToolSummary summary;

  List<Lifecycle> get _lifecycle => switch (summary.state) {
    ToolState.disabled => [Lifecycle.enable],
    ToolState.stopped || ToolState.crashed || ToolState.configError => [Lifecycle.start, Lifecycle.disable],
    ToolState.stopping => const [],
    _ => [Lifecycle.restart, Lifecycle.stop, Lifecycle.disable],
  };

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return ListView(
      padding: const EdgeInsets.all(16),
      children: [
        if (detail.description != null) Text(detail.description!, style: theme.textTheme.bodyLarge),
        const SizedBox(height: 12),
        Wrap(
          spacing: 24,
          runSpacing: 8,
          children: [
            _Fact('State', summary.state.wire),
            _Fact('Version', summary.version),
            _Fact('From', summary.source == ToolSource.bundle ? 'installed bundle' : 'tools folder'),
            if (detail.previousVersion != null) _Fact('Previous version', detail.previousVersion!),
            _Fact('PID', detail.pid?.toString() ?? '—'),
            _Fact('Crashes (5 min)', '${summary.restartsInWindow}'),
          ],
        ),
        if (summary.reason != null)
          Padding(
            padding: const EdgeInsets.only(top: 12),
            child: Text(summary.reason!, style: TextStyle(color: theme.colorScheme.error)),
          ),
        if (detail.upgrading)
          const Padding(padding: EdgeInsets.only(top: 12), child: Text('Changing version: waiting for it to stop…')),
        if (detail.onProbation)
          const Padding(
            padding: EdgeInsets.only(top: 12),
            child: Text('Just upgraded: the hub rolls it back if it fails in the next few seconds.'),
          ),
        if (detail.lastRollback case final r?)
          Padding(
            padding: const EdgeInsets.only(top: 12),
            child: Text(
              '${r.automatic ? 'Rolled back automatically' : 'Rolled back'} from ${r.from} to ${r.to}'
              '${r.reason.isEmpty ? '' : ': ${r.reason}'}',
              key: const ValueKey('last-rollback'),
              style: r.automatic ? TextStyle(color: theme.colorScheme.error) : null,
            ),
          ),
        const SizedBox(height: 20),
        Text('Run', style: theme.textTheme.titleMedium),
        const SizedBox(height: 8),
        Wrap(
          spacing: 8,
          children: [
            for (final action in _lifecycle)
              OutlinedButton(
                key: ValueKey('lifecycle:${action.name}'),
                onPressed: () => runWrite(context, connection, () => connection.api.lifecycle(detail.id, action)),
                child: Text(action.name[0].toUpperCase() + action.name.substring(1)),
              ),
          ],
        ),
        if (summary.source == ToolSource.bundle) ...[
          const SizedBox(height: 20),
          Text('Installed bundle', style: theme.textTheme.titleMedium),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            children: [
              OutlinedButton.icon(
                key: const ValueKey('rollback'),
                icon: const Icon(Icons.undo),
                label: Text(detail.previousVersion == null ? 'Roll back' : 'Roll back to ${detail.previousVersion}'),
                onPressed: detail.upgrading ? null : () => _rollback(context),
              ),
              OutlinedButton.icon(
                key: const ValueKey('remove'),
                icon: const Icon(Icons.delete_outline),
                label: const Text('Remove'),
                onPressed: detail.upgrading ? null : () => _remove(context),
              ),
            ],
          ),
        ],
        if (detail.actions.isNotEmpty) ...[
          const SizedBox(height: 20),
          Text('Actions', style: theme.textTheme.titleMedium),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 8,
            children: [for (final a in detail.actions) ActionButton(connection: connection, tool: detail, action: a)],
          ),
        ],
        if (detail.publishes.isNotEmpty) ...[
          const SizedBox(height: 20),
          Text('Publishes', style: theme.textTheme.titleMedium),
          for (final t in detail.publishes)
            ListTile(dense: true, title: Text(detail.resolveTopic(t.topic)), trailing: Text(t.type)),
        ],
      ],
    );
  }
}

extension on _Overview {
  Future<void> _rollback(BuildContext context) async {
    final ok = await _confirm(
      context,
      'Roll back ${summary.name}?',
      detail.previousVersion == null
          ? 'It goes back to the copy in the hub\'s tools folder.'
          : 'It goes back to version ${detail.previousVersion}. A second rollback comes forward again.',
      'Roll back',
    );
    if (!ok || !context.mounted) return;
    await runWrite(context, connection, () => connection.api.rollback(detail.id));
  }

  Future<void> _remove(BuildContext context) async {
    final ok = await _confirm(
      context,
      'Remove ${summary.name}?',
      'The installed bundle is stopped and removed. If the hub has a copy in its tools folder, that copy '
          'takes over. The tool\'s config, logs and data are kept.',
      'Remove',
    );
    if (!ok || !context.mounted) return;
    final replaced = await runWrite(context, connection, () => connection.api.remove(detail.id));
    if (replaced == false && context.mounted) Navigator.of(context).maybePop();
  }
}

Future<bool> _confirm(BuildContext context, String title, String text, String verb) async =>
    await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(title),
        content: Text(text),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(
            key: ValueKey('confirm:$verb'),
            onPressed: () => Navigator.pop(context, true),
            child: Text(verb),
          ),
        ],
      ),
    ) ??
    false;

class _Fact extends StatelessWidget {
  const _Fact(this.label, this.value);
  final String label;
  final String value;

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      Text(label, style: Theme.of(context).textTheme.labelMedium),
      Text(value, style: Theme.of(context).textTheme.titleMedium),
    ],
  );
}

class ActionButton extends StatelessWidget {
  const ActionButton({super.key, required this.connection, required this.tool, required this.action, this.label});
  final HubConnection connection;
  final ToolDetail tool;
  final ManifestAction action;
  final String? label;

  @override
  Widget build(BuildContext context) => FilledButton.tonal(
    key: ValueKey('action:${action.id}'),
    onPressed: () => runToolAction(context, connection, tool, action),
    child: Text(label ?? action.label),
  );
}

Future<void> runToolAction(
  BuildContext context,
  HubConnection connection,
  ToolDetail tool,
  ManifestAction action,
) async {
  Json params = const {};
  if (action.hasParams) {
    final entered = await showDialog<Json>(
      context: context,
      builder: (_) => _ParamsDialog(action: action),
    );
    if (entered == null) return;
    params = entered;
  } else if (action.confirm) {
    final ok = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text('${action.label}?'),
        content: Text('Run "${action.label}" on ${tool.summary.name}?'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Run')),
        ],
      ),
    );
    if (ok != true) return;
  }
  if (!context.mounted) return;
  final result = await runWrite(context, connection, () => connection.api.callAction(tool.id, action.id, params));
  if (result == null || !context.mounted) return;
  final text = [action.label, ?result.message, if (result.data.isNotEmpty) jsonEncode(result.data)].join(': ');
  showMessage(context, result.ok ? text : '${action.label} failed: ${result.message ?? ''}', error: !result.ok);
}

class _ParamsDialog extends StatefulWidget {
  const _ParamsDialog({required this.action});
  final ManifestAction action;

  @override
  State<_ParamsDialog> createState() => _ParamsDialogState();
}

class _ParamsDialogState extends State<_ParamsDialog> {
  late final FormNode _node = buildForm(widget.action.params);
  late Object? _value = initialValue(_node);
  List<Issue> _issues = const [];

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: Text(widget.action.label),
    content: SizedBox(
      width: 480,
      child: SingleChildScrollView(
        child: SchemaForm(
          node: _node,
          value: _value,
          issues: issuesByPath(_issues),
          onChanged: (v) => setState(() => _value = v),
        ),
      ),
    ),
    actions: [
      TextButton(onPressed: () => Navigator.pop(context), child: const Text('Cancel')),
      FilledButton(
        onPressed: () {
          final issues = validate(_node, _value);
          if (issues.isNotEmpty) {
            setState(() => _issues = issues);
            return;
          }
          Navigator.pop(context, asJson(_value));
        },
        child: const Text('Run'),
      ),
    ],
  );
}
