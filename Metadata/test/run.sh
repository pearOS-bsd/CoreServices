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
install_name_tool -id @executable_path/Metadata-test.dylib "$O/Metadata-test.dylib"
codesign -f -s - "$O/Metadata-test.dylib"
clang -w -o "$O/mddiff-ours" "$H/test/mddiff.c" "$O/Metadata-test.dylib" -framework CoreFoundation -framework CoreServices
if nm -m "$O/mddiff-ours" | grep -E ' _(MD|_MD|kMD|_kMD)' | grep -v Metadata-test; then echo "mddiff-ours does not use our library"; exit 1; fi

D="$HOME/pear-mddiff"
clean() { sh "$H/test/tree.sh" "$D" remove; }
make_tree() {
	sh "$H/test/tree.sh" "$D"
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
	# the alarm: a server that stops answering must not hang the run without a word
	perl -e 'alarm 420; exec @ARGV' "$O/mddiff-$who" "$D" "$H/consts.tsv" >"$O/$who.txt" 2>"$O/$who.err" || { echo "$who: exit $?"; tail -5 "$O/$who.txt" "$O/$who.err"; exit 1; }
done
if diff "$O/apple.txt" "$O/ours.txt" >"$O/diff.txt"; then echo "SAME: $(wc -l <"$O/apple.txt" | tr -d ' ') lines"; else
	echo "DIFFERENT: $(grep -c '^<' "$O/diff.txt") of $(wc -l <"$O/apple.txt" | tr -d ' ') lines"; head -${DIFF_LINES:-60} "$O/diff.txt" | cut -c1-300; exit 1; fi
