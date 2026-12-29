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
# between two processes, through appleeventsd: every pair of senders and receivers
cc $FLAGS -o "$O/remote-apple" "$H/test/remote.c" -framework CoreFoundation -framework CoreServices
cc $FLAGS -o "$O/remote-ours" "$H/test/remote.c" "$O/AE-test.dylib" -framework CoreFoundation -framework CoreServices
for r in apple ours; do
	for s in apple ours; do
		rm -f "$O/pid"
		"$O/remote-$r" receive "$O/pid" >"$O/recv-$r-$s.txt" &
		for i in 1 2 3 4 5 6 7 8 9 10; do [ -s "$O/pid" ] || sleep 1; done
		"$O/remote-$s" send "$(cat "$O/pid")" >"$O/send-$r-$s.txt" || echo "sender failed $?"
		wait $! || [ $r = apple ] || echo "our receiver did not see quit"
	done
done
bad=0
# The same with our receiver served by its run loop instead of reading the port itself.  (macOS's run loop dispatcher
# asks TCC about the sender, which a test over ssh is not granted, so Apple's receiver cannot take part.)
for s in apple ours; do
	rm -f "$O/pid"
	"$O/remote-ours" loop "$O/pid" >"$O/recv-loop-$s.txt" &
	for i in 1 2 3 4 5 6 7 8 9 10; do [ -s "$O/pid" ] || sleep 1; done
	"$O/remote-$s" send "$(cat "$O/pid")" >"$O/send-loop-$s.txt" || echo "sender failed $?"
	wait $! || echo "our run loop receiver did not see quit"
done
same() {
	grep -v '^processed' "$O/$1.txt" >"$O/a.cmp"
	grep -v '^processed' "$O/$2.txt" >"$O/b.cmp"
	if diff "$O/a.cmp" "$O/b.cmp" >"$O/$2.diff"; then echo "SAME $2: $(wc -l <"$O/$2.txt") lines"
	else echo "DIFFERENT $2 (from $1)"; head -20 "$O/$2.diff" | cut -c1-300; bad=1; fi
}
# every pair must see and answer alike: the receivers install event security handlers, so Apple's takes the events too
for p in apple-ours ours-apple ours-ours loop-apple loop-ours; do
	for side in send recv; do same "$side-apple-apple" "$side-$p"; done
done
grep -c '^processed 0' "$O/recv-ours-apple.txt" >/dev/null || { echo "our receiver took nothing"; bad=1; }
# the message itself: each framework decodes what the other sent
for w in apple ours; do "$O/remote-$w" write "$O/message-$w.bin"; done
for w in apple ours; do for f in apple ours; do "$O/remote-$w" read "$O/message-$f.bin" >"$O/$w-decodes-$f.txt" || echo "$w cannot decode $f"; done; done
same apple-decodes-apple ours-decodes-apple
same apple-decodes-apple apple-decodes-ours
same apple-decodes-apple ours-decodes-ours
exit $bad
