/// The API address that a command line names, or null when it names none:
/// `stage.local`, `10.0.0.1:4516`, `[fd00::1]:4516` or the same after
/// `http://`. Without a port, the server's default one.
Uri? serverAddress(String text) {
  // Without the scheme, since Uri drops the port 80 of an http address.
  final uri = Uri.tryParse('//${text.replaceFirst(RegExp('^http://'), '')}');
  if (uri == null ||
      // An option, a character that no host name has, or nothing.
      !RegExp(r'^([^-%][^%]*|.*:.*)$').hasMatch(uri.host) ||
      uri.userInfo.isNotEmpty ||
      !const ['', '/'].contains(uri.path) ||
      uri.hasQuery ||
      uri.hasFragment) {
    return null;
  }
  final port = uri.hasPort ? uri.port : 4516;
  if (port > 65535) return null;
  return Uri(scheme: 'http', host: uri.host, port: port);
}
