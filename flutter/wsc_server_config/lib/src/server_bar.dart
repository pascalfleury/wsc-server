import 'package:material_ui/material_ui.dart';

import 'panes.dart';
import 'server_connection.dart';
import 'server_trees.dart';
import 'settings.dart';
import 'signal_flow.dart';
import 'value_field.dart';

/// The name of the server, and what concerns all of it.
class ServerBar extends StatelessWidget {
  const ServerBar(this.connection, {super.key});

  final ServerConnection connection;

  @override
  Widget build(BuildContext context) {
    final trees = connection.last!;
    final waiting = objects(trees['/info/config/pending_restart']).length;
    final colors = Theme.of(context).colorScheme;
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 8, 8, 0),
      child: Row(
        children: [
          Expanded(child: _Name(connection)),
          ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 240),
            child: SelectionArea(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.end,
                children: [
                  for (final line in [
                    'Version ${trees['/info/server/version']}',
                    'API ${_endpoint(trees)}',
                  ])
                    Text(
                      line,
                      style: Theme.of(context).textTheme.bodySmall,
                      maxLines: 1,
                      overflow: TextOverflow.ellipsis,
                    ),
                ],
              ),
            ),
          ),
          const SizedBox(width: 8),
          if (waiting == 0)
            IconButton(
              tooltip: 'Restart the server',
              icon: const Icon(Icons.restart_alt),
              onPressed: () => showRestart(context, connection),
            )
          else
            IconButton.filled(
              tooltip:
                  'Restart the server: '
                  '$waiting changed ${waiting == 1 ? 'setting waits' : 'settings wait'} for it',
              style: IconButton.styleFrom(
                backgroundColor: colors.error,
                foregroundColor: colors.onError,
              ),
              icon: const Icon(Icons.sync_problem),
              onPressed: () => showRestart(context, connection),
            ),
          IconButton(
            tooltip: 'Settings of the server',
            icon: const Icon(Icons.settings),
            onPressed: () => showDialog<void>(
              context: context,
              // A tap beside it would lose what is typed.
              barrierDismissible: false,
              builder: (_) => _ServerDialog(connection),
            ),
          ),
        ],
      ),
    );
  }
}

/// Where the JSON API listens now, not where it will after a restart.
String _endpoint(ServerTrees trees) {
  final port = trees['/info/server/api_port'];
  return switch (FlowState(trees).running('/server/bind_address')) {
    final String address when address.contains(':') => '[$address]:$port',
    final String address when address.isNotEmpty => '$address:$port',
    _ => 'on all addresses, port $port',
  };
}

/// Asks whether to restart the server, and does it.
Future<void> showRestart(BuildContext context, ServerConnection connection) =>
    showDialog<void>(
      context: context,
      builder: (_) => _RestartDialog(connection),
    );

class _RestartDialog extends StatefulWidget {
  const _RestartDialog(this.connection);

  final ServerConnection connection;

  @override
  State<_RestartDialog> createState() => _RestartDialogState();
}

class _RestartDialogState extends State<_RestartDialog> {
  // As they are when the dialog opens: the restart takes them away.
  late final _pending = objects(
    widget.connection.last?['/info/config/pending_restart'],
  );
  late final _titles = {
    for (final entry in _pending)
      '${entry['path']}': Setting(widget.connection, '${entry['path']}').title,
  };
  var _busy = false;
  String? _error;
  Uri? _moved;

  Future<void> _restart() async {
    setState(() => _busy = true);
    try {
      await widget.connection.restart();
    } on ApiError catch (error) {
      if (!mounted) return;
      return setState(() {
        _error = '$error';
        _busy = false;
      });
    }
    if (!mounted) return;
    for (final entry in _pending) {
      if (entry case {'path': '/server/api_port', 'saved': final int port}
          when port > 0) {
        return setState(
          () =>
              _moved = widget.connection.server.replace(port: port, path: '/'),
        );
      }
    }
    Navigator.pop(context);
  }

