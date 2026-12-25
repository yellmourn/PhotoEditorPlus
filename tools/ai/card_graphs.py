#!/usr/bin/env python3
"""Makes the image model's graphs easier on a graphics card. The numbers that come out are the same.

    card_graphs.py <transformer/model.onnx or vae_decoder.onnx> <folder for the result> [PARTS]

DirectML sends everything up to the next step it leaves to the processor to the card as one job, and Windows resets a card
that works on one job for more than 2 seconds. So these graphs visit the processor often:
- transformer: after every "compare all with all" step (attention), which is also done in PARTS pieces instead of one block
  of several gigabytes;
- picture decoder: after every large convolution, with a single number.

Only the graph is written, the weights stay in the original file. It is named after the first 12 digits of the original's
SHA-256, which is how the AI helper finds it (aiworker/graphs, OrtRuntime.cpp). Needs the Python package "onnx".
"""
import hashlib
import os
import sys

import onnx
from onnx import TensorProto, helper


def split(model, parts):
    graph = model.graph
    for node in graph.node:
        for a in node.attribute:
            if a.name == "allowzero":  # DirectML misreads it, see withoutAllowZero() in OrtRuntime.cpp
                a.i = 0
    readers, maker = {}, {}
    for node in graph.node:
        for name in node.input:
            readers.setdefault(name, []).append(node)
        for name in node.output:
            maker[name] = node
    replaced, dropped = {}, set()
    for number, softmax in enumerate([n for n in graph.node if n.op_type == "Softmax"]):
        # MatMul(q, k) -> Cast(float) -> Softmax -> Cast(half) -> MatMul(.., v)
        up = maker[softmax.input[0]]
        scores = maker[up.input[0]]
        down = readers[softmax.output[0]][0]
        values = readers[down.output[0]][0]
        chain = (scores, up, softmax, down)
        assert [n.op_type for n in chain] + [values.op_type] == ["MatMul", "Cast", "Softmax", "Cast", "MatMul"]
        assert all(len(readers[n.output[0]]) == 1 for n in chain) and values.input[0] == down.output[0]
        q, k = scores.input
        p = f"part{number}_"
        nodes = [helper.make_node("Split", [q], [f"{p}q{i}" for i in range(parts)], name=p + "split", axis=2, num_outputs=parts)]
        for i in range(parts):
            nodes += [
                helper.make_node("MatMul", [f"{p}q{i}", k], [f"{p}a{i}"], name=f"{p}scores{i}"),
                helper.make_node("Cast", [f"{p}a{i}"], [f"{p}b{i}"], name=f"{p}up{i}", to=TensorProto.FLOAT),
                helper.make_node("Softmax", [f"{p}b{i}"], [f"{p}c{i}"], name=f"{p}softmax{i}", axis=-1),
                helper.make_node("Cast", [f"{p}c{i}"], [f"{p}d{i}"], name=f"{p}down{i}", to=TensorProto.FLOAT16),
                helper.make_node("MatMul", [f"{p}d{i}", values.input[1]], [f"{p}e{i}"], name=f"{p}values{i}"),
            ]
        nodes.append(helper.make_node("Concat", [f"{p}e{i}" for i in range(parts)], [p + "joined"], name=p + "join", axis=2))
        # Compress keeps the entries of axis 0 that are marked True (there is one): a copy, and a step DirectML leaves to
        # the processor.
        nodes.append(helper.make_node("Compress", [p + "joined", "keep_all"], [values.output[0]], name=p + "visit", axis=0))
        replaced[id(values)] = nodes
        dropped |= {id(n) for n in chain}
    nodes = []
    for node in graph.node:
        if id(node) not in dropped:
            nodes += replaced.get(id(node), [node])
    nodes = [onnx.NodeProto.FromString(n.SerializeToString()) for n in nodes]
    del graph.node[:]
    graph.node.extend(nodes)
    for node in graph.node:  # notes for people, most of the file's size
        del node.metadata_props[:]
    del graph.value_info[:]
    graph.initializer.append(helper.make_tensor("keep_all", TensorProto.BOOL, [1], [True]))
    return len(replaced)


def pause(model):
    """Every 3 x 3 convolution's result waits for one of its numbers to go to the processor and back (times 0, added)."""
    graph = model.graph
    dims = {i.name: i.dims for i in graph.initializer}
    nodes, pauses = [], 0
    for node in graph.node:
        nodes.append(node)
        if node.op_type != "Conv" or list(dims[node.input[1]][2:]) != [3, 3] or node.output[0] == graph.output[0].name:
            continue
        p, out = f"pause{pauses}_", node.output[0]
        pauses += 1
        node.output[0] = p + "in"
        nodes += [
            helper.make_node("Slice", [p + "in", "pause_from", "pause_to"], [p + "a"], name=p + "one"),
            helper.make_node("Compress", [p + "a", "keep_all"], [p + "b"], name=p + "visit", axis=0),
            helper.make_node("Mul", [p + "b", "pause_zero"], [p + "c"], name=p + "zero"),
            helper.make_node("Add", [p + "in", p + "c"], [out], name=p + "wait"),
        ]
    nodes = [onnx.NodeProto.FromString(n.SerializeToString()) for n in nodes]
    del graph.node[:]
    graph.node.extend(nodes)
    del graph.value_info[:]
    graph.initializer.extend([
        helper.make_tensor("keep_all", TensorProto.BOOL, [1], [True]),
        helper.make_tensor("pause_from", TensorProto.INT64, [4], [0] * 4),
        helper.make_tensor("pause_to", TensorProto.INT64, [4], [1] * 4),
        helper.make_tensor("pause_zero", TensorProto.FLOAT, [1], [0.0]),
    ])
    return pauses


def weights_elsewhere(model, data, name):
    """Weights inside the original file become references to their place in that file."""
    for i in model.graph.initializer:
        if len(i.raw_data) < 1024:
            continue
        at = data.find(i.raw_data)
        assert at >= 0, i.name
        size = len(i.raw_data)
        i.ClearField("raw_data")
        i.data_location = TensorProto.EXTERNAL
        for key, value in (("location", name), ("offset", at), ("length", size)):
            entry = i.external_data.add()
            entry.key, entry.value = key, str(value)


def main():
    source, folder = sys.argv[1], sys.argv[2]
    parts = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    with open(source, "rb") as f:
        data = f.read()
    model = onnx.load(source, load_external_data=False)
    if any(n.op_type == "Conv" for n in model.graph.node):
        done = f"{pause(model)} pauses"
        weights_elsewhere(model, data, "vae_decoder.onnx")
    else:
        done = f"{split(model, parts)} steps in {parts} parts each"
    target = os.path.join(folder, hashlib.sha256(data).hexdigest()[:12] + ".onnx")
    onnx.save(model, target)
    print(f"{target}: {done}")


if __name__ == "__main__":
    main()
