import 'dart:convert';
import 'dart:math' as math;

import 'package:material_ui/material_ui.dart';

import 'server_trees.dart';

/// A part of the server, or what it talks to: a box of the diagram, with the
/// settings that belong to it.
enum Part {
  consoles('Consoles', 0, 0, [
    '/limits/connections',
    '/limits/idle_timeout',
    '/server/keepalive_id',
  ]),
  sacnInput('sACN input', 0, 3, ['/inputs/sacn', '/limits/sacn_']),
  // Also what no other part names, so that a new setting is not lost.
  server('This server', 0, 7, ['/']),
  relay('Passed on', 1, 0, ['/outputs/wsc', '/limits/next_hop']),
  feedback('Feedback', 1, 1, ['/feedback', '/limits/feedback_']),
  osc('OSC', 1, 2, ['/outputs/osc', '/inputs/osc', '/limits/osc_path_length']),
  midi('MIDI', 1, 3, ['/outputs/midi', '/inputs/midi']),
  sacn('sACN', 1, 4, [
    '/outputs/sacn',
    '/limits/streams',
    '/limits/universe_sources',
    '/limits/stream_counters',
  ]),
  artnet('Art-Net', 1, 5, ['/outputs/artnet']),
  dmx512('USB DMX', 1, 6, ['/outputs/dmx512']),
  rdm('RDM', 1, 7, ['/outputs/rdm', '/limits/rdm']),
  peers('Other servers', 2, 0, []),
  oscDevices('OSC devices', 2, 2, ['/discovery/osc_']),
  midiDevices('MIDI devices', 2, 3, []),
  sacnReceivers('sACN receivers', 2, 4, []),
  artnetNodes('Art-Net nodes', 2, 5, ['/limits/artnet_nodes']),
  usbDevices('USB DMX devices', 2, 6, ['/usb_dmx']);

  const Part(this.title, this.column, this.row, this.settings);

  final String title;
  final int column;
  final int row;

  /// What the paths of its settings start with.
  final List<String> settings;

  /// The part that the setting at [path] belongs to: the closest match.
  static Part of(String path) {
    var best = server;
    var length = 0;
    for (final part in values) {
      for (final start in part.settings) {
        if (start.length > length && path.startsWith(start)) {
          best = part;
          length = start.length;
        }
      }
    }
    return best;
  }
}

enum LinkKind { signal, feedback, rdm }

/// That one part passes something on to another.
class Link {
  const Link(this.from, this.to, this.text, {this.kind = LinkKind.signal});

  final Part from;
  final Part to;
  final String text;
  final LinkKind kind;
}

const _toUniverses =
    'Levels from the consoles. Sources of the same universe are merged.';
const _toMessages =
    'Cues and parameters from the consoles. The map turns them into the '
    'messages that the devices know.';

const links = [
  Link(Part.consoles, Part.sacn, _toUniverses),
  Link(Part.consoles, Part.artnet, _toUniverses),
  Link(Part.consoles, Part.dmx512, _toUniverses),
  Link(Part.consoles, Part.osc, _toMessages),
  Link(Part.consoles, Part.midi, _toMessages),
  Link(
    Part.consoles,
    Part.rdm,
    'Consoles read and set the parameters of RDM devices.',
    kind: LinkKind.rdm,
  ),
  Link(
    Part.consoles,
    Part.relay,
    'What this server cannot send itself, such as Art-Net when it is off '
    'here.',
  ),
  Link(
    Part.sacnInput,
    Part.sacn,
    'A route is one more source of its output, merged with the consoles.',
  ),
  Link(
    Part.sacnInput,
    Part.artnet,
    'A route is one more source of its output, merged with the consoles.',
  ),
  Link(
    Part.sacnInput,
    Part.dmx512,
    'A route is one more source of its output, merged with the consoles.',
  ),
  Link(Part.sacn, Part.sacnReceivers, 'Universes to the network.'),
  Link(Part.artnet, Part.artnetNodes, 'Universes to the network.'),
  Link(
    Part.dmx512,
    Part.usbDevices,
    'The output says how a universe is sent, the device which one it plays.',
  ),
  Link(Part.osc, Part.oscDevices, 'OSC messages.'),
  Link(Part.midi, Part.midiDevices, 'MIDI messages.'),
  Link(
    Part.relay,
    Part.peers,
    'Each target goes to a server that was found and reaches it, or else to '
    'the next server, if one is set.',
  ),
  Link(
    Part.rdm,
    Part.artnetNodes,
    'RDM devices behind Art-Net gateways.',
    kind: LinkKind.rdm,
  ),
  Link(
    Part.rdm,
    Part.usbDevices,
    'RDM devices behind USB DMX devices. Each of these can switch RDM off '
    'for itself.',
    kind: LinkKind.rdm,
  ),
  Link(
    Part.oscDevices,
    Part.feedback,
    'OSC messages from devices, at the port of the OSC input.',
    kind: LinkKind.feedback,
  ),
  Link(
    Part.midiDevices,
    Part.feedback,
    'MIDI messages from devices. A device has the same number as input and '
    'as output, so that consoles know it again.',
    kind: LinkKind.feedback,
  ),
  Link(
    Part.feedback,
    Part.consoles,
    'The routes say which console gets which feedback.',
    kind: LinkKind.feedback,
  ),
];

