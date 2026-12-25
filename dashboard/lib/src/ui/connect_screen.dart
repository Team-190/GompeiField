// Picking a hub: saved ones, ones found over mDNS, or an address. The first
// connection to a hub shows its certificate fingerprint to trust (D4).

import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/discovery.dart';
import '../api/tls.dart';
import '../state/hub_connection.dart';
import '../state/settings.dart';
import 'app.dart';

class ConnectScreen extends StatefulWidget {
  const ConnectScreen({super.key, required this.services, required this.onConnected});
  final AppServices services;
  final void Function(HubConnection connection, String name) onConnected;

  @override
  State<ConnectScreen> createState() => _ConnectScreenState();
}

class _ConnectScreenState extends State<ConnectScreen> {
  final _address = TextEditingController();
  final List<DiscoveredHub> _found = [];
  StreamSubscription<DiscoveredHub>? _discovery;
  bool _searching = false;
  bool _busy = false;
  String? _error;

  Settings get _settings => widget.services.settings;

  @override
  void initState() {
    super.initState();
    _search();
  }

  @override
  void dispose() {
    unawaited(_discovery?.cancel());
    _address.dispose();
    super.dispose();
  }

  void _search() {
    unawaited(_discovery?.cancel());
    setState(() {
      _found.clear();
      _searching = true;
    });
    _discovery = widget.services.discover().listen(
      (hub) => setState(() => _found.add(hub)),
      onDone: () {
        if (mounted) setState(() => _searching = false);
      },
      onError: (Object _) {
        if (mounted) setState(() => _searching = false);
      },
    );
  }

