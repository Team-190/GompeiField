import 'dart:async';

import 'package:material_ui/material_ui.dart';

import '../api/client.dart';
import '../api/discovery.dart';
import '../api/tls.dart' as tls;
import '../state/hub_connection.dart';
import '../state/settings.dart';
import 'connect_screen.dart';
import 'hub_shell.dart';

// What the app needs from the outside world, swappable in tests.
class AppServices {
  AppServices({required this.settings, required this.fetchFingerprint, required this.connect, required this.discover});

  factory AppServices.real(Settings settings) => AppServices(
    settings: settings,
    fetchFingerprint: (e) => tls.fetchFingerprint(e.host, e.port),
    connect: (endpoint, pin) async {
      final connection = HubConnection.connect(ApiClient(endpoint, pin: pin));
      try {
        // Fails fast on a wrong address or certificate, before the shell shows.
        await connection.api.hub();
      } on Object {
        connection.dispose();
        rethrow;
      }
      unawaited(connection.start());
      return connection;
    },
    discover: () => discoverHubs(),
  );

  final Settings settings;
  final Future<String> Function(HubEndpoint endpoint) fetchFingerprint;
  final Future<HubConnection> Function(HubEndpoint endpoint, String? pin) connect;
  final Stream<DiscoveredHub> Function() discover;
}

class GompeiFieldApp extends StatefulWidget {
  const GompeiFieldApp({super.key, required this.services});
  final AppServices services;

  @override
  State<GompeiFieldApp> createState() => _GompeiFieldAppState();
}

class _GompeiFieldAppState extends State<GompeiFieldApp> {
  HubConnection? _connection;
  String? _hubName;

  void _connected(HubConnection connection, String name) => setState(() {
    _connection = connection;
    _hubName = name;
  });

  void _disconnect() {
    final c = _connection;
    setState(() => _connection = null);
    c?.dispose();
  }

  @override
  void dispose() {
    _connection?.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    const seed = Color(0xFF9B1B30); // crimson
    return MaterialApp(
      title: 'GompeiField',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(colorSchemeSeed: seed, brightness: Brightness.light),
      darkTheme: ThemeData(colorSchemeSeed: seed, brightness: Brightness.dark),
      home: _connection == null
          ? ConnectScreen(services: widget.services, onConnected: _connected)
          : HubShell(
              key: ObjectKey(_connection),
              connection: _connection!,
              hubName: _hubName ?? _connection!.api.endpoint.label,
              onDisconnect: _disconnect,
            ),
    );
  }
}
