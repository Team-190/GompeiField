import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/types.dart';

// A tiny stand-in for the hub's HTTP side, recording what it was sent.
class FakeHub {
  late HttpServer server;
  final requests = <(String, String, Map<String, String>, String)>[];
  final Map<String, (int, Object?, Map<String, String>)> routes = {};

  Future<void> start() async {
    server = await HttpServer.bind(InternetAddress.loopbackIPv4, 0);
    server.listen((req) async {
      final body = await utf8.decodeStream(req);
      final headers = <String, String>{};
      req.headers.forEach((name, values) => headers[name] = values.join(','));
      requests.add((req.method, req.uri.toString(), headers, body));
      final (status, payload, extra) =
          routes['${req.method} ${req.uri.path}'] ??
          (404, <String, Object?>{'title': 'Not Found', 'status': 404}, const <String, String>{});
      req.response.statusCode = status;
      extra.forEach((name, value) => req.response.headers.set(name, value));
      if (payload != null) {
        req.response.headers.contentType = status >= 400
            ? ContentType('application', 'problem+json')
            : ContentType.json;
        req.response.write(jsonEncode(payload));
      }
      await req.response.close();
    });
  }

  HubEndpoint get endpoint => HubEndpoint.parse('http://127.0.0.1:${server.port}');
}

