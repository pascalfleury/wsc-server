import 'package:material_ui/material_ui.dart';
import 'package:wsc_server_config/wsc_server_config.dart';

void main() => runApp(const WebApp());

class WebApp extends StatelessWidget {
  const WebApp({super.key});

  @override
  Widget build(BuildContext context) => MaterialApp(
    title: 'WSC Server',
    theme: ThemeData(colorSchemeSeed: Colors.indigo),
    darkTheme: ThemeData(
      colorSchemeSeed: Colors.indigo,
      brightness: Brightness.dark,
    ),
    home: Scaffold(
      appBar: AppBar(
        title: const Text('WSC Server'),
        actions: [
          Builder(
            builder: (context) => TextButton(
              onPressed: () => showLicensePage(context: context),
              child: const Text('Licenses'),
            ),
          ),
        ],
      ),
      // The page comes from the server that it configures.
      body: WscServerConfig(server: Uri.base),
    ),
  );
}
