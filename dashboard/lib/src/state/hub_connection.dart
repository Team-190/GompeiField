// Everything the app knows about the hub it's connected to: hub info,
// session, tools, and the event stream's status. Views listen to it.

import 'dart:async';
import 'dart:collection';

import 'package:flutter/foundation.dart';

import '../api/client.dart';
import '../api/events.dart';
import '../api/types.dart';
import '../nt/nt4_client.dart';

class ToolLog {
  const ToolLog(this.toolId, this.line);
  final String toolId;
  final LogLine line;
}

class HubConnection extends ChangeNotifier {
  HubConnection({required this.api, required this.events, NtClient Function(HubInfo hub)? nt})
    : _makeNt = nt ?? ((hub) => NtClient(NtClient.urlFor(api.endpoint.host, hub.ntPort))) {
    _subs.add(events.events.listen(apply));
    _subs.add(
      events.statusChanges.listen((change) {
        final (status, reconnected) = change;
        connection = status;
        notifyListeners();
        if (reconnected) {
          unawaited(refresh()); // events may have been missed while disconnected
        }
      }),
    );
  }

  // The usual setup: the API client's pinned HTTPS client also carries the events.
  factory HubConnection.connect(ApiClient api) => HubConnection(
    api: api,
    events: EventStream(url: api.endpoint.events, connect: ioEventSockets(api.httpClient)),
  );

  final ApiClient api;
  final EventStream events;
  final NtClient Function(HubInfo hub) _makeNt;
  final List<StreamSubscription<Object?>> _subs = [];

  HubInfo? hub;
  SessionInfo session = SessionInfo.none;
  final SplayTreeMap<String, ToolSummary> tools = SplayTreeMap();
  StreamStatus connection = StreamStatus.closed;
  String? loadError;
  NtClient? nt;
  bool _disposed = false;

  // Bumped on every state or config event for a tool, so its page knows to refetch.
  final Map<String, int> toolRevision = {};
  final _logs = StreamController<ToolLog>.broadcast();
  final _field = StreamController<int>.broadcast();
  final _config = StreamController<(String, int)>.broadcast();

  Stream<ToolLog> get logs => _logs.stream;
  Stream<int> get fieldChanges => _field.stream; // new field config versions
  Stream<(String, int)> get configChanges => _config.stream; // (tool id, new version)

  bool get canWrite => session.authenticated;

  Future<void> start() async {
    events.start();
    await refresh();
  }

  @override
  void dispose() {
    _disposed = true;
    for (final s in _subs) {
      unawaited(s.cancel());
    }
    unawaited(events.dispose());
    unawaited(nt?.dispose());
    unawaited(_logs.close());
    unawaited(_field.close());
    unawaited(_config.close());
    api.close();
    super.dispose();
  }

  void _changed() {
    if (!_disposed) notifyListeners();
  }

  Future<void> refresh() async {
    try {
      final results = await Future.wait<Object>([api.hub(), api.session(), api.tools()]);
      hub = results[0] as HubInfo;
      session = results[1] as SessionInfo;
      tools
        ..clear()
        ..addEntries([for (final t in results[2] as List<ToolSummary>) MapEntry(t.id, t)]);
      loadError = null;
      if (nt == null && hub != null && !_disposed) {
        nt = _makeNt(hub!)..start();
      }
    } on ApiError catch (e) {
      loadError = e.message;
    }
    _changed();
  }

  Future<void> login(String password) async {
    await api.login(password);
    session = await api.session();
    _changed();
  }

  Future<void> logout() async {
    try {
      await api.logout();
    } finally {
      session = SessionInfo(authenticated: false, passwordSet: session.passwordSet);
      _changed();
    }
  }

  // A write came back 401: the session expired or the hub restarted.
  bool sessionLost(Object error) {
    if (error is ApiError && error.unauthorized && session.authenticated) {
      session = SessionInfo(authenticated: false, passwordSet: session.passwordSet);
      _changed();
      return true;
    }
    return false;
  }

  @visibleForTesting
  void apply(HubEvent event) {
    final id = event.toolId;
    switch (event.name) {
      case HubEventName.toolState:
        final summary = ToolSummary.tryParse(event.data);
        if (id == null || summary == null) return;
        tools[id] = summary;
        _bump(id);
      case HubEventName.toolRemoved:
        if (id == null) return;
        tools.remove(id);
        _bump(id);
      case HubEventName.toolLog:
        if (id != null && !_logs.isClosed) _logs.add(ToolLog(id, LogLine.parse(event.data)));
        return; // logs don't change the shared state
      case HubEventName.configChanged:
        if (id == null) return;
        _bump(id);
        final version = asInt(asJson(event.data)['version']);
        if (version != null && !_config.isClosed) _config.add((id, version));
      case HubEventName.fieldChanged:
        final version = asInt(asJson(event.data)['version']);
        if (version != null) {
          hub = hub?.withFieldVersion(version);
          if (!_field.isClosed) _field.add(version);
        }
      case HubEventName.hubStatus:
        return;
    }
    _changed();
  }

  void _bump(String id) => toolRevision[id] = (toolRevision[id] ?? 0) + 1;
}
