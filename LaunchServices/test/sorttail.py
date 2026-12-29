# keep the first entry of every "files ..." line, sort the rest
import sys
out = []
for line in open(sys.argv[1], encoding="utf-8"):
    name, sep, value = line.rstrip("\n").partition(" = ")
    if sep and name.startswith("files "):
        first, *rest = value.split(" | ")
        value = " | ".join([first] + sorted(rest))
    out.append(name + sep + value + "\n")
open(sys.argv[1], "w", encoding="utf-8").write("".join(out))
