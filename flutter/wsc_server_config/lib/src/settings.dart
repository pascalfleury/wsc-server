import 'package:material_ui/material_ui.dart';

import 'server_bar.dart';
import 'server_connection.dart';
import 'server_trees.dart';
import 'value_field.dart';

/// A few words for [value].
String describe(Object? value, [Object? unit]) => switch (value) {
  null || '' => 'not set',
  true => 'on',
  false => 'off',
  List(isEmpty: true) || Map(isEmpty: true) => 'none',
  final List<Object?> list
      when list.length <= 4 && list.every((v) => v is num || v is String) =>
    list.join(', '),
  List(:final length) ||
  Map(:final length) => length == 1 ? '1 entry' : '$length entries',
  _ => unit == null ? '$value' : '$value $unit',
};

/// The setting at [path], as the server has saved it.
class Setting {
  Setting(
    this.connection,
    this.path, {
    this.note,
    this.heading,
    this.row,
    this.name,
    this.isSwitch = false,
  });

  final ServerConnection connection;
  final String path;

  /// What the user has to know about it now.
  final String? note;

  /// Above it, where a new group of settings begins.
  final String? heading;

  /// The name of the line that it shares with its neighbours of the same row;
  /// empty: the line has none.
  final String? row;

  /// Its name in a form that says the rest of it.
  final String? name;

  /// Whether it turns a whole part on and off: a slider, not a box to tick.
  final bool isSwitch;

  // Names that say too little without their path.
  static const _titles = {
    '/discovery/enabled': 'Look for devices',
    '/inputs/midi/ports': 'Input ports',
    '/inputs/osc/port': 'Feedback port',
    '/limits/osc_path_length': 'OSC path length',
    '/outputs/midi/ports': 'Output ports',
    '/outputs/artnet/rdm': 'Enable RDM',
  };

  ServerTrees? get trees => connection.last;

  /// Tells it from the others of a form.
  String get id => path;

  Map<String, Object?> get schema => trees?.schemaOf(path) ?? const {};

  Object? get value => trees?['/cfg$path'];

  String get title {
    if (name case final name?) return name;
    if (_titles[path] case final title?) return title;
    if (path.startsWith('/usb_dmx/') && path.endsWith('/rdm')) {
      return 'Enable RDM';
    }
    final title = '${schema['title'] ?? path.split('/').last}';
    // "RDM devices: 4096" would read as a count.
    return path.startsWith('/limits/') ? 'Limit: $title' : title;
  }

  /// In its box while that is empty.
  String? get hint => switch (schema['type']) {
    'array' => path == '/server/interfaces' ? 'all' : 'none',
    'string' => null,
    _ => 'default',
  };

  /// Whether its changes wait for a restart.
  bool get needsRestart =>
      schema['x-restart'] == true || schema['x-restart-api'] == true;

  /// What the server runs with, if that waits for a restart; else null.
  String? get waiting {
    for (final entry in _pending) {
      final at = '${entry['path']}';
      if (at.startsWith('$path/')) return 'other values';
      if (path != at && !path.startsWith('$at/')) continue;
      final running = valueAt(entry['running'], path.substring(at.length));
      if (sameJson(running, value)) continue;
      return describe(running ?? schema['default'], schema['x-unit']);
    }
    return null;
  }

  Iterable<Map<String, Object?>> get _pending =>
      switch (trees?['/info/config/pending_restart']) {
        final List<Object?> list => list.whereType<Map<String, Object?>>(),
        _ => const [],
      };

  /// Where its field shows an error that the server has at [at]; null: it is
  /// about something else.
  String? placeOf(String at) =>
      at == path || at.startsWith('$path/') ? at : null;

  /// The patch of the settings that makes [after] of [before]; null goes back
  /// to the default. Throws an [ApiError] when that cannot be.
  Object? patch(Object? before, Object? after) =>
      patchAt(path, after == null ? null : createPatch(before, after));
}

