// Loads a schema and a value, edits a draft with SchemaForm, and saves it,
// showing the hub's 422 issues next to their fields. Shared by tool configs
// and the field config.

import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../forms/model.dart';
import '../forms/schema_form.dart';
import '../state/hub_connection.dart';
import 'common.dart';

// Waits for both, failing with the first one's own error (record `.wait`
// throws a ParallelWaitError, which callers catching ApiError would miss).
Future<(A, B)> both<A, B>(Future<A> a, Future<B> b) async {
  try {
    return await (a, b).wait;
  } on ParallelWaitError<(A?, B?), (AsyncError?, AsyncError?)> catch (e) {
    final error = (e.errors.$1 ?? e.errors.$2)!;
    Error.throwWithStackTrace(error.error, error.stackTrace);
  }
}

class Loaded {
  const Loaded(this.schema, this.value, this.version);
  final Json schema;
  final Json value;
  final int version;
}

class SchemaEditor extends StatefulWidget {
  const SchemaEditor({
    super.key,
    required this.connection,
    required this.load,
    required this.save,
    required this.remoteVersions,
    this.hiddenKeys = const {},
    this.savedMessage = 'Saved',
  });

  final HubConnection connection;
  final Future<Loaded> Function() load;
  // Saves the draft made from `basedOn`; returns the new value and version.
  final Future<(Json, int)> Function(Json draft, int basedOn) save;
  final Stream<int> remoteVersions; // versions saved by anyone, from events
  final Set<String> hiddenKeys;
  final String savedMessage;

  @override
  State<SchemaEditor> createState() => _SchemaEditorState();
}

class _SchemaEditorState extends State<SchemaEditor> {
  FormNode? _node;
  Json _saved = const {};
  Object? _draft;
  int _version = 0;
  int? _newerOnHub;
  String? _error;
  bool _saving = false;
  List<Issue> _hubIssues = const [];
  StreamSubscription<int>? _remote;

  bool get _dirty => prettyJson(_draft) != prettyJson(_saved);

  @override
  void initState() {
    super.initState();
    _remote = widget.remoteVersions.listen((v) {
      if (v <= _version || !mounted) return;
      if (_dirty) {
        setState(() => _newerOnHub = v);
      } else {
        unawaited(_reload());
      }
    });
    unawaited(_reload());
  }

  @override
  void dispose() {
    unawaited(_remote?.cancel());
    super.dispose();
  }

  Future<void> _reload() async {
    try {
      final loaded = await widget.load();
      if (!mounted) return;
      setState(() {
        _node = buildForm(loaded.schema);
        _saved = loaded.value;
        _draft = loaded.value;
        _version = loaded.version;
        _newerOnHub = null;
        _hubIssues = const [];
        _error = null;
      });
    } on ApiError catch (e) {
      if (mounted) setState(() => _error = e.message);
    }
  }

  Future<void> _save() async {
    final node = _node;
    if (node == null) return; // coverage:ignore-line there is no button before it loads
    final local = validate(node, _draft);
    if (local.isNotEmpty) {
      setState(() => _hubIssues = const []);
      showMessage(context, 'Fix the highlighted fields first', error: true);
      return;
    }
    setState(() => _saving = true);
    try {
      final result = await runWrite(context, widget.connection, () => widget.save(asJson(_draft), _version));
      if (result != null && mounted) {
        final (value, version) = result;
        setState(() {
          _saved = value;
          _draft = value;
          _version = version;
          _hubIssues = const [];
          _newerOnHub = null;
        });
        showMessage(context, '${widget.savedMessage} (version $version)');
      }
    } on ApiError catch (e) {
      if (mounted) setState(() => _hubIssues = [for (final i in e.issues) Issue(i.path, i.message)]);
    } finally {
      if (mounted) setState(() => _saving = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final node = _node;
    if (node == null) return Center(child: Text(_error ?? 'Loading…'));
    final issues = issuesByPath([...validate(node, _draft), ..._hubIssues]);
    final theme = Theme.of(context);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        // At the top, where messages at the bottom of the window can't cover it.
        Padding(
          padding: const EdgeInsets.all(12),
          child: Row(
            children: [
              Text('Version $_version${_dirty ? '  ·  unsaved changes' : ''}', key: const ValueKey('config-version')),
              if (_hubIssues.isNotEmpty) ...[
                const SizedBox(width: 12),
                Text('The hub refused it', style: TextStyle(color: theme.colorScheme.error)),
              ],
              const Spacer(),
              TextButton(
                onPressed: _dirty && !_saving
                    ? () => setState(() {
                        _draft = _saved;
                        _hubIssues = const [];
                      })
                    : null,
                child: const Text('Revert'),
              ),
              const SizedBox(width: 8),
              FilledButton(
                key: const ValueKey('save'),
                onPressed: _dirty && !_saving ? _save : null,
                child: const Text('Save'),
              ),
            ],
          ),
        ),
        const Divider(height: 1),
        if (_newerOnHub != null)
          MaterialBanner(
            content: Text('Someone saved version $_newerOnHub on the hub while you were editing.'),
            actions: [TextButton(onPressed: _reload, child: const Text('Discard mine and reload'))],
          ),
        Expanded(
          child: SingleChildScrollView(
            padding: const EdgeInsets.all(16),
            child: ConstrainedBox(
              constraints: const BoxConstraints(maxWidth: 720),
              child: SchemaForm(
                node: node,
                value: _draft,
                issues: issues,
                hiddenKeys: widget.hiddenKeys,
                enabled: !_saving,
                onChanged: (v) => setState(() {
                  _draft = v;
                  _hubIssues = const [];
                }),
              ),
            ),
          ),
        ),
      ],
    );
  }
}

class ToolConfigEditor extends StatelessWidget {
  const ToolConfigEditor({super.key, required this.connection, required this.toolId});
  final HubConnection connection;
  final String toolId;

  @override
  Widget build(BuildContext context) => SchemaEditor(
    connection: connection,
    remoteVersions: connection.configChanges.where((c) => c.$1 == toolId).map((c) => c.$2),
    load: () async {
      final (schema, config) = await both(connection.api.configSchema(toolId), connection.api.config(toolId));
      return Loaded(schema, config.config, config.version);
    },
    save: (draft, basedOn) async {
      final saved = await connection.api.putConfig(toolId, draft, basedOn: basedOn);
      return (saved.config, saved.version);
    },
  );
}
