// coverage:ignore-file only starts the app with the real settings and network

import 'package:material_ui/material_ui.dart';

import 'src/state/settings.dart';
import 'src/ui/app.dart';

Future<void> main() async {
  WidgetsFlutterBinding.ensureInitialized();
  final settings = Settings(Settings.defaultFile());
  await settings.load();
  runApp(GompeiFieldApp(services: AppServices.real(settings)));
}