  Future<void> _connect(HubEndpoint endpoint, {String? name, String? advertisedFingerprint}) async {
    setState(() {
      _busy = true;
      _error = null;
    });
    try {
      final key = endpoint.toString();
      final saved = _settings.find(key);
      String? pin = saved?.fingerprint;
      if (endpoint.secure && pin == null) {
        final seen = await widget.services.fetchFingerprint(endpoint);
        if (!mounted) return;
        final trusted = await _confirmTrust(endpoint, seen, advertisedFingerprint, changedFrom: null);
        if (!trusted) return;
        pin = seen;
      }
      HubConnection connection;
      try {
        connection = await widget.services.connect(endpoint, pin);
      } on ApiError catch (e) {
        if (e.kind != ApiErrorKind.certificate || e.fingerprint == null || !mounted) rethrow;
        // The pinned certificate changed: the hub was reinstalled, or this
        // isn't the hub it was. Only the operator can tell.
        final trusted = await _confirmTrust(endpoint, e.fingerprint!, advertisedFingerprint, changedFrom: pin);
        if (!trusted) return;
        pin = e.fingerprint;
        connection = await widget.services.connect(endpoint, pin);
      }
      final label = name ?? saved?.name ?? endpoint.label;
      await _settings.remember(SavedHub(url: key, fingerprint: pin, name: label, lastUsed: DateTime.now()));
      if (!mounted) {
        connection.dispose();
        return;
      }
      widget.onConnected(connection, label);
    } on ApiError catch (e) {
      setState(() => _error = e.message);
    } on FormatException catch (e) {
      setState(() => _error = e.message);
    } on Object catch (e) {
      setState(() => _error = "Couldn't reach the hub: $e");
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<bool> _confirmTrust(
    HubEndpoint endpoint,
    String seen,
    String? advertised, {
    required String? changedFrom,
  }) async {
    final matchesMdns = advertised != null && normalizeFingerprint(advertised) == seen;
    final result = await showDialog<bool>(
      context: context,
      builder: (context) => AlertDialog(
        icon: Icon(changedFrom == null ? Icons.verified_user_outlined : Icons.gpp_maybe_outlined),
        title: Text(changedFrom == null ? 'Trust this hub?' : "This hub's certificate changed"),
        content: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 520),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                changedFrom == null
                    ? '${endpoint.label} presents this certificate. Check it matches what '
                          '"gompeifieldd tls-fingerprint" prints on the hub.'
                    : '${endpoint.label} now presents a different certificate. That happens when the hub '
                          'is reinstalled; otherwise this may not be your hub.',
              ),
              const SizedBox(height: 12),
              SelectableText(
                seen,
                key: const ValueKey('fingerprint'),
                style: const TextStyle(fontFamily: 'monospace'),
              ),
              if (advertised != null) ...[
                const SizedBox(height: 8),
                Text(
                  matchesMdns
                      ? 'Matches the fingerprint the hub announces.'
                      : "Doesn't match the fingerprint the hub announces.",
                  style: TextStyle(color: matchesMdns ? null : Theme.of(context).colorScheme.error),
                ),
              ],
            ],
          ),
        ),
        actions: [
          TextButton(onPressed: () => Navigator.pop(context, false), child: const Text('Cancel')),
          FilledButton(onPressed: () => Navigator.pop(context, true), child: const Text('Trust')),
        ],
      ),
    );
    return result ?? false;
  }

  void _connectTyped() {
    try {
      unawaited(_connect(HubEndpoint.parse(_address.text)));
    } on FormatException catch (e) {
      setState(() => _error = e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Scaffold(
      body: Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 560),
          child: ListView(
            padding: const EdgeInsets.all(24),
            shrinkWrap: true,
            children: [
              Text('GompeiField', style: theme.textTheme.headlineMedium),
              const SizedBox(height: 4),
              Text('Connect to a field hub', style: theme.textTheme.bodyLarge),
              const SizedBox(height: 24),
              Row(
                children: [
                  Expanded(
                    child: TextField(
                      key: const ValueKey('address'),
                      controller: _address,
                      enabled: !_busy,
                      decoration: const InputDecoration(
                        labelText: 'Hub address',
                        hintText: '10.1.90.2  or  https://hub.local:5800',
                        border: OutlineInputBorder(),
                      ),
                      onSubmitted: (_) => _connectTyped(),
                    ),
                  ),
                  const SizedBox(width: 12),
                  FilledButton(
                    key: const ValueKey('connect'),
                    onPressed: _busy ? null : _connectTyped,
                    child: const Text('Connect'),
                  ),
                ],
              ),
              if (_busy) const Padding(padding: EdgeInsets.only(top: 12), child: LinearProgressIndicator()),
              if (_error != null)
                Padding(
                  padding: const EdgeInsets.only(top: 12),
                  child: Text(
                    _error!,
                    key: const ValueKey('connect-error'),
                    style: TextStyle(color: theme.colorScheme.error),
                  ),
                ),
              if (_settings.hubs.isNotEmpty) ...[
                const SizedBox(height: 24),
                Text('Recent', style: theme.textTheme.titleSmall),
                for (final hub in _settings.hubs)
                  ListTile(
                    leading: const Icon(Icons.history),
                    title: Text(hub.name ?? hub.url),
                    subtitle: Text(hub.url),
                    enabled: !_busy,
                    onTap: () => _connect(HubEndpoint.parse(hub.url), name: hub.name),
                    trailing: IconButton(
                      tooltip: 'Forget',
                      icon: const Icon(Icons.close),
                      onPressed: () async {
                        await _settings.forget(hub.url);
                        setState(() {});
                      },
                    ),
                  ),
              ],
              const SizedBox(height: 24),
              Row(
                children: [
                  Text('On this network', style: theme.textTheme.titleSmall),
                  const Spacer(),
                  if (_searching)
                    const SizedBox.square(dimension: 16, child: CircularProgressIndicator(strokeWidth: 2))
                  else
                    IconButton(tooltip: 'Search again', icon: const Icon(Icons.refresh), onPressed: _search),
                ],
              ),
              if (_found.isEmpty && !_searching)
                const Padding(padding: EdgeInsets.symmetric(vertical: 8), child: Text('No hubs found over mDNS.')),
              for (final hub in _found)
                ListTile(
                  leading: const Icon(Icons.router_outlined),
                  title: Text(hub.name),
                  subtitle: Text('${hub.endpoint}${hub.version == null ? '' : '  ·  hub ${hub.version}'}'),
                  enabled: !_busy,
                  onTap: () => _connect(hub.endpoint, name: hub.name, advertisedFingerprint: hub.fingerprint),
                ),
            ],
          ),
        ),
      ),
    );
  }
}