  @override
  Widget build(BuildContext context) {
    if (_moved case final moved?) {
      return AlertDialog(
        title: const Text('The server has a new address'),
        content: SelectableText('It is now at $moved'),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context),
            child: const Text('Close'),
          ),
        ],
      );
    }
    return AlertDialog(
      title: const Text('Restart the server?'),
      scrollable: true,
      content: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text(
            'All outputs stop for a moment, which shows in the light, and the '
            'consoles have to connect again.',
          ),
          const SizedBox(height: 12),
          Text(
            _pending.isEmpty
                ? 'No changed setting waits for a restart.'
                : 'These changes take effect:',
          ),
          for (final entry in _pending)
            Text(
              '${_titles['${entry['path']}']} (${entry['path']}): '
              '${describe(entry['running'])} to ${describe(entry['saved'])}',
            ),
          if (_pending.any((entry) => entry['api'] == true))
            const Padding(
              padding: EdgeInsets.only(top: 12),
              child: Text(
                'The address of this page may change, or this computer may '
                'not reach the server any more.',
              ),
            ),
          if (_error != null)
            Text(
              _error!,
              style: TextStyle(color: Theme.of(context).colorScheme.error),
            ),
        ],
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Cancel'),
        ),
        FilledButton(
          onPressed: _busy ? null : _restart,
          child: const Text('Restart'),
        ),
      ],
    );
  }
}

/// The settings of the server itself, and those that no tab has.
class _ServerDialog extends StatelessWidget {
  const _ServerDialog(this.connection);

  final ServerConnection connection;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: connection,
    builder: (context, trees, _) {
      final paths = FlowState(connection.last!)
          .settings(Part.server)
          .keys
          .where((path) => path != '/server/name');
      final settings = <Setting>[];
      for (final (restart, heading) in const [
        (true, 'Take effect after a restart'),
        (false, 'Take effect at once'),
      ]) {
        String? first = heading;
        for (final path in paths) {
          if (Setting(connection, path).needsRestart != restart) continue;
          settings.add(Setting(connection, path, heading: first));
          first = null;
        }
      }
      return AlertDialog(
        title: const Text('Settings of the server'),
        scrollable: true,
        content: SizedBox(
          width: 560,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              if (trees == null) const Text('The server does not answer.'),
              SettingsForm(
                connection,
                settings,
                onRestart: () => showRestart(context, connection),
              ),
            ],
          ),
        ),
        actions: [
          TextButton(
            onPressed: () => showLicensePage(context: context),
            child: const Text('Licenses'),
          ),
          TextButton(
            onPressed: () => Navigator.pop(context),
            child: const Text('Close'),
          ),
        ],
      );
    },
  );
}

/// The name of the server; the button beside it makes it a field.
class _Name extends StatefulWidget {
  const _Name(this.connection);

  final ServerConnection connection;

  @override
  State<_Name> createState() => _NameState();
}

class _NameState extends State<_Name> {
  final _text = TextEditingController();
  var _editing = false;

  @override
  void dispose() {
    _text.dispose();
    super.dispose();
  }

  Future<void> _save() => tryChange(context, () async {
    await widget.connection.patch('/server/name', _text.text);
    if (mounted) setState(() => _editing = false);
  });

  @override
  Widget build(BuildContext context) {
    final name = '${widget.connection.last?['/info/server/name']}';
    if (!_editing) {
      return Row(
        children: [
          Flexible(
            child: Text(
              name,
              style: Theme.of(context).textTheme.headlineSmall,
              overflow: TextOverflow.ellipsis,
            ),
          ),
          IconButton(
            tooltip: 'Change the name',
            icon: const Icon(Icons.edit_outlined, size: 20),
            onPressed: () => setState(() {
              _text.text = name;
              _editing = true;
            }),
          ),
        ],
      );
    }
    return Row(
      children: [
        Flexible(
          child: ConstrainedBox(
            constraints: const BoxConstraints(maxWidth: 400),
            child: TextField(
              controller: _text,
              autofocus: true,
              decoration: framed('Name of the server'),
              onSubmitted: (_) => _save(),
            ),
          ),
        ),
        IconButton(
          tooltip: 'Save the name',
          icon: const Icon(Icons.check),
          onPressed: _save,
        ),
        IconButton(
          tooltip: 'Keep the name',
          icon: const Icon(Icons.close),
          onPressed: () => setState(() => _editing = false),
        ),
      ],
    );
  }
}
