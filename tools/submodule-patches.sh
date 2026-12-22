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
name() { printf '%s' "$1" | sed 's,/,__,g'; }
case "${1:-}" in
apply)
	for patch in patches/submodules/*.patch; do
		[ -e "$patch" ] || continue
		path=$(basename "$patch" .patch | sed 's,__,/,g')
		if git -C "$path" apply --reverse --check --whitespace=nowarn "$root/$patch" 2>/dev/null; then
			continue
		fi
		git -C "$path" apply --whitespace=nowarn "$root/$patch" || {
			echo "submodule-patches: $path is neither pristine nor patched with $patch" >&2
			exit 1
		}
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
		[ -s "$patch" ] || rm "$patch"
	done ;;
*) echo "usage: $0 apply | save <submodule>..." >&2; exit 2 ;;
esac
