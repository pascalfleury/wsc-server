#!/bin/sh
# Fetches the upstream JS client and gateway, and the npm packages they need,
# for the js_* interop tests: tests/interop/js/fetch_upstream.sh [directory]
# The directory is the CMake variable WSC_UPSTREAM_JS.
set -eu

# Bump deliberately, together with package.json.
commit=eca4837c8c1384c9375bc5ffc9f10359700b8f71

here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$here/../../../build/upstream-js}
mkdir -p "$dir"
cd "$dir"
[ -d WSC ] || git init -q WSC
git -C WSC fetch -q --depth 1 https://github.com/ASLS-org/WSC "$commit"
git -C WSC checkout -q --force "$commit"

# Our own lock file: upstream's has the native packages of macOS only.
cp "$here/package.json" "$here/package-lock.json" .
npm ci --ignore-scripts --no-audit --no-fund
mkdir -p node_modules/@asls
ln -sfn ../../WSC/bindings/js/sdk node_modules/@asls/wsc-sdk
echo "upstream JS in $PWD"
