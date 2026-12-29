import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:http/http.dart' as http;

import 'server_trees.dart';

/// Why the server did not do what it was asked.
class ApiError implements Exception {
  const ApiError(this.message, {this.details = const {}});

  final String message;

  /// By the path of each value that was refused, why.
  final Map<String, String> details;

  @override
  String toString() => [message, ...details.values].join('\n');
}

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
  Object? _revision; // of cfg

  /// The trees as they were last known, also while the server is away.
  ServerTrees? last;

  @override
  set value(ServerTrees? trees) {
    last = trees ?? last;
    super.value = trees;
  }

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
    // Firefox lets a second page wait for the end of the first one's stream,
    // to use what it stored.
    final request = http.Request('GET', server.resolve('/api/v1/events'))
      ..headers['Cache-Control'] = 'no-store';
    final response = await client.send(request).timeout(_silence);
    if (response.statusCode != 200) {
      throw http.ClientException('status ${response.statusCode}', request.url);
    }
    final loaded = await Future.wait([
      for (final name in ServerTrees.sources.values) _load(client, name),
    ]).timeout(_silence);
    if (_disposed.isCompleted) return;
    var trees = ServerTrees(
      Map.fromIterables(ServerTrees.sources.keys, loaded),
    );
    value = trees;
    final events = response.stream
        .transform(utf8.decoder)
        .transform(const LineSplitter())
        .timeout(_silence)
        .where((line) => line.startsWith('data: '))
        .map((line) => jsonDecode(line.substring(6)) as Map<String, Object?>)
        .map((event) {
          _revision = event['revision'] ?? _revision;
          return trees = trees.apply(event);
        })
        .listen((trees) => value = trees);
    try {
      await Future.any([events.asFuture<void>(), _disposed.future]);
    } finally {
      unawaited(events.cancel());
    }
  }

  Future<Object?> _load(http.Client client, String tree) async {
    final url = server.resolve('/api/v1/$tree');
    // The schema has its texts in the language of the user.
    final language = PlatformDispatcher.instance.locale.toLanguageTag();
    final response = await client.get(
      url,
      headers: {'Accept-Language': language},
    );
    if (response.statusCode != 200) {
      throw http.ClientException('status ${response.statusCode}', url);
    }
    if (tree == 'cfg') _keepRevision(response);
    return jsonDecode(utf8.decode(response.bodyBytes));
  }

  void _keepRevision(http.Response response) =>
      _revision = response.headers['etag']?.replaceAll('"', '') ?? _revision;

  /// Applies a merge patch at [path] of the settings; null there goes back to
  /// the default. Throws an [ApiError] when the server refuses it.
  Future<void> patch(String path, Object? patch) async {
    final request = http.Request('PATCH', server.resolve('/api/v1/cfg'))
      ..headers['Content-Type'] = 'application/merge-patch+json'
      ..body = jsonEncode(patchAt(path, patch));
    if (_revision != null) request.headers['If-Match'] = '"$_revision"';
    _keepRevision(await _send(request));
  }

  /// Restarts the server with the saved settings.
  Future<void> restart() async =>
      _send(http.Request('POST', server.resolve('/api/v1/restart')));

  Future<http.Response> _send(http.Request request) async {
    final http.Response response;
    // One of its own: that of the stream closes when the server goes.
    final client = newClient();
    try {
      response = await http.Response.fromStream(await client.send(request))
          .timeout(const Duration(seconds: 15));
    } catch (error) {
      debugPrint('$server: $error');
      throw const ApiError('The server does not answer.');
    } finally {
      client.close();
    }
    if (response.statusCode < 300) return response;
    Object? error;
    try {
      error = valueAt(jsonDecode(utf8.decode(response.bodyBytes)), '/error');
    } on FormatException {
      // Something else than the server answered.
    }
    if (valueAt(error, '/code') == 'stale_revision') {
      throw const ApiError(
        'Somebody else changed the settings at the same moment. Try again.',
      );
    }
    final details = valueAt(error, '/details');
    throw ApiError(
      '${valueAt(error, '/message') ?? 'Error ${response.statusCode}'}',
      details: {
        if (details is List)
          for (final detail in details)
            '${valueAt(detail, '/path')}': '${valueAt(detail, '/message')}',
      },
    );
  }

  @override
  void dispose() {
    _disposed.complete();
    _client?.close();
    super.dispose();
  }
}
