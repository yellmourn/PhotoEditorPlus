# Makes tiny ONNX models (and a models.json) to test the AI plumbing without real models.
# Usage: python3 make_test_models.py <Models folder>   (then PEP_AI_MODELS=<Models folder>)
import onnx, json, hashlib, os
from onnx import helper as h, TensorProto as T
import sys
root=sys.argv[1] if len(sys.argv)>1 else '/tmp/aitest/Models'
d=os.path.join(root,'packs','test'); os.makedirs(d,exist_ok=True)
def save(g,name):
    m=h.make_model(g,opset_imports=[h.make_opsetid('',17)]); m.ir_version=8
    onnx.checker.check_model(m); onnx.save(m,os.path.join(d,name))
# subject: mean over channels of a 64x64 input
g=h.make_graph([h.make_node('ReduceMean',['input'],['out'],axes=[1],keepdims=1)],'subj',
  [h.make_tensor_value_info('input',T.FLOAT,[1,3,64,64])],[h.make_tensor_value_info('out',T.FLOAT,[1,1,64,64])])
save(g,'subject.onnx')
# upscale x4 nearest, dynamic
scales=h.make_tensor('scales',T.FLOAT,[4],[1,1,4,4])
g=h.make_graph([h.make_node('Resize',['input','','scales'],['out'],mode='nearest')],'up',
  [h.make_tensor_value_info('input',T.FLOAT,[1,3,'h','w'])],[h.make_tensor_value_info('out',T.FLOAT,[1,3,'H','W'])],[scales])
save(g,'up.onnx')
# inpaint: out = (image*(1-mask) + 0.5*mask)*255, fp16 image input to test conversion
one=h.make_tensor('one',T.FLOAT,[1],[1.0]); half=h.make_tensor('half',T.FLOAT,[1],[0.5]); k=h.make_tensor('k',T.FLOAT,[1],[255.0])
g=h.make_graph([h.make_node('Cast',['image'],['img32'],to=T.FLOAT),
  h.make_node('Sub',['one','mask'],['inv']),h.make_node('Mul',['img32','inv'],['a']),h.make_node('Mul',['mask','half'],['b']),
  h.make_node('Add',['a','b'],['c']),h.make_node('Mul',['c','k'],['output'])],'inp',
  [h.make_tensor_value_info('image',T.FLOAT16,[1,3,64,64]),h.make_tensor_value_info('mask',T.FLOAT,[1,1,64,64])],
  [h.make_tensor_value_info('output',T.FLOAT,[1,3,64,64])],[one,half,k])
save(g,'inpaint.onnx')
# depth: mean of channels at 56x56
g=h.make_graph([h.make_node('ReduceMean',['pixel_values'],['predicted_depth'],axes=[1],keepdims=0)],'depth',
  [h.make_tensor_value_info('pixel_values',T.FLOAT,[1,3,56,56])],[h.make_tensor_value_info('predicted_depth',T.FLOAT,[1,56,56])])
save(g,'depth.onnx')
files=[]
for n in sorted(os.listdir(d)):
    p=os.path.join(d,n); files.append({"name":n,"url":"","sha256":hashlib.sha256(open(p,'rb').read()).hexdigest(),"size":os.path.getsize(p)})
cat={"version":1,"packs":[{"id":"test","tier":0,"name":"Test pack","files":files}],
 "models":[
  {"id":"t-subject","pack":"test","task":"subject","quality":1,"files":{"model":"subject.onnx"},"input":{"size":64},"output":{"index":0}},
  {"id":"t-up","pack":"test","task":"upscale","scale":4,"tile":32,"overlap":4,"files":{"model":"up.onnx"},"input":{},"output":{"range":1}},
  {"id":"t-inpaint","pack":"test","task":"inpaint","files":{"model":"inpaint.onnx"},"input":{"size":64},"output":{"range":255}},
  {"id":"t-depth","pack":"test","task":"depth","files":{"model":"depth.onnx"},"input":{"size":56},"output":{}}]}
json.dump(cat,open(os.path.join(root,'models.json'),'w'),indent=1)
print("ok")
