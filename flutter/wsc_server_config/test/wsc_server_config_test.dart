import 'dart:async';
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/src/server_connection.dart';
import 'package:wsc_server_config/wsc_server_config.dart';

import 'fake_server.dart';

void main() {
  late FakeServer server;

  Widget app({String address = '10.0.0.1'}) => MaterialApp(
    home: WscServerConfig(
      server: Uri.parse('http://$address:4516'),
      newClient: server.client,
    ),
  );

  setUp(() => server = FakeServer());

  Future<void> show(WidgetTester tester) async {
    await tester.pumpWidget(app());
  }

  testWidgets('shows the server and its changes', (tester) async {
    await show(tester);
    await settle(tester);
    expect(find.text('Stage left'), findsOneWidget);
    expect(find.text('Version 1.2'), findsOneWidget);
    expect(find.text('API on all addresses, port 14516'), findsOneWidget);
    expect(find.byIcon(Icons.restart_alt), findsOneWidget);
    expect(find.byIcon(Icons.sync_problem), findsNothing);
    server.send('/config', {
      'pending_restart': [
        {'path': '/server/port'},
      ],
    });
    await settle(tester);
    expect(find.byIcon(Icons.sync_problem), findsOneWidget);
    expect(
      find.byTooltip('Restart the server: 1 changed setting waits for it'),
      findsOneWidget,
    );
  });

  testWidgets('shows the address that the API has until a restart', (
    tester,
  ) async {
    await show(tester);
    await settle(tester);
    for (final (address, shown) in [
      ('10.0.0.1', 'API 10.0.0.1:14516'),
      ('fd00::1', 'API [fd00::1]:14516'),
    ]) {
      server.send('/config', {
        'pending_restart': [
          {
            'path': '/server/bind_address',
            'running': address,
            'saved': '10.0.0.2',
          },
        ],
      });
      await settle(tester);
      expect(find.text(shown), findsOneWidget);
    }
  });

  testWidgets('asks for a stream of its own', (tester) async {
    await show(tester);
    await settle(tester);
    expect(server.cacheControl, 'no-store');
  });

  testWidgets('keeps changes that come while the trees load', (tester) async {
    server.hold = Completer();
    await show(tester);
    await tester.pump();
    server.send('/server', {'name': 'Renamed'});
    await tester.pump();
    expect(find.textContaining('does not answer'), findsOneWidget);
    server.hold!.complete();
    await settle(tester);
    expect(find.text('Renamed'), findsOneWidget);
  });

  testWidgets('tries again after the server is lost', (tester) async {
    await show(tester);
    await settle(tester);
    server.status = 503;
    unawaited(server.events.close());
    await settle(tester);
    expect(find.textContaining('does not answer'), findsOneWidget);
    await tester.pump(ServerConnection.retryAfter);
    expect(server.streams, 2);
    server.status = 200;
    await tester.pump(ServerConnection.retryAfter);
    await settle(tester);
    expect(find.text('Version 1.2'), findsOneWidget);
  });

  testWidgets('a silent server counts as lost', (tester) async {
    await show(tester);
    await settle(tester);
    await tester.pump(const Duration(seconds: 41));
    await settle(tester);
    expect(find.textContaining('does not answer'), findsOneWidget);
    await tester.pump(ServerConnection.retryAfter);
    await settle(tester);
    expect(find.text('Version 1.2'), findsOneWidget);
  });

  testWidgets('tries again after an answer that makes no sense', (
    tester,
  ) async {
    await show(tester);
    await settle(tester);
    server.events.add(utf8.encode('data: [1]\n\n'));
    await settle(tester);
    expect(find.textContaining('does not answer'), findsOneWidget);
    await tester.pump(ServerConnection.retryAfter);
    await settle(tester);
    expect(find.text('Version 1.2'), findsOneWidget);
  });

  testWidgets('follows another server, and stops when it leaves', (
    tester,
  ) async {
    await show(tester);
    await settle(tester);
    final first = server.events;
    await tester.pumpWidget(app(address: '10.0.0.2'));
    await settle(tester);
    expect(server.hosts, ['10.0.0.1', '10.0.0.2']);
    expect(find.text('Version 1.2'), findsOneWidget);
    first.add(utf8.encode('data: {}\n'));
    await settle(tester);
    expect(first.hasListener, isFalse);

    final second = server.events;
    await tester.pumpWidget(const SizedBox());
    second.add(utf8.encode('data: {}\n'));
    await tester.pump(const Duration(minutes: 1));
    expect(second.hasListener, isFalse);
    expect(server.streams, 2);
  });
}
