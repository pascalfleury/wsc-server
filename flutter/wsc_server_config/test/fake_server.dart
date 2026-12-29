import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:wsc_server_config/src/server_trees.dart';

/// A server that is simulated: answers with its trees, sends events, and
/// keeps the requests that change something.
class FakeServer {
  var events = StreamController<List<int>>();
  String? cacheControl; // of the last request for events
  var streams = 0;
  final hosts = <String>[]; // that were asked for a stream
  var status = 200;
  Completer<void>? hold; // the trees wait for it

  /// From a real server: its /cfg, /info and /schema/cfg.
  Map<String, Object?> trees = jsonDecode(
    File('test/server_trees.json').readAsStringSync(),
  ) as Map<String, Object?>;

  /// What came: the method, the path and the body.
  final changes = <(String, String, Object?)>[];
  final revisions = <String?>[];

  /// The answer to the next change, instead of doing it.
  (int, Object?)? refusal;
  var _revision = 7;

  http.Client client() => MockClient.streaming((request, body) async {
    final path = request.url.path;
    if (path == '/api/v1/events') {
      cacheControl = request.headers['Cache-Control'];
      ++streams;
      hosts.add(request.url.host);
      events = StreamController<List<int>>();
      return http.StreamedResponse(events.stream, status);
    }
    if (request.method != 'GET') return _change(request, body);
    await hold?.future;
    return _answer(
      trees[path == '/api/v1/schema/cfg' ? 'schema' : path.split('/').last],
    );
  });

  Future<http.StreamedResponse> _change(
    http.BaseRequest request,
    http.ByteStream body,
  ) async {
    final text = await body.bytesToString();
    final patch = text.isEmpty ? null : jsonDecode(text);
    changes.add((request.method, request.url.path, patch));
    revisions.add(request.headers['If-Match']);
    if (refusal case (final status, final answer)) {
      refusal = null;
      return _answer(answer, status);
    }
    if (request.method == 'PATCH') {
      ++_revision;
      change(patch);
    }
    return _answer(<String, Object?>{});
  }

  http.StreamedResponse _answer(Object? json, [int status = 200]) =>
      http.StreamedResponse(
        Stream.value(utf8.encode(jsonEncode(json))),
        status,
        headers: {'etag': '"$_revision"'},
      );

  /// Changes the settings, as another client does.
  void change(Object? patch) {
    trees = {...trees, 'cfg': mergePatch(trees['cfg'], patch)};
    _event('cfg', '', patch);
  }

  void send(String path, Object? patch) => _event('info', path, patch);

  void _event(String tree, String path, Object? patch) => events.add(
    utf8.encode(
      'data: ${jsonEncode({'tree': tree, 'path': path, 'patch': patch, if (tree == 'cfg') 'revision': _revision})}\n\n',
    ),
  );
}

/// Lets answers and events arrive and the page show them.
Future<void> settle(WidgetTester tester) async {
  for (var i = 0; i < 8; ++i) {
    // The end of a stream takes a turn outside the simulated time.
    await tester.runAsync(() => Future<void>.delayed(Duration.zero));
    await tester.pump(const Duration(milliseconds: 100));
  }
}
