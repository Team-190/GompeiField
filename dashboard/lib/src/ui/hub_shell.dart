import 'package:material_ui/material_ui.dart';

import '../api/events.dart';
import '../state/hub_connection.dart';
import 'common.dart';
import 'field_screen.dart';
import 'hub_screen.dart';
import 'tools_screen.dart';

class HubShell extends StatefulWidget {
  const HubShell({super.key, required this.connection, required this.hubName, required this.onDisconnect});
  final HubConnection connection;
  final String hubName;
  final VoidCallback onDisconnect;

  @override
  State<HubShell> createState() => _HubShellState();
}

class _HubShellState extends State<HubShell> {
  int _page = 0;
  final _toolsNav = GlobalKey<NavigatorState>();

  @override
  Widget build(BuildContext context) {
    final c = widget.connection;
    return ListenableBuilder(
      listenable: c,
      builder: (context, _) => Scaffold(
        appBar: AppBar(
          title: Text(widget.hubName),
          actions: [
            _ConnectionBadge(status: c.connection, error: c.loadError),
            const SizedBox(width: 8),
            if (c.canWrite)
              TextButton.icon(
                key: const ValueKey('sign-out'),
                icon: const Icon(Icons.lock_open),
                label: const Text('Signed in'),
                onPressed: c.logout,
              )
            else
              TextButton.icon(
                key: const ValueKey('open-sign-in'),
                icon: const Icon(Icons.lock_outline),
                label: const Text('Sign in'),
                onPressed: () => ensureSignedIn(context, c),
              ),
            IconButton(tooltip: 'Disconnect', icon: const Icon(Icons.logout), onPressed: widget.onDisconnect),
            const SizedBox(width: 8),
          ],
        ),
        body: Row(
          children: [
            NavigationRail(
              selectedIndex: _page,
              labelType: NavigationRailLabelType.all,
              onDestinationSelected: (i) {
                if (i == 0 && _page == 0) _toolsNav.currentState?.popUntil((r) => r.isFirst);
                setState(() => _page = i);
              },
              destinations: const [
                NavigationRailDestination(icon: Icon(Icons.extension_outlined), label: Text('Tools')),
                NavigationRailDestination(icon: Icon(Icons.stadium_outlined), label: Text('Field')),
                NavigationRailDestination(icon: Icon(Icons.dns_outlined), label: Text('Hub')),
              ],
            ),
            const VerticalDivider(width: 1),
            Expanded(
              child: IndexedStack(
                index: _page,
                children: [
                  Navigator(
                    key: _toolsNav,
                    onGenerateRoute: (_) => MaterialPageRoute<void>(builder: (_) => ToolsScreen(connection: c)),
                  ),
                  FieldScreen(connection: c),
                  HubScreen(connection: c),
                ],
              ),
            ),
          ],
        ),
      ),
    );
  }
}

class _ConnectionBadge extends StatelessWidget {
  const _ConnectionBadge({required this.status, this.error});
  final StreamStatus status;
  final String? error;

  @override
  Widget build(BuildContext context) {
    final (IconData icon, String text, Color? color) = switch (status) {
      // coverage:ignore-line the switch covers every status
      StreamStatus.open when error == null => (Icons.circle, 'Live', Colors.green),
      StreamStatus.open => (Icons.error_outline, error!, Theme.of(context).colorScheme.error),
      StreamStatus.connecting => (Icons.sync, 'Connecting', null),
      StreamStatus.closed => (Icons.cloud_off, 'Disconnected', Theme.of(context).colorScheme.error),
    };
    return Tooltip(
      message: error ?? text,
      child: Row(
        children: [
          Icon(icon, size: 12, color: color),
          const SizedBox(width: 6),
          Text(text),
        ],
      ),
    );
  }
}
