// The control API over dart:io: the session cookie, the pinned certificate,
// and problem+json errors turned into ApiError.

import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'tls.dart';
import 'types.dart';

enum ApiErrorKind { http, unreachable, certificate, badResponse }

class ApiError implements Exception {
  const ApiError({
    required this.kind,
    required this.title,
    this.status = 0,
    this.detail,
    this.issues = const [],
    this.fingerprint,
  });

  final ApiErrorKind kind;
  final int status;
  final String title;
  final String? detail;
  final List<SchemaIssue> issues; // from a 422
  final String? fingerprint; // for certificate errors: what the hub presented

  bool get unauthorized => status == 401;
  bool get stale => status == 412;
  bool get conflict => status == 409;

  String get message => detail == null || detail!.isEmpty ? title : '$title: $detail';

  @override
  String toString() => 'ApiError($status, $message)';
}

// Where a hub is: "host", "host:port", or a full http(s) URL.
class HubEndpoint {
  const HubEndpoint(this.uri);

  final Uri uri;

  static const defaultPort = 5800;

  bool get secure => uri.scheme == 'https';
  String get host => uri.host;
  int get port => uri.hasPort ? uri.port : defaultPort;
  String get label => '$host:$port';

  static HubEndpoint parse(String text) {
    var t = text.trim();
    if (t.isEmpty) {
      throw const FormatException('enter the hub address');
    }
    if (!t.contains('://')) {
      t = 'https://$t';
    }
    final uri = Uri.parse(t);
    if ((uri.scheme != 'https' && uri.scheme != 'http') || uri.host.isEmpty) {
      throw FormatException('not a hub address: $text');
    }
    return HubEndpoint(Uri(scheme: uri.scheme, host: uri.host, port: uri.hasPort ? uri.port : defaultPort));
  }

  Uri api(String path, [Map<String, String>? query]) =>
      uri.replace(path: path, queryParameters: query == null || query.isEmpty ? null : query);

  Uri get events => uri.replace(scheme: secure ? 'wss' : 'ws', path: '/api/v1/ws');

  @override
  bool operator ==(Object other) => other is HubEndpoint && other.uri == uri;

  @override
  int get hashCode => uri.hashCode;

  @override
  String toString() => uri.toString();
}

enum Lifecycle { start, stop, restart, enable, disable }

class ApiClient {
  ApiClient(this.endpoint, {String? pin}) : tls = PinnedTls(pin) {
    _http = endpoint.secure ? tls.httpClient() : (HttpClient()..connectionTimeout = const Duration(seconds: 5));
  }

  final HubEndpoint endpoint;
  final PinnedTls tls;
  late final HttpClient _http;
  String? _session; // gf_session cookie value

  // The client the event stream and anything else talking to this hub uses.
  HttpClient get httpClient => _http;

  void close() => _http.close(force: true);

  Future<Object?> _request(
    String method,
    String path, {
    Object? body,
    List<int>? bytes, // sent as application/octet-stream instead of a JSON body
    Map<String, String>? query,
    Map<String, String> headers = const {},
    Duration timeout = const Duration(seconds: 15),
  }) async {
    final HttpClientResponse response;
    final String text;
    try {
      final request = await _http.openUrl(method, endpoint.api(path, query));
      request.headers.set(HttpHeaders.acceptHeader, 'application/json');
      headers.forEach(request.headers.set);
      if (_session != null) {
        request.headers.set(HttpHeaders.cookieHeader, 'gf_session=$_session');
      }
      if (body != null) {
        final json = utf8.encode(jsonEncode(body));
        request.headers.contentType = ContentType.json;
        request.contentLength = json.length;
        request.add(json);
      } else if (bytes != null) {
        request.headers.contentType = ContentType('application', 'octet-stream');
        request.contentLength = bytes.length;
        request.add(bytes);
      }
      response = await request.close().timeout(timeout);
      text = await utf8.decodeStream(response).timeout(timeout);
    } on HandshakeException catch (e) {
      final seen = tls.lastRejected;
      throw ApiError(
        kind: ApiErrorKind.certificate,
        title: tls.pin == null ? "The hub's certificate isn't trusted yet" : "The hub's certificate changed",
        detail: seen == null ? e.message : 'it now presents $seen',
        fingerprint: seen,
      );
    } on TimeoutException {
      throw ApiError(
        kind: ApiErrorKind.unreachable,
        title: 'Hub unreachable',
        detail: 'no answer in ${timeout.inSeconds} s',
      );
    } on IOException catch (e) {
      throw ApiError(kind: ApiErrorKind.unreachable, title: 'Hub unreachable', detail: e.toString());
    }

    for (final cookie in response.cookies) {
      if (cookie.name == 'gf_session') {
        _session = cookie.value.isEmpty || cookie.maxAge == 0 ? null : cookie.value;
      }
    }
    Object? parsed;
    if (text.isNotEmpty) {
      try {
        parsed = jsonDecode(text);
      } on FormatException {
        parsed = null;
      }
    }
    if (response.statusCode >= 400) {
      final p = asJson(parsed);
      throw ApiError(
        kind: ApiErrorKind.http,
        status: response.statusCode,
        title: asString(p['title']) ?? response.reasonPhrase,
        detail: asString(p['detail']),
        issues: [
          for (final e in asList(p['errors']))
            SchemaIssue(asString(asJson(e)['path']) ?? '', asString(asJson(e)['message']) ?? ''),
        ],
      );
    }
    return parsed;
  }

