import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/discovery.dart';
import 'package:gompeifield_dashboard/src/api/events.dart';
import 'package:gompeifield_dashboard/src/api/types.dart';
import 'package:gompeifield_dashboard/src/forms/model.dart';
import 'package:gompeifield_dashboard/src/forms/schema_form.dart';
import 'package:gompeifield_dashboard/src/nt/msgpack.dart';
import 'package:gompeifield_dashboard/src/nt/nt4_client.dart';
import 'package:gompeifield_dashboard/src/nt/poses.dart';
import 'package:gompeifield_dashboard/src/state/hub_connection.dart';
import 'package:gompeifield_dashboard/src/state/settings.dart';
import 'package:gompeifield_dashboard/src/ui/app.dart';
import 'package:gompeifield_dashboard/src/ui/panels/graph_painter.dart';
import 'package:gompeifield_dashboard/src/ui/panels/panel_view.dart';
import 'package:material_ui/material_ui.dart';

import 'nt_test.dart' show FakeNtSocket;
import 'state_test.dart' show FakeEventSocket;

// Settings without the disk: real file IO never finishes under the widget
// tester's fake clock. (Settings' own file handling is tested in state_test.)
class MemorySettings extends Settings {
  MemorySettings() : super(File('/nonexistent/dashboard.json'));
  int saves = 0;

  @override
  Future<void> load() async {}

  @override
  Future<void> save() async => saves++;
}

Widget host(Widget child) => MaterialApp(
  home: Scaffold(body: SingleChildScrollView(child: child)),
);

Finder input(String pointer) =>
    find.descendant(of: find.byKey(ValueKey('field:$pointer')), matching: find.byType(TextField));

// A connection with no hub behind it: fake event and NT sockets.
HubConnection offlineConnection({FakeNtSocket? nt}) {
  final connection = HubConnection(
    api: ApiClient(HubEndpoint.parse('http://127.0.0.1:9')),
    events: EventStream(url: Uri.parse('ws://h/api/v1/ws'), connect: (_) async => FakeEventSocket()),
  );
  if (nt != null) {
    connection.nt = NtClient(Uri.parse('ws://h:5810/nt/t'), connect: (_) async => nt)..start();
  }
  return connection;
}

