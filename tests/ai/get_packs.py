"""Downloads model packs for a check on the build machine. usage: get_packs.py <Models folder> <pack>..."""
import json, os, shutil, subprocess, sys
root, packs = sys.argv[1], sys.argv[2:]
if packs == ["depth"]:  # one small model from a pack of gigabytes
    packs = ["t2"]
cat = json.load(open("resources/ai/models.json", encoding="utf-8"))
for p in cat["packs"]:
    if p["id"] in packs:
        for f in p["files"]:
            out = os.path.join(root, "packs", p["id"], f["name"])
            os.makedirs(os.path.dirname(out), exist_ok=True)
            if sys.argv[2] == "depth" and "depth" not in f["name"]:
                open(out, "wb").truncate(f["size"])  # a stand-in, so the pack counts as installed (its other tools fail)
                continue
            subprocess.run(["curl", "-sSL", "--fail", "--retry", "4", "-o", out, f["url"]], check=True)
shutil.copytree("aimodels/builtin", os.path.join(root, "packs", "builtin"), dirs_exist_ok=True)
