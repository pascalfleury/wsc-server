import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/src/panes.dart';
import 'package:wsc_server_config/src/server_connection.dart';
import 'package:wsc_server_config/src/server_trees.dart';
import 'package:wsc_server_config/src/settings.dart';
import 'package:wsc_server_config/src/value_field.dart';
import 'package:wsc_server_config/wsc_server_config.dart';

import 'fake_server.dart';

void main() {
  late FakeServer server;
  setUp(() => server = FakeServer());

  Future<void> show(WidgetTester tester, {double width = 1200}) async {
    tester.view.physicalSize = Size(width, 6000);
    tester.view.devicePixelRatio = 1;
    addTearDown(tester.view.reset);
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: WscServerConfig(
            server: Uri.parse('http://10.0.0.1:4516'),
            newClient: server.client,
          ),
        ),
      ),
    );
    await settle(tester);
  }

  Future<void> open(WidgetTester tester, String tab) async {
    await tester.tap(find.widgetWithText(Tab, tab));
    await settle(tester);
  }

  /// The form that has the setting, and its fields.
  Finder form(String path) => find.byWidgetPredicate(
    (widget) =>
        widget is SettingsForm &&
        widget.settings.any((setting) => setting.path == path),
  );

  Finder field(String path) => find.byWidgetPredicate(
    (widget) => widget is ValueField && widget.path == path,
  );

  Finder input(String path) =>
      find.descendant(of: field(path), matching: find.byType(TextField));

  /// Of the dialog, if one is open, else that of all tabs.
  Future<void> press(WidgetTester tester, String button) async {
    await tester.tap(find.text(button).last);
    await settle(tester);
  }

  Future<void> apply(WidgetTester tester) => press(tester, 'Apply');

  Finder box(String path, String title) => find.descendant(
    of: form(path),
    matching: find.byWidgetPredicate(
      (widget) => widget is Checkbox && widget.semanticLabel == title,
    ),
  );

  Set<String> shown(WidgetTester tester) => {
    for (final form in tester.widgetList<SettingsForm>(
      find.byType(SettingsForm),
    ))
      for (final setting in form.settings)
        if (setting is SendingSettings)
          for (final row in setting.rows)
            for (final inside in row) inside.path
        else if (setting is UniverseSettings)
          ...setting.paths
        else
          setting.path,
  };

  void addInfo(String path, Object? value) => server.trees =
      mergePatch(server.trees, patchAt('/info$path', value))!
          as Map<String, Object?>;

  for (final width in [500.0, 1200.0]) {
    testWidgets('each setting has a place, $width wide', (tester) async {
      server.change({
        'outputs': {
          'rdm': {'enabled': true},
        },
      });
      await show(tester, width: width);
      final found = {'/server/name'}; // in the title bar
      for (final tab in ['DMX', 'OSC', 'MIDI', 'WSC']) {
        await open(tester, tab);
        expect(shown(tester), isNotEmpty, reason: tab);
        // Numbers are for the status.
        for (final text in ['taken', 'dropped', 'entries', 'connected']) {
          expect(find.textContaining(text), findsNothing, reason: tab);
        }
        found.addAll(shown(tester));
      }
      await tester.tap(find.byTooltip('Settings of the server'));
      await settle(tester);
      found.addAll(shown(tester));

      // Each target has a pane; a button adds one.
      found.add('/outputs/osc/targets');
      final settings = <String>{};
      void collect(Object? schema, String path) {
        final properties = valueAt(schema, '/properties');
        if (properties is Map<String, Object?>) {
          properties.forEach((key, value) => collect(value, '$path/$key'));
        } else {
          settings.add(path);
        }
      }

      collect(server.trees['schema'], '');
      expect(settings.length, greaterThan(60));
      expect(settings.difference(found), isEmpty);
    });
  }

  testWidgets('a protocol that is off has only its switch', (tester) async {
    server.change({
      'inputs': {
        'sacn': {'enabled': false},
      },
      'outputs': {
        'sacn': {'enabled': false},
        'artnet': {'enabled': false},
      },
    });
    addInfo('/artnet/devices', [
      {'name': 'Node 1'},
    ]);
    await show(tester);
    await open(tester, 'Status');
    for (final text in ['sACN', 'Art-Net', 'RDM', 'sACN input']) {
      expect(find.text(text), findsNothing, reason: text);
    }
    expect(find.text('USB DMX'), findsWidgets);
    await open(tester, 'DMX');
    for (final text in ['sACN', 'Art-Net', 'RDM settings', 'Node 1']) {
      expect(find.text(text), findsNothing, reason: text);
    }
    expect(find.textContaining('Enable'), findsNothing);
    await open(tester, 'WSC');
    expect(field('/limits/sacn_sources'), findsNothing);
    for (final text in ['sACN', 'sACN input', 'Art-Net', 'RDM']) {
      expect(
        find.descendant(
          of: find.widgetWithText(Pane, 'Enabled Protocols'),
          matching: find.text(text),
        ),
        findsOneWidget,
        reason: text,
      );
    }
    Finder slider(String title) => find.descendant(
      of: find.ancestor(of: find.text(title), matching: find.byType(Row)).first,
      matching: find.byType(Switch),
    );
    // The input at the left, the outputs at the right.
    final input = tester.getCenter(slider('sACN input'));
    final sacn = tester.getCenter(slider('sACN'));
    final artnet = slider('Art-Net');
    expect(input.dx, lessThan(sacn.dx));
    expect(tester.getCenter(artnet).dx, sacn.dx);
    expect(tester.getCenter(artnet).dy, greaterThan(sacn.dy));
    expect(
      tester.getCenter(slider('RDM')).dy,
      greaterThan(tester.getCenter(artnet).dy),
    );
    expect(find.bySemanticsLabel('Art-Net'), findsWidgets);
    await tester.tap(artnet);
    await settle(tester);
    await apply(tester);
    expect(server.changes.single.$3, {
      'outputs': {
        'artnet': {'enabled': true},
      },
    });
    await open(tester, 'DMX');
    expect(find.text('Node 1'), findsOneWidget);
    expect(field('/limits/artnet_nodes'), findsOneWidget);
  });

  testWidgets('one Apply saves the changes of all tabs together', (
    tester,
  ) async {
    server.change({
      'outputs': {
        'rdm': {'enabled': true},
      },
    });
    await show(tester);
    final button = find.widgetWithText(FilledButton, 'Apply');
    expect(tester.widget<FilledButton>(button).onPressed, isNull);
    expect(find.text('Reset'), findsNothing);
    expect(
      tester.getCenter(button).dy,
      closeTo(tester.getCenter(find.text('Status')).dy, 1),
    );
    await open(tester, 'DMX');
    expect(button, findsOneWidget);
    await tester.tap(box('/outputs/artnet/rdm', 'Enable RDM'));
    await tester.enterText(input('/limits/rdm_devices'), '20');
    await open(tester, 'WSC');
    await tester.enterText(input('/limits/connections'), '0');
    await settle(tester);
    expect(server.changes, isEmpty);
    server.refusal = (
      400,
      {
        'error': {
          'code': 'validation_failed',
          'message': '1 value was rejected',
          'details': [
            {'path': '/limits/connections', 'message': '0 is below 1'},
          ],
        },
      },
    );
    // Also where its field does not show.
    await open(tester, 'OSC');
    await apply(tester);
    expect(
      find.text('1 value was rejected\nConnections Max: 0 is below 1'),
      findsOneWidget,
    );
    await open(tester, 'WSC');
    await tester.enterText(input('/limits/connections'), '9');
    await settle(tester);
    await apply(tester);
    expect(find.textContaining('rejected'), findsNothing);
    expect(server.changes.last.$1, 'PATCH');
    expect(server.changes.last.$2, '/api/v1/cfg');
    expect(server.changes.last.$3, {
      'outputs': {
        'artnet': {'rdm': false},
      },
      'limits': {'rdm_devices': 20, 'connections': 9},
    });
    expect(server.revisions.last, '"7"');
    expect(tester.widget<FilledButton>(button).onPressed, isNull);
    expect(find.text('Reset'), findsNothing);
  });

  testWidgets('how an output sends is one line, edited in a dialog', (
    tester,
  ) async {
    await show(tester);
    await open(tester, 'DMX');
    // USB DMX does not merge.
    expect(find.text('1 to 44 Hz'), findsOneWidget);
    expect(find.text('1 to 44 Hz, merge htp, on loss hold'), findsNWidgets(2));
    await tester.tap(find.byTooltip('Edit the sending of USB DMX'));
    await settle(tester);
    expect(input('/outputs/dmx512/max_rate'), findsOneWidget);
    expect(field('/outputs/dmx512/merge'), findsNothing);
    await tester.tap(find.text('Close'));
    await settle(tester);

    const output = '/outputs/artnet';
    await tester.tap(find.byTooltip('Edit the sending of Art-Net'));
    await settle(tester);
    double x(Finder at) => tester.getTopLeft(at).dx;
    double y(Finder at) => tester.getTopLeft(at).dy;
    final (min, max) = (field('$output/min_rate'), field('$output/max_rate'));
    final (merge, loss) = (
      field('$output/merge'),
      field('$output/loss_action'),
    );
    final partial = box('$output/min_rate', 'Partial DMX');
    expect(y(min), y(max));
    expect(x(min), lessThan(x(max)));
    expect(x(max), lessThan(x(partial)));
    expect(y(merge), y(loss));
    expect(x(merge), lessThan(x(loss)));
    expect(y(min), lessThan(y(merge)));

    await tester.enterText(input('$output/max_rate'), '30');
    await tester.tap(partial);
    await tester.tap(loss);
    await settle(tester);
    await tester.tap(find.text('release').last);
    await settle(tester);
    await apply(tester);
    expect(server.changes.single.$3, {
      'outputs': {
        'artnet': {
          'max_rate': 30,
          'partial_dmx': true,
          'loss_action': 'release',
        },
      },
    });
    expect(find.byType(AlertDialog), findsNothing);
    expect(
      find.text('1 to 30 Hz, partial DMX, merge htp, on loss release'),
      findsOneWidget,
    );

    server.send('/config', {
      'pending_restart': [
        {
          'path': '$output/loss_action',
          'saved': 'release',
          'running': 'hold',
          'api': false,
        },
      ],
    });
    await settle(tester);
    expect(
      find.text('Waits for a restart; now: Loss action hold'),
      findsOneWidget,
    );
    expect(find.byIcon(Icons.sync_problem), findsOneWidget);
  });

  testWidgets('a refused value stays, with the reason', (tester) async {
    await show(tester);
    await open(tester, 'DMX');
    await tester.tap(find.byTooltip('Edit the sending of sACN'));
    await settle(tester);
    const rate = '/outputs/sacn/max_rate';
    await tester.enterText(input(rate), '99');
    await settle(tester);
    expect(
      find.descendant(of: field(rate), matching: find.text('Hz')),
      findsOneWidget,
    );
    server.refusal = (
      400,
      {
        'error': {
          'code': 'validation_failed',
          'message': '1 value was rejected',
          'details': [
            {'path': rate, 'code': 'maximum', 'message': '99 is above 44'},
          ],
        },
      },
    );
    await apply(tester);
    expect(
      find.descendant(of: field(rate), matching: find.text('99 is above 44')),
      findsOneWidget,
    );
    expect(find.text('99'), findsOneWidget);
    await tester.enterText(input(rate), '30');
    await settle(tester);
    await apply(tester);
    expect(find.text('99 is above 44'), findsNothing);
    expect(valueAt(server.changes.last.$3, rate), 30);
  });

  testWidgets('does not replace the change of somebody else unasked', (
    tester,
  ) async {
    await show(tester);
    await open(tester, 'DMX');
    const interval = '/outputs/artnet/poll_interval';
    await tester.enterText(input(interval), '3000');
    server.change({
      'outputs': {
        'artnet': {'poll_interval': 2000},
      },
      'limits': {'artnet_nodes': 7},
    });
    await settle(tester);
    // What nobody edits here follows the server.
    expect(
      find.descendant(
        of: field('/limits/artnet_nodes'),
        matching: find.text('7'),
      ),
      findsOneWidget,
    );
    await apply(tester);
    expect(find.text('It is now: 2000 ms'), findsOneWidget);
    expect(server.changes, isEmpty);
    await apply(tester);
    expect(valueAt(server.changes.single.$3, interval), 3000);
  });

  testWidgets('what is typed stays in other tabs and while the server is '
      'away, until Reset', (tester) async {
    await show(tester);
    await open(tester, 'DMX');
    const interval = '/outputs/artnet/poll_interval';
    await tester.enterText(input(interval), '3000');
    await settle(tester);
    await open(tester, 'WSC');
    unawaited(server.events.close());
    await settle(tester);
    expect(find.textContaining('does not answer'), findsOneWidget);
    await tester.pump(ServerConnection.retryAfter);
    await settle(tester);
    expect(find.textContaining('does not answer'), findsNothing);
    await open(tester, 'DMX');
    tester.view.physicalSize = const Size(500, 5000);
    await settle(tester);
    String typed() =>
        tester.widget<TextField>(input(interval)).controller!.text;
    expect(typed(), '3000');
    await press(tester, 'Reset');
    expect(find.text('Reset'), findsNothing);
    expect(typed(), '2500');
    expect(server.changes, isEmpty);
  });

  testWidgets('the settings of WSC are in the order of use', (tester) async {
    await show(tester);
    await open(tester, 'WSC');
    for (final (row, below) in [
      (
        ['/limits/connections', '/limits/idle_timeout'],
        find.text('Keepalive ID'),
      ),
      (
        ['/limits/sacn_sources', '/limits/sacn_discovered'],
        field('/inputs/sacn/routes'),
      ),
      (
        [
          '/limits/feedback_events',
          '/limits/feedback_params',
          '/limits/feedback_queue',
        ],
        find.byKey(const ValueKey('/feedback/routes')),
      ),
    ]) {
      final places = [for (final path in row) tester.getRect(field(path))];
      for (var i = 1; i < places.length; ++i) {
        expect(places[i].top, places[0].top, reason: row[i]);
        expect(places[i].left, greaterThan(places[i - 1].left));
      }
      expect(
        tester.getRect(below).top,
        greaterThan(places[0].top),
        reason: '$below',
      );
    }
  });

  testWidgets('the next server is one of those found, or an address', (
    tester,
  ) async {
    addInfo('/wsc', {
      'servers': [
        for (final (name, url, connected) in [
          ('desk', 'ws://desk.local:4515', true),
          ('dimmers', 'ws://dimmers.local:4515', false),
          ('', '', false),
        ])
          {
            'name': name,
            'id': name,
            'api': '10.0.0.7:4516',
            'url': url,
            'connected': connected,
          },
      ],
    });
    await show(tester);
    await open(tester, 'WSC');
    const next = '/outputs/wsc/next';
    expect(find.byIcon(Icons.link), findsOneWidget);
    expect(find.byIcon(Icons.link_off), findsNWidgets(2));
    expect(find.text('10.0.0.7:4516'), findsOneWidget);
    final top = tester.getRect(field('/limits/next_hop_silence')).top;
    expect(tester.getRect(find.text('Find peers')).top, closeTo(top, 30));
    expect(tester.getRect(find.text('desk')).top, greaterThan(top));

    final radios = find.byType(Radio<String>);
    String chosen() => tester
        .widget<RadioGroup<String>>(find.byType(RadioGroup<String>))
        .groupValue!;
    String typed() => tester.widget<TextField>(input(next)).controller!.text;
    await tester.tap(radios.at(2));
    await settle(tester);
    expect(typed(), 'ws://dimmers.local:4515');
    // Nobody knows the address of the last one yet.
    await tester.tap(radios.at(3));
    await settle(tester);
    expect(chosen(), 'ws://dimmers.local:4515');
    await tester.enterText(input(next), 'ws://desk.local:4515');
    await settle(tester);
    expect(chosen(), 'ws://desk.local:4515');
    await apply(tester);
    expect(valueAt(server.changes.single.$3, next), 'ws://desk.local:4515');
    await tester.tap(radios.first);
    await settle(tester);
    expect(typed(), '');
  });

  testWidgets('the settings of OSC are in the order of use', (tester) async {
    await show(tester);
    await open(tester, 'OSC');
    Offset at(Finder finder) => tester.getTopLeft(finder);
    final rows = [
      [field('/outputs/osc/max_rate'), field('/outputs/osc/min_rate')],
      [field('/limits/osc_path_length')],
      [field('/discovery/osc_refresh'), field('/discovery/osc_timeout')],
      [field('/inputs/osc/port')],
      [find.text('Map')],
    ];
    var above = 0.0;
    for (final row in rows) {
      expect(at(row.first).dy, greaterThan(above));
      expect(at(row.last).dy, at(row.first).dy);
      if (row.length > 1) {
        expect(at(row.last).dx, greaterThan(at(row.first).dx));
      }
      above = at(row.first).dy;
    }
    for (final name in ['Rate', 'OSCQuery', 'Refresh', 'Timeout']) {
      expect(find.text(name), findsOneWidget);
    }
    expect(find.text('Feedback port'), findsOneWidget);
    // At the right only a button, until there is a target.
    expect(at(find.text('Add target')).dx, greaterThan(600));
    expect(find.byType(Pane), findsOneWidget);
    await tester.enterText(input('/outputs/osc/min_rate'), '2');
    await settle(tester);
    await apply(tester);
    expect(valueAt(server.changes.single.$3, '/outputs/osc'), {'min_rate': 2});
  });

  testWidgets('adds an OSC target, which gets a pane, and removes it', (
    tester,
  ) async {
    await show(tester);
    await open(tester, 'OSC');
    expect(find.text('Targets'), findsNothing);
    await tester.tap(find.text('Add target'));
    await settle(tester);
    const targets = '/outputs/osc/targets';
    final address = find.widgetWithText(
      TextField,
      'Address and port of the target',
    );
    Future<void> add(String text) async {
      await tester.enterText(address, text);
      await tester.tap(find.widgetWithText(FilledButton, 'Add'));
      await settle(tester);
    }

    server.refusal = (
      400,
      {
        'error': {
          'code': 'validation_failed',
          'message': '1 value was rejected',
          'details': [
            {'path': '$targets/desk', 'message': 'desk is no address'},
          ],
        },
      },
    );
    await add('desk');
    expect(find.text('desk is no address'), findsOneWidget);
    await add(' 10.0.0.7:8000 ');
    expect(
      server.changes.last.$3,
      patchAt(targets, {
        '10.0.0.7:8000': {'bundle': false},
      }),
    );
    expect(address, findsNothing);
    expect(find.byKey(const ValueKey('10.0.0.7:8000')), findsOneWidget);

    await tester.tap(find.text('Add target'));
    await settle(tester);
    final before = server.changes.length;
    await add('10.0.0.7:8000');
    expect(find.text('This target is there already.'), findsOneWidget);
    expect(server.changes, hasLength(before));

    await tester.tap(find.byType(Checkbox));
    await settle(tester);
    expect(find.text('Reset'), findsOneWidget);
    await tester.tap(find.text('Remove target'));
    await settle(tester);
    expect(find.byKey(const ValueKey('10.0.0.7:8000')), findsNothing);
    expect(find.text('Reset'), findsNothing);
  });

  testWidgets('a map gets an entry, moves it up and loses one', (tester) async {
    server.change({
      'outputs': {
        'osc': {
          'map': [
            {'message': 'cue', 'address': 'a.b', 'path': '/a'},
          ],
        },
      },
    });
    await show(tester);
    await open(tester, 'OSC');
    const map = '/outputs/osc/map';
    await tester.tap(find.text('Map'));
    await settle(tester);
    await tester.tap(
      find.descendant(of: field(map), matching: find.text('Add')),
    );
    await settle(tester);
    Finder entry(String label) => find.widgetWithText(TextField, label).last;
    await tester.enterText(entry('Address *'), 'x.y');
    await tester.enterText(entry('Path *'), '/x');
    await tester.enterText(entry('Safe value'), '0.5');
    await tester.tap(find.byTooltip('Move up'));
    await settle(tester);
    await apply(tester);
    expect(valueAt(server.changes.last.$3, map), [
      {'address': 'x.y', 'path': '/x', 'safe_value': 0.5},
      {'message': 'cue', 'address': 'a.b', 'path': '/a'},
    ]);
    await tester.tap(find.byTooltip('Remove').first);
    await settle(tester);
    await apply(tester);
    expect(valueAt(server.changes.last.$3, map), hasLength(1));
  });

  testWidgets('an entry with a key of its own is removed with null', (
    tester,
  ) async {
    const universes = '/outputs/sacn/universes';
    server.change(
      patchAt(universes, {
        '3': {'max_rate': 20},
        '4': {'max_rate': 10},
      }),
    );
    await show(tester);
    await open(tester, 'DMX');
    await tester.tap(
      find.descendant(
        of: form(universes),
        matching: find.text('Universes with their own settings'),
      ),
    );
    await settle(tester);
    await tester.tap(find.byTooltip('Remove').first);
    await settle(tester);
    await apply(tester);
    expect(valueAt(server.changes.last.$3, universes), {'3': null});
  });

  testWidgets('all that a universe has of its own is one entry', (
    tester,
  ) async {
    const output = '/outputs/sacn';
    server.change({
      'outputs': {
        'sacn': {
          'universes': {
            '10': {'max_rate': 20},
          },
          'ranges': {
            '3': [
              {'first': 1, 'last': 2, 'merge': 'ltp'},
            ],
          },
          'send_as': {'3': 7},
        },
      },
    });
    await show(tester);
    await open(tester, 'DMX');
    final list = field('$output/universes');
    expect(find.text('2 entries'), findsOneWidget);
    await tester.tap(
      find.descendant(
        of: form('$output/universes'),
        matching: find.text('Universes with their own settings'),
      ),
    );
    await settle(tester);
    // By number, each with all it has.
    String typed(Finder at) => tester.widget<TextField>(at).controller!.text;
    final numbers = find.descendant(
      of: list,
      matching: find.widgetWithText(TextField, 'Universe'),
    );
    expect(typed(numbers.first), '3');
    expect(typed(input('$output/universes/3/send_as')), '7');
    expect(typed(input('$output/universes/3/ranges/0/last')), '2');
    expect(typed(input('$output/universes/10/max_rate')), '20');

    await tester.enterText(input('$output/universes/3/ranges/0/last'), '4');
    await tester.enterText(input('$output/universes/3/max_rate'), '30');
    await tester.enterText(input('$output/universes/10/send_as'), '7');
    server.refusal = (
      400,
      {
        'error': {
          'code': 'validation_failed',
          'message': '1 value was rejected',
          'details': [
            {'path': '$output/send_as/10', 'message': '3 is sent as 7'},
          ],
        },
      },
    );
    await settle(tester);
    await apply(tester);
    expect(
      find.descendant(
        of: field('$output/universes/10/send_as'),
        matching: find.text('3 is sent as 7'),
      ),
      findsOneWidget,
    );
    await tester.enterText(input('$output/universes/10/send_as'), '8');
    await settle(tester);
    await apply(tester);
    expect(server.changes.last.$3, {
      'outputs': {
        'sacn': {
          'universes': {
            '3': {'max_rate': 30},
          },
          'ranges': {
            '3': [
              {'first': 1, 'last': 4, 'merge': 'ltp'},
            ],
          },
          'send_as': {'10': 8},
        },
      },
    });

    // Universe 3 goes from all tables.
    await tester.tap(
      find.descendant(of: list, matching: find.byTooltip('Remove')).first,
    );
    await settle(tester);
    await apply(tester);
    expect(server.changes.last.$3, {
      'outputs': {
        'sacn': {
          'universes': {'3': null},
          'ranges': {'3': null},
          'send_as': {'3': null},
        },
      },
    });

    // One that has nothing would not be kept.
    final before = server.changes.length;
    await tester.tap(find.text('Add universe'));
    await settle(tester);
    await tester.enterText(numbers.last, '12');
    await settle(tester);
    await apply(tester);
    expect(find.text('Nothing is set.'), findsOneWidget);
    expect(server.changes, hasLength(before));
  });

  testWidgets('a USB device gets its universes and RDM', (tester) async {
    addInfo('/usb_dmx/devices', [
      {
        'key': 'EN/1',
        'manufacturer': 'ENTTEC',
        'product': 'DMX USB PRO',
        'state': 'present',
        'ports': <Object?>[],
      },
    ]);
    await show(tester);
    await open(tester, 'DMX');
    expect(find.text('USB DMX: ENTTEC DMX USB PRO'), findsOneWidget);
    const device = '/usb_dmx/devices/EN~11';
    // RDM is off as a whole.
    expect(find.text('Enable RDM'), findsNothing);
    server.change({
      'outputs': {
        'rdm': {'enabled': true},
      },
    });
    await settle(tester);
    expect(find.text('Enable RDM'), findsNWidgets(2));
    await tester.enterText(input('$device/universes'), '7, 8');
    await tester.tap(box('$device/rdm', 'Enable RDM'));
    await settle(tester);
    await apply(tester);
    expect(server.changes.single.$3, {
      'usb_dmx': {
        'devices': {
          'EN/1': {
            'universes': [7, 8],
            'rdm': false,
          },
        },
      },
    });
  });

  testWidgets('a MIDI device gets a number that is free', (tester) async {
    addInfo('/midi/devices', [
      {
        'id': 'synth',
        'name': 'Synth',
        'details': {'input': false, 'output': true},
      },
    ]);
    server.change({
      'outputs': {
        'midi': {
          'ports': {'0': 'synth', '1': 'Desk'},
        },
      },
    });
    await show(tester);
    await open(tester, 'MIDI');
    expect(find.text('not connected'), findsOneWidget); // the desk
    final synth = find.byKey(const ValueKey('synth'));
    Future<void> enter(String number) async {
      await tester.enterText(
        find.descendant(of: synth, matching: find.byType(TextField)),
        number,
      );
      await settle(tester);
      await apply(tester);
    }

    await enter('1');
    expect(find.text('Desk has the number 1 already.'), findsOneWidget);
    expect(server.changes, isEmpty);
    await enter('5');
    expect(valueAt(server.changes.single.$3, '/outputs/midi/ports'), {
      '0': null,
      '5': 'synth',
    });
    // One of two devices would lose the number.
    final desk = find.byKey(const ValueKey('Desk'));
    await tester.enterText(
      find.descendant(of: desk, matching: find.byType(TextField)).first,
      '8',
    );
    final before = server.changes.length;
    await enter('8');
    expect(
      find.text('Two of the changes set /outputs/midi/ports/8.'),
      findsOneWidget,
    );
    expect(server.changes, hasLength(before));
  });

  testWidgets('restarts only after a question', (tester) async {
    addInfo('/config/pending_restart', [
      {'path': '/server/port', 'saved': 5000, 'running': 4515, 'api': false},
    ]);
    await show(tester);
    await tester.tap(find.byIcon(Icons.sync_problem));
    await settle(tester);
    expect(find.textContaining('4515 to 5000'), findsOneWidget);
    await tester.tap(find.text('Cancel'));
    await settle(tester);
    expect(server.changes, isEmpty);
    await tester.tap(find.byIcon(Icons.sync_problem));
    await settle(tester);
    await tester.tap(find.text('Restart'));
    await settle(tester);
    expect(server.changes, [('POST', '/api/v1/restart', null)]);
    expect(find.byType(AlertDialog), findsNothing);
  });

  testWidgets('the settings of the server offer the restart they need', (
    tester,
  ) async {
    await show(tester);
    await tester.tap(find.byTooltip('Settings of the server'));
    await settle(tester);
    expect(find.text('Restart…'), findsNothing);
    await tester.enterText(input('/server/port'), '5000');
    await settle(tester);
    await apply(tester);
    expect(valueAt(server.changes.single.$3, '/server/port'), 5000);
    server.send('/config', {
      'pending_restart': [
        {'path': '/server/port', 'saved': 5000, 'running': 4515, 'api': false},
      ],
    });
    await settle(tester);
    expect(find.text('Waits for a restart; now: 4515'), findsOneWidget);
    await tester.tap(find.text('Restart…'));
    await settle(tester);
    expect(find.text('Restart the server?'), findsOneWidget);
  });

  testWidgets('renames the server and shows a restart that failed', (
    tester,
  ) async {
    addInfo('/server/last_restart', {'error': 'port 80 is in use', 'at': ''});
    final name = find.widgetWithText(TextField, 'Name of the server');
    await show(tester);
    expect(find.textContaining('port 80 is in use'), findsOneWidget);
    await tester.tap(find.byTooltip('Change the name'));
    await settle(tester);
    await tester.enterText(name, 'Balcony');
    await tester.tap(find.byTooltip('Save the name'));
    await settle(tester);
    expect(server.changes.single.$3, {
      'server': {'name': 'Balcony'},
    });
    expect(name, findsNothing);
  });
}
