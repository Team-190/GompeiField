// Shapes from api/openapi.yaml (the source of truth). Only what the
// dashboard reads is typed; the rest stays as JSON.

typedef Json = Map<String, Object?>;

Json asJson(Object? value) => value is Map ? value.cast<String, Object?>() : <String, Object?>{};
List<Object?> asList(Object? value) => value is List ? value.cast<Object?>() : const [];
String? asString(Object? value) => value is String ? value : null;
int? asInt(Object? value) =>
    value is int ? value : (value is double && value == value.roundToDouble() ? value.toInt() : null);
bool asBool(Object? value) => value == true;

enum ToolState {
  stopped,
  starting,
  registering,
  running,
  degraded,
  stopping,
  crashed,
  configError('config-error'),
  disabled,
  unknown;

  const ToolState([this._wire]);
  final String? _wire;
  String get wire => _wire ?? name;

  static ToolState parse(String? text) =>
      values.firstWhere((s) => s.wire == text && s != unknown, orElse: () => unknown);

  bool get active => this == starting || this == registering || this == running || this == degraded;
}

// Where a tool comes from: an installed .gftool bundle, or a folder in one of
// the hub's tools dirs.
enum ToolSource {
  bundle,
  folder;

  static ToolSource parse(String? text) => text == 'bundle' ? bundle : folder;
}

class ToolSummary {
  const ToolSummary({
    required this.id,
    required this.name,
    required this.version,
    required this.state,
    this.reason,
    this.restartsInWindow = 0,
    this.source = ToolSource.folder,
  });

  final String id;
  final String name;
  final String version;
  final ToolState state;
  final String? reason;
  final int restartsInWindow;
  final ToolSource source;

  static ToolSummary? tryParse(Object? value) {
    final j = asJson(value);
    final id = asString(j['id']);
    if (id == null || j['state'] is! String) {
      return null;
    }
    return ToolSummary(
      id: id,
      name: asString(j['name']) ?? id,
      version: asString(j['version']) ?? '',
      state: ToolState.parse(asString(j['state'])),
      reason: asString(j['reason']),
      restartsInWindow: asInt(j['restarts_in_window']) ?? 0,
      source: ToolSource.parse(asString(j['source'])),
    );
  }
}

// ToolDetail.last_rollback.
class Rollback {
  const Rollback({required this.from, required this.to, required this.reason, required this.automatic, this.time});
  final String from;
  final String to;
  final String reason;
  final bool automatic;
  final DateTime? time;

  static Rollback? tryParse(Object? value) {
    final j = asJson(value);
    final (from, to) = (asString(j['from']), asString(j['to']));
    if (from == null || to == null) return null;
    return Rollback(
      from: from,
      to: to,
      reason: asString(j['reason']) ?? '',
      automatic: asBool(j['automatic']),
      time: DateTime.tryParse(asString(j['time']) ?? ''),
    );
  }
}

// POST /api/v1/tools.
class InstallResult {
  const InstallResult({required this.id, required this.version, this.replaces});
  final String id;
  final String version;
  final String? replaces; // the version it replaces; null for a new tool

  static InstallResult parse(Object? value) {
    final j = asJson(value);
    return InstallResult(
      id: asString(asJson(j['tool'])['id']) ?? '',
      version: asString(j['version']) ?? '',
      replaces: asString(j['replaces']),
    );
  }
}

class ManifestAction {
  const ManifestAction({required this.id, required this.label, this.confirm = false, this.params = const {}});
  final String id;
  final String label;
  final bool confirm;
  final Json params; // JSON Schema for the parameters

  bool get hasParams => asJson(params['properties']).isNotEmpty;
}

enum WidgetKind { value, boolean, graph, field, action }

// One widget of a declarative panel (decision D4; schemas/manifest.schema.json).
class PanelWidget {
  const PanelWidget({
    required this.kind,
    this.label,
    this.topic,
    this.action,
    this.unit,
    this.windowS = 30,
    this.width = 1,
  });

