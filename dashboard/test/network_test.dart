// The parts of the dashboard that talk to sockets: real WebSockets on
// loopback, connections that fail halfway, hub discovery and the hub
// connection's loading.

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/discovery.dart';
import 'package:gompeifield_dashboard/src/api/events.dart';
import 'package:gompeifield_dashboard/src/nt/msgpack.dart';
import 'package:gompeifield_dashboard/src/nt/nt4_client.dart';
import 'package:gompeifield_dashboard/src/state/hub_connection.dart';
import 'package:gompeifield_dashboard/src/state/settings.dart';
import 'package:gompeifield_dashboard/src/ui/app.dart';
import 'package:multicast_dns/multicast_dns.dart';

import 'client_test.dart' show FakeHub;
import 'nt_test.dart' show FakeNtSocket;
import 'state_test.dart' show FakeEventSocket, event, settle;

// Answers a browse with one hub, seen twice.
class FakeMdns implements MDnsClient {
  FakeMdns({this.broken = false, this.tls = '1'});
  final bool broken;
  final String tls;
  bool stopped = false;

  @override
  Object? noSuchMethod(Invocation call) {
    switch (call.memberName) {
      case #start:
        return broken ? Future<void>.error(const SocketException('no multicast')) : Future<void>.value();
      case #stop:
        stopped = true;
        return null;
      case #lookup:
        final query = call.positionalArguments.first as ResourceRecordQuery;
        const service = 'Field hub._gompeifield._tcp.local';
        return switch (query.resourceRecordType) {
          ResourceRecordType.serverPointer => Stream.fromIterable([
            for (var i = 0; i < 2; i++) PtrResourceRecord(query.fullyQualifiedName, 0, domainName: service),
          ]),
          ResourceRecordType.service => Stream.value(
            SrvResourceRecord(service, 0, target: 'hub.local', port: 5801, priority: 0, weight: 0),
          ),
          ResourceRecordType.text => Stream.value(
            TxtResourceRecord(service, 0, text: 'version=0.1.0\nfp=AB:CD\ntls=$tls'),
          ),
          _ => Stream.value(IPAddressResourceRecord('hub.local', 0, address: InternetAddress('10.1.90.2'))),
        };
    }
    return super.noSuchMethod(call);
  }
}

