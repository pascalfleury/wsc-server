#!/bin/sh
# Builds the web app into build/web_app/ of the repository, from where the
# build of the server takes it. Needs Flutter. The files are the same for
# every platform of the server.
set -eu
cd "$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
out=$PWD/../build/web_app

# Everything local: a show network often has no Internet.
(cd web_app && flutter build web --release --csp \
  --no-web-resources-cdn --no-wasm-dry-run --output "$out")

# What this app never loads.
cd "$out"
rm -rf canvaskit/chromium canvaskit/webparagraph canvaskit/*skwasm* \
  canvaskit/wimp* canvaskit/*.symbols
rm -f flutter.js flutter.js.map flutter_service_worker.js .last_build_id \
  version.json
