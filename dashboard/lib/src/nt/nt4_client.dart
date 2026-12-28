// A small NT4 client: subscribe-only, for the topics panels show.
// Protocol: https://github.com/wpilibsuite/allwpilib/blob/main/ntcore/doc/networktables4.adoc
// Text frames carry JSON control messages (subscribe, announce); binary
// frames carry msgpack [topic id, timestamp us, type id, value] values.

import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'msgpack.dart';

const ntSubprotocols = ['v4.1.networktables.first.wpi.edu', 'networktables.first.wpi.edu'];

abstract interface class NtSocket {
  Stream<Object?> get messages; // String (JSON) or List<int> (msgpack)
  void send(String text);
  Future<void> close();
}

typedef NtSocketFactory = Future<NtSocket> Function(Uri url);

class _IoNtSocket implements NtSocket {
  _IoNtSocket(this._ws);
  final WebSocket _ws;

  @override
  Stream<Object?> get messages => _ws;

  @override
  void send(String text) => _ws.add(text);

  @override
  Future<void> close() => _ws.close();
}

Future<NtSocket> ioNtSocket(Uri url) async {
  // Closed through the NtSocket.
  // ignore: close_sinks
  final ws = await WebSocket.connect(url.toString(), protocols: ntSubprotocols).timeout(const Duration(seconds: 10));
  ws.pingInterval = const Duration(seconds: 2);
  return _IoNtSocket(ws);
}

class NtSample {
  const NtSample(this.value, this.received);
  final Object? value;
  final DateTime received;
}

// One topic's latest value and recent numeric history.
class NtTopic extends ChangeNotifier {
  NtTopic(this.name);

  final String name;
  String? type; // from the server's announcement
  NtSample? latest;
  final List<(DateTime, double)> history = [];
  // History kept: the longest any holder asked for (graphs ask for their window).
  Duration keep = Duration.zero;
  int _refs = 0;
  int? _subuid;

  void _set(Object? value, DateTime now) {
    latest = NtSample(value, now);
    if (value is num) {
      history.add((now, value.toDouble()));
      final cutoff = now.subtract(keep);
      final drop = history.indexWhere((s) => !s.$1.isBefore(cutoff));
      if (drop > 0) {
        history.removeRange(0, drop);
      }
      if (history.length > 20000) {
        history.removeRange(0, history.length - 20000);
      }
    }
    notifyListeners();
  }
}

enum NtStatus { connecting, connected, disconnected }

class NtClient {
  NtClient(this.url, {this.connect = ioNtSocket, DateTime Function()? clock}) : _clock = clock ?? DateTime.now;

  // ws://<hub host>:<nt4 port>/nt/<client name>
  static Uri urlFor(String host, int port) =>
      Uri(scheme: 'ws', host: host, port: port, path: '/nt/gompeifield-dashboard-${math.Random().nextInt(1 << 30)}');

  final Uri url;
  final NtSocketFactory connect;
  final DateTime Function() _clock;

  final status = ValueNotifier(NtStatus.disconnected);
  final Map<String, NtTopic> _topics = {};
  final Map<int, NtTopic> _byId = {};
  NtSocket? _socket;
  StreamSubscription<Object?>? _sub;
  Timer? _retry;
  bool _running = false;
  int _nextSubuid = 1;
  int _generation = 0;
  Duration _delay = const Duration(milliseconds: 500);

  void start() {
    if (_running) return;
    _running = true;
    unawaited(_open());
  }

  Future<void> dispose() async {
    _running = false;
    _generation++;
    _retry?.cancel();
    await _sub?.cancel();
    await _socket?.close();
    _socket = null;
    status.value = NtStatus.disconnected;
  }

  // The topic, subscribed while anyone holds it; call release() when done.
  NtTopic acquire(String name, {Duration? keep}) {
    final topic = _topics.putIfAbsent(name, () => NtTopic(name));
    topic._refs++;
    if (keep != null && keep > topic.keep) {
      topic.keep = keep;
    }
    if (topic._subuid == null) {
      topic._subuid = _nextSubuid++;
      _sendSubscribe(topic);
    }
    return topic;
  }

  void release(NtTopic topic) {
    if (--topic._refs > 0) return;
    final subuid = topic._subuid;
    topic._subuid = null;
    _topics.remove(topic.name);
    _byId.removeWhere((_, t) => identical(t, topic));
    if (subuid != null) {
      _send([
        {
          'method': 'unsubscribe',
          'params': {'subuid': subuid},
        },
      ]);
    }
  }

  void _sendSubscribe(NtTopic topic) => _send([
    {
      'method': 'subscribe',
      'params': {
        'topics': [topic.name],
        'subuid': topic._subuid,
        'options': <String, Object?>{},
      },
    },
  ]);

  void _send(List<Object?> messages) {
    try {
      _socket?.send(jsonEncode(messages));
    } on Object {
      // The read side notices the drop and reconnects.
    }
  }

  Future<void> _open() async {
    final generation = ++_generation;
    status.value = NtStatus.connecting;
    final NtSocket socket;
    try {
      socket = await connect(url);
    } on Object {
      if (generation == _generation) _scheduleRetry();
      return;
    }
    if (generation != _generation || !_running) {
      await socket.close();
      return;
    }
    _socket = socket;
    _delay = const Duration(milliseconds: 500);
    _byId.clear();
    status.value = NtStatus.connected;
    for (final topic in _topics.values) {
      _sendSubscribe(topic);
    }
    _sub = socket.messages.listen(
      _onMessage,
      onDone: () => _dropped(generation),
      onError: (Object _) => _dropped(generation),
      cancelOnError: true,
    );
  }

  void _dropped(int generation) {
    if (generation != _generation) return; // coverage:ignore-line the subscription is cancelled first
    _socket = null;
    _sub = null;
    _scheduleRetry();
  }

  void _scheduleRetry() {
    status.value = NtStatus.disconnected;
    if (!_running) return; // coverage:ignore-line stopping changes the generation first
    final wait = _delay;
    _delay = _delay * 2 > const Duration(seconds: 10) ? const Duration(seconds: 10) : _delay * 2;
    _retry = Timer(wait, () => unawaited(_open()));
  }

  void _onMessage(Object? message) {
    if (message is String) {
      final Object? decoded;
      try {
        decoded = jsonDecode(message);
      } on FormatException {
        return;
      }
      if (decoded is! List) return;
      for (final m in decoded) {
        if (m is! Map) continue;
        final params = m['params'];
        if (params is! Map) continue;
        switch (m['method']) {
          case 'announce':
            final name = params['name'];
            final id = params['id'];
            final topic = name is String ? _topics[name] : null;
            if (topic != null && id is int) {
              topic.type = params['type'] is String ? params['type'] as String : null;
              _byId[id] = topic;
            }
          case 'unannounce':
            final id = params['id'];
            if (id is int) _byId.remove(id);
        }
      }
    } else if (message is List<int>) {
      final List<Object?> values;
      try {
        values = decodeAll(message is Uint8List ? message : Uint8List.fromList(message));
      } on FormatException {
        return;
      }
      final now = _clock();
      for (final v in values) {
        if (v is List && v.length == 4 && v[0] is int) {
          _byId[v[0] as int]?._set(v[3], now);
        }
      }
    }
  }
}
