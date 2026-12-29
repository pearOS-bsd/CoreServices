#!/bin/sh
# On a Mac, the same program (sflprobe.m) in four pairs:
#   apple      Apple's framework, Apple's sharedfilelistd (the reference)
#   ourclient  our framework,     Apple's sharedfilelistd
#   ours       our framework,     our sharedfilelistd (a private service name and store)
#   appleclient Apple's framework, our sharedfilelistd (Apple's agent is booted out and put back)
#   sh test/run.sh [OUT]      D=<d>/darwin/sharedfilelistd (default: the repository d beside this one)
# The user's lists are copied aside and put back.
set -e
H="$(cd "$(dirname "$0")/.." && pwd)"
O="${1:-$H/out}"
D="${D:-$H/../../d/darwin/sharedfilelistd}"
mkdir -p "$O" /tmp/sfl
O="$(cd "$O" && pwd)"
sh "$H/build.sh" "$O"
SFL="$H" sh "$D/build.sh" "$O"
cp "$O/SharedFileList" "$O/SharedFileList-test.dylib"
install_name_tool -id "$O/SharedFileList-test.dylib" "$O/SharedFileList-test.dylib"
codesign -f -s - "$O/SharedFileList-test.dylib"
clang -fobjc-arc -o "$O/probe-apple" "$H/test/sflprobe.m" -framework Foundation -framework CoreServices
clang -fobjc-arc -o "$O/probe-ours" "$H/test/sflprobe.m" "$O/SharedFileList-test.dylib" -framework Foundation

clang -fobjc-arc -o "$O/wiretest" -I"$H" "$H/test/wiretest.m" "$H/SFLWire.m" -framework Foundation
"$O/wiretest"

S="$HOME/Library/Application Support/com.apple.sharedfilelist"
LISTS="com.apple.LSSharedFileList.RecentDocuments com.apple.LSSharedFileList.FavoriteItems com.apple.LSSharedFileList.FavoriteServers com.apple.LSSharedFileList.RecentApplications org.pearos.SharedFileListTest"
AGENT=com.apple.coreservices.sharedfilelistd
APPLE_PLIST=/System/Library/LaunchAgents/$AGENT.plist
U=$(id -u)
rm -f "$O/backup.tar"
[ -d "$S" ] && tar cf "$O/backup.tar" -C "$S" .

restore() {
	launchctl bootout gui/$U/org.pearos.sfltest 2>/dev/null || true
	launchctl bootout gui/$U/$AGENT 2>/dev/null || true
	sleep 2
	for l in $LISTS; do rm -f "$S/$l.sfl4"; done
	[ -f "$O/backup.tar" ] && tar xf "$O/backup.tar" -C "$S"
	launchctl bootstrap gui/$U $APPLE_PLIST 2>/dev/null || true
}
trap restore EXIT

# the probes over each list; then what a second program sees, and what reaches an observer
pair() {   # probe, store
	for l in $LISTS; do echo "=== $l"; "$1" $l 2>&1; done
	echo "=== second program"
	"$1" com.apple.LSSharedFileList.RecentDocuments watch 6 >"$O/watch.txt" 2>&1 &
	w=$!
	sleep 2
	"$1" com.apple.LSSharedFileList.RecentDocuments add
	wait $w
	cat "$O/watch.txt"
	sleep 8
	echo "=== files"
	python3 "$H/test/dump.py" "$2" $LISTS
}
mask() { sed -E 's/ seed [0-9]+$//'; }

empty() { launchctl kill TERM gui/$U/$AGENT 2>/dev/null || true; sleep 2; for l in $LISTS; do rm -f "$S/$l.sfl4"; done; }

empty; pair "$O/probe-apple" "$S" | mask >"$O/apple.txt"
empty; pair "$O/probe-ours" "$S" | mask >"$O/ourclient.txt"

job() {   # file, label, service, store
	cat >"$1" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>Label</key><string>$2</string><key>MachServices</key><dict><key>$3</key><true/></dict>
<key>ProgramArguments</key><array><string>$O/sharedfilelistd</string></array>
<key>StandardErrorPath</key><string>$O/$2.err</string>
<key>EnvironmentVariables</key><dict>$4</dict></dict></plist>
PLIST
}
for l in $LISTS; do rm -f "$O/store/$l.sfl4"; done
job "$O/private.plist" org.pearos.sfltest org.pearos.sfltest.xpc "<key>SFL_TEST_SERVICE</key><string>org.pearos.sfltest.xpc</string><key>SFL_TEST_STORE</key><string>$O/store</string>"
launchctl bootstrap gui/$U "$O/private.plist"
export SFL_TEST_SERVICE=org.pearos.sfltest.xpc
pair "$O/probe-ours" "$O/store" | mask >"$O/ours.txt"
unset SFL_TEST_SERVICE
launchctl bootout gui/$U/org.pearos.sfltest

empty
# login items are not sharedfilelistd's: our framework and Apple's over the Mac's backgroundtaskmanagementd
for k in apple ours; do "$O/probe-$k" com.apple.LSSharedFileList.SessionLoginItems 2>/dev/null | mask >"$O/login-$k.txt"; "$O/probe-apple" com.apple.LSSharedFileList.SessionLoginItems clean >/dev/null 2>&1; done

pairs="ourclient ours"
# Apple's client needs our daemon under the real name; with System Integrity Protection on, Apple's agent stays
if launchctl bootout gui/$U/$AGENT 2>"$O/bootout.err"; then
	sleep 2
	job "$O/agent.plist" $AGENT $AGENT.xpc ""
	launchctl bootstrap gui/$U "$O/agent.plist"
	pair "$O/probe-apple" "$S" | mask >"$O/appleclient.txt"
	pairs="$pairs appleclient"
else
	echo "appleclient SKIPPED: $(cat "$O/bootout.err")"
fi

fail=0
for p in $pairs; do
	if diff "$O/apple.txt" "$O/$p.txt" >"$O/$p.diff"; then echo "$p SAME: $(wc -l <"$O/apple.txt" | tr -d ' ') lines"
	else echo "$p DIFFERENT: $(grep -c '^[<>]' "$O/$p.diff") lines"; head -60 "$O/$p.diff"; fail=1; fi
done
if diff "$O/login-apple.txt" "$O/login-ours.txt" >"$O/login.diff"; then echo "login items SAME: $(wc -l <"$O/login-apple.txt" | tr -d ' ') lines"
else echo "login items DIFFERENT:"; cat "$O/login.diff"; fail=1; fi
exit $fail
