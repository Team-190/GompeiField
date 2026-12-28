import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/events.dart';
import 'package:gompeifield_dashboard/src/api/types.dart';
import 'package:gompeifield_dashboard/src/state/hub_connection.dart';
import 'package:gompeifield_dashboard/src/state/settings.dart';

class FakeEventSocket implements EventSocket {
  final incoming = StreamController<Object?>();
  @override
  Stream<Object?> get messages => incoming.stream;
  @override
  Future<void> close() => incoming.close();
}

String event(String name, Object? data, {String? tool}) =>
    jsonEncode({'type': 'event', 'event': name, 'tool_id': ?tool, 'data': data});

Future<void> settle([int ms = 20]) => Future<void>.delayed(Duration(milliseconds: ms));

void main() {
  group('EventStream', () {
    test('parses events, then reconnects with backoff and says it did', () async {
      final sockets = <FakeEventSocket>[];
      var attempts = 0;
      final stream = EventStream(
        url: Uri.parse('ws://h/api/v1/ws'),
        minDelay: const Duration(milliseconds: 10),
        maxDelay: const Duration(milliseconds: 40),
        connect: (_) async {
          attempts++;
          if (attempts == 2) throw const SocketException('refused'); // one failed retry
          sockets.add(FakeEventSocket());
          return sockets.last;
        },
      );
      final events = <HubEvent>[];
      final statuses = <(StreamStatus, bool)>[];
      stream.events.listen(events.add);
      stream.statusChanges.listen(statuses.add);
      stream
        ..start()
        ..start(); // already started
      await settle();
      expect(attempts, 1);
      sockets.last.incoming
        ..add(event('tool.state', {'id': 'a', 'state': 'running'}, tool: 'a'))
        ..add('not json')
        ..add([1, 2]) // binary
        ..add(jsonEncode({'type': 'registered'}))
        ..add(event('no.such.event', {}));
      await settle();
      expect(events.map((e) => (e.name, e.toolId)), [(HubEventName.toolState, 'a')]);

      await sockets.last.incoming.close();
      await settle(200);
      expect(attempts, 3);
      expect(stream.status, StreamStatus.open);
      expect(statuses.where((s) => s.$1 == StreamStatus.open).map((s) => s.$2), [false, true]);
      await stream.dispose();
      expect(stream.status, StreamStatus.closed);
    });
  });

  group('HubConnection', () {
    late HubConnection connection;
    // Closed by the connection (through its event socket).
    // ignore: close_sinks
    late StreamController<Object?> incoming;

    setUp(() async {
      final socket = FakeEventSocket();
      incoming = socket.incoming;
      connection = HubConnection(
        api: ApiClient(HubEndpoint.parse('http://127.0.0.1:9')), // never called here
        events: EventStream(url: Uri.parse('ws://h/api/v1/ws'), connect: (_) async => socket),
      );
      connection.events.start();
      await settle();
    });

    tearDown(() => connection.dispose());

    test('applies tool, config, log and field events', () async {
      var changes = 0;
      connection.addListener(() => changes++);
      final logs = <ToolLog>[];
      final configs = <(String, int)>[];
      final fields = <int>[];
      connection.logs.listen(logs.add);
      connection.configChanges.listen(configs.add);
      connection.fieldChanges.listen(fields.add);
      connection.hub = HubInfo.parse({'version': '0.1.0', 'field_version': 1});

      incoming
        ..add(
          event('tool.state', {
            'id': 'a',
            'name': 'A',
            'version': '1',
            'state': 'crashed',
            'reason': 'exit 3',
          }, tool: 'a'),
        )
        ..add(event('config.changed', {'version': 4}, tool: 'a'))
        ..add(event('tool.log', {'time': '2027-01-01T00:00:00Z', 'level': 'info', 'message': 'hello'}, tool: 'a'))
        ..add(event('field.changed', {'version': 2}));
      await settle();

      expect((connection.tools['a']?.state, connection.tools['a']?.reason), (ToolState.crashed, 'exit 3'));
      expect(connection.toolRevision['a'], 2);
      expect(configs, [('a', 4)]);
      expect(logs.single.line.message, 'hello');
      expect(fields, [2]);
      expect(connection.hub?.fieldVersion, 2);
      expect(changes, greaterThanOrEqualTo(3));

      incoming.add(event('tool.removed', null, tool: 'a'));
      await settle();
      expect(connection.tools.containsKey('a'), isFalse);
      expect(connection.toolRevision['a'], 3);

      // Events without their tool, or with something else in place of it, change nothing.
      final before = changes;
      incoming
        ..add(event('tool.state', {'id': 'b', 'name': 'B', 'version': '1', 'state': 'running'}))
        ..add(event('tool.state', 5, tool: 'b'))
        ..add(event('tool.removed', null))
        ..add(event('config.changed', {'version': 5}));
      await settle();
      expect(connection.tools, isEmpty);
      expect(configs, hasLength(1));
      expect(changes, before);
    });

    test('a 401 on a write ends the session', () {
      connection.session = const SessionInfo(authenticated: true, passwordSet: true);
      expect(connection.sessionLost(const ApiError(kind: ApiErrorKind.http, status: 500, title: 'x')), isFalse);
      expect(connection.sessionLost(const ApiError(kind: ApiErrorKind.http, status: 401, title: 'x')), isTrue);
      expect(connection.canWrite, isFalse);
      expect(connection.session.passwordSet, isTrue);
    });
  });

  group('Settings', () {
    late Directory dir;
    setUp(() async => dir = await Directory.systemTemp.createTemp('gf-settings'));
    tearDown(() => dir.delete(recursive: true));

    test('remembers hubs, most recent first, and survives a broken file', () async {
      final file = File('${dir.path}/nested/dashboard.json');
      final settings = Settings(file);
      await settings.load();
      expect(settings.hubs, isEmpty);
      await settings.remember(
        SavedHub(url: 'https://a:5800', fingerprint: 'AA', name: 'A', lastUsed: DateTime.utc(2027)),
      );
      await settings.remember(SavedHub(url: 'https://b:5800', lastUsed: DateTime.utc(2028)));
      await settings.remember(
        SavedHub(url: 'https://a:5800', fingerprint: 'BB', name: 'A', lastUsed: DateTime.utc(2029)),
      );

      final again = Settings(file);
      await again.load();
      expect(again.hubs.map((h) => (h.url, h.fingerprint)), [('https://a:5800', 'BB'), ('https://b:5800', null)]);
      await again.forget('https://a:5800');
      expect(again.hubs.single.url, 'https://b:5800');

      await file.writeAsString('{"hubs": [{"name": "no address"}, {"url": "https://c:5800"}]}');
      await again.load();
      expect(again.hubs.single.url, 'https://c:5800');

      await file.writeAsString('{not json');
      await again.load();
      expect(again.hubs, isEmpty);
    });

    test('lives in the user config folder', () {
      expect(Settings.defaultFile().path, endsWith('dashboard.json'));
      if (Platform.isWindows) return;
      expect(Settings.defaultFile({'XDG_CONFIG_HOME': '/x'}).path, '/x/gompeifield/dashboard.json');
      expect(Settings.defaultFile({'HOME': '/home/u'}).path, '/home/u/.config/gompeifield/dashboard.json');
    });
  });
}
