"""Small stand-ins for the steps DirectML trips over. usage: dml_small.py <folder> <dml_probe.exe>"""
import itertools, os, subprocess, sys
import numpy as np, onnx, onnxruntime as ort
from onnx import helper as h, numpy_helper as nh, TensorProto as T

folder, exe = sys.argv[1:3]
os.makedirs(folder, exist_ok=True)
rng = np.random.default_rng(0)


def test(label, nodes, inits, feeds, out, out_type):
    g = h.make_graph(nodes, "g", [h.make_tensor_value_info(k, h.np_dtype_to_tensor_dtype(v.dtype), [None] * v.ndim) for k, v in feeds.items()],
                     [h.make_tensor_value_info(out, out_type, None)], [nh.from_array(v, k) for k, v in inits.items()])
    m = h.make_model(g, opset_imports=[h.make_opsetid("", 20), h.make_opsetid("com.microsoft", 1)], ir_version=10)
    p = os.path.join(folder, "m.onnx")
    onnx.save(m, p)
    a = ort.InferenceSession(p, providers=["CPUExecutionProvider"]).run(None, feeds)[0]
    with open(os.path.join(folder, "in.txt"), "w") as f:
        for k, v in feeds.items():
            v.tofile(os.path.join(folder, k + ".bin"))
            f.write(" ".join([k, {"float32": "1", "int64": "7", "float16": "10"}[str(v.dtype)], os.path.join(folder, k + ".bin")] + [str(n) for n in v.shape]) + "\n")
    o = os.path.join(folder, "o.bin")
    if os.path.exists(o):
        os.remove(o)
    r = subprocess.run([exe, p, os.path.join(folder, "in.txt"), o, "all"], capture_output=True, text=True, timeout=120)
    msg = r.stdout.strip()[-230:]
    if os.path.exists(o):
        b = np.fromfile(o, a.dtype)
        msg = f"ok shape cpu {a.shape}, count {b.size}/{a.size}"
        if b.size == a.size:
            msg += f", off by {np.sqrt(((a.ravel().astype(float) - b) ** 2).mean()) / np.sqrt((a.astype(float) ** 2).mean()) * 100:.2f}%"
    print("RESULT", label, "->", msg, flush=True)


def mm(bits, N, K=256, al=4):
    blob = 32 * bits // 8
    return (h.make_node("MatMulNBits", ["x", "q", "s"], ["y"], domain="com.microsoft", K=K, N=N, bits=bits, block_size=32, accuracy_level=al),
            {"q": rng.integers(0, 256, (N, K // 32, blob), dtype=np.uint8), "s": (rng.random((N, K // 32)) * .01 + .001).astype(np.float16)})


x = rng.standard_normal((1, 64, 256)).astype(np.float16)
for bits, N in itertools.product((4, 8), (1024, 4096)):
    n, i = mm(bits, N)
    test(f"MatMulNBits {bits} bit N={N}", [n], i, {"x": x}, "y", T.FLOAT16)
    for az, shape in itertools.product((0, 1), ([1, 64, -1, 128], [0, 0, -1, 128], [1, 64, N // 128, 128])):
        if az and 0 in shape:
            continue
        test(f"  + Reshape {shape} allowzero={az}", [n, h.make_node("Reshape", ["y", "sh"], ["z"], allowzero=az)], {**i, "sh": np.array(shape, np.int64)}, {"x": x}, "z", T.FLOAT16)
y = rng.standard_normal((1, 64, 1024)).astype(np.float16)
for az in (0, 1):
    test(f"Reshape alone allowzero={az}", [h.make_node("Reshape", ["y0", "sh"], ["z"], allowzero=az)], {"sh": np.array([1, 64, -1, 128], np.int64)}, {"y0": y}, "z", T.FLOAT16)
    test(f"Reshape alone, size from Shape, allowzero={az}", [h.make_node("Shape", ["y0"], ["a"], start=0, end=2), h.make_node("Concat", ["a", "b"], ["sh"], axis=0),
         h.make_node("Reshape", ["y0", "sh"], ["z"], allowzero=az)], {"b": np.array([-1, 128], np.int64)}, {"y0": y}, "z", T.FLOAT16)
