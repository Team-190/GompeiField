// End to end: the real app against a real hub running hello-field.
// Run with scripts/test-dashboard-e2e.sh, which starts the hub and passes
// GF_HUB_URL, GF_HUB_FINGERPRINT and GF_PASSWORD.

import 'dart:async';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:gompeifield_dashboard/src/api/client.dart';
import 'package:gompeifield_dashboard/src/api/discovery.dart';
import 'package:gompeifield_dashboard/src/state/settings.dart';
import 'package:gompeifield_dashboard/src/ui/app.dart';
import 'package:integration_test/integration_test.dart';
import 'package:material_ui/material_ui.dart';

const hubUrl = String.fromEnvironment('GF_HUB_URL');
const fingerprint = String.fromEnvironment('GF_HUB_FINGERPRINT');
const password = String.fromEnvironment('GF_PASSWORD');

Future<void> pumpUntil(
  WidgetTester tester,
  bool Function() done,
  String what, {
  Duration timeout = const Duration(seconds: 20),
}) async {
  final end = DateTime.now().add(timeout);
  while (DateTime.now().isBefore(end)) {
    await tester.pump(const Duration(milliseconds: 50));
    if (done()) return;
    await Future<void>.delayed(const Duration(milliseconds: 50));
  }
  final shown = find.byKey(const ValueKey('connect-error')).evaluate().map((e) => (e.widget as Text).data).toList();
  final snack = find.byType(SnackBar).evaluate().map((e) => ((e.widget as SnackBar).content as Text).data).toList();
  final texts = find.byType(Text).evaluate().map((e) => (e.widget as Text).data).whereType<String>().toList();
  throw TestFailure('timed out waiting for $what (connect errors: $shown, messages: $snack)\non screen: $texts');
}

Future<void> waitFor(WidgetTester tester, Finder finder, {Duration timeout = const Duration(seconds: 20)}) =>
    pumpUntil(tester, () => finder.evaluate().isNotEmpty, finder.describeMatch(Plurality.one), timeout: timeout);

// Types into a text field and checks it took: on the desktop runner the
// first keystrokes can land before the field is ready.
Future<void> typeInto(WidgetTester tester, Finder field, String text) async {
  for (var attempt = 0; attempt < 5; attempt++) {
    await tester.pumpAndSettle();
    await tester.tap(field);
    await tester.enterText(field, text);
    await tester.pump();
    final editable = find.descendant(of: field, matching: find.byType(EditableText));
    final target = editable.evaluate().isNotEmpty ? editable : field;
    if (tester.widget<EditableText>(target).controller.text == text) return;
    await Future<void>.delayed(const Duration(milliseconds: 200));
  }
  throw TestFailure('could not type into $field');
}

// Taps once the target is on screen and can be hit (not mid-animation or
// under something).
Future<void> tapWhenReady(WidgetTester tester, Finder finder) async {
  await waitFor(tester, finder.hitTestable());
  await tester.pump(const Duration(milliseconds: 400)); // let tab and route animations finish
  await tester.tap(finder.hitTestable());
  await tester.pump();
}

String textOf(Finder finder) {
  final widget = finder.evaluate().single.widget;
  return widget is Text ? (widget.data ?? '') : '';
}

