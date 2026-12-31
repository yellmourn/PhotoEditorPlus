#!/usr/bin/env python3
# Makes a model file about half as large: the weights are stored in half precision, each with a step that turns it back into a
# full number when the model is opened. The work itself stays in full precision (half precision is slow on processors).
# Usage: python3 tools/ai/half_weights.py model.onnx smaller.onnx
import onnx,numpy as np,sys
from onnx import numpy_helper as nh,helper as h,TensorProto as T
m=onnx.load(sys.argv[1]); g=m.graph; casts=[]
for i in list(g.initializer):
    if i.data_type==T.FLOAT:
        a=nh.to_array(i)
        if a.size<256 or np.abs(a).max()>60000: continue
        n=i.name; b=nh.from_array(a.astype(np.float16),n+'_h'); g.initializer.remove(i); g.initializer.append(b); casts.append(h.make_node('Cast',[n+'_h'],[n],to=T.FLOAT))
for c in reversed(casts): g.node.insert(0,c)
onnx.checker.check_model(m); onnx.save(m,sys.argv[2])
