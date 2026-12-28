import 'dart:io';

import 'package:file_selector/file_selector.dart';
import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../state/hub_connection.dart';
import 'common.dart';
import 'tool_screen.dart';

// Asks the operator for a .gftool file: its name and bytes, or null.
typedef BundlePicker = Future<(String, List<int>)?> Function();

Future<(String, List<int>)?> pickBundleFile() async {
  final file = await openFile(
    acceptedTypeGroups: const [
      XTypeGroup(label: 'GompeiField tool', extensions: ['gftool']),
    ],
  );
  if (file == null) return null;
  return (file.name, await File(file.path).readAsBytes());
}

class ToolsScreen extends StatelessWidget {
  const ToolsScreen({super.key, required this.connection, this.pickBundle = pickBundleFile});
  final HubConnection connection;
  final BundlePicker pickBundle;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: connection,
    builder: (context, _) {
      final tools = connection.tools.values.toList();
      final Widget body;
      if (tools.isEmpty) {
        body = Center(
          child: Text(
            connection.loadError ?? (connection.hub == null ? 'Loading…' : 'No tools are installed on this hub.'),
          ),
        );
      } else {
        body = ListView.separated(
          padding: const EdgeInsets.fromLTRB(16, 16, 16, 88),
          itemCount: tools.length,
          separatorBuilder: (_, _) => const SizedBox(height: 8),
          itemBuilder: (context, i) {
            final t = tools[i];
            return Card(
              child: ListTile(
                key: ValueKey('tool:${t.id}'),
                title: Text(t.name),
                subtitle: Text([t.id, t.version, if (t.source == ToolSource.bundle) 'bundle', ?t.reason].join('  ·  ')),
                trailing: StateChip(t.state),
                onTap: () => Navigator.of(context).push(
                  MaterialPageRoute<void>(
                    builder: (_) => ToolScreen(connection: connection, toolId: t.id),
                  ),
                ),
              ),
            );
          },
        );
      }
      return Scaffold(
        body: body,
        floatingActionButton: FloatingActionButton.extended(
          key: const ValueKey('install-tool'),
          icon: const Icon(Icons.upload_file),
          label: const Text('Install tool'),
          onPressed: () => installBundle(context, connection, pickBundle),
        ),
      );
    },
  );
}

// Picks a .gftool and uploads it. The hub checks it before it changes
// anything; the tool's state then follows in the list.
Future<void> installBundle(BuildContext context, HubConnection connection, BundlePicker pick) async {
  if (!await ensureSignedIn(context, connection)) return;
  final picked = await pick();
  if (picked == null || !context.mounted) return;
  final (name, bytes) = picked;
  final limit = connection.hub?.maxBundleBytes;
  if (limit != null && bytes.length > limit) {
    showMessage(context, '$name is ${_mb(bytes.length)}; this hub takes bundles up to ${_mb(limit)}', error: true);
    return;
  }
  try {
    final result = await runWrite(context, connection, () => connection.api.install(bytes));
    if (result == null || !context.mounted) return;
    showMessage(
      context,
      result.replaces == null
          ? 'Installing ${result.id} ${result.version}'
          : 'Upgrading ${result.id} from ${result.replaces} to ${result.version}',
    );
  } on ApiError catch (e) {
    // A 422, which runWrite rethrows: what's wrong in the bundle.
    if (!context.mounted) return; // coverage:ignore-line runWrite has just checked
    final issues = [for (final i in e.issues) i.path.isEmpty ? i.message : '${i.path}: ${i.message}'].join('\n');
    await showDialog<void>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text("$name can't be installed"),
        content: SingleChildScrollView(child: SelectableText(issues)),
        actions: [TextButton(onPressed: () => Navigator.pop(context), child: const Text('OK'))],
      ),
    );
  }
}

String _mb(int bytes) => '${(bytes / (1 << 20)).toStringAsFixed(1)} MiB';
