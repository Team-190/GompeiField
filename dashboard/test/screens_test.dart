// The screens against a fake hub on loopback: signing in, a tool's page and
// its actions, configs, logs, the field, and the hub itself.

import 'dart:async';
import 'dart:io';

import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/events.dart';
import 'package:gompeifield_dashboard/src/api/types.dart';
import 'package:gompeifield_dashboard/src/nt/nt4_client.dart';
import 'package:gompeifield_dashboard/src/state/hub_connection.dart';
import 'package:gompeifield_dashboard/src/ui/common.dart';
import 'package:gompeifield_dashboard/src/ui/field_screen.dart';
import 'package:gompeifield_dashboard/src/ui/hub_screen.dart';
import 'package:gompeifield_dashboard/src/ui/hub_shell.dart';
import 'package:gompeifield_dashboard/src/ui/logs_view.dart';
import 'package:gompeifield_dashboard/src/ui/schema_editor.dart';
import 'package:gompeifield_dashboard/src/ui/tool_screen.dart';
import 'package:gompeifield_dashboard/src/ui/tools_screen.dart';
import 'package:material_ui/material_ui.dart';

import 'client_test.dart' show FakeHub;
import 'nt_test.dart' show FakeNtSocket;
import 'state_test.dart' show FakeEventSocket;

const none = <String, String>{};

const demo = <String, Object?>{
  'id': 'demo',
  'name': 'Demo',
  'version': '2.0.0',
  'state': 'crashed',
  'reason': 'exit 3',
  'source': 'folder',
  'upgrading': true,
  'on_probation': true,
  'manifest': {
    'tool': {'description': 'Shows things'},
    'actions': [
      {'id': 'plain', 'label': 'Plain'},
      {'id': 'sure', 'label': 'Sure', 'confirm': true},
      {
        'id': 'count',
        'label': 'Count',
        'params': {
          'type': 'object',
          'required': ['n'],
          'properties': {
            'n': {'type': 'integer', 'minimum': 1, 'default': 1},
          },
        },
      },
    ],
    'nt': {
      'publishes': [
        {'topic': 'counter', 'type': 'int'},
      ],
    },
  },
};

const rateSchema = <String, Object?>{
  'type': 'object',
  'required': ['rate'],
  'properties': {
    'version': {'type': 'integer'},
    'rate': {'type': 'integer', 'minimum': 1, 'maximum': 100},
  },
};