/// What the diagram shows of a server: the values it runs with, not those
/// that wait for a restart.
class FlowState {
  FlowState(this._trees)
    : _pending = {
        if (_trees['/info/config/pending_restart'] case final List list)
          for (final entry in list.whereType<Map<String, Object?>>())
            '${entry['path']}': entry['running'],
      };

  final ServerTrees _trees;
  final Map<String, Object?> _pending;

  /// The value of the setting at [path] that is in use.
  Object? running(String path) =>
      _pending.containsKey(path) ? _pending[path] : _trees['/cfg$path'];

  /// Whether a setting of [part] waits for a restart.
  bool waits(Part part) => _pending.keys.any((path) => Part.of(path) == part);

  /// The settings of [part] by path, with the values in use.
  Map<String, Object?> settings(Part part) {
    final found = <String, Object?>{};
    void add(String path, Object? value, int depth) {
      if (depth > 0 && value is Map<String, Object?>) {
        value.forEach((key, member) => add('$path/$key', member, depth - 1));
      } else if (Part.of(path) == part) {
        found[path] = running(path);
      }
    }

    final cfg = _trees['/cfg'];
    if (cfg is Map<String, Object?>) {
      cfg.forEach((key, value) {
        // A setting is one level deeper where there is one node per protocol.
        add('/$key', value, key == 'outputs' || key == 'inputs' ? 2 : 1);
      });
    }
    return found;
  }

  /// Whether the user switched [part] off: then nothing shows it.
  bool isHidden(Part part) => switch (part) {
    Part.sacnInput => running('/inputs/sacn/enabled') == false,
    Part.sacn ||
    Part.sacnReceivers => running('/outputs/sacn/enabled') == false,
    Part.artnet ||
    Part.artnetNodes => running('/outputs/artnet/enabled') == false,
    Part.rdm => running('/outputs/rdm/enabled') == false,
    _ => false,
  };

  /// The links between parts that are not hidden.
  Iterable<Link> get shown =>
      links.where((link) => !isHidden(link.from) && !isHidden(link.to));

  /// Whether [part] takes part: is on, and has something to do.
  bool isOn(Part part) => switch (part) {
    Part.sacnInput => !isHidden(part) && _routes.isNotEmpty,
    Part.sacn || Part.sacnReceivers => !isHidden(part),
    Part.artnet || Part.artnetNodes => !isHidden(part),
    Part.dmx512 || Part.usbDevices => _size('/usb_dmx/devices') > 0,
    Part.midi => _size('/outputs/midi/ports') > 0,
    Part.midiDevices => isOn(Part.midi) || _size('/inputs/midi/ports') > 0,
    Part.rdm => running('/outputs/rdm/enabled') == true,
    Part.relay || Part.peers => _next.isNotEmpty || _peers > 0,
    _ => true,
  };