  final WidgetKind kind;
  final String? label;
  final String? topic; // as written in the manifest
  final String? action;
  final String? unit;
  final double windowS;
  final int width;

  static PanelWidget? tryParse(Object? value) {
    final j = asJson(value);
    final kind = WidgetKind.values.where((k) => k.name == j['kind']).firstOrNull;
    if (kind == null) {
      return null;
    }
    final window = j['window_s'];
    return PanelWidget(
      kind: kind,
      label: asString(j['label']),
      topic: asString(j['topic']),
      action: asString(j['action']),
      unit: asString(j['unit']),
      windowS: window is num ? window.toDouble() : 30,
      width: (asInt(j['width']) ?? 1).clamp(1, 4),
    );
  }
}

class Panel {
  const Panel({required this.id, required this.label, required this.widgets});
  final String id;
  final String label;
  final List<PanelWidget> widgets;
}

class NtTopicDecl {
  const NtTopicDecl(this.topic, this.type);
  final String topic;
  final String type;
}

class ToolDetail {
  const ToolDetail({
    required this.summary,
    required this.manifest,
    required this.pid,
    required this.actions,
    required this.panels,
    required this.publishes,
    this.description,
    this.previousVersion,
    this.lastRollback,
    this.upgrading = false,
    this.onProbation = false,
  });

  final ToolSummary summary;
  final Json manifest;
  final int? pid;
  final List<ManifestAction> actions;
  final List<Panel> panels;
  final List<NtTopicDecl> publishes;
  final String? description;
  final String? previousVersion; // what a rollback goes back to (bundles)
  final Rollback? lastRollback;
  final bool upgrading; // an install, rollback or removal is under way
  final bool onProbation; // just upgraded: rolled back if it fails soon

  String get id => summary.id;

  // The absolute NT4 name of a topic as the manifest writes it.
  String resolveTopic(String topic) => topic.startsWith('/') ? topic : '/GompeiField/$id/$topic';

  String? typeOf(String topic) {
    final full = resolveTopic(topic);
    return publishes.where((p) => resolveTopic(p.topic) == full).firstOrNull?.type;
  }

  ManifestAction? action(String id) => actions.where((a) => a.id == id).firstOrNull;

  static ToolDetail parse(Object? value) {
    final j = asJson(value);
    final summary = ToolSummary.tryParse(j);
    if (summary == null) {
      throw const FormatException('not a ToolDetail');
    }
    final manifest = asJson(j['manifest']);
    final actions = [
      for (final a in asList(manifest['actions']))
        if (asString(asJson(a)['id']) case final id?)
          ManifestAction(
            id: id,
            label: asString(asJson(a)['label']) ?? id,
            confirm: asBool(asJson(a)['confirm']),
            params: asJson(asJson(a)['params']),
          ),
    ];
    final panels = [
      for (final p in asList(asJson(manifest['ui'])['panels']))
        if (asString(asJson(p)['id']) case final id?)
          Panel(
            id: id,
            label: asString(asJson(p)['label']) ?? id,
            widgets: [for (final w in asList(asJson(p)['widgets'])) ?PanelWidget.tryParse(w)],
          ),
    ];
    final publishes = [
      for (final t in asList(asJson(manifest['nt'])['publishes']))
        if ((asString(asJson(t)['topic']), asString(asJson(t)['type'])) case (final topic?, final type?))
          NtTopicDecl(topic, type),
    ];
    return ToolDetail(
      summary: summary,
      manifest: manifest,
      pid: asInt(j['pid']),
      actions: actions,
      panels: panels,
      publishes: publishes,
      description: asString(asJson(manifest['tool'])['description']),
      previousVersion: asString(j['previous_version']),
      lastRollback: Rollback.tryParse(j['last_rollback']),
      upgrading: asBool(j['upgrading']),
      onProbation: asBool(j['on_probation']),
    );
  }
}

class VersionedConfig {
  const VersionedConfig(this.version, this.config);
  final int version;
  final Json config;

  static VersionedConfig parse(Object? value) {
    final j = asJson(value);
    return VersionedConfig(asInt(j['version']) ?? 0, asJson(j['config']));
  }
}

