import 'package:material_ui/material_ui.dart';

import 'server_connection.dart';
import 'server_trees.dart';
import 'settings.dart';
import 'signal_flow.dart';
import 'value_field.dart';

/// Two columns of panes, or one below the other where there is no room.
class Panes extends StatelessWidget {
  const Panes({super.key, required this.left, required this.right});

  final List<Widget> left;
  final List<Widget> right;

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, constraints) {
      final wide = constraints.maxWidth >= 800;
      // The same widgets both ways, so that what is typed stays.
      Widget column(List<Widget> panes) => Flexible(
        flex: wide ? 1 : 0,
        fit: wide ? FlexFit.tight : FlexFit.loose,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: panes,
        ),
      );
      return Flex(
        direction: wide ? Axis.horizontal : Axis.vertical,
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: wide
            ? CrossAxisAlignment.start
            : CrossAxisAlignment.stretch,
        children: [
          column(left),
          SizedBox(width: wide ? 12 : 0),
          column(right),
        ],
      );
    },
  );
}

/// A frame with a title around some lines.
class Pane extends StatelessWidget {
  Pane(
    this.title, {
    String? id,
    this.status,
    this.legend,
    required this.children,
  }) : super(key: ValueKey(id ?? title));

  final String title;

  /// A few words on how it is now.
  final String? status;

  /// At the right of the title, or below it where there is no room.
  final Widget? legend;
  final List<Widget> children;

  @override
  Widget build(BuildContext context) {
    final text = Theme.of(context).textTheme;
    return Card.outlined(
      margin: const EdgeInsets.symmetric(vertical: 6),
      child: Padding(
        padding: const EdgeInsets.symmetric(vertical: 12),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
              child: Wrap(
                alignment: WrapAlignment.spaceBetween,
                spacing: 24,
                runSpacing: 4,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  Wrap(
                    spacing: 12,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(title, style: text.titleMedium),
                      if (status != null) Text(status!, style: text.bodySmall),
                    ],
                  ),
                  ?legend,
                ],
              ),
            ),
            ...children,
          ],
        ),
      ),
    );
  }
}

/// A line that only tells something.
class InfoLine extends StatelessWidget {
  const InfoLine(this.label, this.value, {super.key});

  final String label;
  final Object? value;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 3),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(width: 150, child: Text(label)),
        Expanded(child: Text('${value ?? ''}')),
      ],
    ),
  );
}

/// The objects of a list in the trees.
List<Map<String, Object?>> objects(Object? list) =>
    list is List ? list.whereType<Map<String, Object?>>().toList() : const [];

/// The switches of whole protocols, in their order, with the part of each.
const _protocols = {
  '/inputs/sacn/enabled': Part.sacnInput,
  '/outputs/sacn/enabled': Part.sacn,
  '/outputs/artnet/enabled': Part.artnet,
  '/outputs/rdm/enabled': Part.rdm,
};

/// What the tabs show: each builds its panes from the server as it is now.
class ServerPanes {
  ServerPanes(this.connection, this.edits)
    : trees = connection.last!,
      _flow = FlowState(connection.last!);

  final ServerConnection connection;
  final SettingsEdits edits;
  final ServerTrees trees;
  final FlowState _flow;

  /// The settings of [part] whose path starts with [under].
  List<Setting> _settings(Part part, {String under = '/'}) {
    final paths = [
      for (final path in _flow.settings(part).keys)
        if (path.startsWith(under) && !_protocols.containsKey(path)) path,
    ];
    return [
      for (final limits in [false, true])
        for (final path in paths)
          if (path.startsWith('/limits/') == limits) Setting(connection, path),
    ];
  }

  /// The settings at [paths] in the order of [shown], which gives the path of
  /// each, the name of its line and its own name there.
  List<Setting> _inOrder(
    Iterable<String> paths,
    List<(String, String?, String?)> shown,
  ) {
    final has = paths.toSet();
    return [
      for (final (path, row, name) in shown)
        if (has.remove(path))
          path == '/outputs/wsc/next'
              ? NextServerSetting(connection)
              : Setting(connection, path, row: row, name: name),
      // What a newer server has.
      for (final path in has) Setting(connection, path),
    ];
  }

