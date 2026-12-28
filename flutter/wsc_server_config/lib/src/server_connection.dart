import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:http/http.dart' as http;

import 'server_trees.dart';

/// Follows a server: [value] has its trees, kept current, or null while the
/// server does not answer. Tries again until [dispose].
class ServerConnection extends ValueNotifier<ServerTrees?> {
  /// [server] is the address of the API, such as `http://10.0.0.1:4516`.
  ServerConnection(this.server, {this.newClient = http.Client.new})
    : super(null) {
    unawaited(_run());
  }

  static const retryAfter = Duration(seconds: 2);

  // The server sends something every 15 s at least. A computer that lost its
  // network says nothing, not even that the connection ended.
  static const _silence = Duration(seconds: 40);

  final Uri server;
  final http.Client Function() newClient;

  final _disposed = Completer<void>();
  http.Client? _client;

  Future<void> _run() async {
    while (!_disposed.isCompleted) {
      final client = _client = newClient();
      try {
        await _follow(client);
      } catch (error) {
        // Also what is no Exception: something else may answer there.
        debugPrint('$server: $error');
      } finally {
        client.close();
      }
      if (_disposed.isCompleted) return;
      value = null;
      await Future.any([Future<void>.delayed(retryAfter), _disposed.future]);
    }
  }

  // The stream first, then the trees: so no change is missed between them.
  // The events that come before the trees wait in the stream.
  Future<void> _follow(http.Client client) async {
    final request = http.Request('GET', server.resolve('/api/v1/events'));
    final response = await client.send(request).timeout(_silence);
    if (response.statusCode != 200) {
      throw http.ClientException('status ${response.statusCode}', request.url);
    }
    final loaded = await Future.wait([
      for (final name in ServerTrees.names) _load(client, name),
    ]).timeout(_silence);
    if (_disposed.isCompleted) return;
    var trees = ServerTrees(Map.fromIterables(ServerTrees.names, loaded));
    value = trees;
    final events = response.stream
        .transform(utf8.decoder)
        .transform(const LineSplitter())
        .timeout(_silence)
        .where((line) => line.startsWith('data: '))
        .map((line) => jsonDecode(line.substring(6)) as Map<String, Object?>)
        .map((event) => trees = trees.apply(event))
        .listen((trees) => value = trees);
    try {
      await Future.any([events.asFuture<void>(), _disposed.future]);
    } finally {
      unawaited(events.cancel());
    }
  }

  Future<Object?> _load(http.Client client, String tree) async {
    final url = server.resolve('/api/v1/$tree');
    final response = await client.get(url);
    if (response.statusCode != 200) {
      throw http.ClientException('status ${response.statusCode}', url);
    }
    return jsonDecode(utf8.decode(response.bodyBytes));
  }

  @override
  void dispose() {
    _disposed.complete();
    _client?.close();
    super.dispose();
  }
}
