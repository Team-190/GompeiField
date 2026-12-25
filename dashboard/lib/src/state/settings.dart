// Hubs this laptop has connected to, with their pinned certificate
// fingerprints. Kept in the user's config folder:
//   Linux:   $XDG_CONFIG_HOME/gompeifield/dashboard.json (~/.config/...)
//   Windows: %APPDATA%\GompeiField\dashboard.json

import 'dart:convert';
import 'dart:io';

import '../api/types.dart';

class SavedHub {
  const SavedHub({required this.url, this.fingerprint, this.name, this.lastUsed});

  final String url; // HubEndpoint form
  final String? fingerprint; // pinned; null for an http:// hub
  final String? name;
  final DateTime? lastUsed;

  SavedHub copyWith({String? fingerprint, String? name, DateTime? lastUsed}) => SavedHub(
    url: url,
    fingerprint: fingerprint ?? this.fingerprint,
    name: name ?? this.name,
    lastUsed: lastUsed ?? this.lastUsed,
  );

  Json toJson() => {
    'url': url,
    'fingerprint': ?fingerprint,
    'name': ?name,
    'last_used': ?lastUsed?.toUtc().toIso8601String(),
  };

  static SavedHub? fromJson(Object? value) {
    final j = asJson(value);
    final url = asString(j['url']);
    if (url == null) return null;
    return SavedHub(
      url: url,
      fingerprint: asString(j['fingerprint']),
      name: asString(j['name']),
      lastUsed: DateTime.tryParse(asString(j['last_used']) ?? ''),
    );
  }
}

class Settings {
  Settings(this.file);

  final File file;
  List<SavedHub> hubs = [];

  static File defaultFile([Map<String, String>? environment]) {
    final env = environment ?? Platform.environment;
    if (Platform.isWindows) {
      final appData = env['APPDATA'] ?? '${env['USERPROFILE']}\\AppData\\Roaming';
      return File('$appData\\GompeiField\\dashboard.json');
    }
    final config = env['XDG_CONFIG_HOME'] ?? '${env['HOME']}/.config';
    return File('$config/gompeifield/dashboard.json');
  }

  Future<void> load() async {
    try {
      final data = asJson(jsonDecode(await file.readAsString()));
      hubs = [for (final h in asList(data['hubs'])) ?SavedHub.fromJson(h)];
    } on FileSystemException {
      hubs = [];
    } on FormatException {
      hubs = []; // a broken file: start over rather than refuse to run
    }
    hubs.sort((a, b) => (b.lastUsed ?? DateTime(0)).compareTo(a.lastUsed ?? DateTime(0)));
  }

  SavedHub? find(String url) => hubs.where((h) => h.url == url).firstOrNull;

  Future<void> remember(SavedHub hub) async {
    hubs = [hub, ...hubs.where((h) => h.url != hub.url)];
    await save();
  }

  Future<void> forget(String url) async {
    hubs = hubs.where((h) => h.url != url).toList();
    await save();
  }

  Future<void> save() async {
    await file.parent.create(recursive: true);
    final tmp = File('${file.path}.tmp');
    await tmp.writeAsString(
      const JsonEncoder.withIndent('  ').convert({
        'hubs': [for (final h in hubs) h.toJson()],
      }),
      flush: true,
    );
    await tmp.rename(file.path);
  }
}
