# the content of .sfl4 files under a directory, without what differs from run to run (uuids, bookmarks, lengths)
import os, plistlib, sys

def read(path):
    d = plistlib.load(open(path, "rb"))
    o = d["$objects"]
    def r(u):
        x = o[u.data] if isinstance(u, plistlib.UID) else u
        if isinstance(x, dict) and "NS.keys" in x:
            return {r(k): r(v) for k, v in zip(x["NS.keys"], x["NS.objects"])}
        if isinstance(x, dict) and "NS.objects" in x:
            return [r(v) for v in x["NS.objects"]]
        if isinstance(x, bytes):
            return "data"
        return x
    return r(d["$top"]["root"])

def clean(v):
    if isinstance(v, dict):
        return "{" + ", ".join("%s=%s" % (k, "uuid" if k == "uuid" else clean(v[k])) for k in sorted(v)) + "}"
    if isinstance(v, list):
        return "[" + ", ".join(clean(x) for x in v) + "]"
    return str(v)

root = sys.argv[1]
for name in sys.argv[2:]:
    p = os.path.join(root, name + ".sfl4")
    d = read(p) if os.path.exists(p) else None
    # the Finder of a logged-in Mac edits the sidebar list it is told about; it does not see a private daemon
    if d and name.endswith("FavoriteItems"):
        for i in d["items"]:
            for k in ("com.apple.finder.dontshowonreappearance", "com.apple.LSSharedFileList.ItemIsHidden", "org.pearos.test"):
                i["CustomItemProperties"].pop(k, None)
    print(name, clean(d) if d else "no file")
