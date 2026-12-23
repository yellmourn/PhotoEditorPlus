"""Runs a real FLUX.2 klein part on DirectML in several ways and compares it with the processor.
usage: dml_probe.py <folder> <text|transformer|vae>            (everything; each way in its own process)
       dml_probe.py <folder> <part> <way>                      (one way)"""
import os, subprocess, sys, time
import numpy as np

HF = "https://huggingface.co/"
MB = HF + "moonbox-dev/FLUX.2-klein-4B-ONNX/resolve/a4db7ae1209a26a46de5a06fcb71eb03c0c59263/"
HL = HF + "hlhc/FLUX.2-klein-4B-onnx-int4/resolve/41667f618148856aeca7722a080f21e4a49db4fa/"
Q = os.environ.get("QUANT", "int8")
FILES = {"text": [MB + Q + "/text_encoder/model.onnx", MB + Q + "/text_encoder/model.onnx.data"],
         "transformer": [MB + Q + "/transformer/model.onnx", MB + Q + "/transformer/model.onnx.data"],
         "vae_encoder": [HL + "vae_encoder.onnx"], "vae_decoder": [HL + "vae_decoder.onnx"]}
WAYS = ["cpu", "dml", "dml-noopt", "dml-basic", "dml-fixed"]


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


def one(folder, part, way):
    import onnxruntime as ort
    o = ort.SessionOptions()
    o.log_severity_level = 3
    f, dims = feeds(part)
    prov = ["CPUExecutionProvider"]
    if way != "cpu":
        prov = ["DmlExecutionProvider", "CPUExecutionProvider"]
        o.enable_mem_pattern = False
        o.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    if "noopt" in way:
        o.graph_optimization_level = ort.GraphOptimizationLevel.ORT_DISABLE_ALL
    if "basic" in way:
        o.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_BASIC
    if "fixed" in way:
        for k, v in dims.items():
            o.add_free_dimension_override_by_name(k, v)
    d = os.path.join(folder, part)
    t = time.time()
    s = ort.InferenceSession(os.path.join(d, "vae.onnx" if part.startswith("vae") else "model.onnx"), o, providers=prov)
    t1 = time.time()
    out = s.run(None, f)[0].astype(np.float32)
    t2 = time.time()
    out2 = s.run(None, f)[0].astype(np.float32)
    msg = f"RESULT {part} {way}: opened {t1 - t:.1f}s, run {t2 - t1:.1f}s, again {time.time() - t2:.1f}s, providers {s.get_providers()}, finite {np.isfinite(out).all()}"
    ref = os.path.join(d, "ref.npy")
    if way == "cpu":
        np.save(ref, out)
    elif os.path.exists(ref):
        a = np.load(ref)
        if part == "text":
            a, out, out2 = a[:, :40], out[:, :40], out2[:, :40]
        rms = np.sqrt((a ** 2).mean())
        msg += f", off by {np.sqrt(((a - out) ** 2).mean()) / rms * 100:.2f}% / {np.sqrt(((a - out2) ** 2).mean()) / rms * 100:.2f}%"
    print(msg, flush=True)


if len(sys.argv) > 3:
    one(*sys.argv[1:4])
else:
    folder, what = sys.argv[1:3]
    for part in (["vae_encoder", "vae_decoder"] if what == "vae" else [what]):
        d = os.path.join(folder, part)
        os.makedirs(d, exist_ok=True)
        for u in FILES[part]:
            name = "vae.onnx" if part.startswith("vae") else u.rsplit("/", 1)[1]
            subprocess.run(["curl", "-sSL", "--fail", "--retry", "4", "-o", os.path.join(d, name), u], check=True)
        for way in WAYS:
            try:
                p = subprocess.run([sys.executable, __file__, folder, part, way], capture_output=True, text=True, timeout=1500)
                print(p.stdout[-1500:], flush=True)
                if p.returncode:
                    print(f"RESULT {part} {way}: FAILED {p.returncode}\n{p.stderr[-1500:]}", flush=True)
            except subprocess.TimeoutExpired:
                print(f"RESULT {part} {way}: too slow", flush=True)
