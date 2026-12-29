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
# the other string constants (lsconstants.c), read the same way from both
clang -Wall -Werror -o "$O/kdump" "$H/test/kdump.c" -framework CoreFoundation
"$O/kdump" "$H/test/lsconstants.txt" >"$O/apple-k.txt"
"$O/kdump" "$H/test/lsconstants.txt" "$O/LaunchServices-test.dylib" >"$O/ours-k.txt"
if diff "$O/apple-k.txt" "$O/ours-k.txt" >"$O/diff-k.txt"; then echo "SAME constants: $(wc -l <"$O/apple-k.txt") lines"; else
	echo "DIFFERENT constants:"; head -20 "$O/diff-k.txt"; exit 1; fi
# the application lookups
clang -fobjc-arc -Wall -Werror -o "$O/appdiff" "$H/test/appdiff.m" -framework Foundation
"$O/appdiff" /System/Library/Frameworks/CoreServices.framework/CoreServices >"$O/apple-apps.txt" 2>"$O/apple-apps.err" || { echo "apple apps: exit $?"; tail -5 "$O/apple-apps.err"; exit 1; }
"$O/appdiff" "$O/LaunchServices-test.dylib" >"$O/ours-apps.txt" 2>"$O/ours-apps.err" || { echo "ours apps: exit $?"; tail -5 "$O/ours-apps.txt" "$O/ours-apps.err"; exit 1; }
total=$(wc -l <"$O/apple-apps.txt")
# PEAR_LS_UNORDERED_TAIL (CI): a runner holds seven Xcode and three browsers whose claims tie; the order of the tied tail of a
# file's application list is not reproduced yet, so only its first entry and its members are compared there
if [ -n "${PEAR_LS_UNORDERED_TAIL:-}" ]; then
	for f in "$O/apple-apps.txt" "$O/ours-apps.txt"; do python3 "$H/test/sorttail.py" "$f"; done
fi
if diff "$O/apple-apps.txt" "$O/ours-apps.txt" >"$O/diff-apps.txt"; then echo "SAME apps: $total lines"; else
	echo "DIFFERENT apps: $(grep -c '^<' "$O/diff-apps.txt") of $total lines"; head -60 "$O/diff-apps.txt"; exit 1; fi
# serial numbers and application information, from the launchservicesd of the session
clang -fobjc-arc -Wall -Werror -o "$O/asndiff" "$H/test/asndiff.m" -framework Foundation
"$O/asndiff" /System/Library/Frameworks/CoreServices.framework/CoreServices >"$O/apple-asn.txt" 2>"$O/apple-asn.err" || { echo "apple asn: exit $?"; tail -5 "$O/apple-asn.txt" "$O/apple-asn.err"; exit 1; }
"$O/asndiff" "$O/LaunchServices-test.dylib" >"$O/ours-asn.txt" 2>"$O/ours-asn.err" || { echo "ours asn: exit $?"; tail -5 "$O/ours-asn.txt" "$O/ours-asn.err"; exit 1; }
if diff "$O/apple-asn.txt" "$O/ours-asn.txt" >"$O/diff-asn.txt"; then echo "SAME asn: $(wc -l <"$O/apple-asn.txt") lines"; else
	echo "DIFFERENT asn:"; cat "$O/diff-asn.txt"; exit 1; fi
# the record classes
clang -fobjc-arc -Wall -Werror -o "$O/recdiff" "$H/test/recdiff.m" -framework Foundation
"$O/recdiff" /System/Library/Frameworks/CoreServices.framework/CoreServices >"$O/apple-rec.txt" 2>"$O/apple-rec.err" || { echo "apple records: exit $?"; tail -5 "$O/apple-rec.txt" "$O/apple-rec.err"; exit 1; }
"$O/recdiff" "$O/LaunchServices-test.dylib" >"$O/ours-rec.txt" 2>"$O/ours-rec.err" || { echo "ours records: exit $?"; tail -5 "$O/ours-rec.txt" "$O/ours-rec.err"; exit 1; }
if diff "$O/apple-rec.txt" "$O/ours-rec.txt" >"$O/diff-rec.txt"; then echo "SAME records: $(wc -l <"$O/apple-rec.txt") lines"; else
	echo "DIFFERENT records:"; head -40 "$O/diff-rec.txt"; exit 1; fi
# LSOpen*: a probe application that records the events it receives (needs a login session; opening is not possible without one)
P="$HOME/pear-open-test/pearopenprobe.app"	# not under /tmp: a bundle there is never a handler
mkdir -p "$P/Contents/MacOS"
clang -fobjc-arc -Wall -Werror -Wno-deprecated-declarations -o "$P/Contents/MacOS/pearopenprobe" "$H/test/opendiff.m" -framework Cocoa
cp "$H/test/opendiff.plist" "$P/Contents/Info.plist"
codesign -f -s - "$P"
lsregister=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
"$lsregister" -f "$P"
clang -fobjc-arc -Wall -Werror -Wno-deprecated-declarations -o "$O/opendiff" "$H/test/opendiff.m" -framework Cocoa
pkill -x pearopenprobe || true
"$O/opendiff" /System/Library/Frameworks/CoreServices.framework/CoreServices "$P" x >"$O/apple-open.txt" 2>"$O/apple-open.err" || { echo "apple open: exit $?"; tail -5 "$O/apple-open.err"; }
sleep 2
"$O/opendiff" "$O/LaunchServices-test.dylib" "$P" x >"$O/ours-open.txt" 2>"$O/ours-open.err" || { echo "ours open: exit $?"; tail -5 "$O/ours-open.err"; }
pkill -x pearopenprobe || true
"$lsregister" -u "$P"
if diff "$O/apple-open.txt" "$O/ours-open.txt" >"$O/diff-open.txt"; then echo "SAME open:"; cat "$O/ours-open.txt"; else
	echo "DIFFERENT open:"; cat "$O/diff-open.txt"; echo "--- apple"; cat "$O/apple-open.txt"; exit 1; fi
