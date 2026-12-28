// Small pieces the screens share: tool state chips, sign-in, and running a
// write with its errors shown.

import 'dart:convert';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/types.dart';
import '../state/hub_connection.dart';

class StateChip extends StatelessWidget {
  const StateChip(this.state, {super.key});
  final ToolState state;

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final (Color bg, Color fg) = switch (state) {
      // coverage:ignore-line the switch covers every state
      ToolState.running => (Colors.green.shade700, Colors.white),
      ToolState.degraded => (Colors.amber.shade700, Colors.black),
      ToolState.crashed || ToolState.configError => (scheme.error, scheme.onError),
      ToolState.starting ||
      ToolState.registering ||
      ToolState.stopping => (scheme.tertiaryContainer, scheme.onTertiaryContainer),
      _ => (scheme.surfaceContainerHighest, scheme.onSurfaceVariant),
    };
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 3),
      decoration: BoxDecoration(color: bg, borderRadius: BorderRadius.circular(12)),
      child: Text(
        state.wire,
        style: TextStyle(color: fg, fontSize: 12, fontWeight: FontWeight.w600),
      ),
    );
  }
}

void showMessage(BuildContext context, String text, {bool error = false}) {
  final messenger = ScaffoldMessenger.maybeOf(context);
  messenger?.hideCurrentSnackBar();
  messenger?.showSnackBar(
    SnackBar(
      content: Text(text),
      backgroundColor: error ? Theme.of(context).colorScheme.error : null,
      behavior: SnackBarBehavior.floating,
    ),
  );
}

// Asks for the field password if this session can't write yet. True once it can.
Future<bool> ensureSignedIn(BuildContext context, HubConnection connection) async {
  if (connection.canWrite) return true;
  if (!connection.session.passwordSet) {
    showMessage(
      context,
      "This hub has no field password yet. Set one on the hub with 'gompeifieldd set-password'.",
      error: true,
    );
    return false;
  }
  final ok = await showDialog<bool>(
    context: context,
    builder: (_) => SignInDialog(connection: connection),
  );
  return ok ?? false;
}

class SignInDialog extends StatefulWidget {
  const SignInDialog({super.key, required this.connection});
  final HubConnection connection;

  @override
  State<SignInDialog> createState() => _SignInDialogState();
}

class _SignInDialogState extends State<SignInDialog> {
  final _password = TextEditingController();
  bool _busy = false;
  String? _error;

  @override
  void dispose() {
    _password.dispose();
    super.dispose();
  }

  Future<void> _submit() async {
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      await widget.connection.login(_password.text);
      if (mounted) Navigator.pop(context, true);
    } on ApiError catch (e) {
      setState(() => _error = e.unauthorized ? 'Wrong password' : e.message);
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  @override
  Widget build(BuildContext context) => AlertDialog(
    title: const Text('Sign in'),
    content: SizedBox(
      width: 360,
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text('Changes need the field password. Viewing never does.'),
          const SizedBox(height: 12),
          TextField(
            key: const ValueKey('password'),
            controller: _password,
            obscureText: true,
            autofocus: true,
            enabled: !_busy,
            decoration: InputDecoration(
              labelText: 'Field password',
              errorText: _error,
              border: const OutlineInputBorder(),
            ),
            onSubmitted: (_) => _submit(),
          ),
        ],
      ),
    ),
    actions: [
      TextButton(onPressed: _busy ? null : () => Navigator.pop(context, false), child: const Text('Cancel')),
      FilledButton(key: const ValueKey('sign-in'), onPressed: _busy ? null : _submit, child: const Text('Sign in')),
    ],
  );
}

// Signs in if needed, runs `write`, and reports failures. Returns its result,
// or null if it didn't run or failed.
Future<T?> runWrite<T>(BuildContext context, HubConnection connection, Future<T> Function() write) async {
  if (!await ensureSignedIn(context, connection)) return null;
  try {
    return await write();
  } on ApiError catch (e) {
    if (!context.mounted) return null;
    if (connection.sessionLost(e)) {
      showMessage(context, 'Your session ended. Sign in again.', error: true);
    } else if (e.issues.isEmpty) {
      showMessage(context, e.message, error: true);
    }
    if (e.issues.isNotEmpty) rethrow; // the form shows them
    return null;
  }
}

String prettyJson(Object? value) => const JsonEncoder.withIndent('  ').convert(value);
