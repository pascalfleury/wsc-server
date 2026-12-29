/// Applies a JSON Merge Patch (RFC 7386) and returns the new value. Changes
/// neither argument.
Object? mergePatch(Object? target, Object? patch) {
  if (patch is! Map<String, Object?>) return patch;
  final merged = {...?(target is Map<String, Object?> ? target : null)};
  patch.forEach((key, value) {
    if (value == null) {
      merged.remove(key);
    } else {
      merged[key] = mergePatch(merged[key], value);
    }
  });
  return merged;
}

/// The merge patch that makes [after] of [before].
Object? createPatch(Object? before, Object? after) {
  if (before is! Map<String, Object?> || after is! Map<String, Object?>) {
    return after;
  }
  return <String, Object?>{
    for (final key in before.keys)
      if (!after.containsKey(key)) key: null,
    for (final MapEntry(:key, :value) in after.entries)
      if (!before.containsKey(key))
        key: value
      else if (!sameJson(before[key], value))
        key: createPatch(before[key], value),
  };
}

/// One merge patch that does what [a] and then [b] do.
Object? joinPatches(Object? a, Object? b) =>
    a is Map<String, Object?> && b is Map<String, Object?>
    ? <String, Object?>{
        ...a,
        for (final MapEntry(:key, :value) in b.entries)
          key: a.containsKey(key) ? joinPatches(a[key], value) : value,
      }
    : b;

/// Whether two JSON values are equal; the order of keys does not matter.
bool sameJson(Object? a, Object? b) => switch ((a, b)) {
  (final Map<String, Object?> a, final Map<String, Object?> b) =>
    a.length == b.length &&
        a.keys.every((key) => b.containsKey(key) && sameJson(a[key], b[key])),
  (final List<Object?> a, final List<Object?> b) =>
    a.length == b.length &&
        [for (var i = 0; i < a.length; ++i) i]
            .every((i) => sameJson(a[i], b[i])),
  _ => a == b,
};

/// [key] as a part of a path (RFC 6901).
String escapeKey(String key) => key.replaceAll('~', '~0').replaceAll('/', '~1');

/// The value at [path] in [value], or null.
Object? valueAt(Object? value, String path) {
  for (final key in _keys(path)) {
    value = value is Map<String, Object?> ? value[key] : null;
  }
  return value;
}

/// The merge patch that applies [patch] at [path].
Object? patchAt(String path, Object? patch) =>
    _keys(path)
        .toList()
        .reversed
        .fold(patch, (inner, key) => <String, Object?>{key: inner});

// The keys of a JSON Pointer (RFC 6901).
Iterable<String> _keys(String path) => path
    .split('/')
    .skip(1)
    .map((key) => key.replaceAll('~1', '/').replaceAll('~0', '~'));

/// What a server's API shows at one moment: its settings (`cfg`), what runs
/// (`state`), what it reports (`info`), and the `schema` of its settings. See
/// docs/CONFIG.org.
class ServerTrees {
  const ServerTrees(this._trees);

  /// Each tree and where the API has it.
  static const sources = {
    'cfg': 'cfg',
    'state': 'state',
    'info': 'info',
    'schema': 'schema/cfg',
  };

  final Map<String, Object?> _trees;

  /// The value at a path such as `/info/server/name`, or null.
  Object? operator [](String path) => valueAt(_trees, path);

  /// The JSON Schema of the setting at a path of `cfg`; empty if unknown.
  Map<String, Object?> schemaOf(String path) {
    var schema = this['/schema'];
    for (final key in _keys(path)) {
      schema =
          valueAt(schema, '/properties/${escapeKey(key)}') ??
          valueAt(schema, '/additionalProperties');
    }
    return schema is Map<String, Object?> ? schema : const {};
  }

  /// The trees after an event of the change stream.
  ServerTrees apply(Map<String, Object?> event) {
    final patch = patchAt('/${event['tree']}${event['path']}', event['patch']);
    return ServerTrees(mergePatch(_trees, patch) as Map<String, Object?>);
  }
}
