# wsc_server_config

A widget that shows and configures a WSC server through its JSON API.

    dependencies:
      wsc_server_config:
        git:
          url: <this repository>
          path: flutter/wsc_server_config

```dart
import 'package:wsc_server_config/wsc_server_config.dart';

WscServerConfig(server: Uri.parse('http://10.0.0.1:4516'))
```

The widget is complete in itself. It connects, follows the changes of the
server, connects again when the server was away, and disconnects when it leaves
the widget tree. Give it another `server` and it follows that one. It fills the
space it gets, which must be bounded (in a `Column`, put it into an
`Expanded`), and takes colors and fonts from the `Theme` around it. It needs
a `MaterialApp`, or what one provides, above it.

A mixer app that itself runs in a browser cannot use it as it is: the server
refuses requests from web pages of another address (`docs/CONFIG.org`, "Web
pages"). Desktop and mobile apps can. On Android and iOS the app has to allow
plain HTTP, and on macOS network access.
