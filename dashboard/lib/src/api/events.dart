// The hub's event stream (WebSocket /api/v1/ws, no token: events only),
// reconnecting with backoff when the hub restarts or the network drops.

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'types.dart';

enum StreamStatus { connecting, open, closed }

// A connected socket, as the stream needs it (a fake in tests).
abstract interface class EventSocket {
  Stream<Object?> get messages; // text frames
  Future<void> close();
}

typedef EventSocketFactory = Future<EventSocket> Function(Uri url);

class _IoEventSocket implements EventSocket {
  _IoEventSocket(this._ws);
  final WebSocket _ws;

  @override
  Stream<Object?> get messages => _ws;

  @override
  Future<void> close() => _ws.close();
}

EventSocketFactory ioEventSockets(HttpClient client) => (url) async {
  // Closed through the EventSocket.
  // ignore: close_sinks
  final ws = await WebSocket.connect(url.toString(), customClient: client).timeout(const Duration(seconds: 10));
  ws.pingInterval = const Duration(seconds: 5);
  return _IoEventSocket(ws);
};

class EventStream {
  EventStream({
    required this.url,
    required this.connect,
    this.minDelay = const Duration(milliseconds: 500),
    this.maxDelay = const Duration(seconds: 10),
  }) : _delay = minDelay;

  final Uri url;
  final EventSocketFactory connect;
  final Duration minDelay;
  final Duration maxDelay;

  Duration _delay;
  bool _stopped = true;
  bool _everOpened = false;
  EventSocket? _socket;
  StreamSubscription<Object?>? _subscription;
  Timer? _timer;
  int _generation = 0;

  StreamStatus status = StreamStatus.closed;

  final _events = StreamController<HubEvent>.broadcast();
  // `true` when the stream opens again after a drop: events may have been
  // missed, so refetch.
  final _status = StreamController<(StreamStatus, bool)>.broadcast();

  Stream<HubEvent> get events => _events.stream;
  Stream<(StreamStatus, bool)> get statusChanges => _status.stream;

  void start() {
    if (!_stopped) {
      return;
    }
    _stopped = false;
    unawaited(_open());
  }

  Future<void> stop() async {
    _stopped = true;
    _generation++;
    _timer?.cancel();
    _timer = null;
    await _subscription?.cancel();
    _subscription = null;
    final socket = _socket;
    _socket = null;
    await socket?.close();
    _setStatus(StreamStatus.closed, false);
  }

  Future<void> dispose() async {
    await stop();
    await _events.close();
    await _status.close();
  }

  void _setStatus(StreamStatus s, bool reconnected) {
    status = s;
    if (!_status.isClosed) {
      _status.add((s, reconnected));
    }
  }

  Future<void> _open() async {
    final generation = ++_generation;
    _setStatus(StreamStatus.connecting, false);
    final EventSocket socket;
    try {
      socket = await connect(url);
    } on Object {
      if (generation == _generation) {
        _setStatus(StreamStatus.closed, false);
        _scheduleReconnect();
      }
      return;
    }
    if (generation != _generation || _stopped) {
      await socket.close();
      return;
    }
    _socket = socket;
    _delay = minDelay;
    final reconnected = _everOpened;
    _everOpened = true;
    _setStatus(StreamStatus.open, reconnected);
    _subscription = socket.messages.listen(
      (message) {
        if (message is! String) {
          return;
        }
        final Object? decoded;
        try {
          decoded = jsonDecode(message);
        } on FormatException {
          return;
        }
        final event = HubEvent.tryParse(decoded);
        if (event != null && !_events.isClosed) {
          _events.add(event);
        }
      },
      onDone: () => _dropped(generation),
      onError: (Object _) => _dropped(generation),
      cancelOnError: true,
    );
  }

  void _dropped(int generation) {
    if (generation != _generation) {
      // coverage:ignore-line the subscription is cancelled first
      return;
    }
    _socket = null;
    _subscription = null;
    _setStatus(StreamStatus.closed, false);
    _scheduleReconnect();
  }

  void _scheduleReconnect() {
    if (_stopped) {
      // coverage:ignore-line stopping changes the generation first
      return;
    }
    final wait = _delay;
    final doubled = _delay * 2;
    _delay = doubled > maxDelay ? maxDelay : doubled;
    _timer = Timer(wait, () {
      _timer = null;
      if (!_stopped) {
        unawaited(_open());
      }
    });
  }
}
