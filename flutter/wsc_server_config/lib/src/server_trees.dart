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

/// What a server's API shows at one moment: its settings (`cfg`), what runs
/// (`state`) and what it reports (`info`). See docs/CONFIG.org.
class ServerTrees {
  const ServerTrees(this._trees);

  static const names = ['cfg', 'state', 'info'];

  final Map<String, Object?> _trees;

  /// The value at a path such as `/info/server/name`, or null.
  Object? operator [](String path) {
    Object? value = _trees;
    for (final key in _keys(path)) {
      value = value is Map<String, Object?> ? value[key] : null;
    }
    return value;
  }

  /// The trees after an event of the change stream.
  ServerTrees apply(Map<String, Object?> event) {
    final keys = [event['tree'] as String, ..._keys(event['path'] as String)];
    final patch = keys.reversed.fold(
      event['patch'],
      (inner, key) => <String, Object?>{key: inner},
    );
    return ServerTrees(mergePatch(_trees, patch) as Map<String, Object?>);
  }

  // The keys of a JSON Pointer (RFC 6901).
  static Iterable<String> _keys(String path) => path
      .split('/')
      .skip(1)
      .map((key) => key.replaceAll('~1', '/').replaceAll('~0', '~'));
}
