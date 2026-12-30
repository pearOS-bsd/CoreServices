#!/bin/sh
# On a Mac with Spotlight indexing on: the same program over Apple's Metadata.framework and over ours, both asking the
# Mac's mds.   sh test/run.sh [OUT]      The test files are made in ~/pear-mddiff and removed again.
set -e
H="$(cd "$(dirname "$0")/.." && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
O="$(cd "$O" && pwd)"
sh "$H/build.sh" "$O"
clang -w -o "$O/mddiff-apple" "$H/test/mddiff.c" -framework CoreServices -framework CoreFoundation
# ours under a private install name so that dyld does not take the copy of the shared cache
cp "$O/Metadata" "$O/Metadata-test.dylib"
install_name_tool -id "$O/Metadata-test.dylib" "$O/Metadata-test.dylib"
codesign -f -s - "$O/Metadata-test.dylib"
clang -w -o "$O/mddiff-ours" "$H/test/mddiff.c" "$O/Metadata-test.dylib" -framework CoreFoundation -framework CoreServices
if nm -m "$O/mddiff-ours" | grep -E ' _(MD|_MD|kMD|_kMD)' | grep -v Metadata-test; then echo "mddiff-ours does not use our library"; exit 1; fi

D="$HOME/pear-mddiff"
clean() {
	for f in mdd-a.txt mdd-b.txt "mdd c.png" mdd-link "Mdd Éa.txt" mdd-new.txt mdd-off.txt mdd-late.txt mdd-folder/mdd-inside.txt; do rm -f "$D/$f"; done
	rmdir "$D/mdd-folder" "$D" 2>/dev/null || true
}
make_tree() {
	clean
	mkdir -p "$D/mdd-folder"
	printf 'hello\n' >"$D/mdd-a.txt"
	printf 'second file with more bytes\n' >"$D/mdd-b.txt"
	printf '\211PNG\r\n\032\n\0\0\0\015IHDR\0\0\0\002\0\0\0\003\010\002\0\0\0\066\210\111\330\0\0\0\0IEND\256B\140\202' >"$D/mdd c.png"
	printf 'abc' >"$D/Mdd Éa.txt"
	printf 'inside\n' >"$D/mdd-folder/mdd-inside.txt"
	ln -s mdd-a.txt "$D/mdd-link"
	# until mds has them all
	i=0
	while [ "$(mdfind -onlyin "$D" 'kMDItemFSName == "mdd*"cd' | wc -l)" -lt 6 ]; do
		i=$((i + 1)); [ $i -lt 90 ] || { echo "mds does not index $D"; mdfind -onlyin "$D" 'kMDItemFSName == "*"'; exit 1; }
		sleep 1
	done
	sleep 5
}
trap clean EXIT
for who in apple ours; do
	make_tree
	"$O/mddiff-$who" "$D" "$H/consts.tsv" >"$O/$who.txt" 2>"$O/$who.err" || { echo "$who: exit $?"; tail -5 "$O/$who.txt" "$O/$who.err"; exit 1; }
done
if diff "$O/apple.txt" "$O/ours.txt" >"$O/diff.txt"; then echo "SAME: $(wc -l <"$O/apple.txt" | tr -d ' ') lines"; else
	echo "DIFFERENT: $(grep -c '^<' "$O/diff.txt") of $(wc -l <"$O/apple.txt" | tr -d ' ') lines"; head -${DIFF_LINES:-60} "$O/diff.txt" | cut -c1-300; exit 1; fi
