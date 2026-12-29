import 'package:flutter_test/flutter_test.dart';
import 'package:wsc_server_web_app/server_address.dart';

void main() {
  test('takes a host with or without scheme and port', () {
    for (final (text, host, port) in [
      ('stage.local', 'stage.local', 4516),
      ('10.0.0.1:5000', '10.0.0.1', 5000),
      ('http://10.0.0.1:80/', '10.0.0.1', 80),
      ('http://localhost', 'localhost', 4516),
      ('[::1]:5000', '::1', 5000),
      ('[::1]', '::1', 4516),
    ]) {
      final uri = serverAddress(text);
      expect((uri?.scheme, uri?.host, uri?.port), ('http', host, port));
    }
  });

  test('refuses what is no address of a server', () {
    for (final text in [
      '',
      ':4516',
      '10.0.0.1:port',
      '10.0.0.1:70000',
      '::1',
      'https://10.0.0.1',
      'ws://10.0.0.1:4515',
      'user@10.0.0.1',
      '10.0.0.1/api',
      '10.0.0.1?x',
      '--help',
      'two words',
    ]) {
      expect(serverAddress(text), isNull, reason: text);
    }
  });
}
