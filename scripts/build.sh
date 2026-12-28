#!/bin/sh
# Builds the release, runs its tests and builds the packages (D-41) for one
# platform, on that platform: there is no cross-compiling.
#
#   scripts/build.sh linux|raspi|osx|windows
#
#   linux    deb and rpm (x86-64 Linux; rpm needs rpmbuild, e.g. the
#            Debian and Ubuntu package rpm)
#   raspi    the same for arm64: on a Raspberry Pi 4 or 5 with a 64-bit OS,
#            or another arm64 Linux machine
#   osx      .pkg (productbuild)
#   windows  MSI; from Git Bash, with WiX 5 and two extensions:
#              dotnet tool install -g wix --version 5.0.2
#              wix extension add -g WixToolset.UI.wixext/5.0.2
#              wix extension add -g WixToolset.Util.wixext/5.0.2
#            WiX 5 is MS-RL; WiX 6 and later need their Open Source
#            Maintenance Fee EULA accepted first. On a newer .NET than 6:
#            DOTNET_ROLL_FORWARD=Major.
#
# The web app is built with Flutter. Without Flutter, build/web_app/ has to have
# it already, from flutter/build_web.sh on another computer.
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

set --  # more options for configuring
case $platform in
  linux | raspi)
    command -v rpmbuild >/dev/null || {
      echo "rpmbuild is missing: install rpm (apt install rpm)" >&2
      exit 1
    }
    generators="DEB;RPM"
    ;;
  osx) generators=productbuild ;;
  windows)
    generators=WIX
    # The libraries and the C++ runtime go into the executable, the only
    # program file in the MSI: no DLLs to ship.
    set -- -DVCPKG_TARGET_TRIPLET=x64-windows-static \
      -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
    ;;
esac

if [ -z "${CMAKE_BUILD_PARALLEL_LEVEL:-}" ]; then
  CMAKE_BUILD_PARALLEL_LEVEL=$(nproc 2>/dev/null ||
    sysctl -n hw.ncpu 2>/dev/null || echo "${NUMBER_OF_PROCESSORS:-2}")
  export CMAKE_BUILD_PARALLEL_LEVEL
fi

cd "$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
scripts/update_assets.sh --check
if command -v flutter >/dev/null; then
  flutter/build_web.sh
elif [ ! -f build/web_app/index.html ]; then
  echo "no web app: install Flutter, or copy build/web_app/ from a computer" \
    "where flutter/build_web.sh ran" >&2
  exit 1
fi
cmake --preset release "$@"
cmake --build --preset release
ctest --preset release
(cd build/release && cpack -G "$generators" -C Release)
echo "packages in build/packages/:"
ls build/packages