/// The next server: one of those that the server knows, or any address.
class NextServerSetting extends Setting {
  NextServerSetting(ServerConnection connection)
    : super(
        connection,
        '/outputs/wsc/next',
        name: 'Address of the next server',
      );

  /// Those that were found or are listed as peers.
  List<Map<String, Object?>> get servers =>
      switch (trees?['/info/wsc/servers']) {
        final List<Object?> list =>
          list.whereType<Map<String, Object?>>().toList(),
        _ => const [],
      };
}

/// How an output sends: one line in the form of the output at [path], edited
/// in a dialog.
class SendingSettings extends Setting {
  SendingSettings(super.connection, super.path, this.output);

  /// The name of the output.
  final String output;

  /// The settings by line of the dialog; an output has not all of them.
  late final List<List<Setting>> rows = [
    for (final keys in const [
      ['min_rate', 'max_rate', 'partial_dmx'],
      ['merge', 'loss_action'],
    ])
      [
        for (final key in keys)
          if (valueAt(schema, '/properties/$key') != null)
            Setting(connection, '$path/$key'),
      ],
  ].where((row) => row.isNotEmpty).toList();

  @override
  String get title => 'Sending';

  @override
  String? placeOf(String at) => null; // its dialog shows them

  String get summary {
    Object? of(String key) => valueAt(value, '/$key');
    return [
      '${of('min_rate')} to ${of('max_rate')} Hz',
      if (of('partial_dmx') == true) 'partial DMX',
      if (of('merge') case final merge?) 'merge $merge',
      if (of('loss_action') case final action?) 'on loss $action',
    ].join(', ');
  }

  @override
  String? get waiting {
    final all = [
      for (final setting in rows.expand((row) => row))
        if (setting.waiting case final running?) '${setting.title} $running',
    ];
    return all.isEmpty ? null : all.join(', ');
  }
}

/// All that single universes of the output at [output] have of their own, as
/// one list by universe. The server has a table by universe for each kind.
class UniverseSettings extends Setting {
  UniverseSettings(ServerConnection connection, this.output)
    : super(connection, '$output/universes');

  final String output;

  /// The tables beside [path] that this edits too, where the output has them.
  static const _tables = ['send_as', 'ranges'];

  /// The settings that it stands for.
  late final paths = [
    path,
    for (final table in _tables)
      if (trees?.schemaOf('$output/$table').isNotEmpty ?? false)
        '$output/$table',
  ];

  @override
  String get title => 'Universes with their own settings';

  @override
  late final Map<String, Object?> schema = () {
    final own = super.schema;
    Map<String, Object?>? entry(String name) {
      final table = trees?.schemaOf('$output/$name');
      final schema = valueAt(table, '/additionalProperties');
      return schema is Map<String, Object?>
          ? {...schema, 'title': valueAt(table, '/title')}
          : null;
    }

    return {
      ...own,
      'description':
          'What single universes have instead of the settings of the output. '
          'All others are sent as the output says.',
      'propertyNames': {'title': 'Universe'},
      'additionalProperties': {
        'type': 'object',
        'properties': {
          'send_as': ?entry('send_as'),
          for (final name in ['min_rate', 'max_rate', 'partial_dmx'])
            name: ?valueAt(own, '/additionalProperties/properties/$name'),
          'ranges': ?entry('ranges'),
        },
      },
    };
  }();

  @override
  Object? get value {
    final universes = <String, Map<String, Object?>>{};
    Map<String, Object?> entry(String universe) =>
        universes.putIfAbsent(universe, () => {});
    if (super.value case final Map<String, Object?> rates) {
      rates.forEach((universe, own) {
        if (own is Map<String, Object?>) entry(universe).addAll(own);
      });
    }
    for (final table in _tables) {
      if (trees?['/cfg$output/$table'] case final Map<String, Object?> values) {
        values.forEach((universe, own) => entry(universe)[table] = own);
      }
    }
    final order = universes.keys.toList()
      ..sort((a, b) => (int.tryParse(a) ?? 0).compareTo(int.tryParse(b) ?? 0));
    return {for (final universe in order) universe: universes[universe]};
  }

