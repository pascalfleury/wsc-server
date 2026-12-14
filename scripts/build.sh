#!/bin/sh
# Builds the release, runs its tests and builds the packages (D-41) for one
# platform, on that platform: there is no cross-compiling.
#
#   scripts/build.sh linux|raspi|osx|windows
#
#   linux    deb, and rpm when rpmbuild is installed (x86-64 Linux)
#   raspi    the same for arm64: on a Raspberry Pi 4 or 5 with a 64-bit OS,
#            or another arm64 Linux machine
#   osx      .pkg (productbuild)
#   windows  MSI; from Git Bash, with WiX 4 or later and its UI extension
#            (`dotnet tool install -g wix`, then
#            `wix extension add -g WixToolset.UI.wixext`)
#
# The build is build/release/, the packages land in build/packages/. Needs
# VCPKG_ROOT, as every preset does.
set -eu

usage() {
  echo "usage: $0 linux|raspi|osx|windows" >&2
  exit 2
}
[ $# -eq 1 ] || usage
platform=$1

os=$(uname -s)
arch=$(uname -m)
case $platform in
  linux)
    want="Linux x86_64"
    host="$os $arch"
    ;;
  raspi)
    want="Linux aarch64"
    host="$os $arch"
    ;;
  osx)
    want=Darwin
    host=$os
    ;;
  windows)
    want=Windows
    case $os in MINGW* | MSYS* | CYGWIN*) host=Windows ;; *) host=$os ;; esac
    ;;
  *) usage ;;
esac
[ "$host" = "$want" ] || {
  echo "$platform packages are built on $want; this is $os $arch" >&2
  exit 1
}

case $platform in
  linux | raspi)
    generators=DEB
    if command -v rpmbuild >/dev/null; then
      generators="DEB;RPM"
    else
      echo "note: rpmbuild is not installed: no rpm" >&2
    fi
    ;;
  osx) generators=productbuild ;;
  windows) generators=WIX ;;
esac

if [ -z "${CMAKE_BUILD_PARALLEL_LEVEL:-}" ]; then
  CMAKE_BUILD_PARALLEL_LEVEL=$(nproc 2>/dev/null ||
    sysctl -n hw.ncpu 2>/dev/null || echo "${NUMBER_OF_PROCESSORS:-2}")
  export CMAKE_BUILD_PARALLEL_LEVEL
fi

cd "$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
scripts/update_assets.sh --check
cmake --preset release
cmake --build --preset release
ctest --preset release
(cd build/release && cpack -G "$generators" -C Release)
echo "packages in build/packages/:"
ls build/packages
