#!/usr/bin/env python3
"""Makes the image model's graph easier on a graphics card: every "compare all with all" step (attention) is done in
PARTS pieces instead of one block of several gigabytes, and after each one the result visits the processor. DirectML
sends everything up to such a visit to the card as one job, and Windows resets a card that works on one job for more than
2 seconds; without the visits the whole model is one job from its second run on. The numbers that come out are the same.

    split_attention.py <transformer/model.onnx> <folder for the result> [PARTS]

Only the graph is written (without weights), named after the first 12 digits of the original's SHA-256, which is how the
AI helper finds it (aiworker/graphs, OrtRuntime.cpp). Needs the Python package "onnx".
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


def main():
    source, folder = sys.argv[1], sys.argv[2]
    parts = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    with open(source, "rb") as f:
        name = hashlib.sha256(f.read()).hexdigest()[:12]
    model = onnx.load(source, load_external_data=False)
    done = split(model, parts)
    target = os.path.join(folder, name + ".onnx")
    onnx.save(model, target)
    print(f"{target}: {done} steps in {parts} parts each")


if __name__ == "__main__":
    main()