  Widget _form(List<Setting> settings) =>
      SettingsForm(connection, settings, edits: edits);

  /// [settings] with those of how the output at [path] sends as one line, and
  /// those of single universes as one list.
  List<Setting> _ofOutput(String path, String output, List<Setting> settings) {
    final sending = SendingSettings(connection, path, output);
    final universes = UniverseSettings(connection, path);
    final inside = {
      for (final row in sending.rows)
        for (final setting in row) setting.path,
      ...universes.paths,
    }..remove(universes.path);
    return [
      sending,
      for (final setting in settings)
        if (setting.path == universes.path)
          universes
        else if (!inside.contains(setting.path))
          setting,
    ];
  }

  /// Whether the protocol at [path] is on as saved, so that one that waits
  /// for a restart can be set up. Older servers have no switch for some.
  bool _isOn(String path) => trees['/cfg$path/enabled'] != false;

  Widget wsc() {
    return Panes(
      left: [
        Pane(
          'Enabled Protocols',
          children: [
            SettingsForm.columns(connection, [
              for (final way in ['/inputs/', '/outputs/'])
                [
                  for (final MapEntry(key: path, value: part)
                      in _protocols.entries)
                    if (path.startsWith(way) &&
                        _flow.settings(part).containsKey(path))
                      Setting(
                        connection,
                        path,
                        name: part.title,
                        isSwitch: true,
                      ),
                ],
            ], edits: edits),
          ],
        ),
        Pane(
          'Consoles',
          children: [
            for (final session in objects(trees['/info/sessions']))
              InfoLine(
                '${session['peer']}',
                '${session['transport']}, since ${localTime(session['since'])}',
              ),
            _form(
              _inOrder(_flow.settings(Part.consoles).keys, const [
                ('/limits/connections', 'Connections', 'Max'),
                ('/limits/idle_timeout', 'Connections', 'Timeout'),
                ('/server/keepalive_id', null, null),
              ]),
            ),
          ],
        ),
        Pane(
          'Feedback',
          children: [
            _form(
              _inOrder(_flow.settings(Part.feedback).keys, const [
                ('/limits/feedback_events', 'Limits', 'Events'),
                ('/limits/feedback_params', 'Limits', 'Parameters'),
                ('/limits/feedback_queue', 'Limits', 'Max queue'),
                ('/feedback/routes', null, null),
              ]),
            ),
          ],
        ),
        if (_isOn('/inputs/sacn'))
          Pane(
            'sACN input',
            children: [
              for (final source in objects(trees['/info/sacn/devices']))
                InfoLine(
                  '${source['name']}',
                  '${valueAt(source, '/address/ip')}, universes '
                      '${describe(valueAt(source, '/details/universes'))}',
                ),
              _form(
                _inOrder(
                  [
                    for (final setting in _settings(Part.sacnInput))
                      setting.path,
                  ],
                  const [
                    ('/limits/sacn_sources', 'Limits', 'Sources'),
                    ('/limits/sacn_discovered', 'Limits', 'Discovered'),
                    ('/inputs/sacn/routes', null, null),
                  ],
                ),
              ),
            ],
          ),
      ],
      right: [
        Pane(
          'Passed on to other servers',
          children: [
            _form(
              _inOrder(_flow.settings(Part.relay).keys, const [
                ('/outputs/wsc/find_peers', '', 'Find peers'),
                ('/limits/next_hop_silence', '', 'Disconnect silence'),
                ('/outputs/wsc/next', null, null),
              ]),
            ),
          ],
        ),
        for (final peer in objects(trees['/info/peers']))
          Pane(
            'Server ${[for (final network in objects(peer['networks'])) network['address']].join(', ')}',
            id: '${peer['id']}',
            children: [
              InfoLine('ID', peer['id']),
              InfoLine('WebSocket port', peer['port']),
              InfoLine('Outputs', describe(peer['outputs'])),
              for (final dongle in objects(peer['dongles']))
                InfoLine(
                  'USB DMX ${dongle['usb']}',
                  'universes ${describe(dongle['universes'])}',
                ),
            ],
          ),
      ],
    );
  }

