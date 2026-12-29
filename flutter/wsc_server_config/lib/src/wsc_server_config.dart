import 'package:http/http.dart' as http;
import 'package:material_ui/material_ui.dart';

import 'panes.dart';
import 'server_bar.dart';
import 'server_connection.dart';
import 'server_trees.dart';
import 'settings.dart';
import 'signal_flow.dart';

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

  /// Of all tabs: one "Apply" saves them.
  late SettingsEdits _edits = SettingsEdits(_connection);

  ServerConnection _connect() =>
      ServerConnection(widget.server, newClient: widget.newClient);

  @override
  void didUpdateWidget(WscServerConfig old) {
    super.didUpdateWidget(old);
    if (old.server == widget.server) return;
    _edits.dispose();
    _connection.dispose();
    _connection = _connect();
    _edits = SettingsEdits(_connection);
  }

  @override
  void dispose() {
    _edits.dispose();
    _connection.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Material(
    type: MaterialType.transparency,
    // Outside of what follows the server: a restart keeps the tab.
    child: DefaultTabController(
      key: ValueKey(widget.server),
      length: 5,
      child: ValueListenableBuilder(
        valueListenable: _connection,
        // What is typed stays while the server is away.
        builder: (context, trees, _) => switch (_connection.last) {
          null => Center(child: Text(_away)),
          final last => _tabs(last, answers: trees != null),
        },
      ),
    ),
  );

  String get _away =>
      'The server at ${widget.server.authority} does not answer. '
      'Trying again…';

  Widget _tabs(ServerTrees trees, {required bool answers}) {
    final panes = ServerPanes(_connection, _edits);
    final failed = trees['/info/server/last_restart/error'];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        ServerBar(_connection),
        if (!answers)
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16),
            child: Text(
              _away,
              style: TextStyle(color: Theme.of(context).colorScheme.error),
            ),
          ),
        if (failed != null)
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16),
            child: Text(
              'The last restart failed, so the server runs with the settings '
              'from before: $failed',
              style: TextStyle(color: Theme.of(context).colorScheme.error),
            ),
          ),
        Row(
          children: [
            const Expanded(
              child: TabBar(
                isScrollable: true,
                tabAlignment: TabAlignment.start,
                dividerHeight: 0,
                tabs: [
                  Tab(text: 'Status'),
                  Tab(text: 'WSC'),
                  Tab(text: 'DMX'),
                  Tab(text: 'OSC'),
                  Tab(text: 'MIDI'),
                ],
              ),
            ),
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 12),
              child: ApplyButtons(_edits),
            ),
          ],
        ),
        const Divider(height: 1),
        // What was refused may be on another tab.
        ListenableBuilder(
          listenable: _edits,
          builder: (context, _) => switch (_edits.problems()) {
            null => const SizedBox(),
            final problems => Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
              child: Text(
                problems,
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              ),
            ),
          },
        ),
        Expanded(
          child: TabBarView(
            children: [
              for (final view in [
                _status(trees),
                panes.wsc(),
                panes.dmx(),
                panes.osc(),
                panes.midi(),
              ])
                _KeepAlive(
                  child: SingleChildScrollView(
                    padding: const EdgeInsets.all(12),
                    child: view,
                  ),
                ),
            ],
          ),
        ),
      ],
    );
  }

  Widget _status(ServerTrees trees) {
    const counters = '/info/metrics/since_restart';
    final flow = FlowState(trees);
    return SelectionArea(
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Panes(
            left: [
              Pane(
                'Server',
                children: [
                  InfoLine('ID', trees['/info/server/id']),
                  InfoLine('WebSocket port', trees['/info/server/port']),
                  InfoLine(
                    'Running since',
                    localTime(trees['/info/server/started']),
                  ),
                ],
              ),
            ],
            right: [
              Pane(
                'Since the last restart',
                children: [
                  for (final (output, name) in const [
                    ('sacn', 'sACN'),
                    ('artnet', 'Art-Net'),
                    ('dmx512', 'USB DMX'),
                    ('osc', 'OSC'),
                    ('midi', 'MIDI'),
                    ('rdm', 'RDM'),
                  ])
                    if (flow.running('/outputs/$output/enabled') != false)
                      InfoLine(
                        name,
                        packets(trees['$counters/outputs/$output']),
                      ),
                  InfoLine(
                    'Feedback',
                    '${trees['$counters/feedback/received'] ?? 0} received, '
                        '${trees['$counters/feedback/dropped'] ?? 0} dropped',
                  ),
                  InfoLine(
                    'Lost, memory full',
                    trees['$counters/frame_pool/exhausted'] ?? 0,
                  ),
                ],
              ),
            ],
          ),
          Pane(
            'How the parts work together',
            legend: FlowLegend(trees),
            children: [
              Padding(
                padding: const EdgeInsets.all(16),
                child: SignalFlow(trees),
              ),
            ],
          ),
        ],
      ),
    );
  }
}

/// Keeps a tab, with what is typed there, while another one shows.
class _KeepAlive extends StatefulWidget {
  const _KeepAlive({required this.child});

  final Widget child;

  @override
  State<_KeepAlive> createState() => _KeepAliveState();
}

class _KeepAliveState extends State<_KeepAlive>
    with AutomaticKeepAliveClientMixin {
  @override
  bool get wantKeepAlive => true;

  @override
  Widget build(BuildContext context) {
    super.build(context);
    return widget.child;
  }
}
