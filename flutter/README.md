# Flutter code

Separate from the C++ server beside it: the two share the server's JSON API
(`docs/CONFIG.org`) and nothing else. Nothing here is needed to build or test
the server, and nothing of the server to build or test this.

- `wsc_server_config/`: a package with one widget that shows and configures a
  server, for any Flutter app.
- `web_app/`: a small app around that widget, which the server serves to
  browsers. `build_web.sh` builds it into `build/web_app/` of the repository;
  the build of the server puts that folder into the program.

After a change:

    dart format .
    flutter analyze
    (cd wsc_server_config && flutter test)
    ./build_web.sh    # then build the server again to see it in a browser
