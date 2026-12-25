import 'dart:async';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../nt/nt4_client.dart';
import '../state/hub_connection.dart';
import 'common.dart';

class HubScreen extends StatefulWidget {
  const HubScreen({super.key, required this.connection});
  final HubConnection connection;

  @override
  State<HubScreen> createState() => _HubScreenState();
}

class _HubScreenState extends State<HubScreen> {
  RecordingStatus? _recording;

  @override
  void initState() {
    super.initState();
    unawaited(_loadRecording());
  }

  Future<void> _loadRecording() async {
    try {
      final r = await widget.connection.api.recording();
      if (mounted) setState(() => _recording = r);
    } on ApiError {
      // shown as unknown
    }
  }

  Future<void> _toggleRecording() async {
    final c = widget.connection;
    final active = _recording?.active ?? false;
    final r = await runWrite(context, c, () => active ? c.api.stopRecording() : c.api.startRecording());
    if (r != null && mounted) setState(() => _recording = r);
  }

  @override
  Widget build(BuildContext context) {
    final c = widget.connection;
    return ListenableBuilder(
      listenable: c,
      builder: (context, _) {
        final hub = c.hub;
        final theme = Theme.of(context);
        return ListView(
          padding: const EdgeInsets.all(16),
          children: [
            Text('Hub', style: theme.textTheme.titleLarge),
            const SizedBox(height: 8),
            _row('Address', c.api.endpoint.toString()),
            _row('Version', hub?.version ?? '—'),
            _row('NT4 port', hub == null ? '—' : '${hub.ntPort}'),
            _row('Field config', hub == null ? '—' : 'version ${hub.fieldVersion}'),
            _row('Time sync', hub?.timeSyncSource ?? '—'),
            _row('HTTPS', hub == null ? '—' : (hub.tlsEnabled ? 'on' : 'off (plain HTTP)')),
            if (hub?.fingerprint case final fp?)
              ListTile(
                contentPadding: EdgeInsets.zero,
                title: const Text('Certificate (SHA-256)'),
                subtitle: SelectableText(fp, style: const TextStyle(fontFamily: 'monospace')),
                trailing: IconButton(
                  tooltip: 'Copy',
                  icon: const Icon(Icons.copy),
                  onPressed: () => Clipboard.setData(ClipboardData(text: fp)),
                ),
              ),
            if (c.nt != null)
              ValueListenableBuilder(
                valueListenable: c.nt!.status,
                builder: (_, status, _) => _row('NT4', switch (status) {
                  NtStatus.connected => 'connected',
                  NtStatus.connecting => 'connecting',
                  NtStatus.disconnected => 'disconnected',
                }),
              ),
            const SizedBox(height: 24),
            Text('Recording', style: theme.textTheme.titleLarge),
            const SizedBox(height: 8),
            Row(
              children: [
                Expanded(
                  child: Text(switch (_recording) {
                    null => 'Unknown',
                    RecordingStatus(active: true, :final file) => 'Recording to ${file ?? '…'}',
                    _ => 'Not recording',
                  }),
                ),
                FilledButton.icon(
                  key: const ValueKey('recording'),
                  icon: Icon((_recording?.active ?? false) ? Icons.stop : Icons.fiber_manual_record),
                  label: Text((_recording?.active ?? false) ? 'Stop' : 'Start'),
                  onPressed: _recording == null ? null : _toggleRecording,
                ),
              ],
            ),
          ],
        );
      },
    );
  }

  Widget _row(String label, String value) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 4),
    child: Row(
      children: [
        SizedBox(width: 160, child: Text(label, style: Theme.of(context).textTheme.labelLarge)),
        Expanded(child: Text(value)),
      ],
    ),
  );
}
