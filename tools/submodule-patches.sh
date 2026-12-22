#!/bin/sh
# Local changes to submodules whose upstreams this project cannot push to.
# Each patches/submodules/<path with '/' as '__'>.patch holds every change to
# that submodule relative to its pinned commit.
#
#   submodule-patches.sh apply            apply those not applied yet (CMake does this)
#   submodule-patches.sh save <path>...   regenerate from the working trees
set -eu
cd "$(dirname "$0")/.."
root=$PWD
# The patch a working tree holds, so that work which goes on from there is told
# apart from a tree that a newer patch does not fit.
stamp() { sha256sum < "$2" > "$(git -C "$1" rev-parse --absolute-git-dir)/darling-patch"; }
current() { [ "$(sha256sum < "$2")" = "$(cat "$(git -C "$1" rev-parse --absolute-git-dir)/darling-patch" 2>/dev/null)" ]; }
name() { printf '%s' "$1" | sed 's,/,__,g'; }
case "${1:-}" in
apply)
	for patch in patches/submodules/*.patch; do
		[ -e "$patch" ] || continue
		path=$(basename "$patch" .patch | sed 's,__,/,g')
		if current "$path" "$patch"; then
			continue
		fi
		if git -C "$path" apply --reverse --check --whitespace=nowarn "$root/$patch" 2>/dev/null; then
			stamp "$path" "$patch"
			continue
		fi
		git -C "$path" apply --whitespace=nowarn "$root/$patch" || {
			echo "submodule-patches: $path is neither pristine nor patched with $patch" >&2
			exit 1
		}
		stamp "$path" "$patch"
		echo "patched $path"
	done ;;
save)
	shift
	for path; do
		path=${path%/}
		patch=patches/submodules/$(name "$path").patch
		pin=$(git -C "$(dirname "$path")" ls-tree HEAD "$(basename "$path")" | awk '$2 == "commit" { print $3 }')
		[ -n "$pin" ] || { echo "submodule-patches: $path is not a submodule" >&2; exit 1; }
		index=$(mktemp -u)
		GIT_INDEX_FILE=$index git -C "$path" read-tree "$pin"
		GIT_INDEX_FILE=$index git -C "$path" add -A --ignore-errors .
		GIT_INDEX_FILE=$index git -C "$path" diff --cached --binary --ignore-submodules "$pin" > "$patch"
		rm -f "$index"
		if [ -s "$patch" ]; then stamp "$path" "$patch"; else rm "$patch"; fi
	done ;;
*) echo "usage: $0 apply | save <submodule>..." >&2; exit 2 ;;
esac
