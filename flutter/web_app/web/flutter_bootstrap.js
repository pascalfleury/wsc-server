{{flutter_js}}
{{flutter_build_config}}

// One drawing engine for all browsers, instead of a second one for Chrome:
// every file goes into the server's program.
_flutter.loader.load({config: {canvasKitVariant: "full"}});