  Widget dmx() {
    final rdm = _isOn('/outputs/rdm');
    const usb = '/usb_dmx/devices';
    final devices = {
      for (final device in objects(trees['/info/usb_dmx/devices']))
        '${device['key']}': device,
    };
    final saved = trees['/cfg$usb'];
    return Panes(
      left: [
        Pane(
          'DMX settings',
          children: [_form(_settings(Part.sacn, under: '/limits/'))],
        ),
        if (rdm)
          Pane(
            'RDM settings',
            children: [
              InfoLine(
                'Connected Broker',
                trees['/info/rdm/rdmnet_broker'] ?? '-',
              ),
              for (final device in objects(trees['/info/rdm/devices']))
                InfoLine('${device['id']}', _rdmPlace(device['address'])),
              _form(_settings(Part.rdm)),
            ],
          ),
        Pane(
          'USB DMX settings',
          children: [
            for (final warning in objects(trees['/info/usb_dmx/warnings']))
              InfoLine('Warning', warning['message']),
            _form(
              _ofOutput('/outputs/dmx512', 'USB DMX', [
                ..._settings(Part.dmx512),
                ..._settings(Part.usbDevices),
              ]),
            ),
          ],
        ),
      ],
      right: [
        if (_isOn('/outputs/sacn'))
          Pane(
            'sACN',
            children: [
              _form(
                _ofOutput(
                  '/outputs/sacn',
                  'sACN',
                  _settings(Part.sacn, under: '/outputs/'),
                ),
              ),
            ],
          ),
        if (_isOn('/outputs/artnet'))
          Pane(
            'Art-Net',
            children: [
              for (final node in objects(trees['/info/artnet/devices']))
                InfoLine(
                  '${node['name']}',
                  [
                    valueAt(node, '/address/ip'),
                    if (rdm && valueAt(node, '/details/rdm') == true) 'RDM',
                  ].join(', '),
                ),
              _form(
                _ofOutput('/outputs/artnet', 'Art-Net', [
                  for (final setting in _settings(Part.artnet))
                    if (rdm || setting.path != '/outputs/artnet/rdm') setting,
                  ..._settings(Part.artnetNodes),
                ]),
              ),
            ],
          ),
        for (final key in {
          ...devices.keys,
          if (saved is Map<String, Object?>) ...saved.keys,
        })
          Pane(
            'USB DMX: ${_usbName(devices[key]) ?? key}',
            id: key,
            status: '${devices[key]?['state'] ?? 'not connected'}',
            children: [
              InfoLine('Key', key),
              for (final port in objects(devices[key]?['ports']))
                InfoLine(
                  'Output ${(port['index'] as int? ?? 0) + 1}',
                  [
                    port['state'],
                    if (port['universe'] != null)
                      'universe ${port['universe']}',
                    ?port['error'],
                  ].join(', '),
                ),
              if (devices[key]?['error'] case final error?)
                InfoLine('Error', error),
              _form([
                for (final name in [
                  'universes',
                  'kind',
                  if (rdm) ...['rdm', 'rdm_timeout'],
                ])
                  Setting(connection, '$usb/${escapeKey(key)}/$name'),
              ]),
              if (valueAt(saved, '/${escapeKey(key)}') != null)
                _Remove(connection, edits, '$usb/${escapeKey(key)}'),
            ],
          ),
      ],
    );
  }

  static String? _usbName(Map<String, Object?>? device) {
    if (device == null) return null;
    final name = [
      device['manufacturer'],
      device['product'],
    ].where((part) => part != null && part != '').join(' ');
    return name.isEmpty ? null : name;
  }

  static String _rdmPlace(Object? address) => [
    for (final (key, name) in const [
      ('ip', ''),
      ('port_address', 'Art-Net universe '),
      ('usb_id', 'USB '),
      ('gateway', 'gateway '),
      ('endpoint', 'endpoint '),
    ])
      if (valueAt(address, '/$key') case final value?) '$name$value',
  ].join(', ');

