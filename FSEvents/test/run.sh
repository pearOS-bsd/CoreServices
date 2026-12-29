#!/bin/sh
# On a Mac: the same test program against Apple's FSEvents and against ours, both talking to the Mac's fseventsd.
#   sh test/run.sh [OUT]
set -e
H="$(cd "$(dirname "$0")/.." && pwd)"
O="${1:-$H/out}"
mkdir -p "$O"
O="$(cd "$O" && pwd)"
sh "$H/build.sh" "$O"
cc -Wall -o "$O/fsdiff-apple" "$H/test/fsdiff.c" -framework CoreServices -framework CoreFoundation
# ours under a private install name so that dyld does not take the copy of the shared cache
cp "$O/FSEvents" "$O/FSEvents-test.dylib"
install_name_tool -id "$O/FSEvents-test.dylib" "$O/FSEvents-test.dylib"
codesign -f -s - "$O/FSEvents-test.dylib"
cc -Wall -o "$O/fsdiff-ours" "$H/test/fsdiff.c" "$O/FSEvents-test.dylib" -framework CoreFoundation
if nm -m "$O/fsdiff-ours" | grep FSEvent | grep -v FSEvents-test; then echo "fsdiff-ours does not use our library"; exit 1; fi
# event paths as the daemon reports them: a directory below /private/tmp
for v in apple ours; do
	rm -rf /private/tmp/fsdiff.d
	mkdir /private/tmp/fsdiff.d
	sleep 2
	"$O/fsdiff-$v" /private/tmp/fsdiff.d >"$O/$v.txt" 2>"$O/$v.err" || { echo "$v: exit $?"; tail -5 "$O/$v.txt" "$O/$v.err"; exit 1; }
done
rm -rf /private/tmp/fsdiff.d
if diff "$O/apple.txt" "$O/ours.txt"; then echo "SAME: $(wc -l <"$O/ours.txt") lines"; else echo "DIFFERENT"; exit 1; fi
