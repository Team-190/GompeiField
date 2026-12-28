import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/nt/msgpack.dart';
import 'package:gompeifield_dashboard/src/nt/nt4_client.dart';
import 'package:gompeifield_dashboard/src/nt/poses.dart';

class FakeNtSocket implements NtSocket {
  final incoming = StreamController<Object?>();
  final sent = <List<Object?>>[];
  bool closed = false;
  bool broken = false;

  @override
  Stream<Object?> get messages => incoming.stream;

  @override
  void send(String text) {
    if (broken) throw StateError('closed');
    sent.add(jsonDecode(text) as List<Object?>);
  }

  @override
  Future<void> close() async {
    closed = true;
    await incoming.close();
  }

  List<String> get methods => [
    for (final batch in sent)
      for (final m in batch) (m as Map)['method'] as String,
  ];
}

Future<void> settle() => Future<void>.delayed(const Duration(milliseconds: 20));

void main() {
  group('msgpack', () {
    test('decodes the types NT4 uses', () {
      final bytes = Uint8List.fromList([
        0x94, 0x05, 0xcd, 0x01, 0x00, 0x02, 0xd0, 0xfb, // [5, 256, 2, -5]
        0xc3, 0xc0, 0xa2, 0x68, 0x69, // true, nil, "hi"
        0xcb, 0x3f, 0xf8, 0, 0, 0, 0, 0, 0, // 1.5
        0xc4, 0x02, 0xaa, 0xbb, // bin
        0x81, 0xa1, 0x6b, 0xff, // {"k": -1}
      ]);
      expect(decodeAll(bytes), [
        [5, 256, 2, -5],
        true,
        null,
        'hi',
        1.5,
        Uint8List.fromList([0xaa, 0xbb]),
        {'k': -1},
      ]);
    });

    test('round-trips what it encodes', () {
      final value = [
        -1,
        1 << 40,
        3.25,
        'topic/é',
        Uint8List.fromList([1, 2, 3]),
        {'a': null, 'b': false},
        <Object?>[],
      ];
      expect(decodeAll(encode(value)).single, value);
    });

    test('decodes every width', () {
      final wide = <List<int>, Object?>{
        [0xc4, 1, 9]: Uint8List.fromList([9]),
        [0xc5, 0, 1, 9]: Uint8List.fromList([9]),
        [0xca, 0x3f, 0xc0, 0, 0]: 1.5,
        [0xcc, 200]: 200,
        [0xce, 0, 1, 0, 0]: 65536,
        [0xcf, 0, 0, 0, 1, 0, 0, 0, 0]: 1 << 32,
        [0xd1, 0xff, 0xfe]: -2,
        [0xd2, 0xff, 0xff, 0xff, 0xfd]: -3,
        [0xd9, 1, 0x68]: 'h',
        [0xda, 0, 1, 0x68]: 'h',
        [0xdc, 0, 1, 5]: [5],
        [0xde, 0, 1, 5, 6]: {5: 6},
      };
      wide.forEach((bytes, value) => expect(decodeAll(Uint8List.fromList(bytes)), [value]));
      expect(() => encode(Object()), throwsArgumentError);
    });

    test('refuses truncated input', () {
      expect(() => decodeAll(Uint8List.fromList([0xcd, 0x01])), throwsFormatException);
      expect(() => decodeAll(Uint8List.fromList([0xc1])), throwsFormatException);
    });
  });

  group('poses', () {
    test('Pose2d and arrays of them', () {
      const a = FieldPose(1, 2, 0.5);
      const b = FieldPose(-3, 4.25, -1);
      expect(decodePoses('struct:Pose2d', encodePose2d([a])), [a]);
      expect(decodePoses('struct:Pose2d[]', encodePose2d([a, b])), [a, b]);
      expect(decodePoses('struct:Pose2d[]', Uint8List(0)), isEmpty);
    });

    test('compare and print', () {
      final x = double.parse('1.5');
      expect(FieldPose(x, 2, 0).hashCode, const FieldPose(1.5, 2, 0).hashCode);
      expect('${FieldPose(x, 2, 0)}', 'FieldPose(1.500, 2.000, 0.000)');
    });

    test('Pose3d draws as its yaw', () {
      final data = ByteData(56);
      final yaw = 0.75;
      final values = [1.0, 2.0, 3.0, math.cos(yaw / 2), 0.0, 0.0, math.sin(yaw / 2)];
      for (var i = 0; i < 7; i++) {
        data.setFloat64(i * 8, values[i], Endian.little);
      }
      final pose = decodePoses('struct:Pose3d', data.buffer.asUint8List()).single;
      expect((pose.x, pose.y), (1.0, 2.0));
      expect(pose.heading, closeTo(yaw, 1e-12));
    });

    test('anything else draws nothing', () {
      expect(decodePoses('struct:Pose2d', Uint8List(23)), isEmpty);
      expect(decodePoses('struct:Pose2d', encodePose2d(const [FieldPose(0, 0, 0), FieldPose(0, 0, 0)])), isEmpty);
      expect(decodePoses('struct:Pose2d', 'not bytes'), isEmpty);
      expect(isPoseType('struct:Pose3d[]'), isTrue);
      expect(isPoseType('double'), isFalse);
    });
  });

  group('NtClient', () {
    late List<FakeNtSocket> sockets;
    late NtClient client;
    var now = DateTime(2027, 1, 1);

    setUp(() {
      sockets = [];
      now = DateTime(2027, 1, 1);
      client = NtClient(Uri.parse('ws://127.0.0.1:5810/nt/test'), connect: (_) async => sockets.last, clock: () => now);
    });

    tearDown(() => client.dispose());

    test('subscribes, follows announcements, and records values', () async {
      sockets.add(FakeNtSocket());
      client.start();
      await settle();
      expect(client.status.value, NtStatus.connected);

      final counter = client.acquire('/GompeiField/hellofield/counter', keep: const Duration(seconds: 2));
      expect(sockets.last.methods, ['subscribe']);
      sockets.last.incoming.add(
        jsonEncode([
          {
            'method': 'announce',
            'params': {
              'name': '/GompeiField/hellofield/counter',
              'id': 7,
              'type': 'int',
              'properties': <String, Object?>{},
            },
          },
          {
            'method': 'announce',
            'params': {'name': '/somebody/else', 'id': 8, 'type': 'int'},
          },
        ]),
      );
      await settle();
      expect(counter.type, 'int');

      var notified = 0;
      counter.addListener(() => notified++);
      for (var i = 0; i < 4; i++) {
        sockets.last.incoming.add(
          Uint8List.fromList([
            ...encode([7, 1000 + i, 2, i]),
            ...encode([8, 1000, 2, 99]),
          ]),
        );
        await settle();
        now = now.add(const Duration(seconds: 1));
      }
      expect(counter.latest?.value, 3);
      expect(notified, 4);
      expect(counter.history.map((s) => s.$2), [1, 2, 3], reason: 'only the last 2 s are kept');

      client.release(counter);
      expect(sockets.last.methods, ['subscribe', 'unsubscribe']);
    });

    test('resubscribes after the connection drops', () async {
      sockets.add(FakeNtSocket());
      client
        ..start()
        ..start(); // already started
      await settle();
      final topic = client.acquire('/a');
      expect(client.acquire('/a'), same(topic), reason: 'shared');
      final first = sockets.last;
      sockets.add(FakeNtSocket());
      await first.incoming.close();
      await Future<void>.delayed(const Duration(milliseconds: 700));
      expect(client.status.value, NtStatus.connected);
      expect(sockets.last.methods, ['subscribe']);
      client.release(topic);
      expect(sockets.last.methods, ['subscribe'], reason: 'still held once');
      client.release(topic);
      expect(sockets.last.methods, ['subscribe', 'unsubscribe']);
    });

    test('a socket that fails to send is left to the read side', () async {
      sockets.add(FakeNtSocket()..broken = true);
      client.start();
      await settle();
      client.release(client.acquire('/a'));
      expect(client.status.value, NtStatus.connected);
    });
  });
}
