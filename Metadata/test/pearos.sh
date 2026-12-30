#!/bin/sh
# Inside a private pearOS test VM (never a system in use: it replaces the running launchd): Apple's Metadata.framework
# and ours against pearOS's mds, on a UFS memory disk.
#   sh pearos.sh DIR     DIR holds mds, mdworker, fseventsd, mddiff-apple, mddiff-ours, Metadata-test.dylib, consts.tsv,
#                        tree.sh and jobs/com.apple.{fseventsd,metadata.mds,mdworker.shared}.plist (of d/darwin)
# apple.txt and ours.txt are left in DIR.
W="$1"
L=/usr/libexec/pearos
cd "$W" || exit 1
chmod +x mds mdworker fseventsd mddiff-apple mddiff-ours
mkdir -p vol run
mount | grep -q "on $W/vol " || mdmfs -s 128m md "$W/vol" || exit 1
for j in cfprefsd.xpc.daemon cfprefsd.xpc.agent distnoted.xpc.daemon distnoted.xpc.agent; do sed "s/@USER@/root/g" $L/jobs/com.apple.$j.plist >run/com.apple.$j.plist; done
for j in fseventsd metadata.mds mdworker.shared; do sed -e "s|/usr/libexec/pearos|$W|g" -e "s|_mdworker|root|g" jobs/com.apple.$j.plist >run/com.apple.$j.plist; done
# mds serves the memory disk only, and logs
sed -i '' "s|<key>Label</key>|<key>EnvironmentVariables</key><dict><key>MDS_VOLUMES</key><string>$W/vol</string><key>MDS_LOG</key><string>1</string></dict><key>StandardErrorPath</key><string>$W/mds.log</string><key>Label</key>|" run/com.apple.metadata.mds.plist
cat >t.sh <<E2
cd $W
export HOME=/var/root
for who in apple ours; do
	sh tree.sh $W/vol/t
	pkill -x mds	# started again by launchd: a new index
	sleep 12
	./mddiff-\$who $W/vol/t consts.tsv >\$who.txt 2>\$who.err; echo "\$who rc \$?"
done
touch done
E2
rm -f done mds.log
pkill -9 -x launchd; pkill -9 -f launchd-mach; pkill -9 -f "launchd\["; pkill -9 -f /usr/sbin/notifyd; pkill -9 -f "pearos/distnoted"; pkill -9 -f "pearos/cfprefsd"; pkill -9 -x mds; pkill -9 -x fseventsd
sleep 2
/sbin/launchd -D "$W/state" /usr/sbin/notifyd $L/lsd-stub "$L/lsd-stub com.apple.containermanagerd" "$W"/run/*.plist "/bin/sh $W/t.sh" >launchd.log 2>&1 &
n=0
while [ ! -e done ] && [ $n -lt 400 ]; do sleep 5; n=$((n + 5)); done
echo "after $n s"; wc -l apple.txt ours.txt
if diff apple.txt ours.txt >diff.txt; then echo "SAME"; else echo "DIFFERENT: $(grep -c '^<' diff.txt) lines"; head -40 diff.txt | cut -c1-300; fi