  @override
  String? get waiting =>
      paths.any((path) => Setting(connection, path).waiting != null)
      ? 'other values'
      : null;

  @override
  String? placeOf(String at) {
    for (final table in _tables) {
      final start = '$output/$table';
      if (at == start) return path;
      if (!at.startsWith('$start/')) continue;
      final [universe, ...rest] = at.substring(start.length + 1).split('/');
      return [path, universe, table, ...rest].join('/');
    }
    return super.placeOf(at);
  }

  @override
  Object? patch(Object? before, Object? after) {
    final (from, to) = (_split(before), _split(after));
    if (after is Map<String, Object?>) {
      for (final universe in after.keys) {
        if (to.values.any((table) => table.containsKey(universe)) ||
            valueAt(before, '/${escapeKey(universe)}') != null) {
          continue;
        }
        throw ApiError(
          'A universe has no settings of its own yet.',
          details: {'$path/${escapeKey(universe)}': 'Nothing is set.'},
        );
      }
    }
    return [
      for (final MapEntry(key: at, value: table) in to.entries)
        patchAt(at, createPatch(from[at], table)),
    ].reduce(joinPatches);
  }

  /// The tables of the server, by path.
  Map<String, Map<String, Object?>> _split(Object? value) {
    final tables = {for (final path in paths) path: <String, Object?>{}};
    if (value is! Map<String, Object?>) return tables;
    for (final MapEntry(key: universe, value: own) in value.entries) {
      if (own is! Map<String, Object?>) continue;
      final rates = {...own};
      for (final table in _tables) {
        final part = rates.remove(table);
        if (part == null || part is List && part.isEmpty) continue;
        tables['$output/$table']?[universe] = part;
      }
      if (rates.isNotEmpty) tables[path]![universe] = rates;
    }
    return tables;
  }
}

class _SendingDialog extends StatelessWidget {
  const _SendingDialog(this.sending);

  final SendingSettings sending;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: sending.connection,
    builder: (context, trees, _) => AlertDialog(
      title: Text('Sending of ${sending.output}'),
      scrollable: true,
      contentPadding: const EdgeInsets.fromLTRB(8, 16, 8, 8),
      content: SizedBox(
        width: 560,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (trees == null)
              const Padding(
                padding: EdgeInsets.symmetric(horizontal: 16),
                child: Text('The server does not answer.'),
              ),
            SettingsForm.rows(
              sending.connection,
              sending.rows,
              onRestart: () => showRestart(context, sending.connection),
              onApplied: () => Navigator.pop(context),
            ),
          ],
        ),
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: const Text('Close'),
        ),
      ],
    ),
  );
}

/// Does [change] and shows the error if the server refuses it.
Future<void> tryChange(
  BuildContext context,
  Future<void> Function() change,
) async {
  try {
    await change();
  } on ApiError catch (error) {
    if (!context.mounted) return;
    await showDialog<void>(
      context: context,
      builder: (context) => AlertDialog(
        title: const Text('Not changed'),
        content: Text('$error'),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context),
            child: const Text('Close'),
          ),
        ],
      ),
    );
  }
}

/// What the user changed and has not saved yet. [apply] saves all of it
/// together, or nothing.
class SettingsEdits extends ChangeNotifier {
  SettingsEdits(this.connection);

  final ServerConnection connection;

  /// Those that a form has shown, by id.
  final _settings = <String, Setting>{};

  /// By the id of a setting: what the user made of it, and what it was.
  final _edits = <String, Object?>{};
  final _before = <String, Object?>{};

  /// The value that a field started with, and how often it started anew.
  final _shown = <String, Object?>{};
  final _starts = <String, int>{};

  ApiError? _error;
  var _busy = false;
  var _disposed = false;

  /// Whether there is something to save, and nothing on its way.
  bool get canApply => !_busy && _edits.isNotEmpty;
  bool get canReset => !_busy && (_edits.isNotEmpty || _error != null);