  static String _id(String id) => Uri.encodeComponent(id);

  bool get hasSession => _session != null;

  Future<HubInfo> hub() async => HubInfo.parse(await _request('GET', '/api/v1/hub'));
  Future<SessionInfo> session() async => SessionInfo.parse(await _request('GET', '/api/v1/session'));

  Future<void> login(String password) => _request('POST', '/api/v1/session', body: {'password': password});

  Future<void> logout() async {
    try {
      await _request('DELETE', '/api/v1/session');
    } finally {
      _session = null;
    }
  }

  Future<List<ToolSummary>> tools() async => [
    for (final t in asList(await _request('GET', '/api/v1/tools'))) ?ToolSummary.tryParse(t),
  ];

  Future<ToolDetail> tool(String id) async => ToolDetail.parse(await _request('GET', '/api/v1/tools/${_id(id)}'));

  Future<void> lifecycle(String id, Lifecycle action) => _request('POST', '/api/v1/tools/${_id(id)}/${action.name}');

  // Installs or upgrades a tool from a .gftool bundle. The hub answers once
  // it's checked and in place; the tool's state follows in tool.state events.
  Future<InstallResult> install(List<int> bundle) async => InstallResult.parse(
    await _request('POST', '/api/v1/tools', bytes: bundle, timeout: const Duration(seconds: 120)),
  );

  Future<void> rollback(String id) => _request('POST', '/api/v1/tools/${_id(id)}/rollback');

  // True when a tools-dir copy takes over, false when the tool goes away.
  Future<bool> remove(String id) async => await _request('DELETE', '/api/v1/tools/${_id(id)}') != null;

  Future<VersionedConfig> config(String id) async =>
      VersionedConfig.parse(await _request('GET', '/api/v1/tools/${_id(id)}/config'));

  Future<Json> configSchema(String id) async => asJson(await _request('GET', '/api/v1/tools/${_id(id)}/config/schema'));

  // `basedOn` is the version the edit started from: a newer one on the hub gives 412.
  Future<VersionedConfig> putConfig(String id, Json config, {int? basedOn}) async => VersionedConfig.parse(
    await _request(
      'PUT',
      '/api/v1/tools/${_id(id)}/config',
      body: config,
      headers: basedOn == null ? const {} : {'If-Match': '"$basedOn"'},
    ),
  );

  Future<ActionResult> callAction(String id, String action, [Json params = const {}]) async =>
      ActionResult.parse(await _request('POST', '/api/v1/tools/${_id(id)}/actions/${_id(action)}', body: params));

  Future<List<LogLine>> logs(String id, {int limit = 500, LogLevel? level}) async => [
    for (final l in asList(
      await _request('GET', '/api/v1/tools/${_id(id)}/logs', query: {'limit': '$limit', 'level': ?level?.name}),
    ))
      LogLine.parse(l),
  ];

  Future<Json> field() async => asJson(await _request('GET', '/api/v1/field'));
  Future<Json> fieldSchema() async => asJson(await _request('GET', '/api/v1/field/schema'));
  Future<Json> putField(Json field) async => asJson(await _request('PUT', '/api/v1/field', body: field));

  Future<RecordingStatus> recording() async => RecordingStatus.parse(await _request('GET', '/api/v1/recording'));
  Future<RecordingStatus> startRecording() async =>
      RecordingStatus.parse(await _request('POST', '/api/v1/recording/start'));
  Future<RecordingStatus> stopRecording() async =>
      RecordingStatus.parse(await _request('POST', '/api/v1/recording/stop'));
}
