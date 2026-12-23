"""Downloads model packs for a check on the build machine. usage: get_packs.py <Models folder> <pack>..."""
import json, os, shutil, subprocess, sys
root, packs = sys.argv[1], sys.argv[2:]
cat = json.load(open("resources/ai/models.json", encoding="utf-8"))
for p in cat["packs"]:
    if p["id"] in packs:
        for f in p["files"]:
            out = os.path.join(root, "packs", p["id"], f["name"])
            os.makedirs(os.path.dirname(out), exist_ok=True)
            subprocess.run(["curl", "-sSL", "--fail", "--retry", "4", "-o", out, f["url"]], check=True)
shutil.copytree("aimodels/builtin", os.path.join(root, "packs", "builtin"), dirs_exist_ok=True)