class ActionResult {
  const ActionResult({required this.ok, this.message, this.data = const {}});
  final bool ok;
  final String? message;
  final Json data;

  static ActionResult parse(Object? value) {
    final j = asJson(value);
    return ActionResult(ok: asBool(j['ok']), message: asString(j['message']), data: asJson(j['data']));
  }
}

enum LogLevel {
  debug,
  info,
  warn,
  error;

  static LogLevel parse(String? text) => values.where((l) => l.name == text).firstOrNull ?? info;
}

class LogLine {
  const LogLine({required this.time, required this.level, required this.message, this.fields = const {}, this.stream});
  final DateTime? time;
  final LogLevel level;
  final String message;
  final Json fields;
  final String? stream;

  static LogLine parse(Object? value) {
    final j = asJson(value);
    return LogLine(
      time: DateTime.tryParse(asString(j['time']) ?? ''),
      level: LogLevel.parse(asString(j['level'])),
      message: asString(j['message']) ?? '',
      fields: asJson(j['fields']),
      stream: asString(j['stream']),
    );
  }
}

class HubInfo {
  const HubInfo({
    required this.version,
    required this.ntPort,
    required this.fieldVersion,
    required this.tlsEnabled,
    this.fingerprint,
    this.timeSyncSource,
    this.maxBundleBytes,
  });

  final String version;
  final int ntPort;
  final int fieldVersion;
  final bool tlsEnabled;
  final String? fingerprint;
  final String? timeSyncSource;
  final int? maxBundleBytes; // largest .gftool the hub takes

  HubInfo withFieldVersion(int v) => HubInfo(
    version: version,
    ntPort: ntPort,
    fieldVersion: v,
    tlsEnabled: tlsEnabled,
    fingerprint: fingerprint,
    timeSyncSource: timeSyncSource,
    maxBundleBytes: maxBundleBytes,
  );

  static HubInfo parse(Object? value) {
    final j = asJson(value);
    final tls = asJson(j['tls']);
    return HubInfo(
      version: asString(j['version']) ?? '?',
      ntPort: asInt(j['nt4_port']) ?? 5810,
      fieldVersion: asInt(j['field_version']) ?? 0,
      tlsEnabled: asBool(tls['enabled']),
      fingerprint: asString(tls['fingerprint_sha256']),
      timeSyncSource: asString(asJson(j['time_sync'])['source']),
      maxBundleBytes: asInt(j['max_bundle_bytes']),
    );
  }
}

class SessionInfo {
  const SessionInfo({required this.authenticated, required this.passwordSet});
  final bool authenticated;
  final bool passwordSet;

  static const none = SessionInfo(authenticated: false, passwordSet: false);

  static SessionInfo parse(Object? value) {
    final j = asJson(value);
    return SessionInfo(authenticated: asBool(j['authenticated']), passwordSet: asBool(j['password_set']));
  }
}

class RecordingStatus {
  const RecordingStatus(this.active, this.file);
  final bool active;
  final String? file;

  static RecordingStatus parse(Object? value) {
    final j = asJson(value);
    return RecordingStatus(asBool(j['active']), asString(j['file']));
  }
}

class SchemaIssue {
  const SchemaIssue(this.path, this.message);
  final String path; // JSON Pointer; '' is the root
  final String message;
}

enum HubEventName {
  toolState('tool.state'),
  toolLog('tool.log'),
  toolRemoved('tool.removed'),
  configChanged('config.changed'),
  fieldChanged('field.changed'),
  hubStatus('hub.status');

  const HubEventName(this.wire);
  final String wire;
}

class HubEvent {
  const HubEvent(this.name, this.toolId, this.data);
  final HubEventName name;
  final String? toolId;
  final Object? data;

  static HubEvent? tryParse(Object? value) {
    final j = asJson(value);
    if (j['type'] != 'event') {
      return null;
    }
    final name = HubEventName.values.where((n) => n.wire == j['event']).firstOrNull;
    return name == null ? null : HubEvent(name, asString(j['tool_id']), j['data']);
  }
}