  Widget osc() {
    const targets = '/outputs/osc/targets';
    final devices = {
      for (final device in objects(trees['/info/osc/devices']))
        '${valueAt(device, '/details/osc_ip') ?? valueAt(device, '/address/host')}:'
                '${valueAt(device, '/details/osc_port') ?? valueAt(device, '/address/port')}':
            device,
    };
    final saved = trees['/cfg$targets'];
    final keys = {
      ...devices.keys,
      if (saved is Map<String, Object?>) ...saved.keys,
    };
    final settings = _inOrder(
      [
        for (final part in [Part.osc, Part.oscDevices])
          ..._flow.settings(part).keys.where((path) => path != targets),
      ],
      const [
        ('/outputs/osc/max_rate', 'Rate', 'Max'),
        ('/outputs/osc/min_rate', 'Rate', 'Min'),
        ('/limits/osc_path_length', null, null),
        ('/discovery/osc_refresh', 'OSCQuery', 'Refresh'),
        ('/discovery/osc_timeout', 'OSCQuery', 'Timeout'),
        ('/inputs/osc/port', null, null),
        ('/outputs/osc/map', null, null),
      ],
    );
    return Panes(
      left: [
        Pane('OSC settings and mappings', children: [_form(settings)]),
      ],
      right: [
        _AddTarget(connection, targets),
        for (final key in keys)
          Pane(
            '${devices[key]?['name'] ?? key}',
            id: key,
            status: devices[key] == null ? 'not announced' : 'found',
            children: [
              InfoLine('Address', key),
              _form([Setting(connection, '$targets/${escapeKey(key)}/bundle')]),
              if (valueAt(saved, '/${escapeKey(key)}') != null)
                _Remove(
                  connection,
                  edits,
                  '$targets/${escapeKey(key)}',
                  label: 'Remove target',
                ),
            ],
          ),
      ],
    );
  }

  Widget midi() {
    final devices = objects(trees['/info/midi/devices']);
    final names = {
      for (final device in devices) ...['${device['id']}', '${device['name']}'],
    };
    // Those with a number that are not here now.
    final missing = {
      for (final way in _midiWays.keys)
        if (trees['/cfg/$way/midi/ports'] case final Map<String, Object?> ports)
          for (final name in ports.values)
            if (!names.contains(name)) '$name',
    };
    return Panes(
      left: [
        Pane(
          'MIDI settings and mappings',
          children: [_form(_settings(Part.midi))],
        ),
      ],
      right: [
        if (devices.isEmpty && missing.isEmpty)
          Pane(
            'MIDI endpoints',
            children: [InfoLine('None', 'No device was found.')],
          ),
        for (final device in devices)
          Pane(
            '${device['name']}',
            id: '${device['id']}',
            status: 'connected',
            children: [
              if (valueAt(device, '/details/manufacturer') case final maker?)
                InfoLine('Manufacturer', maker),
              _form([
                for (final way in _midiWays.keys)
                  if (valueAt(
                        device,
                        way == 'inputs' ? '/details/input' : '/details/output',
                      ) ==
                      true)
                    _MidiNumber(connection, way, {
                      '${device['id']}',
                      '${device['name']}',
                    }),
              ]),
            ],
          ),
        for (final name in missing)
          Pane(
            name,
            status: 'not connected',
            children: [
              _form([
                for (final way in _midiWays.keys)
                  _MidiNumber(connection, way, {name}),
              ]),
            ],
          ),
      ],
    );
  }
}

const _midiWays = {'outputs': 'Output number', 'inputs': 'Input number'};

/// The number by which consoles know a MIDI device. The server has the names
/// by number.
class _MidiNumber extends Setting {
  _MidiNumber(ServerConnection connection, this.way, this.names)
    : super(connection, '/$way/midi/ports');

  /// `inputs` or `outputs`.
  final String way;

  /// What the server may call the device; the first is its id.
  final Set<String> names;

  Map<String, Object?> _in(Object? ports) =>
      ports is Map<String, Object?> ? ports : const {};

  List<String> _numbers(Object? ports) => [
    for (final MapEntry(key: number, value: name) in _in(ports).entries)
      if (names.contains(name)) number,
  ];

  @override
  String get id => '$path ${names.first}';

  @override
  String get title => _midiWays[way]!;

  @override
  String get hint => 'not used';

  @override
  Map<String, Object?> get schema => const {
    'type': 'integer',
    'minimum': 0,
    'maximum': 255,
    'description':
        'Consoles use this number for the device; empty: it is not used. Give '
        'it the same number as input and as output.',
  };

