import 'dart:async';
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/src/server_connection.dart';
import 'package:wsc_server_config/wsc_server_config.dart';

/// A server that is simulated: answers with its trees and sends events.
class FakeServer {
  var events = StreamController<List<int>>();
  var streams = 0;
  final hosts = <String>[]; // that were asked for a stream
  var status = 200;
  Completer<void>? hold; // the trees wait for it

  http.Client client() => MockClient.streaming((request, _) async {
    if (request.url.path == '/api/v1/events') {
      ++streams;
      hosts.add(request.url.host);
      events = StreamController<List<int>>();
      return http.StreamedResponse(events.stream, status);
    }
    await hold?.future;
    final tree = switch (request.url.path) {
      '/api/v1/info' => {
        'server': {'name': 'Bühne <b>', 'version': '1.2'},
        'config': {'pending_restart': <Object>[]},
      },
      _ => <String, Object?>{},
    };
    return http.StreamedResponse(
      Stream.value(utf8.encode(jsonEncode(tree))),
      200,
    );
  });

  void send(String path, Object? patch) => events.add(
    utf8.encode(
      'data: ${jsonEncode({'tree': 'info', 'path': path, 'patch': patch})}\n\n',
    ),
  );
}

/// Lets answers and events arrive and the page show them.
Future<void> settle(WidgetTester tester) async {
  for (var i = 0; i < 5; ++i) {
    // The end of a stream takes a turn outside the simulated time.
    await tester.runAsync(() => Future<void>.delayed(Duration.zero));
    await tester.pump(const Duration(milliseconds: 1));
  }
}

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
    expect(find.text('Bühne <b>'), findsOneWidget);
    expect(find.text('Nothing'), findsOneWidget);
    server.send('/config', {
      'pending_restart': [
        {'path': '/server/port'},
      ],
    });
    await settle(tester);
    expect(find.text('/server/port'), findsOneWidget);
    expect(find.text('Nothing'), findsNothing);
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
    expect(find.text('1.2'), findsOneWidget);
  });

  testWidgets('a silent server counts as lost', (tester) async {
    await show(tester);
    await settle(tester);
    await tester.pump(const Duration(seconds: 41));
    await settle(tester);
    expect(find.textContaining('does not answer'), findsOneWidget);
    await tester.pump(ServerConnection.retryAfter);
    await settle(tester);
    expect(find.text('1.2'), findsOneWidget);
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
    expect(find.text('1.2'), findsOneWidget);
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
    expect(find.text('1.2'), findsOneWidget);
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
