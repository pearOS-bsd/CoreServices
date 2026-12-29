#!/bin/sh
# On a Mac: the same test program over Apple's LaunchServices and over ours, both reading the database of the Mac's lsd.
#   sh test/run.sh [OUT]
set -e
H="$(cd "$(dirname "$0")/.." && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
O="$(cd "$O" && pwd)"
sh "$H/build.sh" "$O"
# ours under a private install name so that dyld does not take the copy of the shared cache
cp "$O/LaunchServices" "$O/LaunchServices-test.dylib"
install_name_tool -id "$O/LaunchServices-test.dylib" "$O/LaunchServices-test.dylib"
codesign -f -s - "$O/LaunchServices-test.dylib"
clang -fobjc-arc -Wall -Werror -o "$O/utdiff" "$H/test/utdiff.m" -framework Foundation
# the names of the constants Apple's framework has
sed -n 's/^S(\([A-Za-z0-9_]*\),.*/\1/p' "$H/constants.c" >"$O/constants.txt"
"$O/utdiff" /System/Library/Frameworks/CoreServices.framework/CoreServices "$O/constants.txt" >"$O/apple.txt" 2>"$O/apple.err" || { echo "apple: exit $?"; tail -5 "$O/apple.err"; exit 1; }
"$O/utdiff" "$O/LaunchServices-test.dylib" "$O/constants.txt" >"$O/ours.txt" 2>"$O/ours.err" || { echo "ours: exit $?"; tail -5 "$O/ours.txt" "$O/ours.err"; exit 1; }
total=$(wc -l <"$O/apple.txt")
if diff "$O/apple.txt" "$O/ours.txt" >"$O/diff.txt"; then echo "SAME: $total lines"; else
	echo "DIFFERENT: $(grep -c '^<' "$O/diff.txt") of $total lines"; head -60 "$O/diff.txt"; exit 1; fi
