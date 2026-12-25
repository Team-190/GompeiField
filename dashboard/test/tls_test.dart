import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/tls.dart';

// A real HTTPS server with a throwaway self-signed certificate (made with the
// openssl CLI, which CI and the dev shell have).
Future<(HttpServer, String)?> selfSignedServer(Directory dir) async {
  final key = '${dir.path}/key.pem';
  final cert = '${dir.path}/cert.pem';
  final made = await Process.run('openssl', [
    'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', //
    '-keyout', key, '-out', cert, '-days', '1', '-subj', '/CN=gompeifield-test',
  ]);
  if (made.exitCode != 0) return null;
  final fp = await Process.run('openssl', ['x509', '-in', cert, '-noout', '-fingerprint', '-sha256']);
  final expected = (fp.stdout as String).trim().split('=').last;
  final context = SecurityContext()
    ..useCertificateChain(cert)
    ..usePrivateKey(key);
  final server = await HttpServer.bindSecure(InternetAddress.loopbackIPv4, 0, context);
  server.listen((req) {
    req.response
      ..headers.contentType = ContentType.json
      ..write(
        jsonEncode({
          'version': '0.1.0',
          'nt4_port': 5810,
          'tls': {'enabled': true},
        }),
      );
    req.response.close();
  });
  return (server, expected);
}

void main() {
  test('fingerprints read like the hub prints them', () {
    // SHA-256("abc")
    expect(
      fingerprintOf(utf8.encode('abc')),
      'BA:78:16:BF:8F:01:CF:EA:41:41:40:DE:5D:AE:22:23:B0:03:61:A3:96:17:7A:9C:B4:10:FF:61:F2:00:15:AD',
    );
    expect(normalizeFingerprint('ba7816bf 8f01'), 'BA:78:16:BF:8F:01');
    expect(isFingerprint(fingerprintOf([1])), isTrue);
    expect(isFingerprint('AB:CD'), isFalse);
  });

  group('against a self-signed server', () {
    late Directory dir;
    HttpServer? server;
    String? expected;

    setUpAll(() async {
      dir = await Directory.systemTemp.createTemp('gf-tls');
      final made = await selfSignedServer(dir);
      server = made?.$1;
      expected = made?.$2;
    });

    tearDownAll(() async {
      await server?.close(force: true);
      await dir.delete(recursive: true);
    });

    HubEndpoint endpoint() => HubEndpoint.parse('https://127.0.0.1:${server!.port}');

    test('reads the fingerprint without trusting it', () async {
      if (server == null) return markTestSkipped('no openssl');
      expect(await fetchFingerprint('127.0.0.1', server!.port), expected);
    });

    test('talks only to the pinned certificate', () async {
      if (server == null) return markTestSkipped('no openssl');
      final pinned = ApiClient(endpoint(), pin: expected);
      expect((await pinned.hub()).version, '0.1.0');
      pinned.close();

      for (final pin in [null, List.filled(32, 'AB').join(':')]) {
        final client = ApiClient(endpoint(), pin: pin);
        await expectLater(
          client.hub(),
          throwsA(
            isA<ApiError>()
                .having((e) => e.kind, 'kind', ApiErrorKind.certificate)
                .having((e) => e.fingerprint, 'fingerprint', expected),
          ),
        );
        client.close();
      }
    });
  });
}