void main() {
  late FakeHub hub;
  late HubConnection connection;

  setUp(() async {
    HttpOverrides.global = null; // see bundles_ui_test
    hub = FakeHub();
    await hub.start();
    connection = HubConnection(
      api: ApiClient(hub.endpoint),
      events: EventStream(url: Uri.parse('ws://h/api/v1/ws'), connect: (_) async => FakeEventSocket()),
    );
    connection.session = const SessionInfo(authenticated: true, passwordSet: true);
    connection.hub = HubInfo.parse({
      'version': '0.1.0',
      'nt4_port': 5810,
      'field_version': 1,
      'tls': {'enabled': true, 'fingerprint_sha256': 'AB:CD'},
    });
  });

  tearDown(() async {
    connection.dispose();
    await hub.server.close(force: true);
  });

  Future<void> pumpUntil(WidgetTester tester, bool Function() done) async {
    for (var i = 0; i < 100 && !done(); i++) {
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 10)));
      await tester.pump(const Duration(milliseconds: 10));
    }
    expect(done(), isTrue, reason: 'never happened');
  }

  bool shown(Finder finder) => finder.evaluate().isNotEmpty;
  Future<void> waitFor(WidgetTester tester, String text) =>
      pumpUntil(tester, () => shown(find.textContaining(text, findRichText: true)));
  bool requested(String method, String path) => hub.requests.any((r) => r.$1 == method && r.$2.startsWith(path));

  Future<void> show(WidgetTester tester, Widget screen) async {
    tester.view.physicalSize = const Size(1400, 1400);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(MaterialApp(home: Scaffold(body: screen)));
  }

  // Ends a test with no timer left: keep-alives and SnackBars.
  Future<void> finish(WidgetTester tester) async {
    await tester.pumpWidget(const SizedBox());
    connection.api.close();
    await tester.pump(const Duration(seconds: 20));
  }

  void changed(HubEventName name, Object? data, {String? tool}) => connection.apply(HubEvent(name, tool, data));

  testWidgets('every state has a chip', (tester) async {
    await show(tester, Column(children: [for (final s in ToolState.values) StateChip(s)]));
    for (final s in ToolState.values) {
      expect(find.text(s.wire), findsOneWidget);
    }
  });

  testWidgets('signing in and out, and moving between pages', (tester) async {
    connection.session = const SessionInfo(authenticated: false, passwordSet: true);
    changed(HubEventName.toolState, demo, tool: 'demo');
    changed(HubEventName.toolState, {...demo, 'id': 'other', 'name': 'Other'}, tool: 'other');
    hub.routes['GET /api/v1/tools/demo'] = (200, demo, none);
    var disconnected = false;
    await show(tester, HubShell(connection: connection, hubName: 'Field hub', onDisconnect: () => disconnected = true));

    final signIn = find.byKey(const ValueKey('open-sign-in'));
    await tester.tap(signIn);
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(shown(find.byKey(const ValueKey('password'))), isFalse);

    await tester.tap(signIn);
    await tester.pumpAndSettle();
    hub.routes['POST /api/v1/session'] = (401, {'title': 'Unauthorized'}, none);
    await tester.enterText(find.byKey(const ValueKey('password')), 'nope');
    await tester.tap(find.byKey(const ValueKey('sign-in')));
    await waitFor(tester, 'Wrong password');
    hub.routes['POST /api/v1/session'] = (204, null, none);
    hub.routes['GET /api/v1/session'] = (200, {'authenticated': true, 'password_set': true}, none);
    await tester.enterText(find.byKey(const ValueKey('password')), 'right');
    await tester.testTextInput.receiveAction(TextInputAction.done);
    await waitFor(tester, 'Signed in');
    await tester.pumpAndSettle();

    // The tools list opens a tool; tapping Tools again goes back to the list.
    await tester.tap(find.byKey(const ValueKey('tool:demo')));
    await waitFor(tester, 'Shows things');
    await tester.pumpAndSettle();
    await tester.tap(find.text('Tools'));
    await tester.pumpAndSettle();
    expect(shown(find.byType(ToolScreen)), isFalse);
    await tester.tap(find.text('Field'));
    await tester.pump();
    expect(tester.widget<IndexedStack>(find.byType(IndexedStack).first).index, 1);

    hub.routes['DELETE /api/v1/session'] = (204, null, none);
    await tester.tap(find.byKey(const ValueKey('sign-out')));
    await pumpUntil(tester, () => shown(signIn));

    for (final (status, text) in [(StreamStatus.open, 'Live'), (StreamStatus.connecting, 'Connecting')]) {
      connection.connection = status;
      changed(HubEventName.fieldChanged, {'version': 2});
      await tester.pump();
      expect(find.text(text), findsOneWidget);
    }
    connection
      ..connection = StreamStatus.open
      ..loadError = 'the hub is confused';
    changed(HubEventName.fieldChanged, {'version': 2});
    await tester.pump();
    expect(find.text('the hub is confused'), findsOneWidget);
    await tester.tap(find.byTooltip('Disconnect'));
    expect(disconnected, isTrue);
    await finish(tester);
  });

  testWidgets('writes say when they need a password, or the session ended', (tester) async {
    late BuildContext context;
    await show(
      tester,
      Builder(
        builder: (c) {
          context = c;
          return const SizedBox();
        },
      ),
    );
    connection.session = SessionInfo.none;
    expect(await runWrite(context, connection, () async => 1), isNull);
    await tester.pump();
    expect(find.textContaining('no field password yet'), findsOneWidget);

    connection.session = const SessionInfo(authenticated: true, passwordSet: true);
    Future<int> fail(int status) =>
        Future.error(ApiError(kind: ApiErrorKind.http, status: status, title: 'Error $status'));
    if (!context.mounted) return;
    await runWrite(context, connection, () => fail(500));
    await tester.pumpAndSettle();
    expect(find.text('Error 500'), findsOneWidget);
    if (!context.mounted) return;
    await runWrite(context, connection, () => fail(401));
    await tester.pumpAndSettle();
    expect(find.text('Your session ended. Sign in again.'), findsOneWidget);
    expect(connection.canWrite, isFalse);

    // Failing after the screen is gone says nothing.
    connection.session = const SessionInfo(authenticated: true, passwordSet: true);
    final late = Completer<int>();
    if (!context.mounted) return;
    final write = runWrite(context, connection, () => late.future);
    await tester.pumpWidget(const SizedBox());
    late.completeError(const ApiError(kind: ApiErrorKind.http, status: 500, title: 'late'));
    expect(await write, isNull);
    await finish(tester);
  });

  testWidgets("a tool's page follows the tool and runs it", (tester) async {
    hub.routes['GET /api/v1/tools/demo'] = (200, demo, none);
    hub.routes['POST /api/v1/tools/demo/start'] = (202, demo, none);
    await show(tester, ToolScreen(connection: connection, toolId: 'demo'));
    await waitFor(tester, 'Shows things');
    for (final text in ['exit 3', '/GompeiField/demo/counter', 'Plain']) {
      expect(find.text(text), findsOneWidget);
    }
    expect(find.textContaining('Changing version'), findsOneWidget);
    expect(find.textContaining('Just upgraded'), findsOneWidget);
    await tester.tap(find.byKey(const ValueKey('lifecycle:start')));
    await pumpUntil(tester, () => requested('POST', '/api/v1/tools/demo/start'));

    changed(HubEventName.toolState, {...demo, 'state': 'running', 'reason': null}, tool: 'demo');
    await pumpUntil(tester, () => shown(find.byKey(const ValueKey('lifecycle:stop'))));
    changed(HubEventName.toolState, {...demo, 'state': 'stopping'}, tool: 'demo');
    await pumpUntil(tester, () => !shown(find.byKey(const ValueKey('lifecycle:stop'))));
    changed(HubEventName.toolState, {...demo, 'state': 'disabled'}, tool: 'demo');
    await pumpUntil(tester, () => shown(find.byKey(const ValueKey('lifecycle:enable'))));

    hub.routes.remove('GET /api/v1/tools/demo');
    changed(HubEventName.toolRemoved, null, tool: 'demo');
    await waitFor(tester, 'This tool was removed from the hub.');
    await finish(tester);
  });

  testWidgets('actions ask first when they should, and show their answer', (tester) async {
    hub.routes['GET /api/v1/tools/demo'] = (200, demo, none);
    hub.routes['POST /api/v1/tools/demo/actions/plain'] = (
      200,
      {
        'ok': true,
        'message': 'did it',
        'data': {'n': 3},
      },
      none,
    );
    hub.routes['POST /api/v1/tools/demo/actions/sure'] = (200, {'ok': false, 'message': 'not now'}, none);
    hub.routes['POST /api/v1/tools/demo/actions/count'] = (200, {'ok': true}, none);
    await show(tester, ToolScreen(connection: connection, toolId: 'demo'));
    await waitFor(tester, 'Plain');
    await tester.tap(find.byKey(const ValueKey('action:plain')));
    await waitFor(tester, 'Plain: did it: {"n":3}');

    final sure = find.byKey(const ValueKey('action:sure'));
    await tester.tap(sure);
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(requested('POST', '/api/v1/tools/demo/actions/sure'), isFalse);
    await tester.tap(sure);
    await tester.pumpAndSettle();
    await tester.tap(find.text('Run').last);
    await waitFor(tester, 'Sure failed: not now');

    final count = find.byKey(const ValueKey('action:count'));
    await tester.tap(count);
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    await tester.tap(count);
    await tester.pumpAndSettle();
    final n = find.descendant(of: find.byType(AlertDialog), matching: find.byType(TextField));
    await tester.enterText(n, '0');
    await tester.tap(find.text('Run').last);
    await tester.pumpAndSettle();
    expect(shown(find.byType(AlertDialog)), isTrue, reason: '0 is below the minimum');
    await tester.enterText(n, '7');
    await tester.tap(find.text('Run').last);
    await pumpUntil(tester, () => requested('POST', '/api/v1/tools/demo/actions/count'));
    expect(hub.requests.last.$4, '{"n":7}');
    await tester.pumpAndSettle();
    hub.routes['POST /api/v1/tools/demo/actions/plain'] = (500, {'title': 'Broken'}, none);
    await tester.tap(find.byKey(const ValueKey('action:plain')));
    await waitFor(tester, 'Broken');
    await finish(tester);
  });

  testWidgets('leaving a page while it waits', (tester) async {
    // A page that can go away while its dialogs stay.
    late BuildContext context;
    var there = true;
    late StateSetter rebuild;
    await show(
      tester,
      StatefulBuilder(
        builder: (_, setState) {
          rebuild = setState;
          return there
              ? Builder(
                  builder: (c) {
                    context = c;
                    return const Text('page');
                  },
                )
              : const SizedBox();
        },
      ),
    );
    Future<void> leave() async {
      rebuild(() => there = false);
      await tester.pump();
      expect(find.text('page'), findsNothing);
    }

    Future<void> comeBack() async {
      rebuild(() => there = true);
      await tester.pump();
    }

    // An action whose question is answered after the page has gone doesn't run.
    final tool = ToolDetail.parse(demo);
    final action = runToolAction(context, connection, tool, tool.action('sure')!);
    await tester.pumpAndSettle();
    await leave();
    await tester.tap(find.text('Run'));
    await tester.pumpAndSettle();
    await action;
    expect(hub.requests, isEmpty);

    // An install that fails, then one that's refused after the page has gone.
    await comeBack();
    hub.routes['POST /api/v1/tools'] = (500, {'title': 'Disk full'}, none);
    if (!context.mounted) return;
    unawaited(installBundle(context, connection, () async => ('x.gftool', [1])));
    await waitFor(tester, 'Disk full');
    hub.routes['POST /api/v1/tools'] = (
      422,
      {
        'title': 'No',
        'errors': [
          {'path': '', 'message': 'not a zip'},
        ],
      },
      none,
    );
    final uploaded = Completer<(String, List<int>)>();
    if (!context.mounted) return;
    var done = false;
    unawaited(installBundle(context, connection, () => uploaded.future).then((_) => done = true));
    uploaded.complete(('x.gftool', [1]));
    await tester.pump(); // enough to start the upload, but not for its answer
    await leave();
    await pumpUntil(tester, () => done);

    // Without a password on the hub, nothing is even picked.
    await comeBack();
    connection.session = SessionInfo.none;
    if (!context.mounted) return;
    await installBundle(context, connection, () async => fail('picked'));
    await finish(tester);
  });

  testWidgets('pages that close while they load', (tester) async {
    const path = '/api/v1/tools/demo';
    hub.routes['GET $path/config/schema'] = (200, rateSchema, none);
    hub.routes['GET $path/config'] = (
      200,
      {
        'version': 1,
        'config': {'rate': 5},
      },
      none,
    );
    hub.routes['GET $path/logs'] = (200, <Object?>[], none);
    await show(
      tester,
      Column(
        children: [
          Expanded(
            child: ToolConfigEditor(connection: connection, toolId: 'demo'),
          ),
          Expanded(
            child: LogsView(connection: connection, toolId: 'demo'),
          ),
        ],
      ),
    );
    await tester.pumpWidget(const SizedBox());
    await pumpUntil(tester, () => hub.requests.length == 3);
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
    expect(tester.takeException(), isNull);
    await finish(tester);
  });

  testWidgets("editing a tool's config", (tester) async {
    const path = '/api/v1/tools/demo/config';
    void stored(int version, int rate) => hub.routes['GET $path'] = (
      200,
      {
        'version': version,
        'config': {'rate': rate},
      },
      none,
    );
    await show(tester, ToolConfigEditor(connection: connection, toolId: 'demo'));
    await waitFor(tester, 'Not Found');
    await tester.pumpWidget(const SizedBox());

    hub.routes['GET $path/schema'] = (200, rateSchema, none);
    stored(1, 5);
    await show(tester, ToolConfigEditor(connection: connection, toolId: 'demo'));
    await waitFor(tester, 'Version 1');
    final rate = find.descendant(of: find.byKey(const ValueKey('field:/rate')), matching: find.byType(TextField));
    final save = find.byKey(const ValueKey('save'));

    // Our own version again: nothing to do.
    final asked = hub.requests.length;
    changed(HubEventName.configChanged, {'version': 1}, tool: 'demo');
    await tester.pump();
    expect(hub.requests, hasLength(asked));

    // Saved by someone else while nothing is being edited: just shown.
    stored(2, 6);
    changed(HubEventName.configChanged, {'version': 2}, tool: 'demo');
    await waitFor(tester, 'Version 2');

    await tester.enterText(rate, '7');
    await tester.pump();
    expect(find.textContaining('unsaved changes'), findsOneWidget);
    await tester.tap(find.text('Revert'));
    await tester.pump();
    expect(find.textContaining('unsaved changes'), findsNothing);

    await tester.enterText(rate, '1000');
    await tester.pump();
    await tester.tap(save);
    await tester.pumpAndSettle();
    expect(find.text('Fix the highlighted fields first'), findsOneWidget);
    expect(requested('PUT', path), isFalse);

    hub.routes['PUT $path'] = (
      422,
      {
        'title': 'Unprocessable Content',
        'errors': [
          {'path': '/rate', 'message': 'too fast for this camera'},
        ],
      },
      none,
    );
    await tester.enterText(rate, '50');
    await tester.pump();
    await tester.tap(save);
    await waitFor(tester, 'The hub refused it');
    expect(find.text('too fast for this camera'), findsOneWidget);

    // Saved by someone else during an edit: offered, not forced.
    stored(3, 8);
    changed(HubEventName.configChanged, {'version': 3}, tool: 'demo');
    await waitFor(tester, 'Someone saved version 3');
    await tester.tap(find.text('Discard mine and reload'));
    await waitFor(tester, 'Version 3');

    hub.routes['PUT $path'] = (
      200,
      {
        'version': 4,
        'config': {'rate': 9},
      },
      none,
    );
    await tester.enterText(rate, '9');
    await tester.pump();
    await tester.tap(save);
    await waitFor(tester, 'Saved (version 4)');
    expect(hub.requests.last.$3['if-match'], '"3"');
    await finish(tester);
  });

  testWidgets('saving the field sends the next version', (tester) async {
    hub.routes['GET /api/v1/field/schema'] = (200, rateSchema, none);
    hub.routes['GET /api/v1/field'] = (200, {'version': 4, 'rate': 5}, none);
    hub.routes['PUT /api/v1/field'] = (200, {'version': 5, 'rate': 6}, none);
    await show(tester, FieldScreen(connection: connection));
    await waitFor(tester, 'Version 4');
    expect(shown(find.byKey(const ValueKey('field:/version'))), isFalse);
    await tester.enterText(find.byType(TextField), '6');
    await tester.pump();
    await tester.tap(find.byKey(const ValueKey('save')));
    await waitFor(tester, 'Field config saved (version 5)');
    expect(hub.requests.last.$4, '{"version":5,"rate":6}');
    await finish(tester);
  });

  testWidgets('logs load, follow, filter and reload', (tester) async {
    const path = 'GET /api/v1/tools/demo/logs';
    await show(tester, LogsView(connection: connection, toolId: 'demo'));
    await waitFor(tester, 'Not Found');
    hub.routes[path] = (
      200,
      [
        for (final level in ['debug', 'info', 'warn', 'error'])
          {
            'time': '2027-01-01T00:00:00.123Z',
            'level': level,
            'message': 'a $level line',
            'stream': 'stderr',
            'fields': {'k': 1},
          },
      ],
      none,
    );
    await tester.tap(find.byTooltip('Reload'));
    await waitFor(tester, 'a warn line');
    expect(find.textContaining('Not Found'), findsNothing, reason: 'it loaded this time');
    expect(find.textContaining(RegExp(r'info +\[stderr\] a info line +\{ "k": 1 \}')), findsOneWidget);

    await tester.tap(find.text('warn'));
    await tester.pumpAndSettle();
    expect(find.textContaining('a info line'), findsNothing);
    expect(find.textContaining('a error line'), findsOneWidget);

    changed(HubEventName.toolLog, {'level': 'error', 'message': 'just now'}, tool: 'demo');
    changed(HubEventName.toolLog, {'level': 'error', 'message': 'elsewhere'}, tool: 'other');
    await waitFor(tester, 'just now');
    expect(find.textContaining('elsewhere'), findsNothing);
    await tester.tap(find.text('Follow'));
    await tester.pump();
    for (var i = 0; i <= LogsView.maxLines; i++) {
      changed(HubEventName.toolLog, {'level': 'error', 'message': 'line $i'}, tool: 'demo');
    }
    await tester.pumpAndSettle();
    expect(find.textContaining('just now'), findsNothing, reason: 'only the newest lines are kept');
    await finish(tester);
  });

  testWidgets('the hub page copies the fingerprint and records', (tester) async {
    String? copied;
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (call) async {
      if (call.method == 'Clipboard.setData') copied = (call.arguments as Map)['text'] as String;
      return null;
    });
    hub.routes['GET /api/v1/recording'] = (200, {'active': false}, none);
    hub.routes['POST /api/v1/recording/start'] = (200, {'active': true, 'file': 'x.wpilog'}, none);
    hub.routes['POST /api/v1/recording/stop'] = (200, {'active': false}, none);
    final nt = connection.nt = NtClient(Uri.parse('ws://h'), connect: (_) async => FakeNtSocket());
    await show(tester, HubScreen(connection: connection));
    await waitFor(tester, 'Not recording');
    await tester.tap(find.byTooltip('Copy'));
    await tester.pump();
    expect(copied, 'AB:CD');
    for (final status in NtStatus.values) {
      nt.status.value = status;
      await tester.pump();
      expect(find.text(status.name), findsOneWidget);
    }
    await tester.tap(find.byKey(const ValueKey('recording')));
    await waitFor(tester, 'Recording to x.wpilog');
    await tester.tap(find.byKey(const ValueKey('recording')));
    await waitFor(tester, 'Not recording');
    await finish(tester);
  });

  testWidgets('installs the bundle picked in the file dialog', (tester) async {
    late File bundle;
    await tester.runAsync(() async {
      final dir = await Directory.systemTemp.createTemp('gf-bundle');
      bundle = File('${dir.path}/new.gftool');
      await bundle.writeAsBytes([1, 2, 3]);
    });
    addTearDown(() => bundle.parent.deleteSync(recursive: true));
    List<String>? picked;
    tester.binding.defaultBinaryMessenger.setMockMethodCallHandler(
      const MethodChannel('plugins.flutter.io/file_selector'),
      (_) async => picked,
    );
    hub.routes['POST /api/v1/tools'] = (202, {'version': '1.0.0', 'tool': demo}, none);
    await show(tester, ToolsScreen(connection: connection));
    final install = find.byKey(const ValueKey('install-tool'));
    await tester.tap(install);
    await tester.pumpAndSettle();
    expect(hub.requests, isEmpty, reason: 'cancelled');
    picked = [bundle.path];
    await tester.tap(install);
    await waitFor(tester, 'Installing demo 1.0.0');
    expect(hub.requests.single.$4.codeUnits, [1, 2, 3]);
    await finish(tester);
  });
}