  @override
  Object? get value => switch (_numbers(super.value)) {
    [final number, ...] => int.tryParse(number),
    _ => null,
  };

  @override
  String? get waiting {
    for (final entry in objects(trees?['/info/config/pending_restart'])) {
      if (entry['path'] != path) continue;
      final running = _numbers(entry['running']);
      if (sameJson(running, _numbers(super.value))) return null;
      return running.isEmpty ? 'not used' : running.join(', ');
    }
    return null;
  }

  @override
  Object? patch(Object? before, Object? after) {
    final user = _in(super.value)['$after'];
    if (user != null && !names.contains(user)) {
      throw ApiError('$user has the number $after already.');
    }
    return patchAt(path, {
      for (final old in _numbers(super.value)) old: null,
      if (after != null) '$after': names.first,
    });
  }
}

/// Adds an OSC target to the setting at [path]: a button that becomes a field
/// for the address.
class _AddTarget extends StatefulWidget {
  const _AddTarget(this.connection, this.path);

  final ServerConnection connection;
  final String path;

  @override
  State<_AddTarget> createState() => _AddTargetState();
}

class _AddTargetState extends State<_AddTarget> {
  final _address = TextEditingController();
  var _open = false;
  String? _error;

  @override
  void dispose() {
    _address.dispose();
    super.dispose();
  }

  void _close() => setState(() {
    _address.clear();
    _error = null;
    _open = false;
  });

  Future<void> _add() async {
    final address = _address.text.trim();
    final targets = widget.connection.last?['/cfg${widget.path}'];
    String? error;
    if (address.isEmpty) {
      error = 'Enter the address of the target.';
    } else if (valueAt(targets, '/${escapeKey(address)}') != null) {
      error = 'This target is there already.';
    } else {
      try {
        // The server keeps no entry without a value.
        await widget.connection.patch(widget.path, {
          address: {'bundle': false},
        });
      } on ApiError catch (refused) {
        error = refused.details.isEmpty
            ? refused.message
            : refused.details.values.join('\n');
      }
    }
    if (!mounted) return;
    if (error == null) return _close();
    setState(() => _error = error);
  }

  @override
  Widget build(BuildContext context) => Padding(
    // In line with the frames of the panes.
    padding: const EdgeInsets.symmetric(vertical: 6),
    child: _open
        ? Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: TextField(
                  controller: _address,
                  autofocus: true,
                  decoration: framed(
                    'Address and port of the target',
                    hint: '10.0.0.7:8000',
                    error: _error,
                  ),
                  onSubmitted: (_) => _add(),
                ),
              ),
              const SizedBox(width: 8),
              TextButton(onPressed: _close, child: const Text('Cancel')),
              FilledButton(onPressed: _add, child: const Text('Add')),
            ],
          )
        : Align(
            alignment: Alignment.centerLeft,
            child: OutlinedButton.icon(
              onPressed: () => setState(() => _open = true),
              icon: const Icon(Icons.add),
              label: const Text('Add target'),
            ),
          ),
  );
}

/// Takes an entry out of the settings.
class _Remove extends StatelessWidget {
  const _Remove(
    this.connection,
    this.edits,
    this.path, {
    this.label = 'Remove its settings',
  });

  final ServerConnection connection;
  final SettingsEdits edits;
  final String path;
  final String label;

  @override
  Widget build(BuildContext context) => Align(
    alignment: Alignment.centerLeft,
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 8),
      child: TextButton.icon(
        icon: const Icon(Icons.delete_outline),
        label: Text(label),
        onPressed: () => tryChange(context, () async {
          await connection.patch(path, null);
          edits.forget(path);
        }),
      ),
    ),
  );
}

/// A time of the server in the time zone of the user.
String localTime(Object? time) =>
    DateTime.tryParse('$time')?.toLocal().toString().split('.').first ?? '';

/// What an output did with its packets.
String packets(Object? counters) {
  int of(String name) => switch (valueAt(counters, '/$name')) {
    final int count => count,
    _ => 0,
  };
  return [
    '${of('applied')} taken',
    '${of('rejected')} refused',
    if (of('send_errors') > 0) '${of('send_errors')} not sent',
  ].join(', ');
}