Finder valueIn(String widgetKey) =>
    find.descendant(of: find.byKey(ValueKey(widgetKey)), matching: find.byKey(const ValueKey('value')));

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  late Directory home;
  late Settings settings;
  late ApiClient hub; // a second client, to check what the app did

  setUpAll(() async {
    if (hubUrl.isEmpty) {
      fail('run this through scripts/test-dashboard-e2e.sh (GF_HUB_URL is not set)');
    }
    home = await Directory.systemTemp.createTemp('gf-dashboard-e2e');
    settings = Settings(File('${home.path}/dashboard.json'));
    await settings.load();
    hub = ApiClient(HubEndpoint.parse(hubUrl), pin: fingerprint.isEmpty ? null : fingerprint);
  });

  tearDownAll(() async {
    hub.close();
    await home.delete(recursive: true);
  });

  Widget app() {
    final real = AppServices.real(settings);
    return GompeiFieldApp(
      services: AppServices(
        settings: settings,
        fetchFingerprint: real.fetchFingerprint,
        connect: real.connect,
        discover: () => const Stream<DiscoveredHub>.empty(), // no mDNS here
      ),
    );
  }

  testWidgets('connect, watch, sign in, act, configure, and reconnect', (tester) async {
    await tester.pumpWidget(app());
    await typeInto(tester, find.byKey(const ValueKey('address')), hubUrl);
    await tapWhenReady(tester, find.byKey(const ValueKey('connect')));

    // First connection: the hub's fingerprint, as the hub reported it.
    if (hubUrl.startsWith('https')) {
      await waitFor(tester, find.byKey(const ValueKey('fingerprint')));
      expect((tester.widget(find.byKey(const ValueKey('fingerprint'))) as SelectableText).data, fingerprint);
      await tapWhenReady(tester, find.text('Trust'));
    }

    // The tool list, live.
    await waitFor(tester, find.byKey(const ValueKey('tool:hello-field')));
    await waitFor(
      tester,
      find.descendant(of: find.byKey(const ValueKey('tool:hello-field')), matching: find.text('running')),
    );
    expect(settings.find(HubEndpoint.parse(hubUrl).toString())?.fingerprint, fingerprint.isEmpty ? null : fingerprint);

    // Its declarative panel: values from NT4.
    await tapWhenReady(tester, find.byKey(const ValueKey('tool:hello-field')));
    await waitFor(tester, find.text('Hello'));
    await tapWhenReady(tester, find.text('Hello'));
    await pumpUntil(tester, () {
      final v = valueIn('widget:main:0');
      return v.evaluate().isNotEmpty && int.tryParse(textOf(v)) != null;
    }, 'a counter value');
    final first = int.parse(textOf(valueIn('widget:main:0')));
    await pumpUntil(
      tester,
      () => (int.tryParse(textOf(valueIn('widget:main:0'))) ?? -1) > first,
      'the counter to count',
    );
    await pumpUntil(tester, () => textOf(valueIn('widget:main:2')).startsWith('('), 'a pose');

    // An action from the panel: not signed in yet, so it asks.
    await tapWhenReady(tester, find.byKey(const ValueKey('action:reset-counter')));
    await waitFor(tester, find.byKey(const ValueKey('password')));
    await typeInto(tester, find.byKey(const ValueKey('password')), 'wrong');
    await tapWhenReady(tester, find.byKey(const ValueKey('sign-in')));
    await waitFor(tester, find.text('Wrong password'), timeout: const Duration(seconds: 10));
    await typeInto(tester, find.byKey(const ValueKey('password')), password);
    await tapWhenReady(tester, find.byKey(const ValueKey('sign-in')));
    await waitFor(tester, find.byKey(const ValueKey('sign-out'))); // signed in
    await tapWhenReady(tester, find.byKey(const ValueKey('action:reset-counter')));
    await waitFor(tester, find.textContaining('counter reset'));

    // Config: the form from the tool's schema; local checks, then a save.
    await tapWhenReady(tester, find.text('Config'));
    final rate = find.descendant(
      of: find.byKey(const ValueKey('field:/publish_rate_hz')),
      matching: find.byType(TextField),
    );
    await waitFor(tester, rate);
    await typeInto(tester, rate, '500');
    await waitFor(tester, find.text('Must be at most 100'));
    await typeInto(tester, rate, '25');
    await tester.pump();
    await tapWhenReady(tester, find.byKey(const ValueKey('save')));
    await pumpUntil(
      tester,
      () => textOf(find.byKey(const ValueKey('config-version'))) == 'Version 2',
      'config version 2',
    );
    expect((await hub.config('hello-field')).config['publish_rate_hz'], 25);

    // Logs: the tool saw the new config.
    await tapWhenReady(tester, find.text('Logs'));
    await waitFor(tester, find.textContaining('configured'));

    // Lifecycle: stop, then start again.
    await tapWhenReady(tester, find.text('Overview'));
    await waitFor(tester, find.byKey(const ValueKey('lifecycle:stop')));
    await tapWhenReady(tester, find.byKey(const ValueKey('lifecycle:stop')));
    await waitFor(tester, find.byKey(const ValueKey('lifecycle:start')));
    await tapWhenReady(tester, find.byKey(const ValueKey('lifecycle:start')));
    await waitFor(tester, find.byKey(const ValueKey('lifecycle:restart')));

    // The field config page saves with version + 1.
    final fieldBefore = await hub.field();
    final versionBefore = fieldBefore['version'] as int;
    final nextSeason = (fieldBefore['field'] as Map)['season'] == 2027 ? 2028 : 2027;
    await tapWhenReady(tester, find.text('Field'));
    final season = find.descendant(
      of: find.byKey(const ValueKey('field:/field/season')),
      matching: find.byType(TextField),
    );
    await waitFor(tester, season);
    await typeInto(tester, season, '$nextSeason');
    await tester.pump();
    await tapWhenReady(tester, find.byKey(const ValueKey('save')));
    await pumpUntil(
      tester,
      () => textOf(find.byKey(const ValueKey('config-version')).hitTestable()) == 'Version ${versionBefore + 1}',
      'field version + 1',
    );
    expect(((await hub.field())['field'] as Map)['season'], nextSeason);

    // Disconnect and come back: the pinned hub connects with no question.
    await tapWhenReady(tester, find.byTooltip('Disconnect'));
    await waitFor(tester, find.text('Recent'));
    await tapWhenReady(tester, find.text(HubEndpoint.parse(hubUrl).toString()));
    await waitFor(tester, find.byKey(const ValueKey('tool:hello-field')));
    expect(find.byKey(const ValueKey('fingerprint')), findsNothing);
    await tapWhenReady(tester, find.byTooltip('Disconnect'));
    await waitFor(tester, find.text('Recent'));
  });

  testWidgets('a hub whose certificate changed is not trusted silently', (tester) async {
    if (!hubUrl.startsWith('https')) return;
    final key = HubEndpoint.parse(hubUrl).toString();
    await settings.remember(
      SavedHub(url: key, fingerprint: List.filled(32, '00').join(':'), name: 'old hub', lastUsed: DateTime.now()),
    );

    await tester.pumpWidget(app());
    await tapWhenReady(tester, find.text('old hub'));
    await waitFor(tester, find.text("This hub's certificate changed"));
    expect((tester.widget(find.byKey(const ValueKey('fingerprint'))) as SelectableText).data, fingerprint);
    await tapWhenReady(tester, find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(find.byKey(const ValueKey('tool:hello-field')), findsNothing);
    expect(settings.find(key)?.fingerprint, isNot(fingerprint), reason: 'cancel keeps the old pin');
  });
}
