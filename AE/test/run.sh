#!/bin/sh
# On a Mac: the same test program over Apple's AE and over ours.
#   sh test/run.sh [OUT]
set -e
H="$(cd "$(dirname "$0")/.." && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
O="$(cd "$O" && pwd)"
sh "$H/build.sh" "$O"
clang -w -o "$O/aediff-apple" "$H/test/aediff.c" -framework CoreServices -framework CoreFoundation
# ours under a private install name so that dyld does not take the copy of the shared cache
cp "$O/AE" "$O/AE-test.dylib"
install_name_tool -id "$O/AE-test.dylib" "$O/AE-test.dylib"
codesign -f -s - "$O/AE-test.dylib"
clang -w -o "$O/aediff-ours" "$H/test/aediff.c" "$O/AE-test.dylib" -framework CoreFoundation -framework CoreServices
if nm -m "$O/aediff-ours" | grep ' _AE' | grep -v AE-test; then echo "aediff-ours does not use our library"; exit 1; fi
"$O/aediff-apple" >"$O/apple.txt" || { echo "apple: exit $?"; tail -3 "$O/apple.txt"; exit 1; }
"$O/aediff-ours" >"$O/ours.txt" || { echo "ours: exit $?"; tail -3 "$O/ours.txt"; exit 1; }
total=$(wc -l <"$O/apple.txt")
if diff "$O/apple.txt" "$O/ours.txt" >"$O/diff.txt"; then echo "SAME: $total lines"; else
	echo "DIFFERENT: $(grep -c '^<' "$O/diff.txt") of $total lines"; head -40 "$O/diff.txt" | cut -c1-300; exit 1; fi
# each reads the flattened event the other wrote
for w in apple ours; do "$O/aediff-$w" write "$O/event-$w.bin"; done
for w in apple ours; do "$O/aediff-$w" read "$O/event-apple.bin" >"$O/$w-read-apple.txt"; "$O/aediff-$w" read "$O/event-ours.bin" >"$O/$w-read-ours.txt"; done
for f in ours-read-apple apple-read-ours ours-read-ours; do
	if diff "$O/apple-read-apple.txt" "$O/$f.txt"; then echo "SAME $f: $(wc -l <"$O/$f.txt") lines"; else echo "DIFFERENT $f"; exit 1; fi
done
