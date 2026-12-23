"""Runs a real FLUX.2 klein part on DirectML in several ways and compares it with the processor.
usage: dml_probe.py <folder> <text|transformer|vae> <dml_probe.exe>"""
import os, subprocess, sys
import numpy as np

HF = "https://huggingface.co/"
MB = HF + "moonbox-dev/FLUX.2-klein-4B-ONNX/resolve/a4db7ae1209a26a46de5a06fcb71eb03c0c59263/"
HL = HF + "hlhc/FLUX.2-klein-4B-onnx-int4/resolve/41667f618148856aeca7722a080f21e4a49db4fa/"
Q = os.environ.get("QUANT", "int8")
FILES = {"text": [MB + Q + "/text_encoder/model.onnx", MB + Q + "/text_encoder/model.onnx.data"],
         "transformer": [MB + Q + "/transformer/model.onnx", MB + Q + "/transformer/model.onnx.data"],
         "vae_encoder": [HL + "vae_encoder.onnx"], "vae_decoder": [HL + "vae_decoder.onnx"]}


def feeds(part):
    r = np.random.default_rng(1)
    if part == "text":
        ids = np.full((1, 512), 151643, np.int64)
        ids[0, :40] = r.integers(100, 20000, 40)
        mask = np.zeros((1, 512), np.int64)
        mask[0, :40] = 1
        return {"input_ids": ids, "attention_mask": mask}, {"batch": 1, "seq": 512}
    if part == "transformer":
        n = 16 * 20
        grid = [[t, y, x, 0] for t in (0, 10) for y in range(16) for x in range(20)]
        return {"hidden_states": r.standard_normal((1, 2 * n, 128)).astype(np.float16),
                "encoder_hidden_states": (r.standard_normal((1, 512, 7680)) * 3).astype(np.float16),
                "timestep": np.array([0.7], np.float16), "img_ids": np.array([grid], np.int64),
                "txt_ids": np.array([[[0, 0, 0, i] for i in range(512)]], np.int64)}, \
            {"batch": 1, "txt_tokens": 512, "img_tokens": 2 * n}
    if part == "vae_encoder":
        return {"image": (r.random((1, 3, 256, 320)) * 2 - 1).astype(np.float32)}, {"n": 1, "h": 256, "w": 320}
    return {"latents": r.standard_normal((1, 128, 16, 20)).astype(np.float32)}, {"n": 1, "lh": 16, "lw": 20}


def compare(name, a, b, part):
    if part == "text":
        a, b = a[:, :40], b[:, :40]
    return f"{name} off by {np.sqrt(((a - b) ** 2).mean()) / np.sqrt((a ** 2).mean()) * 100:.2f}%, finite {np.isfinite(b).all()}"


folder, what, exe = sys.argv[1:4]
import onnxruntime as ort
for part in (["vae_encoder", "vae_decoder"] if what == "vae" else [what]):
    d = os.path.join(folder, part)
    os.makedirs(d, exist_ok=True)
    for u in FILES[part]:
        name = "model.onnx" if part.startswith("vae") else u.rsplit("/", 1)[1]
        subprocess.run(["curl", "-sSL", "--fail", "--retry", "4", "-o", os.path.join(d, name), u], check=True)
    model = os.path.join(d, "model.onnx")
    f, dims = feeds(part)
    refs = {}
    for lvl in ("ORT_ENABLE_ALL", "ORT_ENABLE_BASIC"):
        o = ort.SessionOptions()
        o.graph_optimization_level = getattr(ort.GraphOptimizationLevel, lvl)
        s = ort.InferenceSession(model, o, providers=["CPUExecutionProvider"])
        refs[lvl] = s.run(None, f)[0]
        del s
    a, b = refs["ORT_ENABLE_ALL"], refs["ORT_ENABLE_BASIC"]
    print("RESULT", part, "processor", a.shape, compare("basic vs all", a.astype(np.float32), b.astype(np.float32), part), flush=True)
    lines = []
    for k, x in f.items():
        x.tofile(os.path.join(d, k + ".bin"))
        lines.append(" ".join([k, {"float32": "1", "int64": "7", "float16": "10"}[str(x.dtype)], os.path.join(d, k + ".bin")] + [str(n) for n in x.shape]))
    open(os.path.join(d, "in.txt"), "w").write("\n".join(lines) + "\n")
    fixed = [f"{k}={v}" for k, v in dims.items()]
    for way, args in {"as in the app": ["all"], "fixed sizes": ["all"] + fixed, "basic": ["basic"], "none": ["none"], "fixed basic": ["basic"] + fixed}.items():
        out = os.path.join(d, "out.bin")
        if os.path.exists(out):
            os.remove(out)
        try:
            p = subprocess.run([exe, model, os.path.join(d, "in.txt"), out] + args, capture_output=True, text=True, timeout=600)
            print(f"RESULT {part} [{way}] exit {p.returncode}: {(p.stdout + p.stderr)[-900:].strip()}", flush=True)
        except subprocess.TimeoutExpired as e:
            print(f"RESULT {part} [{way}] too slow: {e.stdout}", flush=True)
        if os.path.exists(out):
            got = np.fromfile(out, a.dtype).reshape(a.shape).astype(np.float32)
            print("RESULT      ", "; ".join(compare(k, r.astype(np.float32), got, part) for k, r in refs.items()), flush=True)