  bool isActive(Link link) => switch ((link.from, link.to)) {
    (Part.sacnInput, final output) =>
      _routedTo.contains(output.name) && isOn(output),
    (Part.oscDevices, _) => (running('/inputs/osc/port') ?? 0) != 0,
    (Part.midiDevices, _) => _size('/inputs/midi/ports') > 0,
    (Part.rdm, Part.artnetNodes) => _artnetRdm,
    (final from, final to) => isOn(from) && isOn(to),
  };

  /// A few words about [part] now.
  String status(Part part) => switch (part) {
    Part.sacnInput =>
      '${_count(_routes.length, 'route')}, '
          '${_count(_found('sacn'), 'source')} found',
    Part.consoles => '${_length(_trees['/info/sessions'])} connected',
    Part.server => switch (running('/server/interfaces')) {
      final List<Object?> names when names.isNotEmpty => names.join(', '),
      _ => 'all networks',
    },
    Part.sacn => _universes('sacn'),
    Part.artnet => _universes('artnet'),
    Part.dmx512 => isOn(part) ? _universes('dmx512') : 'no universes set',
    Part.osc => _count(_length(running('/outputs/osc/map')), 'map entry'),
    Part.midi =>
      '${_count(_size('/outputs/midi/ports'), 'port')}, '
          '${_count(_length(running('/outputs/midi/map')), 'map entry')}',
    Part.rdm => _count(_found('rdm'), 'device'),
    Part.relay => switch ((_peers, _next)) {
      (0, '') => 'no other server',
      (final n, '') => 'to ${_count(n, 'server')}',
      (_, final next) => 'next: $next',
    },
    Part.feedback => _count(_length(running('/feedback/routes')), 'route'),
    Part.sacnReceivers => 'on the network',
    Part.artnetNodes => '${_found('artnet')} found',
    Part.usbDevices => '${_found('dmx512')} found',
    Part.oscDevices => '${_found('osc')} found',
    Part.midiDevices => '${_found('midi')} found',
    Part.peers => '$_peers found',
  };

  bool get _artnetRdm =>
      isOn(Part.rdm) &&
      isOn(Part.artnet) &&
      running('/outputs/artnet/rdm') != false;

  int get _peers => _length(_trees['/info/peers']);

  String get _next => '${running('/outputs/wsc/next') ?? ''}';

  List<Object?> get _routes => switch (running('/inputs/sacn/routes')) {
    final List<Object?> routes => routes,
    _ => const [],
  };

  // The outputs that a route <in>:[<output>/]<out> names.
  Set<String> get _routedTo => {
    for (final route in _routes)
      switch ('$route'.split('@').first.split(':').last.split('/')) {
        [final output, _] => output,
        _ => 'sacn',
      },
  };

  String _universes(String output) => [
    if (running('/outputs/$output/merge') case final String merge) merge,
    if (running('/outputs/$output/max_rate') case final num rate)
      'up to $rate Hz',
  ].join(', ');

  int _found(String protocol) => _length(_trees['/info/$protocol/devices']);

  int _size(String path) => switch (running(path)) {
    final Map<String, Object?> map => map.length,
    _ => 0,
  };

  static int _length(Object? list) => list is List ? list.length : 0;

  static String _count(int n, String what) => n == 1
      ? '1 $what'
      : '$n ${what.endsWith('y') ? '${what.substring(0, what.length - 1)}ie' : what}s';
}

/// How the parts of a server work together, as it runs now. A tap on a part
/// shows its links and settings.
class SignalFlow extends StatefulWidget {
  const SignalFlow(this.trees, {super.key});

  final ServerTrees trees;

  @override
  State<SignalFlow> createState() => _SignalFlowState();
}

class _SignalFlowState extends State<SignalFlow> {
  static const _gap = 16.0;

  Part? _selected;