  @override
  void dispose() {
    _disposed = true;
    super.dispose();
  }

  void _restartField(Setting setting) {
    _shown[setting.id] = setting.value;
    _starts[setting.id] = (_starts[setting.id] ?? 0) + 1;
  }

  /// Before a field shows [setting].
  void _show(Setting setting) {
    final id = setting.id;
    _settings[id] = setting;
    // A field nobody edits follows the server.
    if (!_edits.containsKey(id) && !sameJson(_shown[id], setting.value) ||
        !_shown.containsKey(id)) {
      _restartField(setting);
    }
  }

  void _change(Setting setting, Object? value) {
    final before = _before.putIfAbsent(setting.id, () => setting.value);
    if (sameJson(before, value)) {
      _edits.remove(setting.id);
      _before.remove(setting.id);
    } else {
      _edits[setting.id] = value;
    }
    notifyListeners();
  }

  void reset() {
    _edits.clear();
    _before.clear();
    _error = null;
    _settings.values.forEach(_restartField);
    notifyListeners();
  }

  /// Drops the changes below [path], which is gone.
  void forget(String path) {
    if (_disposed) return;
    bool isBelow(String id, _) => _settings[id]!.path.startsWith('$path/');
    _edits.removeWhere(isBelow);
    _before.removeWhere(isBelow);
    notifyListeners();
  }

  /// Why nothing was saved; [atFields]: also what the fields say, with their
  /// names.
  String? problems({bool atFields = true}) {
    final error = _error;
    if (error == null) return null;
    return [
      error.message,
      for (final MapEntry(key: at, value: message) in error.details.entries)
        if (_settings.values.where((s) => s.placeOf(at) != null).firstOrNull
            case final setting?) ...[
          if (atFields)
            '${'${setting.row ?? ''} ${setting.title}'.trim()}: $message',
        ] else
          message,
    ].join('\n');
  }

  /// Whether all is saved.
  Future<bool> apply() async {
    final edited = [
      for (final MapEntry(key: id, value: setting) in _settings.entries)
        if (_edits.containsKey(id)) setting,
    ];
    _busy = true;
    notifyListeners();
    ApiError? failed;
    final sent = {..._edits};
    try {
      // Theirs would be lost, also when only an entry of a list is changed.
      final theirs = [
        for (final setting in edited)
          if (!sameJson(setting.value, _before[setting.id])) setting,
      ];
      if (theirs.isNotEmpty) {
        for (final setting in theirs) {
          _before[setting.id] = setting.value;
        }
        throw ApiError(
          'Somebody else changed this in the meantime. Apply again to replace '
          'it.',
          details: {
            for (final setting in theirs)
              setting.path:
                  'It is now: '
                  '${describe(setting.value, setting.schema['x-unit'])}',
          },
        );
      }
      await connection.patch(
        '',
        [
          for (final setting in edited)
            setting.patch(_before[setting.id], _edits[setting.id]),
        ].reduce((a, b) {
          if (_clash(a, b) case final path?) {
            throw ApiError('Two of the changes set $path.');
          }
          return joinPatches(a, b);
        }),
      );
    } on ApiError catch (error) {
      failed = error;
    }
    if (_disposed) return false;
    _busy = false;
    _error = failed;
    if (failed == null) {
      for (final MapEntry(key: id, :value) in sent.entries) {
        // Not what was typed while it was saved.
        if (_edits.containsKey(id) && sameJson(_edits[id], value)) {
          _edits.remove(id);
        }
        _before.remove(id);
        if (_edits.containsKey(id)) _before[id] = value;
      }
    }
    notifyListeners();
    return failed == null && _edits.isEmpty;
  }

  /// Where two patches want different values; one would be lost.
  static String? _clash(Object? a, Object? b) {
    if (a is! Map<String, Object?> || b is! Map<String, Object?>) {
      return sameJson(a, b) ? null : '';
    }
    for (final MapEntry(:key, :value) in b.entries) {
      if (!a.containsKey(key)) continue;
      if (_clash(a[key], value) case final path?) return '/$key$path';
    }
    return null;
  }
}

