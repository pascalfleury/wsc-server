import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/wsc_server_config.dart';

import 'server_address.dart';
import 'text_spacing.dart';

void main(List<String> arguments) {
  // In a browser, the page comes from the server that it configures.
  final server = kIsWeb
      ? Uri.base
      : arguments.length == 1
      ? serverAddress(arguments.single)
      : null;
  if (server == null) {
    final help = arguments.length == 1 && arguments.single == '--help';
    (help ? stdout : stderr).writeln(
      'Usage: wsc-server-config <address>\n'
      'Shows and configures the WSC server whose JSON API is at the address, '
      'such as\nstage.local, 10.0.0.1:4516 or [fd00::1]:4516. The port is '
      '4516 if none is given.',
    );
    exit(help ? 0 : 64); // EX_USAGE
  }
  runApp(WebApp(server));
}

class WebApp extends StatelessWidget {
  const WebApp(this.server, {super.key});

  final Uri server;

  @override
  Widget build(BuildContext context) => MaterialApp(
    title: 'WSC Server',
    theme: ThemeData(colorSchemeSeed: Colors.indigo),
    darkTheme: ThemeData(
      colorSchemeSeed: Colors.indigo,
      brightness: Brightness.dark,
    ),
    builder: (context, child) => TextSpacing(child: child!),
    home: Scaffold(
      body: SafeArea(child: WscServerConfig(server: server)),
    ),
  );
}