  @override
  Widget build(BuildContext context) {
    final state = FlowState(widget.trees);
    final colors = Theme.of(context).colorScheme;
    final selected = switch (_selected) {
      final part? when !state.isHidden(part) => part,
      _ => null,
    };
    // Two lines of text, which the user may have enlarged.
    final boxHeight = math.max(
      52.0,
      MediaQuery.textScalerOf(context).scale(40),
    );
    final rowHeight = boxHeight + _gap;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        LayoutBuilder(
          builder: (context, constraints) {
            final width = constraints.maxWidth.clamp(620.0, 1000.0);
            final box = Size(width * 0.25, boxHeight);
            Rect place(Part part) =>
                Offset(
                  part.column * (width - box.width) / 2,
                  part.row * rowHeight,
                ) &
                box;
            return SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              child: SizedBox(
                width: width,
                height: 7 * rowHeight + boxHeight,
                child: CustomPaint(
                  painter: _LinkPainter(state, selected, place, colors),
                  child: Stack(
                    children: [
                      for (final part in Part.values)
                        if (!state.isHidden(part))
                          Positioned.fromRect(
                            rect: place(part),
                            child: _box(part, state, colors),
                          ),
                    ],
                  ),
                ),
              ),
            );
          },
        ),
        const SizedBox(height: 16),
        if (selected == null)
          const Text('Tap a box to see how it works with the others.')
        else
          _Details(selected, state),
      ],
    );
  }

  Widget _box(Part part, FlowState state, ColorScheme colors) {
    final on = state.isOn(part);
    final text = Theme.of(context).textTheme;
    final color = on ? colors.onSurface : colors.onSurfaceVariant;
    return Semantics(
      selected: part == _selected,
      child: Material(
        color: on ? colors.surfaceContainerHighest : colors.surface,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(8),
          side: part == _selected
              ? BorderSide(color: colors.primary, width: 3)
              : BorderSide(color: on ? colors.outline : colors.outlineVariant),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: () =>
              setState(() => _selected = part == _selected ? null : part),
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 10),
            child: Row(
              children: [
                Expanded(
                  child: Column(
                    mainAxisAlignment: MainAxisAlignment.center,
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      for (final (line, style) in [
                        (part.title, text.titleSmall),
                        (state.status(part), text.bodySmall),
                      ])
                        Text(
                          line,
                          style: style?.copyWith(color: color),
                          maxLines: 1,
                          overflow: TextOverflow.ellipsis,
                        ),
                    ],
                  ),
                ),
                if (state.waits(part))
                  Tooltip(
                    message: 'Has settings that wait for a restart',
                    child: Icon(
                      Icons.restart_alt,
                      size: 18,
                      color: colors.error,
                      semanticLabel: 'waits for a restart',
                    ),
                  ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

/// What the lines of [SignalFlow] mean.
class FlowLegend extends StatelessWidget {
  const FlowLegend(this.trees, {super.key});

  final ServerTrees trees;

  @override
  Widget build(BuildContext context) {
    final colors = Theme.of(context).colorScheme;
    return Wrap(
      spacing: 24,
      children: [
        for (final (kind, name) in const [
          (LinkKind.signal, 'to the devices'),
          (LinkKind.feedback, 'back to the consoles'),
          (LinkKind.rdm, 'RDM, both ways'),
        ])
          if (kind != LinkKind.rdm || !FlowState(trees).isHidden(Part.rdm))
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                CustomPaint(
                  size: const Size(40, 12),
                  painter: _LegendPainter(kind, colors),
                ),
                const SizedBox(width: 8),
                Text(name),
              ],
            ),
        const Text('Pale: not set up'),
      ],
    );
  }
}

/// The links and the settings of a part.
class _Details extends StatelessWidget {
  const _Details(this.part, this.state);

  final Part part;
  final FlowState state;

  @override
  Widget build(BuildContext context) {
    final text = Theme.of(context).textTheme;
    final settings = state.settings(part);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(part.title, style: text.titleMedium),
        for (final link in state.shown)
          if (link.from == part || link.to == part)
            Padding(
              padding: const EdgeInsets.only(top: 6),
              child: Text(
                '${link.from.title} to ${link.to.title}'
                '${state.isActive(link) ? '' : ' (off)'}: ${link.text}',
              ),
            ),
        if (settings.isNotEmpty) ...[
          const SizedBox(height: 12),
          Text('Settings in use', style: text.titleSmall),
          for (final MapEntry(key: path, :value) in settings.entries)
            Padding(
              padding: const EdgeInsets.only(top: 2),
              child: Text(
                '$path: ${jsonEncode(value)}',
                maxLines: 3,
                overflow: TextOverflow.ellipsis,
              ),
            ),
        ],
      ],
    );
  }
}