/// "Reset", while there is something to reset, and "Apply".
class ApplyButtons extends StatelessWidget {
  const ApplyButtons(this.edits, {super.key, this.onApplied});

  final SettingsEdits edits;

  /// Called when all changes are saved.
  final VoidCallback? onApplied;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: edits,
    builder: (context, _) => Row(
      mainAxisSize: MainAxisSize.min,
      spacing: 8,
      children: [
        if (edits.canReset)
          TextButton(onPressed: edits.reset, child: const Text('Reset')),
        FilledButton(
          onPressed: edits.canApply
              ? () async {
                  if (await edits.apply()) onApplied?.call();
                }
              : null,
          child: const Text('Apply'),
        ),
      ],
    ),
  );
}

/// Settings that are changed in place, in [edits] or, in a dialog, with
/// buttons of its own.
class SettingsForm extends StatefulWidget {
  const SettingsForm(
    this.connection,
    this.settings, {
    super.key,
    this.edits,
    this.onRestart,
  }) : rows = null,
       columns = null,
       onApplied = null;

  /// With each of [columns] beside the others.
  SettingsForm.columns(
    this.connection,
    List<List<Setting>> this.columns, {
    super.key,
    this.edits,
  }) : settings = [for (final column in columns) ...column],
       rows = null,
       onRestart = null,
       onApplied = null;

  /// With the settings of each of [rows] beside each other.
  SettingsForm.rows(
    this.connection,
    List<List<Setting>> this.rows, {
    super.key,
    required this.onRestart,
    required this.onApplied,
  }) : settings = [for (final row in rows) ...row],
       columns = null,
       edits = null;

  final ServerConnection connection;
  final List<Setting> settings;
  final List<List<Setting>>? rows;
  final List<List<Setting>>? columns;

  /// Shared with other forms; somebody else has the buttons then.
  final SettingsEdits? edits;

  /// Called when all changes are saved.
  final VoidCallback? onApplied;

  /// Of the button that shows while one of the settings waits for a restart.
  final VoidCallback? onRestart;

  @override
  State<SettingsForm> createState() => _SettingsFormState();
}

class _SettingsFormState extends State<SettingsForm> {
  late final _own = widget.edits == null
      ? SettingsEdits(widget.connection)
      : null;

  SettingsEdits get _edits => widget.edits ?? _own!;

  @override
  void dispose() {
    _own?.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) =>
      ListenableBuilder(listenable: _edits, builder: _form);