void main() {
  // One widget test is enough for Flutter to swap HttpClient for a mock that
  // answers 400; these talk to real servers on loopback.
  setUp(() => HttpOverrides.global = null);

  group('discovery', () {
    test('finds each hub once, with what it announces', () async {
      final mdns = FakeMdns();
      final hub = (await discoverHubs(mdns: mdns).toList()).single;
      expect((hub.name, hub.endpoint.toString()), ('Field hub', 'https://10.1.90.2:5801'));
      expect((hub.fingerprint, hub.version), ('AB:CD', '0.1.0'));
      expect(mdns.stopped, isTrue);
      expect((await discoverHubs(mdns: FakeMdns(tls: '0')).toList()).single.endpoint.secure, isFalse);
    });

    test('finds nothing, quietly, without multicast', () async {
      expect(await discoverHubs(mdns: FakeMdns(broken: true)).toList(), isEmpty);
    });
  });

  group('real WebSockets', () {
    late HttpServer server;
    late Completer<WebSocket> accepted;

    setUp(() async {
      accepted = Completer();
      server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
      server.listen((request) async {
        accepted.complete(
          await WebSocketTransformer.upgrade(
            request,
            protocolSelector: request.headers['sec-websocket-protocol'] == null ? null : (offered) => offered.first,
          ),
        );
      });
    });
    tearDown(() => server.close(force: true));

    test('carry events', () async {
      final http = HttpClient();
      final socket = await ioEventSockets(http)(Uri.parse('ws://127.0.0.1:${server.port}/api/v1/ws'));
      // Closed with the server.
      // ignore: close_sinks
      final hubSide = await accepted.future;
      hubSide.add('hello');
      expect(await socket.messages.first, 'hello');
      unawaited(hubSide.drain<void>());
      await socket.close();
      http.close(force: true);
    });

    test('carry NT4', () async {
      final url = NtClient.urlFor('127.0.0.1', server.port);
      expect(url.path, startsWith('/nt/gompeifield-dashboard-'));
      final socket = await ioNtSocket(url);
      // Closed with the server.
      // ignore: close_sinks
      final hubSide = await accepted.future;
      expect(hubSide.protocol, ntSubprotocols.first);
      socket.send('subscribe');
      expect(await hubSide.first, 'subscribe');
      unawaited(socket.messages.drain<void>());
      await socket.close();
    });
  });

  group('EventStream', () {
    test('closes a connection that arrives after it stopped', () async {
      final pending = Completer<EventSocket>();
      final stream = EventStream(url: Uri.parse('ws://h'), connect: (_) => pending.future)..start();
      await stream.stop();
      final late = FakeEventSocket();
      unawaited(late.incoming.stream.drain<void>());
      pending.complete(late);
      await settle();
      expect(late.incoming.isClosed, isTrue);
      expect(stream.status, StreamStatus.closed);
      await stream.dispose();
    });

    test('reconnects after an error', () async {
      final sockets = <FakeEventSocket>[];
      final stream = EventStream(
        url: Uri.parse('ws://h'),
        minDelay: const Duration(milliseconds: 5),
        connect: (_) async {
          sockets.add(FakeEventSocket());
          return sockets.last;
        },
      )..start();
      await settle();
      sockets.first.incoming.addError(const SocketException('reset'));
      await settle(50);
      expect(sockets, hasLength(2));
      await stream.dispose();
    });
  });

  group('NtClient', () {
    test('closes a connection that arrives after it stopped', () async {
      final pending = Completer<NtSocket>();
      final client = NtClient(Uri.parse('ws://h'), connect: (_) => pending.future)..start();
      await client.dispose();
      final late = FakeNtSocket();
      unawaited(late.incoming.stream.drain<void>());
      pending.complete(late);
      await settle();
      expect(late.closed, isTrue);
    });

    test('retries when it cannot connect, and after an error', () async {
      final socket = FakeNtSocket();
      var attempts = 0;
      final client = NtClient(
        Uri.parse('ws://h'),
        connect: (_) async => ++attempts == 1 ? throw const SocketException('refused') : socket,
      )..start();
      await settle();
      expect(client.status.value, NtStatus.disconnected);
      await settle(600);
      expect(client.status.value, NtStatus.connected);
      socket.incoming.addError(const SocketException('reset'));
      await settle();
      expect(client.status.value, NtStatus.disconnected);
      await client.dispose();
    });

    test('ignores nonsense, forgets unannounced topics and limits its history', () async {
      final socket = FakeNtSocket();
      final client = NtClient(Uri.parse('ws://h'), connect: (_) async => socket)..start();
      await settle();
      final topic = client.acquire('/t', keep: const Duration(hours: 1));
      String control(String method) => jsonEncode([
        {
          'method': method,
          'params': {'name': '/t', 'id': 1, 'type': 'int'},
        },
      ]);
      socket.incoming
        ..add('not json')
        ..add('{}')
        ..add(jsonEncode([5, <String, Object?>{}]))
        ..add(Uint8List.fromList([0xc1]))
        ..add(control('announce'))
        ..add(encode([1, 0, 2, 1]).toList());
      await settle();
      expect(topic.latest?.value, 1);

      final many = BytesBuilder();
      for (var i = 0; i < 20001; i++) {
        many.add(encode([1, 0, 2, i]));
      }
      socket.incoming.add(many.takeBytes());
      await settle(100);
      expect(topic.history, hasLength(20000));

      socket.incoming
        ..add(control('unannounce'))
        ..add(encode([1, 0, 2, 7]));
      await settle();
      expect(topic.latest?.value, 20000);
      await client.dispose();
    });
  });

  group('HubConnection', () {
    late FakeHub hub;

    setUp(() async {
      hub = FakeHub();
      await hub.start();
      hub.routes['GET /api/v1/hub'] = (200, {'version': '0.1.0', 'nt4_port': 9, 'field_version': 1}, const {});
      hub.routes['GET /api/v1/session'] = (200, {'authenticated': false, 'password_set': true}, const {});
      hub.routes['GET /api/v1/tools'] = (
        200,
        [
          {'id': 'a', 'name': 'A', 'version': '1', 'state': 'running'},
        ],
        const {},
      );
    });
    tearDown(() => hub.server.close(force: true));

    test('loads the hub, then again when events may have been missed', () async {
      final sockets = <FakeEventSocket>[];
      final connection = HubConnection(
        api: ApiClient(hub.endpoint),
        events: EventStream(
          url: Uri.parse('ws://h'),
          minDelay: const Duration(milliseconds: 5),
          connect: (_) async {
            sockets.add(FakeEventSocket());
            return sockets.last;
          },
        ),
        nt: (_) => NtClient(Uri.parse('ws://h'), connect: (_) async => FakeNtSocket()),
      );
      await connection.start();
      expect((connection.hub?.version, connection.tools.keys.single), ('0.1.0', 'a'));
      expect((connection.session.passwordSet, connection.loadError), (true, null));

      sockets.last.incoming.add(event('hub.status', {}));
      hub.routes['GET /api/v1/tools'] = (500, {'title': 'Broken'}, const {});
      await sockets.last.incoming.close();
      await settle(200);
      expect(connection.loadError, 'Broken');
      connection.dispose();
    });

    test("the app's real services connect, or say why not", () async {
      final services = AppServices.real(Settings(File('/nonexistent/dashboard.json')));
      final connection = await services.connect(hub.endpoint, null);
      await settle(200);
      expect(connection.hub?.ntPort, 9);
      connection.dispose();

      hub.routes.remove('GET /api/v1/hub');
      await expectLater(services.connect(hub.endpoint, null), throwsA(isA<ApiError>()));
      await expectLater(services.fetchFingerprint(HubEndpoint.parse('https://127.0.0.1:1')), throwsA(anything));
      expect(services.discover(), isA<Stream<DiscoveredHub>>()); // not listened to: that would use the network
    });
  });

  group('ApiClient', () {
    test('reads and writes the rest of the API', () async {
      final hub = FakeHub();
      await hub.start();
      final api = ApiClient(hub.endpoint);
      hub.routes.addAll({
        'GET /api/v1/session': (200, {'authenticated': true, 'password_set': true}, const {}),
        'GET /api/v1/tools/t/config': (
          200,
          {
            'version': 3,
            'config': {'a': 1},
          },
          const {},
        ),
        'GET /api/v1/tools/t/config/schema': (200, {'type': 'object'}, const {}),
        'POST /api/v1/tools/t/actions/go': (
          200,
          {
            'ok': true,
            'message': 'done',
            'data': {'n': 1},
          },
          const {},
        ),
        'GET /api/v1/field': (200, {'version': 1}, const {}),
        'GET /api/v1/field/schema': (200, {'type': 'object'}, const {}),
        'PUT /api/v1/field': (200, {'version': 2}, const {}),
        'GET /api/v1/recording': (200, {'active': false}, const {}),
        'POST /api/v1/recording/start': (200, {'active': true, 'file': 'x.wpilog'}, const {}),
        'POST /api/v1/recording/stop': (200, {'active': false, 'file': 'x.wpilog'}, const {}),
      });
      expect((await api.session()).authenticated, isTrue);
      final config = await api.config('t');
      expect(config.version, 3);
      expect(config.config, {'a': 1});
      expect(await api.configSchema('t'), {'type': 'object'});
      final result = await api.callAction('t', 'go', {'n': 1});
      expect((result.ok, result.message), (true, 'done'));
      expect(result.data, {'n': 1});
      expect(await api.field(), {'version': 1});
      expect(await api.fieldSchema(), {'type': 'object'});
      expect(await api.putField({'version': 2}), {'version': 2});
      expect((await api.recording()).active, isFalse);
      expect((await api.startRecording()).file, 'x.wpilog');
      expect((await api.stopRecording()).active, isFalse);
      api.close();
      await hub.server.close(force: true);
    });

    test('survives an answer that is not JSON', () async {
      final server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
      server.listen((request) {
        request.response
          ..statusCode = 502
          ..write('<html>')
          ..close();
      });
      final api = ApiClient(HubEndpoint.parse('http://127.0.0.1:${server.port}'));
      await expectLater(api.hub(), throwsA(isA<ApiError>().having((e) => '$e', 'text', 'ApiError(502, Bad Gateway)')));
      api.close();
      await server.close(force: true);
    });

    // Under the widget tester's fake clock, so the 15 s pass at once.
    testWidgets('gives up on a hub that never answers', (tester) async {
      HttpOverrides.global = null;
      late HttpServer server;
      await tester.runAsync(() async {
        server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
        server.listen((_) {});
      });
      final api = ApiClient(HubEndpoint.parse('http://127.0.0.1:${server.port}'));
      Object? error;
      unawaited(api.hub().then<void>((_) {}, onError: (Object e) => error = e));
      for (var i = 0; i < 10; i++) {
        await tester.runAsync(() => settle());
        await tester.pump();
      }
      await tester.pump(const Duration(seconds: 16));
      expect((error as ApiError?)?.message, 'Hub unreachable: no answer in 15 s');
      api.close();
      await tester.runAsync(() => server.close(force: true));
      await tester.pump(const Duration(seconds: 20));
    });

    test('endpoints compare by address', () {
      final a = HubEndpoint.parse('10.1.90.2');
      expect(a, HubEndpoint.parse('https://10.1.90.2:5800'));
      expect(a.hashCode, HubEndpoint.parse('https://10.1.90.2:5800').hashCode);
    });
  });
}
