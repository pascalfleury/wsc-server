import 'package:http/http.dart' as http;
import 'package:material_ui/material_ui.dart';

import 'server_connection.dart';
import 'server_trees.dart';

/// Shows and configures the server at [server].
///
/// Complete in itself: it connects, follows the server and disconnects when it
/// leaves the widget tree. Fills the space it gets, which must be bounded, and
/// takes its look from the [Theme] around it.
class WscServerConfig extends StatefulWidget {
  const WscServerConfig({
    super.key,
    required this.server,
    this.newClient = http.Client.new,
  });

  /// The address of the server's JSON API, such as `http://10.0.0.1:4516`.
  final Uri server;

  /// Makes the HTTP clients; a test gives its own.
  final http.Client Function() newClient;

  @override
  State<WscServerConfig> createState() => _WscServerConfigState();
}

class _WscServerConfigState extends State<WscServerConfig> {
  late ServerConnection _connection = _connect();

  ServerConnection _connect() =>
      ServerConnection(widget.server, newClient: widget.newClient);

  @override
  void didUpdateWidget(WscServerConfig old) {
    super.didUpdateWidget(old);
    if (old.server == widget.server) return;
    _connection.dispose();
    _connection = _connect();
  }

  @override
  void dispose() {
    _connection.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Material(
    type: MaterialType.transparency,
    child: ValueListenableBuilder(
      valueListenable: _connection,
      builder: (context, trees, _) => trees == null
          ? const Center(
              child: Text('The server does not answer. Trying again…'),
            )
          : _StartPage(trees),
    ),
  );
}

class _StartPage extends StatelessWidget {
  const _StartPage(this.trees);

  final ServerTrees trees;

  @override
  Widget build(BuildContext context) {
    final started = DateTime.tryParse('${trees['/info/server/started']}');
    final pending = trees['/info/config/pending_restart'];
    final paths = [
      if (pending is List)
        for (final entry in pending) '${(entry as Map)['path']}',
    ];
    final text = Theme.of(context).textTheme;
    return SelectionArea(
      child: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Text('${trees['/info/server/name']}', style: text.headlineMedium),
          const SizedBox(height: 16),
          _row('Version', trees['/info/server/version']),
          _row('ID', trees['/info/server/id']),
          _row('WebSocket port', trees['/info/server/port']),
          _row('API port', trees['/info/server/api_port']),
          _row('Running since', started?.toLocal().toString().split('.').first),
          const SizedBox(height: 16),
          Text('Waiting for a restart', style: text.titleMedium),
          for (final path in paths.isEmpty ? const ['Nothing'] : paths)
            Text(path),
        ],
      ),
    );
  }

  static Widget _row(String label, Object? value) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 2),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(width: 140, child: Text(label)),
        Expanded(child: Text('${value ?? ''}')),
      ],
    ),
  );
}