  Widget _form(BuildContext context, _) {
    final problems = _edits.problems(atFields: false);
    final text = Theme.of(context).textTheme;
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (widget.rows case final rows?)
            for (final row in rows) _beside(row)
          else if (widget.columns case final columns?)
            Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              spacing: 12,
              children: [
                for (final column in columns)
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [for (final setting in column) _field(setting)],
                    ),
                  ),
              ],
            )
          else
            for (final setting in widget.settings) ...[
              if (setting.heading != null)
                Padding(
                  padding: const EdgeInsets.only(top: 12),
                  child: Text(setting.heading!, style: text.titleSmall),
                ),
              if (setting.row == null)
                _field(setting)
              else if (setting == _rowOf(setting).first)
                Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    if (setting.row!.isNotEmpty)
                      Padding(
                        padding: const EdgeInsets.only(top: 16),
                        child: SizedBox(
                          width: MediaQuery.textScalerOf(context).scale(90),
                          child: Text(setting.row!),
                        ),
                      ),
                    Expanded(child: _beside(_rowOf(setting))),
                  ],
                ),
            ],
          if (widget.edits == null) ...[
            if (problems != null)
              Padding(
                padding: const EdgeInsets.only(top: 8),
                child: Text(
                  problems,
                  style: TextStyle(color: Theme.of(context).colorScheme.error),
                ),
              ),
            const SizedBox(height: 8),
            Wrap(
              alignment: WrapAlignment.end,
              spacing: 8,
              runSpacing: 8,
              children: [
                if (widget.settings.any((setting) => setting.waiting != null))
                  TextButton.icon(
                    onPressed: widget.onRestart,
                    icon: const Icon(Icons.restart_alt),
                    label: const Text('Restart…'),
                  ),
                ApplyButtons(_edits, onApplied: widget.onApplied),
              ],
            ),
          ],
        ],
      ),
    );
  }

  List<Setting> _rowOf(Setting setting) => [
    for (final other in widget.settings)
      if (other.row == setting.row) other,
  ];

  Widget _beside(List<Setting> settings) => Row(
    crossAxisAlignment: CrossAxisAlignment.start,
    spacing: 12,
    children: [
      for (final setting in settings) Expanded(child: _field(setting)),
    ],
  );

  Widget _sending(SendingSettings sending) {
    final waiting = sending.waiting;
    return Row(
      children: [
        Expanded(flex: 4, child: Text(sending.title)),
        Expanded(
          flex: 5,
          child: Row(
            children: [
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(sending.summary),
                    if (waiting != null)
                      Text(
                        'Waits for a restart; now: $waiting',
                        style: Theme.of(context).textTheme.bodySmall,
                      ),
                  ],
                ),
              ),
              IconButton(
                tooltip: 'Edit the sending of ${sending.output}',
                icon: const Icon(Icons.edit_outlined, size: 20),
                onPressed: () => showDialog<void>(
                  context: context,
                  // A tap beside it would lose what is typed.
                  barrierDismissible: false,
                  builder: (_) => _SendingDialog(sending),
                ),
              ),
            ],
          ),
        ),
      ],
    );
  }

  Widget _field(Setting setting) {
    if (setting is SendingSettings) return _sending(setting);
    final id = setting.id;
    _edits._show(setting);
    final edited = _edits._edits.containsKey(id);
    final schema = setting.schema;
    final value = edited ? _edits._edits[id] : setting.value;
    final waiting = setting.waiting;
    final note = [
      ?setting.note,
      if (waiting != null) 'Waits for a restart; now: $waiting',
    ].join('\n');
    final errors = {
      for (final MapEntry(key: at, value: message)
          in (_edits._error?.details ?? const <String, String>{}).entries)
        ?setting.placeOf(at): message,
    };
    final theme = Theme.of(context);
    final help = ValueField.help(schema);
    final name = Text(
      setting.title,
      style: edited ? const TextStyle(fontWeight: FontWeight.bold) : null,
    );
    final about = help.isEmpty
        ? const SizedBox()
        : Tooltip(
            message: help,
            triggerMode: TooltipTriggerMode.tap,
            showDuration: const Duration(seconds: 20),
            constraints: const BoxConstraints(maxWidth: 400),
            child: Padding(
              padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
              child: Icon(
                Icons.info_outline,
                size: 16,
                color: theme.colorScheme.onSurfaceVariant,
                semanticLabel: 'About ${setting.title}',
              ),
            ),
          );
    ValueField field({required bool compact}) => ValueField(
      key: ValueKey('$id ${_edits._starts[id]}'),
      schema: schema,
      value: value,
      path: setting.path,
      errors: errors,
      compact: compact,
      changed: edited,
      label: compact ? setting.title : null,
      note: note.isEmpty ? null : note,
      hint: setting.hint,
      optional: setting.value == null,
      onChanged: (value) => _edits._change(setting, value),
    );

    if (!ValueField.isSimple(schema)) {
      return ExpansionTile(
        key: ValueKey(id),
        tilePadding: EdgeInsets.zero,
        childrenPadding: const EdgeInsets.only(bottom: 8),
        expandedCrossAxisAlignment: CrossAxisAlignment.stretch,
        // What is typed stays when it is closed.
        maintainState: true,
        shape: const Border(),
        title: Row(
          children: [
            Expanded(
              flex: 4,
              child: DefaultTextStyle.merge(
                style: theme.textTheme.bodyMedium,
                child: Row(
                  children: [
                    Flexible(child: name),
                    about,
                  ],
                ),
              ),
            ),
            Expanded(
              flex: 5,
              child: Text(
                describe(value),
                style: theme.textTheme.bodyMedium?.copyWith(
                  color: errors.isNotEmpty ? theme.colorScheme.error : null,
                ),
              ),
            ),
          ],
        ),
        subtitle: note.isEmpty ? null : Text(note),
        children: [field(compact: false)],
      );
    }
    final error = errors[setting.path];
    final line = Padding(
      padding: const EdgeInsets.symmetric(vertical: 6),
      child: schema['type'] == 'boolean'
          ? Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Row(
                  children: [
                    if (setting.isSwitch)
                      MergeSemantics(
                        child: Semantics(
                          label: setting.title,
                          child: Switch(
                            value: (value ?? schema['default']) == true,
                            onChanged: (on) => _edits._change(setting, on),
                          ),
                        ),
                      )
                    else
                      Checkbox(
                        semanticLabel: setting.title,
                        value: (value ?? schema['default']) == true,
                        onChanged: (on) => _edits._change(setting, on),
                      ),
                    if (setting.isSwitch) const SizedBox(width: 8),
                    Flexible(child: name),
                    about,
                  ],
                ),
                if (note.isNotEmpty)
                  Text(note, style: theme.textTheme.bodySmall),
                if (error != null)
                  Text(error, style: TextStyle(color: theme.colorScheme.error)),
              ],
            )
          : Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Expanded(child: field(compact: true)),
                Padding(padding: const EdgeInsets.only(top: 8), child: about),
              ],
            ),
    );
    if (setting is! NextServerSetting) return line;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [_servers(setting, '${value ?? ''}'), line],
    );
  }

  /// The servers to choose the next one from; [next] is chosen.
  Widget _servers(NextServerSetting setting, String next) {
    final colors = Theme.of(context).colorScheme;
    final small = Theme.of(context).textTheme.bodySmall;
    TableRow row(String url, String name, {bool? connected}) => TableRow(
      children: [
        Semantics(
          label: 'Next server: $name',
          child: Radio<String>(
            // Its address is not known before it answered once; the empty
            // one is that of no server.
            value: url.isEmpty && connected != null ? name : url,
            enabled: url.isNotEmpty || connected == null,
          ),
        ),
        Text(name, overflow: TextOverflow.ellipsis),
        Text(
          url.replaceFirst('ws://', ''),
          style: small,
          overflow: TextOverflow.ellipsis,
        ),
        if (connected == null)
          const SizedBox()
        else
          Tooltip(
            message: connected ? 'Connected' : 'Not connected',
            child: Icon(
              connected ? Icons.link : Icons.link_off,
              color: connected ? colors.primary : colors.error,
              semanticLabel: connected ? 'Connected' : 'Not connected',
            ),
          ),
      ],
    );
    return RadioGroup<String>(
      groupValue: next,
      onChanged: (url) {
        _edits._change(setting, url);
        // The field below shows it too.
        _edits._starts[setting.id] = (_edits._starts[setting.id] ?? 0) + 1;
      },
      child: Table(
        columnWidths: const {
          0: IntrinsicColumnWidth(),
          1: FlexColumnWidth(),
          2: FlexColumnWidth(),
          3: IntrinsicColumnWidth(),
        },
        defaultVerticalAlignment: TableCellVerticalAlignment.middle,
        children: [
          TableRow(
            children: [
              for (final title in ['Next', 'Server', 'Address', 'Connected'])
                Padding(
                  padding: const EdgeInsets.all(4),
                  child: Text(title, style: small),
                ),
            ],
          ),
          row('', 'No next server'),
          for (final server in setting.servers)
            row(
              '${server['url']}',
              server['name'] == '' ? '${server['api']}' : '${server['name']}',
              connected: server['connected'] == true,
            ),
        ],
      ),
    );
  }
}
