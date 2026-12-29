import 'package:flutter_test/flutter_test.dart';
import 'package:wsc_server_config/src/server_trees.dart';

void main() {
  test('a merge patch merges, replaces and removes', () {
    final before = {
      'a': {'b': 1, 'c': 2},
      'd': [1, 2],
    };
    expect(
      mergePatch(before, {
        'a': {'b': null, 'e': 3},
        'd': [4],
      }),
      {
        'a': {'c': 2, 'e': 3},
        'd': [4],
      },
    );
    expect(before['a'], {'b': 1, 'c': 2});
    expect(
      mergePatch(5, {
        'a': {'b': null},
      }),
      {'a': <String, Object?>{}},
    );
  });

  test('a patch that was made turns one value into the other', () {
    for (final (before, after) in <(Object?, Object?)>[
      (1, 2),
      (<String, Object?>{}, [1]),
      (
        {
          'same': {
            'x': [1],
          },
          'gone': 1,
          'other': {'a': 1, 'b': 2},
        },
        {
          'same': {
            'x': [1],
          },
          'other': {'b': 3},
          'new': <String, Object?>{},
        },
      ),
    ]) {
      final patch = createPatch(before, after);
      expect(mergePatch(before, patch), after);
      if (patch is Map) expect(patch.containsKey('same'), isFalse);
    }
    expect(sameJson([1, 2], [1]), isFalse);
    expect(patchAt('/a/b~1c', 5), {
      'a': {'b/c': 5},
    });
  });

  test('joined patches do what both do, removals too', () {
    expect(
      joinPatches(
        {
          'a': {'b': null, 'c': 1},
        },
        {
          'a': {'d': null},
          'e': 2,
        },
      ),
      {
        'a': {'b': null, 'c': 1, 'd': null},
        'e': 2,
      },
    );
  });

  test('an event changes the value at its path', () {
    const trees = ServerTrees({
      'cfg': {
        'a': {
          'b/c': {'x': 1},
        },
      },
      'info': {'gone': 1},
    });
    final after = trees
        .apply({
          'tree': 'cfg',
          'path': '/a/b~1c',
          'patch': {'y': 2},
        })
        .apply({'tree': 'info', 'path': '/gone', 'patch': null});
    expect(after['/cfg/a/b~1c'], {'x': 1, 'y': 2});
    expect(after['/info'], <String, Object?>{});
    expect(after['/info/none/deeper'], isNull);
  });
}
