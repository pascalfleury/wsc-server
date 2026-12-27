#!/bin/sh
# Runs the scenarios of docs/gherkin/ against the real wsc-server.
#
#   tests/gherkin/run.sh [behave options] [folder, or its number, or file]...
#   tests/gherkin/run.sh 06
#   tests/gherkin/run.sh --tags=@F-31 06
#   tests/gherkin/run.sh --name=Silence
#
# Without a path it runs the folders that have steps (see `ready` below).
# WSC_BUILD is the build to test, build/dev by default. Needs Linux, podman,
# iproute2 and Python 3.12; no root. Everything runs in namespaces of its own:
# nothing reaches the network, the USB devices, the MIDI ports or the Avahi of
# this computer.
set -eu

ready="06"

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
WSC_BUILD=$(CDPATH= cd -- "${WSC_BUILD:-$root/build/dev}" && pwd)
export WSC_BUILD PYTHONDONTWRITEBYTECODE=1
[ -x "$WSC_BUILD/src/wsc-server" ] || {
  echo "no wsc-server in $WSC_BUILD: build it first" >&2
  exit 1
}

venv=$root/build/gherkin/venv
if ! cmp -s "$here/requirements.txt" "$venv/installed.txt"; then
  python3 -m venv --clear "$venv"
  "$venv/bin/pip" install -q --require-hashes -r "$here/requirements.txt"
  cp "$here/requirements.txt" "$venv/installed.txt"
fi

# Turns "06" and docs/gherkin/... into paths below tests/gherkin/features.
paths=0
for arg; do
  shift
  case $arg in
    -*) ;;
    [0-9][0-9]) arg=$(echo "$here/features/$arg"-*) paths=1 ;;
    *docs/gherkin/*) arg=$here/features/${arg#*docs/gherkin/} paths=1 ;;
    *) paths=1 ;;
  esac
  set -- "$@" "$arg"
done
if [ $paths = 0 ]; then
  for folder in $ready; do set -- "$@" "$here/features/$folder"-*; done
fi

cd "$here"
# The private /run/dbus hides Avahi; the others hide USB, serial and MIDI.
exec podman unshare unshare --net --mount sh -c '
  set -e
  for dir in /run/dbus /dev/snd /sys/class/tty /sys/bus/usb; do
    [ ! -d $dir ] || mount -t tmpfs none $dir
  done
  exec "$@"' sh "$venv/bin/behave" --tags="not @unit and not @not_built" "$@"