void main() {
  group('SchemaForm', () {
    final schema = <String, Object?>{
      'type': 'object',
      'required': ['rate', 'mode'],
      'properties': {
        'rate': {'type': 'number', 'minimum': 1, 'maximum': 100},
        'enabled': {'type': 'boolean', 'description': 'Whether it runs'},
        'mode': {
          'enum': ['fast', 'slow'],
        },
        'name': {'type': 'string'},
        'teams': {
          'type': 'array',
          'items': {'type': 'integer'},
        },
      },
    };

    testWidgets('edits each kind and reports issues at their paths', (tester) async {
      final node = buildForm(schema);
      Object? value = <String, Object?>{
        'rate': 10,
        'mode': 'fast',
        'teams': [190],
      };
      Map<String, List<String>> issues = const {};
      late StateSetter rebuild;
      await tester.pumpWidget(
        host(
          StatefulBuilder(
            builder: (context, setState) {
              rebuild = setState;
              return SchemaForm(node: node, value: value, issues: issues, onChanged: (v) => setState(() => value = v));
            },
          ),
        ),
      );

      // A number: typed text that isn't a number stays, with a message; the value doesn't change.
      await tester.enterText(input('/rate'), 'abc');
      await tester.pump();
      expect(find.text('Not a number'), findsOneWidget);
      expect((value as Map)['rate'], 10);
      await tester.enterText(input('/rate'), '42.5');
      await tester.pump();
      expect((value as Map)['rate'], 42.5);

      // An optional field is added on request, then removed.
      expect(find.byKey(const ValueKey('field:/enabled')), findsNothing);
      await tester.tap(find.byKey(const ValueKey('add:/enabled')));
      await tester.pump();
      await tester.tap(find.byKey(const ValueKey('field:/enabled')));
      await tester.pump();
      expect((value as Map)['enabled'], isTrue);

      // An array: add an item and fill it in.
      await tester.tap(find.byKey(const ValueKey('append:/teams')));
      await tester.pump();
      await tester.enterText(input('/teams/1'), '254');
      await tester.pump();
      expect((value as Map)['teams'], [190, 254]);

      // An enum.
      await tester.tap(find.byKey(const ValueKey('field:/mode')));
      await tester.pumpAndSettle();
      await tester.tap(find.text('slow').last);
      await tester.pumpAndSettle();
      expect((value as Map)['mode'], 'slow');

      // The hub's 422 paths land next to their fields.
      rebuild(() => issues = issuesByPath([const Issue('/teams/1', 'team 254 is not at this event')]));
      await tester.pump();
      expect(find.text('team 254 is not at this event'), findsOneWidget);
      expect(validate(node, value), isEmpty);
    });

    testWidgets('takes a new value from outside without losing focus state', (tester) async {
      final node = buildForm(schema);
      var value = <String, Object?>{'rate': 10, 'mode': 'fast'};
      late StateSetter rebuild;
      await tester.pumpWidget(
        host(
          StatefulBuilder(
            builder: (context, setState) {
              rebuild = setState;
              return SchemaForm(node: node, value: value, onChanged: (_) {});
            },
          ),
        ),
      );
      expect(tester.widget<TextField>(input('/rate')).controller!.text, '10');
      rebuild(() => value = {'rate': 20, 'mode': 'fast'});
      await tester.pump();
      expect(tester.widget<TextField>(input('/rate')).controller!.text, '20');
    });
  });

  testWidgets('SchemaForm: text, groups, JSON, removing, and issues on each', (tester) async {
    final node = buildForm({
      'type': 'object',
      'properties': {
        'name': {'type': 'string'},
        'enabled': {'type': 'boolean', 'description': 'Whether it runs'},
        'pid': {
          'type': 'object',
          'required': ['p'],
          'properties': {
            'p': {'type': 'number'},
          },
        },
        'mode': {
          'enum': ['fast', 'slow'],
        },
        'teams': {
          'type': 'array',
          'items': {'type': 'integer'},
        },
        'extra': <String, Object?>{},
      },
    });
    Object? value = <String, Object?>{'enabled': true};
    await tester.pumpWidget(
      host(
        StatefulBuilder(
          builder: (context, setState) => SchemaForm(
            node: node,
            value: value,
            issues: const {
              '/enabled': ['not today'],
              '/pid': ['p alone is not enough'],
            },
            onChanged: (v) => setState(() => value = v),
          ),
        ),
      ),
    );
    Map<Object?, Object?> current() => value! as Map;
    Future<void> tap(Finder finder) async {
      await tester.ensureVisible(finder);
      await tester.tap(finder);
      await tester.pump();
    }

    expect(find.text('not today'), findsOneWidget);
    for (final key in ['name', 'pid', 'mode', 'teams', 'extra']) {
      await tap(find.byKey(ValueKey('add:/$key')));
    }
    expect(current(), {
      'enabled': true,
      'name': '',
      'pid': {'p': 0.0},
      'mode': 'fast',
      'teams': <Object?>[],
      'extra': null,
    });
    expect(find.text('p alone is not enough'), findsOneWidget);

    await tester.enterText(input('/name'), 'left');
    await tester.enterText(input('/extra'), '{"a": ');
    await tester.pump();
    expect(find.text('Not valid JSON'), findsOneWidget);
    await tester.enterText(input('/extra'), '{"a": 1}');
    await tester.pump();
    expect(find.text('Not valid JSON'), findsNothing);
    expect(current()['name'], 'left');
    expect(current()['extra'], {'a': 1});

    // Every optional field has a remove button; so does each array item.
    await tap(find.byKey(const ValueKey('append:/teams')));
    expect(current()['teams'], hasLength(1));
    await tap(find.descendant(of: find.byKey(const ValueKey('field:/teams/0')), matching: find.byTooltip('Remove')));
    expect(current()['teams'], isEmpty);
    for (var left = current().length; left > 0; left--) {
      await tap(find.byTooltip('Remove').first);
    }
    expect(current(), isEmpty);
  });

  testWidgets('a panel shows its topics live from NT4', (tester) async {
    final nt = FakeNtSocket();
    final connection = offlineConnection(nt: nt);
    addTearDown(connection.dispose);
    final tool = ToolDetail.parse({
      'id': 'hellofield',
      'name': 'Hello Field',
      'version': '0.1.0',
      'state': 'running',
      'manifest': {
        'nt': {
          'publishes': [
            {'topic': 'counter', 'type': 'int'},
            {'topic': 'ok', 'type': 'boolean'},
            {'topic': 'pose', 'type': 'struct:Pose2d'},
          ],
        },
        'actions': [
          {'id': 'reset-counter', 'label': 'Reset counter'},
        ],
        'ui': {
          'panels': [
            {
              'id': 'main',
              'label': 'Hello',
              'widgets': [
                {'kind': 'value', 'topic': 'counter', 'unit': 'ticks'},
                {'kind': 'boolean', 'topic': 'ok'},
                {'kind': 'graph', 'topic': 'counter', 'window_s': 5, 'width': 2},
                {'kind': 'field', 'topic': 'pose', 'width': 2},
                {'kind': 'action', 'action': 'reset-counter'},
              ],
            },
          ],
        },
      },
    });

    await tester.runAsync(() async {
      await tester.pumpWidget(
        MaterialApp(
          home: Scaffold(
            body: PanelView(connection: connection, tool: tool, panel: tool.panels.single),
          ),
        ),
      );
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    final subscribed = [
      for (final batch in nt.sent)
        for (final m in batch)
          if ((m as Map)['method'] == 'subscribe') ...((m['params'] as Map)['topics'] as List),
    ];
    expect(subscribed.toSet(), {
      '/GompeiField/hellofield/counter',
      '/GompeiField/hellofield/ok',
      '/GompeiField/hellofield/pose',
    });
    expect(find.text('—'), findsNWidgets(3));

    await tester.runAsync(() async {
      nt.incoming.add(
        jsonEncode([
          for (final (i, name) in ['counter', 'ok', 'pose'].indexed)
            {
              'method': 'announce',
              'params': {'name': '/GompeiField/hellofield/$name', 'id': i + 1, 'type': 'x'},
            },
        ]),
      );
      await Future<void>.delayed(const Duration(milliseconds: 20));
      nt.incoming.add(
        Uint8List.fromList([
          ...encode([1, 0, 2, 41]),
          ...encode([1, 1, 2, 42]),
          ...encode([2, 0, 0, true]),
          ...encode([
            3,
            0,
            5,
            encodePose2d(const [FieldPose(8.27, 4.03, 0)]),
          ]),
        ]),
      );
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pump();
    expect(find.text('42 ticks'), findsOneWidget);
    expect(find.text('true'), findsOneWidget);
    expect(find.text('(8.27, 4.03) 0°'), findsOneWidget);
    expect(find.byKey(const ValueKey('action:reset-counter')), findsOneWidget);

    await tester.pumpWidget(const SizedBox());
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
    final unsubscribed = [
      for (final batch in nt.sent)
        for (final m in batch)
          if ((m as Map)['method'] == 'unsubscribe') m,
    ];
    expect(unsubscribed, hasLength(3), reason: 'topics are released when the panel goes away');
  });

  group('connecting', () {
    late MemorySettings settings;
    const seen = 'AB:CD:EF:01:23:45:67:89:AB:CD:EF:01:23:45:67:89:AB:CD:EF:01:23:45:67:89:AB:CD:EF:01:23:45:67:89';

    setUp(() => settings = MemorySettings());

    AppServices services({required List<String?> pins, Object? Function(String? pin)? fail}) => AppServices(
      settings: settings,
      fetchFingerprint: (_) async => seen,
      connect: (endpoint, pin) async {
        pins.add(pin);
        final error = fail?.call(pin);
        if (error != null) throw error;
        return offlineConnection();
      },
      discover: () => Stream.value(
        DiscoveredHub(name: 'Field hub', endpoint: HubEndpoint.parse('10.1.90.2'), fingerprint: seen, version: '0.1.0'),
      ),
    );

    testWidgets('asks to trust a new hub, then pins it', (tester) async {
      final pins = <String?>[];
      await tester.pumpWidget(GompeiFieldApp(services: services(pins: pins)));
      await tester.pump();
      expect(find.text('Field hub'), findsOneWidget, reason: 'found over mDNS');

      await tester.tap(find.text('Field hub'));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump(const Duration(milliseconds: 500));
      expect(find.text('Trust this hub?'), findsOneWidget);
      expect(find.text(seen), findsOneWidget);
      expect(find.text('Matches the fingerprint the hub announces.'), findsOneWidget);

      await tester.tap(find.text('Trust'));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
      await tester.pump();
      expect(pins, [seen]);
      expect(settings.find('https://10.1.90.2:5800')?.fingerprint, seen);
      expect(find.byTooltip('Disconnect'), findsOneWidget, reason: 'in the hub shell');
      await tester.pumpWidget(const SizedBox());
    });

    testWidgets('cancel trusts nothing', (tester) async {
      final pins = <String?>[];
      await tester.pumpWidget(GompeiFieldApp(services: services(pins: pins)));
      await tester.enterText(find.byKey(const ValueKey('address')), 'hub.local');
      await tester.tap(find.byKey(const ValueKey('connect')));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump(const Duration(milliseconds: 500));
      expect(find.text('Matches the fingerprint the hub announces.'), findsNothing, reason: 'typed, not discovered');
      await tester.tap(find.text('Cancel'));
      await tester.pump(const Duration(milliseconds: 500));
      expect(pins, isEmpty);
      expect(settings.hubs, isEmpty);
    });

    testWidgets('a changed certificate needs the operator to accept it', (tester) async {
      await settings.remember(const SavedHub(url: 'https://10.1.90.2:5800', fingerprint: 'OLD', name: 'Field hub'));
      final pins = <String?>[];
      await tester.pumpWidget(
        GompeiFieldApp(
          services: services(
            pins: pins,
            fail: (pin) => pin == 'OLD'
                ? const ApiError(
                    kind: ApiErrorKind.certificate,
                    title: "The hub's certificate changed",
                    fingerprint: seen,
                  )
                : null,
          ),
        ),
      );
      await tester.tap(find.text('https://10.1.90.2:5800'));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump(const Duration(milliseconds: 500));
      expect(find.text("This hub's certificate changed"), findsOneWidget);
      await tester.tap(find.text('Trust'));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
      await tester.pump();
      expect(pins, ['OLD', seen]);
      expect(settings.find('https://10.1.90.2:5800')?.fingerprint, seen);
      await tester.pumpWidget(const SizedBox());
    });

    testWidgets('refusing a changed certificate connects to nothing', (tester) async {
      await settings.remember(const SavedHub(url: 'https://10.1.90.2:5800', fingerprint: 'OLD', name: 'Field hub'));
      final pins = <String?>[];
      await tester.pumpWidget(
        GompeiFieldApp(
          services: services(
            pins: pins,
            fail: (_) => const ApiError(kind: ApiErrorKind.certificate, title: 'changed', fingerprint: seen),
          ),
        ),
      );
      await tester.tap(find.text('https://10.1.90.2:5800'));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump(const Duration(milliseconds: 500));
      await tester.tap(find.text('Cancel'));
      await tester.pump(const Duration(milliseconds: 500));
      expect(pins, ['OLD']);
      expect(settings.hubs.single.fingerprint, 'OLD');
    });

    testWidgets('leaving while the certificate is fetched asks nothing', (tester) async {
      final fetched = Completer<String>();
      final pins = <String?>[];
      final base = services(pins: pins);
      await tester.pumpWidget(
        GompeiFieldApp(
          services: AppServices(
            settings: settings,
            fetchFingerprint: (_) => fetched.future,
            connect: base.connect,
            discover: base.discover,
          ),
        ),
      );
      await tester.enterText(find.byKey(const ValueKey('address')), 'hub.local');
      await tester.tap(find.byKey(const ValueKey('connect')));
      await tester.pump();
      await tester.pumpWidget(const SizedBox());
      fetched.complete(seen);
      await tester.pump();
      expect(pins, isEmpty);
    });

    testWidgets('shows why a connection failed', (tester) async {
      await tester.pumpWidget(
        GompeiFieldApp(
          services: services(
            pins: [],
            fail: (_) => const ApiError(kind: ApiErrorKind.unreachable, title: 'Hub unreachable', detail: 'refused'),
          ),
        ),
      );
      await tester.enterText(find.byKey(const ValueKey('address')), 'http://127.0.0.1:1');
      await tester.tap(find.byKey(const ValueKey('connect')));
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump();
      expect(find.text('Hub unreachable: refused'), findsOneWidget);
    });
  });

  test('values read well, and a tool needs an id', () {
    expect(formatValue(3.0), '3.0');
    expect(formatValue(1.23456), '1.235');
    expect(formatValue([1, 2.0, 'x']), '[1, 2.0, x]');
    expect(() => ToolDetail.parse('nonsense'), throwsFormatException);
  });

  testWidgets('panels wait for NT, and say when an action is unknown', (tester) async {
    final connection = offlineConnection();
    addTearDown(connection.dispose);
    final tool = ToolDetail.parse({
      'id': 'demo',
      'name': 'Demo',
      'version': '1.0.0',
      'state': 'running',
      'manifest': {
        'ui': {
          'panels': [
            {
              'id': 'main',
              'label': 'Main',
              'widgets': [
                {'kind': 'value', 'topic': 'counter'},
                {'kind': 'action', 'action': 'nope'},
              ],
            },
          ],
        },
      },
    });
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: PanelView(connection: connection, tool: tool, panel: tool.panels.single),
        ),
      ),
    );
    expect(find.text('—'), findsOneWidget);
    expect(find.text('unknown action'), findsOneWidget);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('SchemaForm: descriptions of groups, and issues on lists', (tester) async {
    await tester.pumpWidget(
      host(
        SchemaForm(
          node: buildForm({
            'type': 'object',
            'required': ['pid', 'teams'],
            'properties': {
              'pid': {'type': 'object', 'description': 'The gains', 'properties': <String, Object?>{}},
              'teams': {
                'type': 'array',
                'items': {'type': 'integer'},
              },
            },
          }),
          value: const {'pid': <String, Object?>{}, 'teams': <Object?>[]},
          issues: const {
            '/teams': ['nobody is playing'],
          },
          onChanged: (_) {},
        ),
      ),
    );
    expect(find.text('The gains'), findsOneWidget);
    expect(find.text('nobody is playing'), findsOneWidget);
  });

  testWidgets('graphs of a value that never changes, and one that falls', (tester) async {
    final now = DateTime(2027);
    final then = now.subtract(const Duration(seconds: 1));
    for (final samples in [
      [(then, 5.0), (now, 5.0)],
      [(then, 5.0), (now, 3.0)], // and one that falls
    ]) {
      await tester.pumpWidget(
        CustomPaint(
          size: const Size(100, 50),
          painter: GraphPainter(
            samples: samples,
            window: const Duration(seconds: 5),
            now: now,
            color: Colors.red,
            axisColor: Colors.grey,
            textStyle: const TextStyle(fontSize: 10),
          ),
        ),
      );
      expect(tester.takeException(), isNull);
    }
  });

  group('the connect screen', () {
    late MemorySettings settings;
    setUp(() => settings = MemorySettings());

    // http://, so there's no certificate to ask about.
    AppServices services(
      Future<HubConnection> Function() connect, {
      Stream<DiscoveredHub> Function() discover = Stream.empty,
    }) => AppServices(
      settings: settings,
      fetchFingerprint: (_) async => throw const SocketException('unused'),
      connect: (_, _) => connect(),
      discover: discover,
    );
    Future<void> type(WidgetTester tester, String address) async {
      await tester.enterText(find.byKey(const ValueKey('address')), address);
      await tester.testTextInput.receiveAction(TextInputAction.done);
      await tester.pump();
    }

    testWidgets('names the hub by its address, and comes back on disconnect', (tester) async {
      await tester.pumpWidget(GompeiFieldApp(services: services(() async => offlineConnection())));
      await tester.pump();
      expect(find.text('No hubs found over mDNS.'), findsOneWidget);
      await type(tester, 'http://10.1.90.2');
      await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
      await tester.pump();
      expect(find.text('10.1.90.2:5800'), findsOneWidget);
      await tester.tap(find.byTooltip('Disconnect'));
      await tester.pumpAndSettle();
      expect(find.text('Recent'), findsOneWidget);
      await tester.tap(find.byTooltip('Forget'));
      await tester.pumpAndSettle();
      expect(settings.hubs, isEmpty);
      expect(find.text('Recent'), findsNothing);
    });

    testWidgets('says what went wrong', (tester) async {
      Object error = const FormatException('not a hub');
      await tester.pumpWidget(
        GompeiFieldApp(
          services: services(() async => throw error, discover: () => Stream.error(const SocketException('no mDNS'))),
        ),
      );
      await type(tester, '');
      expect(find.text('enter the hub address'), findsOneWidget);
      await type(tester, 'http://h');
      await tester.pump();
      expect(find.text('not a hub'), findsOneWidget);
      error = StateError('broken');
      await type(tester, 'http://h');
      await tester.pump();
      expect(find.textContaining("Couldn't reach the hub: Bad state: broken"), findsOneWidget);
      expect(find.byTooltip('Search again'), findsOneWidget);
    });

    testWidgets('drops a connection that arrives after it closed', (tester) async {
      final pending = Completer<HubConnection>();
      await tester.pumpWidget(GompeiFieldApp(services: services(() => pending.future)));
      await type(tester, 'http://h');
      await tester.pumpWidget(const SizedBox());
      final late = offlineConnection();
      pending.complete(late);
      await tester.pump();
      expect(() => late.addListener(() {}), throwsFlutterError, reason: 'disposed');
    });
  });

  test('TXT records parse into keys', () {
    expect(parseTxt('version=0.1.0\napi=/api/v1\nfp=AB:CD\ntls=1'), {
      'version': '0.1.0',
      'api': '/api/v1',
      'fp': 'AB:CD',
      'tls': '1',
    });
  });
}
