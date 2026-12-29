import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/src/server_trees.dart';
import 'package:wsc_server_config/src/signal_flow.dart';

FlowState flow({
  Map<String, Object?> cfg = const {},
  Map<String, Object?> info = const {},
}) => FlowState(ServerTrees({'cfg': cfg, 'info': info}));

Link link(Part from, Part to) =>
    links.singleWhere((link) => link.from == from && link.to == to);

void main() {
  test('each setting belongs to the part that fits best', () {
    expect(Part.of('/outputs/artnet/poll_interval'), Part.artnet);
    expect(Part.of('/limits/artnet_nodes'), Part.artnetNodes);
    expect(Part.of('/limits/rdmnet_commands'), Part.rdm);
    expect(Part.of('/outputs/wsc/next'), Part.relay);
    expect(Part.of('/server/name'), Part.server);
    // One that a later server brings.
    expect(Part.of('/later/setting'), Part.server);
  });

  test('a part lists its settings', () {
    final state = flow(
      cfg: {
        'outputs': {
          'artnet': {
            'merge': 'htp',
            'universes': {
              '3': {'max_rate': 20},
            },
          },
          'osc': {'max_rate': 250},
        },
        'limits': {'artnet_nodes': 7},
      },
    );
    expect(state.settings(Part.artnet), {
      '/outputs/artnet/merge': 'htp',
      '/outputs/artnet/universes': {
        '3': {'max_rate': 20},
      },
    });
    expect(state.settings(Part.artnetNodes), {'/limits/artnet_nodes': 7});
  });

  test('a route links the sACN input to the output it names', () {
    final state = flow(
      cfg: {
        'inputs': {
          'sacn': {
            'routes': ['1:2', '7:dmx512/3@10.0.0.9:6454'],
          },
        },
        'usb_dmx': {
          'devices': {'EN1': <String, Object?>{}},
        },
      },
    );
    expect(state.isActive(link(Part.sacnInput, Part.sacn)), isTrue);
    expect(state.isActive(link(Part.sacnInput, Part.dmx512)), isTrue);
    expect(state.isActive(link(Part.sacnInput, Part.artnet)), isFalse);
    expect(state.status(Part.sacnInput), '2 routes, 0 sources found');
  });

  test('shows what runs, not what waits for a restart', () {
    final state = flow(
      cfg: {
        'outputs': {
          'artnet': {'enabled': false, 'merge': 'htp', 'max_rate': 44},
          'wsc': {'next': ''},
        },
      },
      info: {
        'config': {
          'pending_restart': [
            {
              'path': '/outputs/artnet/enabled',
              'saved': false,
              'running': true,
            },
          ],
        },
      },
    );
    expect(state.isOn(Part.artnet), isTrue);
    expect(state.status(Part.artnet), 'htp, up to 44 Hz');
    expect(state.waits(Part.artnet), isTrue);
    expect(state.waits(Part.sacn), isFalse);
    expect(state.isActive(link(Part.consoles, Part.relay)), isFalse);
  });

  test('hides what is switched off, with its links', () {
    final state = flow(
      cfg: {
        'inputs': {
          'sacn': {'enabled': false},
        },
        'outputs': {
          'sacn': {'enabled': false},
          'artnet': {'enabled': false},
          'rdm': {'enabled': false},
        },
      },
    );
    expect(Part.values.where(state.isHidden), [
      Part.sacnInput,
      Part.sacn,
      Part.artnet,
      Part.rdm,
      Part.sacnReceivers,
      Part.artnetNodes,
    ]);
    for (final link in state.shown) {
      expect(state.isHidden(link.from) || state.isHidden(link.to), isFalse);
    }
    // An older server has no switch for sACN.
    expect(Part.values.where(flow().isHidden), isEmpty);
  });

  test('RDM reaches the gateways of an Art-Net output with RDM', () {
    for (final (artnet, rdm) in [
      (<String, Object?>{'enabled': true}, true),
      (<String, Object?>{'enabled': true, 'rdm': false}, false),
      (<String, Object?>{'enabled': false}, false),
    ]) {
      final state = flow(
        cfg: {
          'outputs': {
            'artnet': artnet,
            'rdm': {'enabled': true},
          },
        },
      );
      expect(state.isActive(link(Part.rdm, Part.artnetNodes)), rdm);
      // None is set up.
      expect(state.isActive(link(Part.rdm, Part.usbDevices)), isFalse);
    }
  });

  test('passes on to servers that were found, and to the next one', () {
    final found = flow(
      info: {
        'peers': [
          {'id': 'a'},
        ],
      },
    );
    expect(found.status(Part.relay), 'to 1 server');
    expect(found.isActive(link(Part.relay, Part.peers)), isTrue);
    final next = flow(
      cfg: {
        'outputs': {
          'wsc': {'next': 'ws://10.0.0.2:4515'},
        },
      },
    );
    expect(next.status(Part.relay), 'next: ws://10.0.0.2:4515');
    expect(next.isActive(link(Part.consoles, Part.relay)), isTrue);
  });

  for (final width in [360.0, 1200.0]) {
    testWidgets('a tap shows the links and settings, $width wide', (
      tester,
    ) async {
      tester.view.physicalSize = Size(width, 1600);
      tester.view.devicePixelRatio = 1;
      addTearDown(tester.view.reset);
      await tester.pumpWidget(
        const MaterialApp(
          home: Material(
            child: SingleChildScrollView(
              child: SignalFlow(
                ServerTrees({
                  'cfg': {
                    'inputs': {
                      'sacn': {'routes': <Object?>[]},
                    },
                  },
                }),
              ),
            ),
          ),
        ),
      );
      expect(find.text('Consoles'), findsOneWidget);
      await tester.tap(find.text('sACN input'));
      await tester.pump();
      expect(
        find.textContaining('sACN input to Art-Net (off): A route'),
        findsOneWidget,
      );
      expect(find.text('/inputs/sacn/routes: []'), findsOneWidget);
      await tester.tap(find.text('sACN input').first);
      await tester.pump();
      expect(find.textContaining('Tap a box'), findsOneWidget);
    });
  }

  testWidgets('the boxes grow with the text', (tester) async {
    await tester.pumpWidget(
      MaterialApp(
        home: MediaQuery(
          data: const MediaQueryData(textScaler: TextScaler.linear(2)),
          child: Scaffold(
            body: SingleChildScrollView(
              child: SignalFlow(ServerTrees(const {'cfg': {}, 'info': {}})),
            ),
          ),
        ),
      ),
    );
    expect(tester.takeException(), isNull);
  });
}