Color _colorOf(LinkKind kind, ColorScheme colors) => switch (kind) {
  LinkKind.signal => colors.primary,
  LinkKind.feedback => colors.tertiary,
  LinkKind.rdm => colors.secondary,
};

/// Draws [path] with an arrow at its end; each kind has its own dashes, for
/// those who do not see the colors.
void _drawLink(Canvas canvas, Path path, LinkKind kind, Color color, double w) {
  final line = Paint()
    ..color = color
    ..strokeWidth = w
    ..strokeCap = StrokeCap.round
    ..style = PaintingStyle.stroke;
  final (dash, gap) = switch (kind) {
    LinkKind.signal => (double.infinity, 0.0),
    LinkKind.feedback => (8.0, 6.0),
    LinkKind.rdm => (1.0, 5.0),
  };
  for (final metric in path.computeMetrics()) {
    final end = metric.length - 6; // under the arrow
    for (var at = 0.0; at < end; at += dash + gap) {
      canvas.drawPath(metric.extractPath(at, math.min(at + dash, end)), line);
    }
    final tip = metric.getTangentForOffset(metric.length);
    if (tip == null) continue;
    final back = tip.vector * 9;
    final side = Offset(-tip.vector.dy, tip.vector.dx) * 4.5;
    canvas.drawPath(
      Path()..addPolygon([
        tip.position,
        tip.position - back + side,
        tip.position - back - side,
      ], true),
      Paint()..color = color,
    );
  }
}

class _LinkPainter extends CustomPainter {
  _LinkPainter(this.state, this.selected, this.place, this.colors);

  final FlowState state;
  final Part? selected;
  final Rect Function(Part) place;
  final ColorScheme colors;

  @override
  void paint(Canvas canvas, Size size) {
    bool isSelected(Link link) => link.from == selected || link.to == selected;
    // The pale ones first: the others cross over them.
    int rank(Link link) =>
        (isSelected(link) ? 2 : 0) + (state.isActive(link) ? 1 : 0);
    for (final link in [...state.shown]..sort((a, b) => rank(a) - rank(b))) {
      final from = place(link.from);
      final to = place(link.to);
      final right = to.left > from.left;
      // Those that go back leave and arrive lower, next to the others.
      final shift = Offset(0, right ? -6 : 12);
      final start = (right ? from.centerRight : from.centerLeft) + shift;
      final end = (right ? to.centerLeft : to.centerRight) + shift;
      final bend = Offset((end.dx - start.dx) / 2, 0);
      final path = Path()
        ..moveTo(start.dx, start.dy)
        ..cubicTo(
          start.dx + bend.dx,
          start.dy,
          end.dx - bend.dx,
          end.dy,
          end.dx,
          end.dy,
        );
      final active = state.isActive(link);
      final color = active
          ? _colorOf(link.kind, colors)
          : colors.outlineVariant;
      _drawLink(
        canvas,
        path,
        link.kind,
        selected == null || isSelected(link)
            ? color
            : color.withValues(alpha: 0.2),
        isSelected(link) ? 3 : 1.5,
      );
    }
  }

  @override
  bool shouldRepaint(_LinkPainter old) => true; // rebuilt only on a change
}

class _LegendPainter extends CustomPainter {
  const _LegendPainter(this.kind, this.colors);

  final LinkKind kind;
  final ColorScheme colors;

  @override
  void paint(Canvas canvas, Size size) => _drawLink(
    canvas,
    Path()
      ..moveTo(0, size.height / 2)
      ..lineTo(size.width, size.height / 2),
    kind,
    _colorOf(kind, colors),
    2,
  );

  @override
  bool shouldRepaint(_LegendPainter old) =>
      old.kind != kind || old.colors != colors;
}
