import 'package:material_ui/material_ui.dart';

import 'server_trees.dart';

/// The one look of all fields: a frame with the name in its upper line, also
/// while the field is empty.
InputDecoration framed(
  String? label, {
  bool changed = false,
  String? hint,
  String? help,
  String? unit,
  String? error,
}) => InputDecoration(
  labelText: label,
  labelStyle: changed ? const TextStyle(fontWeight: FontWeight.bold) : null,
  floatingLabelBehavior: FloatingLabelBehavior.always,
  isDense: true,
  hintText: hint,
  // Not to be taken for something typed.
  hintStyle: const TextStyle(fontStyle: FontStyle.italic),
  helperText: help,
  helperMaxLines: 6,
  suffixText: unit,
  errorText: error,
  errorMaxLines: 4,
  border: const OutlineInputBorder(),
);

/// Edits a value of any JSON Schema that the server uses. Checks nothing: the
/// server does, and [errors] says what it refused, by path.
class ValueField extends StatelessWidget {
  const ValueField({
    super.key,
    required this.schema,
    required this.value,
    required this.onChanged,
    required this.path,
    this.errors = const {},
    this.label,
    this.optional = false,
    this.compact = false,
    this.changed = false,
    this.note,
    this.hint,
  });

  final Map<String, Object?> schema;

  /// What the field starts with.
  final Object? value;
  final ValueChanged<Object?> onChanged;

  /// Where the value is in the settings.
  final String path;
  final Map<String, String> errors;
  final String? label;

  /// Whether the value may be left out: null.
  final bool optional;

  /// Without a help text: something beside it has that.
  final bool compact;

  /// Whether the user changed it and has not saved that.
  final bool changed;

  /// Below the field.
  final String? note;

  /// In the field while it is empty.
  final String? hint;

  /// Whether one box edits a value of [schema].
  static bool isSimple(Object? schema) =>
      valueAt(schema, '/properties') == null &&
      valueAt(schema, '/additionalProperties') is! Map &&
      (valueAt(schema, '/items') == null ||
          valueAt(schema, '/items/type') != 'object' &&
              valueAt(schema, '/items/type') != 'array');

  @override
  Widget build(BuildContext context) {
    final properties = schema['properties'];
    if (isSimple(schema)) {
      final choices = switch (schema) {
        {'enum': final List<Object?> values} => values,
        {'type': 'boolean'} => const [true, false],
        _ => null,
      };
      return choices == null ? _TextValue(this) : _choice(choices);
    }
    final error = errors[path];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        if (label != null)
          Text(label!, style: Theme.of(context).textTheme.titleSmall),
        if (error != null)
          Text(
            error,
            style: TextStyle(color: Theme.of(context).colorScheme.error),
          ),
        if (properties is Map<String, Object?>)
          _ObjectValue(this, properties)
        else
          _Rows(this),
      ],
    );
  }

  Widget _choice(List<Object?> values) => DropdownButtonFormField<Object?>(
    initialValue: values.contains(value) ? value : schema['default'],
    isExpanded: true,
    decoration: _decoration(),
    items: [
      if (optional && schema['default'] == null)
        const DropdownMenuItem(child: Text('not set')),
      for (final choice in values)
        DropdownMenuItem(
          value: choice,
          child: Text(choice is bool ? (choice ? 'on' : 'off') : '$choice'),
        ),
    ],
    onChanged: onChanged,
  );

  /// What a value of [schema] does, and its bounds.
  static String help(Map<String, Object?> schema) => [
    ?schema['description'] as String?,
    if (schema['minimum'] != null && schema['maximum'] != null)
      '${schema['minimum']} to ${schema['maximum']}.',
    if (schema['type'] == 'array' && isSimple(schema))
      'One per line, or separated by commas.',
  ].join(' ');

  InputDecoration _decoration() => framed(
    label,
    changed: changed,
    hint: hint,
    help: compact ? note : help(schema),
    unit: schema['x-unit'] as String?,
    error: _errorHere,
  );

  // Also those of the entries of a list that is one text.
  String? get _errorHere {
    final here = [
      for (final MapEntry(key: at, value: message) in errors.entries)
        if (at == path || at.startsWith('$path/')) message,
    ];
    return here.isEmpty ? null : here.join('\n');
  }
}

/// A number or a text, or a list of these: one a line.
class _TextValue extends StatefulWidget {
  const _TextValue(this.field);

  final ValueField field;

  @override
  State<_TextValue> createState() => _TextValueState();
}

class _TextValueState extends State<_TextValue> {
  late final bool _isList = widget.field.schema['type'] == 'array';
  late final _text = TextEditingController(
    text: switch (widget.field.value) {
      final List<Object?> list => list.join('\n'),
      final value => '${value ?? widget.field.schema['default'] ?? ''}',
    },
  );

  @override
  void dispose() {
    _text.dispose();
    super.dispose();
  }

  // What is no number stays a text, which the server refuses.
  static Object _parse(String text, Object? type) {
    final types = type is List ? type : [type];
    if (types.contains('integer') || types.contains('number')) {
      if (num.tryParse(text.trim()) case final number?) return number;
    }
    if (types.contains('boolean')) {
      if (bool.tryParse(text.trim()) case final flag?) return flag;
    }
    return text;
  }

