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
