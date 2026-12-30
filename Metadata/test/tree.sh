# sh tree.sh DIR: the files mddiff works on, made new (DIR is removed first: only its own files)
D="$1"
for f in mdd-a.txt mdd-b.txt "mdd c.png" mdd-link "Mdd Éa.txt" mdd-new.txt mdd-off.txt mdd-late.txt mdd-folder/mdd-inside.txt; do rm -f "$D/$f"; done
rmdir "$D/mdd-folder" "$D" 2>/dev/null || true
[ "$2" = remove ] && exit 0
mkdir -p "$D/mdd-folder"
printf 'hello\n' >"$D/mdd-a.txt"
printf 'second file with more bytes\n' >"$D/mdd-b.txt"
printf '\211PNG\r\n\032\n\0\0\0\015IHDR\0\0\0\002\0\0\0\003\010\002\0\0\0\066\210\111\330\0\0\0\0IEND\256B\140\202' >"$D/mdd c.png"
printf 'abc' >"$D/Mdd Éa.txt"
printf 'inside\n' >"$D/mdd-folder/mdd-inside.txt"
ln -s mdd-a.txt "$D/mdd-link"
