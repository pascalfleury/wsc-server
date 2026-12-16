#!/bin/sh
# Raises the project version by one step, files the pending changes under it,
# commits that and tags the commit vX.Y.Z. Pushes nothing.
#
#   scripts/update_version.sh major|minor|patch
#
# Writes the new version to CMakeLists.txt (the source of truth: --version
# and /info/server derive from it) and vcpkg.json. In CHANGELOG.org, the
# entries under "* Unreleased" become the new version's, dated today, and
# "* Unreleased" starts empty; the file is created when missing. The commit
# holds these three files only, with entries of the changelog that were not
# committed yet.
set -eu

usage() {
  echo "usage: $0 major|minor|patch" >&2
  exit 2
}
[ $# -eq 1 ] || usage
part=$1
case $part in major | minor | patch) ;; *) usage ;; esac

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cmake_file=$root/CMakeLists.txt
vcpkg_file=$root/vcpkg.json
changelog=$root/CHANGELOG.org

old=$(sed -nE 's/^project\(wsc_server VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' \
  "$cmake_file")
[ -n "$old" ] || {
  echo "no 'project(wsc_server VERSION x.y.z' in $cmake_file" >&2
  exit 1
}
vcpkg_old=$(sed -nE 's/^ *"version-string": "([^"]*)".*/\1/p' "$vcpkg_file")
[ "$vcpkg_old" = "$old" ] || {
  echo "vcpkg.json has version $vcpkg_old, CMakeLists.txt $old: fix by hand" >&2
  exit 1
}

IFS=. read -r major minor patch <<EOF
$old
EOF
case $part in
  major) new=$((major + 1)).0.0 ;;
  minor) new=$major.$((minor + 1)).0 ;;
  patch) new=$major.$minor.$((patch + 1)) ;;
esac

tag=v$new
if git -C "$root" rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
  echo "the tag $tag exists already" >&2
  exit 1
fi
# Other edits in these files would end up in the version's commit.
git -C "$root" diff --quiet HEAD -- CMakeLists.txt vcpkg.json || {
  echo "CMakeLists.txt or vcpkg.json has uncommitted changes" >&2
  exit 1
}

if [ ! -f "$changelog" ]; then
  cat >"$changelog" <<'EOF'
#+TITLE: wsc-server changelog

Changes per version, newest first. Add each change under "Unreleased";
=scripts/update_version.sh= files them under the next version.

* Unreleased
EOF
fi
grep -q '^\* Unreleased$' "$changelog" || {
  echo "no '* Unreleased' heading in $changelog" >&2
  exit 1
}

# Rewrites $1 through the sed program $2 (portable: no sed -i).
rewrite() {
  sed -E "$2" "$1" >"$1.tmp" && mv "$1.tmp" "$1"
}
rewrite "$cmake_file" "s/^(project\(wsc_server VERSION )$old/\1$new/"
rewrite "$vcpkg_file" "s/^( *\"version-string\": \")$old\"/\1$new\"/"

# The entries under "Unreleased" stay where they are; the new heading
# above them makes them the new version's.
pending=$(awk '/^\* Unreleased$/ { on = 1; next } /^\* / { on = 0 }
               on && NF { n++ } END { print n + 0 }' "$changelog")
awk -v heading="* $new ($(date +%Y-%m-%d))" '
  { print }
  /^\* Unreleased$/ { print ""; print heading }
' "$changelog" >"$changelog.tmp" && mv "$changelog.tmp" "$changelog"

echo "version $old -> $new (CMakeLists.txt, vcpkg.json, CHANGELOG.org)"
[ "$pending" -gt 0 ] ||
  echo "note: no entries under '* Unreleased': $new lists no changes" >&2

git -C "$root" add CHANGELOG.org
git -C "$root" commit -q -m "Release $new." -- \
  CMakeLists.txt vcpkg.json CHANGELOG.org
git -C "$root" tag -a "$tag" -m "Release $new"
echo "committed and tagged $tag; to release it: git push origin HEAD $tag"