  void _changed(String text) {
    final ValueField(:schema, :optional, :onChanged) = widget.field;
    if (_isList) {
      final type = valueAt(schema, '/items/type');
      final list = [
        for (final part in text.split(RegExp('[\n,]')))
          if (part.trim().isNotEmpty) _parse(part.trim(), type),
      ];
      onChanged(optional && list.isEmpty ? null : list);
    } else if (text.isEmpty && (optional || schema['type'] != 'string')) {
      onChanged(null);
    } else {
      onChanged(_parse(text, schema['type']));
    }
  }

  @override
  Widget build(BuildContext context) => TextField(
    controller: _text,
    onChanged: _changed,
    minLines: 1,
    maxLines: _isList ? 8 : 1,
    keyboardType: _isList ? TextInputType.multiline : null,
    decoration: widget.field._decoration(),
  );
}

/// An object with fixed keys.
class _ObjectValue extends StatefulWidget {
  const _ObjectValue(this.field, this.properties);

  final ValueField field;
  final Map<String, Object?> properties;

  @override
  State<_ObjectValue> createState() => _ObjectValueState();
}

class _ObjectValueState extends State<_ObjectValue> {
  late final Map<String, Object?> _value = {
    if (widget.field.value case final Map<String, Object?> value) ...value,
  };

  @override
  Widget build(BuildContext context) {
    final ValueField(:schema, :path, :errors, :onChanged) = widget.field;
    final required = switch (schema['required']) {
      final List<Object?> keys => keys,
      _ => const <Object?>[],
    };
    // Those that have to be there first.
    final keys = [
      for (final key in required) '$key',
      for (final key in widget.properties.keys)
        if (!required.contains(key)) key,
    ];
    return Wrap(
      spacing: 12,
      runSpacing: 12,
      children: [
        for (final key in keys)
          if (widget.properties[key] case final Map<String, Object?> property)
            SizedBox(
              width: ValueField.isSimple(property) ? 240 : double.infinity,
              child: ValueField(
                schema: property,
                value: _value[key],
                path: '$path/${escapeKey(key)}',
                errors: errors,
                label:
                    '${property['title'] ?? key}'
                    '${required.contains(key) ? ' *' : ''}',
                optional: true,
                onChanged: (value) {
                  if (value == null) {
                    _value.remove(key);
                  } else {
                    _value[key] = value;
                  }
                  onChanged({..._value});
                },
              ),
            ),
      ],
    );
  }
}

class _Row {
  _Row(this.key, this.value);

  final id = UniqueKey();
  String key;
  Object? value;
}

/// A list of objects, or an object whose keys the user chooses.
class _Rows extends StatefulWidget {
  const _Rows(this.field);

  final ValueField field;

  @override
  State<_Rows> createState() => _RowsState();
}

class _RowsState extends State<_Rows> {
  late final bool _isList = widget.field.schema['type'] == 'array';
  late final _entry =
      widget.field.schema[_isList ? 'items' : 'additionalProperties']!
          as Map<String, Object?>;
  late final List<_Row> _rows = switch (widget.field.value) {
    final List<Object?> list => [for (final value in list) _Row('', value)],
    final Map<String, Object?> map => [
      for (final MapEntry(:key, :value) in map.entries) _Row(key, value),
    ],
    _ => [],
  };

  void _change(void Function() change) {
    setState(change);
    widget.field.onChanged(
      _isList
          ? [for (final row in _rows) row.value]
          : <String, Object?>{for (final row in _rows) row.key: row.value},
    );
  }

  Object? get _empty => switch (_entry['type']) {
    'object' => <String, Object?>{},
    'array' => <Object?>[],
    _ => '',
  };

  @override
  Widget build(BuildContext context) {
    final ValueField(:path, :errors, :schema) = widget.field;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        for (final (index, row) in _rows.indexed)
          Card.outlined(
            key: row.id,
            margin: const EdgeInsets.symmetric(vertical: 6),
            child: Padding(
              padding: const EdgeInsets.all(12),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      if (_isList)
                        Expanded(child: Text('Entry ${index + 1}'))
                      else
                        Expanded(
                          child: TextFormField(
                            initialValue: row.key,
                            decoration: framed(
                              '${valueAt(schema, '/propertyNames/title') ?? schema['title'] ?? 'Name'}',
                              error:
                                  _rows.any(
                                    (other) =>
                                        other != row && other.key == row.key,
                                  )
                                  ? 'Twice in this list: only the last one '
                                        'counts.'
                                  : null,
                            ),
                            onChanged: (key) => _change(() => row.key = key),
                          ),
                        ),
                      if (_isList && index > 0)
                        IconButton(
                          tooltip: 'Move up',
                          icon: const Icon(Icons.arrow_upward),
                          onPressed: () => _change(
                            () =>
                                _rows.insert(index - 1, _rows.removeAt(index)),
                          ),
                        ),
                      IconButton(
                        tooltip: 'Remove',
                        icon: const Icon(Icons.delete_outline),
                        onPressed: () => _change(() => _rows.remove(row)),
                      ),
                    ],
                  ),
                  const SizedBox(height: 12),
                  ValueField(
                    schema: _entry,
                    value: row.value,
                    path: '$path/${_isList ? index : escapeKey(row.key)}',
                    errors: errors,
                    onChanged: (value) => _change(() => row.value = value),
                  ),
                ],
              ),
            ),
          ),
        TextButton.icon(
          onPressed: () => _change(() => _rows.add(_Row('', _empty))),
          icon: const Icon(Icons.add),
          label: Text(switch (valueAt(schema, '/propertyNames/title')) {
            final String key => 'Add ${key.toLowerCase()}',
            _ => 'Add',
          }),
        ),
      ],
    );
  }
}
