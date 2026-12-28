// The dashboard's side of tool bundles: installing a .gftool from the tools
// list, and rolling back or removing an installed bundle from its page.

import 'dart:async';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/events.dart';
import 'package:gompeifield_dashboard/src/api/types.dart';
import 'package:gompeifield_dashboard/src/state/hub_connection.dart';
import 'package:gompeifield_dashboard/src/ui/tool_screen.dart';
import 'package:gompeifield_dashboard/src/ui/tools_screen.dart';
import 'package:material_ui/material_ui.dart';

import 'client_test.dart' show FakeHub;
import 'state_test.dart' show FakeEventSocket;

const _bundleTool = {
  'id': 'demo',
  'name': 'Demo',
  'version': '2.0.0',
  'state': 'running',
  'source': 'bundle',
  'previous_version': '1.0.0',
  'upgrading': false,
  'on_probation': false,
  'last_rollback': {
    'from': '3.0.0',
    'to': '2.0.0',
    'reason': 'crashed (exit 3)',
    'automatic': true,
    'time': '2027-01-01T00:00:00Z',
  },
  'manifest': <String, Object?>{},
};

void main() {
  late FakeHub hub;
  late HubConnection connection;

  setUp(() async {
    // testWidgets swaps HttpClient for a mock that answers 400; these talk to
    // a real (fake) hub on loopback.
    HttpOverrides.global = null;
    hub = FakeHub();
    await hub.start();
    connection = HubConnection(
      api: ApiClient(hub.endpoint),
      events: EventStream(url: Uri.parse('ws://h/api/v1/ws'), connect: (_) async => FakeEventSocket()),
    );
    connection.session = const SessionInfo(authenticated: true, passwordSet: true);
    connection.hub = HubInfo.parse({'version': '0.1.0', 'max_bundle_bytes': 64});
  });

  tearDown(() async {
    connection.dispose();
    await hub.server.close(force: true);
  });

  // Ends a test with no timer left: the HTTP client's keep-alive and any
  // SnackBar's.
  Future<void> finish(WidgetTester tester) async {
    connection.api.close();
    await tester.pump(const Duration(seconds: 10));
    await tester.pumpAndSettle();
  }

  Future<void> pumpUntil(WidgetTester tester, bool Function() done) async {
    for (var i = 0; i < 100 && !done(); i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump();
    }
  }

  testWidgets('installs a picked bundle and says what it replaces', (tester) async {
    hub.routes['POST /api/v1/tools'] = (
      202,
      {
        'version': '2.0.0',
        'replaces': '1.0.0',
        'tool': {'id': 'demo', 'name': 'Demo', 'version': '1.0.0', 'state': 'stopping', 'source': 'bundle'},
      },
      const {},
    );
    await tester.pumpWidget(
      MaterialApp(
        home: ToolsScreen(connection: connection, pickBundle: () async => ('demo-2.0.0.gftool', [1, 2, 3])),
      ),
    );
    await tester.tap(find.byKey(const ValueKey('install-tool')));
    await pumpUntil(tester, () => find.textContaining('Upgrading demo').evaluate().isNotEmpty);
    expect(find.text('Upgrading demo from 1.0.0 to 2.0.0'), findsOneWidget);
    expect(hub.requests.single.$1, 'POST');
    expect(hub.requests.single.$3['content-type'], 'application/octet-stream');
    await finish(tester);
  });

  testWidgets("shows why a bundle can't be installed", (tester) async {
    hub.routes['POST /api/v1/tools'] = (
      422,
      {
        'title': 'Unprocessable Content',
        'errors': [
          {'path': 'gompeifield-tool.toml', 'message': 'tool.version: must be a version'},
        ],
      },
      const {},
    );
    await tester.pumpWidget(
      MaterialApp(
        home: ToolsScreen(connection: connection, pickBundle: () async => ('bad.gftool', [1])),
      ),
    );
    await tester.tap(find.byKey(const ValueKey('install-tool')));
    await pumpUntil(tester, () => find.textContaining("can't be installed").evaluate().isNotEmpty);
    expect(find.text("bad.gftool can't be installed"), findsOneWidget);
    expect(find.text('gompeifield-tool.toml: tool.version: must be a version'), findsOneWidget);
    await tester.tap(find.text('OK'));
    await tester.pumpAndSettle();
    expect(find.text("bad.gftool can't be installed"), findsNothing);
    await finish(tester);
  });

  testWidgets('refuses a bundle larger than the hub takes, without sending it', (tester) async {
    await tester.pumpWidget(
      MaterialApp(
        home: ToolsScreen(connection: connection, pickBundle: () async => ('big.gftool', List.filled(65, 0))),
      ),
    );
    await tester.tap(find.byKey(const ValueKey('install-tool')));
    await pumpUntil(tester, () => find.textContaining('takes bundles up to').evaluate().isNotEmpty);
    expect(find.textContaining('takes bundles up to'), findsOneWidget);
    expect(hub.requests, isEmpty);
    await finish(tester);
  });

  testWidgets("a bundle's page shows where it's from, its last rollback, and rolls back", (tester) async {
    hub.routes['GET /api/v1/tools/demo'] = (200, _bundleTool, const {});
    hub.routes['POST /api/v1/tools/demo/rollback'] = (202, _bundleTool, const {});
    await tester.pumpWidget(
      MaterialApp(
        home: ToolScreen(connection: connection, toolId: 'demo'),
      ),
    );
    await pumpUntil(tester, () => find.byKey(const ValueKey('rollback')).evaluate().isNotEmpty);
    expect(find.text('installed bundle'), findsOneWidget);
    expect(find.text('Roll back to 1.0.0'), findsOneWidget);
    expect(find.text('Rolled back automatically from 3.0.0 to 2.0.0: crashed (exit 3)'), findsOneWidget);

    await tester.tap(find.byKey(const ValueKey('rollback')));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(hub.requests.where((r) => r.$1 != 'GET'), isEmpty);
    await tester.tap(find.byKey(const ValueKey('rollback')));
    await tester.pumpAndSettle();
    await tester.tap(find.byKey(const ValueKey('confirm:Roll back')));
    await pumpUntil(tester, () => hub.requests.any((r) => r.$2 == '/api/v1/tools/demo/rollback'));
    expect(hub.requests.last.$1, 'POST');
    await finish(tester);
  });

  testWidgets('removing the only copy leaves the page', (tester) async {
    hub.routes['GET /api/v1/tools/demo'] = (200, _bundleTool, const {});
    hub.routes['DELETE /api/v1/tools/demo'] = (204, null, const {});
    final nav = GlobalKey<NavigatorState>();
    await tester.pumpWidget(
      MaterialApp(
        navigatorKey: nav,
        home: const Scaffold(body: Text('tools list')),
      ),
    );
    unawaited(
      nav.currentState!.push(
        MaterialPageRoute<void>(
          builder: (_) => ToolScreen(connection: connection, toolId: 'demo'),
        ),
      ),
    );
    await tester.pump();
    await pumpUntil(tester, () => find.byKey(const ValueKey('remove')).evaluate().isNotEmpty);
    await tester.tap(find.byKey(const ValueKey('remove')));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(hub.requests.where((r) => r.$1 != 'GET'), isEmpty);
    await tester.tap(find.byKey(const ValueKey('remove')));
    await tester.pumpAndSettle();
    expect(find.textContaining('config, logs and data are kept'), findsOneWidget);
    await tester.tap(find.byKey(const ValueKey('confirm:Remove')));
    await pumpUntil(
      tester,
      () => find.text('tools list').evaluate().isNotEmpty && find.byType(ToolScreen).evaluate().isEmpty,
    );
    expect(find.text('tools list'), findsOneWidget);
    expect(hub.requests.last.$1, 'DELETE');
    await finish(tester);
  });

  testWidgets('a tools-folder tool has no bundle buttons', (tester) async {
    hub.routes['GET /api/v1/tools/demo'] = (
      200,
      {..._bundleTool, 'source': 'folder', 'previous_version': null, 'last_rollback': null},
      const {},
    );
    await tester.pumpWidget(
      MaterialApp(
        home: ToolScreen(connection: connection, toolId: 'demo'),
      ),
    );
    await pumpUntil(tester, () => find.text('tools folder').evaluate().isNotEmpty);
    expect(find.byKey(const ValueKey('rollback')), findsNothing);
    expect(find.byKey(const ValueKey('remove')), findsNothing);
    expect(find.byKey(const ValueKey('last-rollback')), findsNothing);
    await finish(tester);
  });
}