void main() {
  group('HubEndpoint', () {
    test('parses what people type', () {
      expect(HubEndpoint.parse('10.1.90.2').toString(), 'https://10.1.90.2:5800');
      expect(HubEndpoint.parse(' hub.local:6000 ').toString(), 'https://hub.local:6000');
      expect(HubEndpoint.parse('http://127.0.0.1:5800/whatever').toString(), 'http://127.0.0.1:5800');
      expect(HubEndpoint.parse('https://h').events.toString(), 'wss://h:5800/api/v1/ws');
      expect(HubEndpoint.parse('http://h:1').events.toString(), 'ws://h:1/api/v1/ws');
      expect(() => HubEndpoint.parse(''), throwsFormatException);
      expect(() => HubEndpoint.parse('ftp://h'), throwsFormatException);
    });
  });

  group('ApiClient', () {
    late FakeHub hub;
    late ApiClient api;

    setUp(() async {
      hub = FakeHub();
      await hub.start();
      api = ApiClient(hub.endpoint);
    });

    tearDown(() async {
      api.close();
      await hub.server.close(force: true);
    });

    test('keeps the session cookie and sends it with writes', () async {
      hub.routes['POST /api/v1/session'] = (
        204,
        null,
        {'set-cookie': 'gf_session=abc123; HttpOnly; SameSite=Strict; Path=/'},
      );
      hub.routes['POST /api/v1/tools/hello-field/restart'] = (202, {'accepted': true}, const {});
      hub.routes['DELETE /api/v1/session'] = (204, null, {'set-cookie': 'gf_session=; Max-Age=0; Path=/'});
      await api.login('pw');
      expect(jsonDecode(hub.requests.last.$4), {'password': 'pw'});
      expect(api.hasSession, isTrue);
      await api.lifecycle('hello-field', Lifecycle.restart);
      expect(hub.requests.last.$3['cookie'], 'gf_session=abc123');
      await api.logout();
      expect(api.hasSession, isFalse);
    });

    test('turns problem+json into ApiError, with 422 issues', () async {
      hub.routes['PUT /api/v1/tools/t/config'] = (
        422,
        {
          'title': 'Unprocessable Content',
          'status': 422,
          'detail': 'config failed validation',
          'errors': [
            {'path': '/publish_rate_hz', 'message': 'maximum'},
          ],
        },
        const {},
      );
      final error = await api
          .putConfig('t', {'publish_rate_hz': 500}, basedOn: 3)
          .then<ApiError?>((_) => null, onError: (Object e) => e as ApiError);
      expect(hub.requests.last.$3['if-match'], '"3"');
      expect(error?.status, 422);
      expect(error?.message, 'Unprocessable Content: config failed validation');
      expect(error?.issues.single.path, '/publish_rate_hz');

      hub.routes['POST /api/v1/session'] = (
        401,
        {'title': 'Unauthorized', 'status': 401, 'detail': 'wrong password'},
        const {},
      );
      await expectLater(api.login('x'), throwsA(isA<ApiError>().having((e) => e.unauthorized, 'unauthorized', isTrue)));
    });

    test('parses the shapes the dashboard reads', () async {
      hub.routes['GET /api/v1/tools'] = (
        200,
        [
          {
            'id': 'a',
            'name': 'A',
            'version': '1.0.0',
            'state': 'config-error',
            'reason': 'bad',
            'restarts_in_window': 2,
          },
          {'id': 'b', 'name': 'B', 'version': '1.0.0', 'state': 'warp-speed'},
          {'not': 'a tool'},
        ],
        const {},
      );
      hub.routes['GET /api/v1/tools/hello-field'] = (
        200,
        {
          'id': 'hello-field',
          'name': 'Hello Field',
          'version': '0.1.0',
          'state': 'running',
          'pid': 42,
          'manifest': {
            'tool': {'description': 'hi'},
            'actions': [
              {'id': 'reset-counter', 'label': 'Reset counter', 'params': <String, Object?>{}},
              {
                'id': 'go',
                'label': 'Go',
                'confirm': true,
                'params': {
                  'properties': {
                    'n': {'type': 'integer'},
                  },
                },
              },
            ],
            'nt': {
              'publishes': [
                {'topic': 'counter', 'type': 'int'},
                {'topic': '/GompeiField/hello-field/pose', 'type': 'struct:Pose2d'},
              ],
            },
            'ui': {
              'panels': [
                {
                  'id': 'main',
                  'label': 'Hello',
                  'widgets': [
                    {'kind': 'value', 'topic': 'counter', 'unit': 'ticks'},
                    {'kind': 'graph', 'topic': 'counter', 'window_s': 20, 'width': 2},
                    {'kind': 'sparkles'},
                  ],
                },
              ],
            },
          },
        },
        const {},
      );
      hub.routes['GET /api/v1/tools/hello-field/logs'] = (
        200,
        [
          {
            'time': '2027-01-01T00:00:00Z',
            'level': 'warn',
            'message': 'hm',
            'stream': 'stderr',
            'fields': {'k': 1},
          },
        ],
        const {},
      );

      final tools = await api.tools();
      expect(tools.map((t) => (t.id, t.state)), [('a', ToolState.configError), ('b', ToolState.unknown)]);
      expect((tools.first.reason, tools.first.restartsInWindow), ('bad', 2));

      final detail = await api.tool('hello-field');
      expect((detail.pid, detail.description), (42, 'hi'));
      expect(detail.actions.map((a) => (a.id, a.hasParams, a.confirm)), [
        ('reset-counter', false, false),
        ('go', true, true),
      ]);
      expect(detail.resolveTopic('counter'), '/GompeiField/hello-field/counter');
      expect(detail.typeOf('pose'), 'struct:Pose2d');
      final panel = detail.panels.single;
      expect(panel.widgets.map((w) => w.kind), [
        WidgetKind.value,
        WidgetKind.graph,
      ], reason: 'unknown kinds are skipped');
      expect((panel.widgets[1].windowS, panel.widgets[1].width, panel.widgets[0].unit), (20.0, 2, 'ticks'));

      final logs = await api.logs('hello-field', limit: 5, level: LogLevel.warn);
      expect(hub.requests.last.$2, '/api/v1/tools/hello-field/logs?limit=5&level=warn');
      expect((logs.single.level, logs.single.stream), (LogLevel.warn, 'stderr'));
      expect(logs.single.fields, {'k': 1});
    });

    test('installs, rolls back and removes bundles', () async {
      hub.routes['POST /api/v1/tools'] = (
        202,
        {
          'version': '0.2.0',
          'replaces': '0.1.0',
          'tool': {'id': 'hello-field', 'name': 'Hello', 'version': '0.1.0', 'state': 'running', 'source': 'folder'},
        },
        const {},
      );
      final result = await api.install([0x50, 0x4b, 3, 4]);
      expect((result.id, result.version, result.replaces), ('hello-field', '0.2.0', '0.1.0'));
      expect(hub.requests.last.$3['content-type'], 'application/octet-stream');
      expect(hub.requests.last.$4, utf8.decode([0x50, 0x4b, 3, 4]));

      hub.routes['POST /api/v1/tools'] = (
        422,
        {
          'title': 'Unprocessable Content',
          'detail': "the bundle can't be installed",
          'errors': [
            {'path': 'bin/x.exe', 'message': "entrypoint for windows-x86_64 isn't in the bundle"},
          ],
        },
        const {},
      );
      await expectLater(
        api.install([1]),
        throwsA(isA<ApiError>().having((e) => e.issues.single.path, 'path', 'bin/x.exe')),
      );

      hub.routes['POST /api/v1/tools/t/rollback'] = (
        202,
        {'id': 't', 'name': 'T', 'version': '1', 'state': 'stopping', 'source': 'bundle'},
        const {},
      );
      await api.rollback('t');
      expect(hub.requests.last.$2, '/api/v1/tools/t/rollback');

      hub.routes['DELETE /api/v1/tools/t'] = (
        202,
        {'id': 't', 'name': 'T', 'version': '1', 'state': 'stopping', 'source': 'folder'},
        const {},
      );
      expect(await api.remove('t'), isTrue);
      hub.routes['DELETE /api/v1/tools/t'] = (204, null, const {});
      expect(await api.remove('t'), isFalse);
    });

    test('reads what a bundle adds to a tool and the hub', () async {
      hub.routes['GET /api/v1/tools/t'] = (
        200,
        {
          'id': 't',
          'name': 'T',
          'version': '2.0.0',
          'state': 'running',
          'source': 'bundle',
          'previous_version': '1.0.0',
          'upgrading': false,
          'on_probation': true,
          'last_rollback': {
            'from': '3.0.0',
            'to': '2.0.0',
            'reason': 'crashed (exit 3)',
            'automatic': true,
            'time': '2027-01-01T00:00:00Z',
          },
          'manifest': <String, Object?>{},
        },
        const {},
      );
      final t = await api.tool('t');
      expect(
        (t.summary.source, t.previousVersion, t.onProbation, t.upgrading),
        (ToolSource.bundle, '1.0.0', true, false),
      );
      expect(
        (t.lastRollback?.from, t.lastRollback?.automatic, t.lastRollback?.reason),
        ('3.0.0', true, 'crashed (exit 3)'),
      );
      hub.routes['GET /api/v1/hub'] = (200, {'version': '0.1.0', 'max_bundle_bytes': 1000}, const {});
      expect((await api.hub()).maxBundleBytes, 1000);
      // Older hubs: no source means a folder.
      expect(ToolSummary.tryParse({'id': 'x', 'state': 'running'})?.source, ToolSource.folder);
    });

    test('says so when the hub is not there', () async {
      await hub.server.close(force: true);
      await expectLater(api.hub(), throwsA(isA<ApiError>().having((e) => e.kind, 'kind', ApiErrorKind.unreachable)));
    });
  });
}
