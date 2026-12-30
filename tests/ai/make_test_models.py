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
# ---- Batch V
def vi(name,shape,t=T.FLOAT): return h.make_tensor_value_info(name,t,shape)
def cst(name,vals,t=T.INT64): return h.make_tensor(name,t,[len(vals)],vals)
# colorize: colour channels from red and green
save(h.make_graph([h.make_node('Slice',['input','s','e','ax'],['a']),h.make_node('Mul',['a','k'],['out'])],'col',
  [vi('input',[1,3,64,64])],[vi('out',[1,2,64,64])],[cst('s',[0]),cst('e',[2]),cst('ax',[1]),cst('k',[40.0],T.FLOAT)]),'colorize.onnx')
# jpeg, restoreface: a little darker
for n,shape in (('jpeg',[1,3,'h','w']),('restoreface',[1,3,512,512])):
    save(h.make_graph([h.make_node('Mul',['input','k'],['out'])],n,[vi('input',shape)],[vi('out',shape)],[cst('k',[0.8],T.FLOAT)]),n+'.onnx')
# style: half the picture, half the style's mean colour
save(h.make_graph([h.make_node('ReduceMean',['style'],['m'],axes=[1,2],keepdims=1),h.make_node('Add',['content','m'],['x']),h.make_node('Mul',['x','k'],['out'])],'style',
  [vi('content',[1,256,256,3]),vi('style',[1,256,256,3])],[vi('out',[1,256,256,3])],[cst('k',[0.5],T.FLOAT)]),'style.onnx')
# names: 512 numbers from the picture
# (allowzero=1 with a -1: DirectML trips over that, the helper has to work around it)
save(h.make_graph([h.make_node('Reshape',['pixel_values','sh'],['x'],allowzero=1),h.make_node('Slice',['x','s','e','ax'],['image_embeds'])],'names',
  [vi('pixel_values',[1,3,32,32])],[vi('image_embeds',[1,512])],[cst('sh',[1,-1]),cst('s',[1000]),cst('e',[1512]),cst('ax',[1])]),'names.onnx')
# search: a photo is its mean colour, the words "red" and "blue" are those colours, everything else is grey. The word list is a tiny
# SentencePiece file; "re" + "d" has to win over "r" + "ed" (its score is better).
import struct
def varint(n):
    out=b''
    while n>127: out+=bytes([n&127|128]); n>>=7
    return out+bytes([n])
def piece(text,score,kind):
    b=text.encode(); b=b'\x0a'+varint(len(b))+b+b'\x15'+struct.pack('<f',score)+b'\x18'+varint(kind)
    return b'\x0a'+varint(len(b))+b
pieces=[('<pad>',0,3),('<eos>',0,3),('<bos>',0,3),('<unk>',0,2)]+[('<0x%02X>'%i,0,6) for i in range(256)]
pieces+=[(t,-i,1) for i,t in enumerate(['\u2581','re','red','ed','bl','ue','blue']+list('abcdefghijklmnopqrstuvwxyz'))]
open(os.path.join(d,'words.model'),'wb').write(b''.join(piece(*p) for p in pieces)+b'\x12\x02\x18\x01')
table=[[0.01,0.01,0.01] for _ in pieces]; table[0]=table[1]=[0,0,0]
table[[p[0] for p in pieces].index('red')]=[1,-1,-1]; table[[p[0] for p in pieces].index('blue')]=[-1,-1,1]
save(h.make_graph([h.make_node('Gather',['table','input_ids'],['g'],axis=0),h.make_node('ReduceSum',['g','ax'],['pooler_output'],keepdims=0)],'words',
  [vi('input_ids',[1,8],T.INT64)],[vi('pooler_output',[1,3])],[h.make_tensor('table',T.FLOAT,[len(pieces),3],[v for r in table for v in r]),cst('ax',[1])]),'words.onnx')
save(h.make_graph([h.make_node('ReduceMean',['pixel_values'],['pooler_output'],axes=[2,3],keepdims=0)],'look',
  [vi('pixel_values',[1,3,32,32])],[vi('pooler_output',[1,3])]),'look.onnx')
# FLUX.2: half precision like the real one. The text model repeats the mask, the image model steers towards the first picture it is given.
save(h.make_graph([h.make_node('Cast',['attention_mask'],['m'],to=T.FLOAT16),h.make_node('Unsqueeze',['m','ax'],['u']),h.make_node('Tile',['u','r'],['out'])],'text',
  [vi('input_ids',[1,512],T.INT64),vi('attention_mask',[1,512],T.INT64)],[vi('out',[1,512,7680],T.FLOAT16)],[cst('ax',[2]),cst('r',[1,1,7680])]),'text.onnx')
save(h.make_graph([h.make_node('Reshape',['hidden_states','sh'],['hs'],allowzero=1),h.make_node('Mul',['hs','k'],['out'])],'flux',
  [vi('hidden_states',[1,'n',128],T.FLOAT16),vi('encoder_hidden_states',[1,512,7680],T.FLOAT16),vi('timestep',[1],T.FLOAT16),vi('img_ids',[1,'n',4],T.INT64),
   vi('txt_ids',[1,512,4],T.INT64)],[vi('out',[1,'n',128],T.FLOAT16)],[h.make_tensor('k',T.FLOAT16,[1],[0.5]),cst('sh',[1,-1,128])]),'transformer.onnx')
save(h.make_graph([h.make_node('AveragePool',['image'],['p'],kernel_shape=[16,16],strides=[16,16]),h.make_node('Tile',['p','r'],['t']),
   h.make_node('Slice',['t','s','e','ax'],['latent'])],'enc',[vi('image',[1,3,'h','w'])],[vi('latent',[1,128,'a','b'])],
   [cst('r',[1,43,1,1]),cst('s',[0]),cst('e',[128]),cst('ax',[1])]),'vae_encoder.onnx')
save(h.make_graph([h.make_node('Slice',['latent','s','e','ax'],['p']),h.make_node('Resize',['p','','sc'],['image'],mode='nearest')],'dec',
   [vi('latent',[1,128,'a','b'])],[vi('image',[1,3,'h','w'])],[cst('s',[0]),cst('e',[3]),cst('ax',[1]),cst('sc',[1.,1.,16.,16.],T.FLOAT)]),'vae_decoder.onnx')
# find: the features are the picture itself, the detector takes what is bright in red (query 0), what is bright in blue (query 1, less sure)
# and the first once more (query 2, has to be left out). Words with a "z" in them (token 57) aren't in the picture.
for n,outs in (('find_vision',('features_288','features_144','features_72')),('find_vision_cpu',('fpn_hidden_state_0','fpn_hidden_state_1','fpn_hidden_state_2'))):
    save(h.make_graph([h.make_node('Identity',['pixel_values'],[o]) for o in outs]+[h.make_node('ReduceMean',['pixel_values'],['extra'],keepdims=0)],n,
      [vi('pixel_values',[1,3,32,32])],[vi(o,[1,3,32,32]) for o in outs]+[vi('extra',[])]),n+'.onnx')
save(h.make_graph([h.make_node('Equal',['input_ids','z'],['e']),h.make_node('Cast',['e'],['f'],to=T.FLOAT),h.make_node('Unsqueeze',['f','ax'],['text_features'])],'find_text',
  [vi('input_ids',[1,8],T.INT64),vi('attention_mask',[1,8],T.INT64)],[vi('text_features',[1,8,1])],[cst('z',[57]),cst('ax',[2])]),'find_text.onnx')
save(h.make_graph([h.make_node('Gather',['features_288','which'],['g'],axis=1),h.make_node('Mul',['g','ten'],['pred_masks']),
   h.make_node('ReduceMax',['text_features'],['gone'],keepdims=0),h.make_node('Mul',['gone','minus'],['x']),h.make_node('Add',['x','five'],['presence_logits']),
   h.make_node('ReduceMean',['features_144'],['m1'],keepdims=0),h.make_node('ReduceMean',['features_72'],['m2'],keepdims=0),h.make_node('Cast',['text_mask'],['tm'],to=T.FLOAT),
   h.make_node('ReduceSum',['tm'],['m3'],keepdims=0),h.make_node('Sum',['m1','m2','m3'],['m']),h.make_node('Mul',['m','zero'],['nothing']),
   h.make_node('Add',['lg','nothing'],['pred_logits']),h.make_node('Add',['bx','nothing'],['pred_boxes'])],'find_detector',
  [vi('features_288',[1,3,32,32]),vi('features_144',[1,3,32,32]),vi('features_72',[1,3,32,32]),vi('text_features',[1,8,1]),vi('text_mask',[1,8],T.INT64)],
  [vi('pred_logits',[1,3]),vi('pred_boxes',[1,3,4]),vi('presence_logits',[1]),vi('pred_masks',[1,3,32,32])],
  [cst('which',[0,2,0]),cst('ten',[10.],T.FLOAT),cst('minus',[-20.],T.FLOAT),cst('five',[5.],T.FLOAT),cst('zero',[0.],T.FLOAT),
   h.make_tensor('lg',T.FLOAT,[1,3],[3.,-0.4,1.]),h.make_tensor('bx',T.FLOAT,[1,3,4],[.25,.25,.5,.75, .5,.5,1.,1., .25,.25,.5,.75])]),'find_detector.onnx')
json.dump(dict({chr(97+i)+'</w>':i+32 for i in range(26)},**{"<|startoftext|>":98,"<|endoftext|>":99}),open(os.path.join(d,'vocab.json'),'w'))
open(os.path.join(d,'merges.txt'),'w').write('#version\nq q\n')
json.dump({"model":{"vocab":{chr(33+i):i for i in range(94)},"merges":["a b"]}},open(os.path.join(d,'tokenizer.json'),'w'))
# Two image models for the second engine. tests/ai/fake_sd.cpp takes its place: it only looks whether the files are there.
more=[]
for pid,choice,names in (("pictures","Stand-in Pictures",("diffusion","text","vae")),("editor","Stand-in Editor",("diffusion","text","vision","vae","lora")),("splitter","",("diffusion","text","vae","lora"))):
    e=os.path.join(root,'packs',pid); os.makedirs(e,exist_ok=True); fs=[]
    for n in names:
        data=(pid+n).encode(); open(os.path.join(e,n+'.gguf'),'wb').write(data)
        fs.append({"name":n+".gguf","url":"","sha256":hashlib.sha256(data).hexdigest(),"size":len(data)})
    more.append({"id":pid,"tier":2,"name":choice or pid,"extra":True,**({"choice":choice} if choice else {}),"files":fs})
def sdcpp(pid,task,quality,**kw):
    names=[p for p in more if p["id"]==pid][0]["files"]
    return dict({"id":pid+"-"+task,"pack":pid,"task":task,"engine":"sdcpp","quality":quality,"vramMB":10000,"size":256,
      "files":{f["name"][:-5]:f["name"] for f in names}},**kw)
more_models=[sdcpp("pictures","generate",-1,steps=8,multiple=16,fill="picture")]+[
  sdcpp("editor",t,-2,multiple=32,sigmas=[1,0.9,0.75,0.5,0],modelArgs="a=b",fill="reference",pictureWord="Picture",workMB=[100,1.2],fillAdd="Add %1 %2, at most %3 percent wide.") for t in ("generate","edit")]+[sdcpp("splitter","layers",1,steps=8,multiple=32,cfg=4,flowShift=3,quick={"steps":4,"cfg":1})]
# The real small models that come with the program.
import shutil
here=os.path.dirname(os.path.abspath(__file__)); shutil.copytree(os.path.join(here,'../../aimodels/builtin'),os.path.join(root,'packs','builtin'),dirs_exist_ok=True)
real=json.load(open(os.path.join(here,'../../resources/ai/models.json'),encoding='utf-8'))
files=[]
for n in sorted(os.listdir(d)):
    p=os.path.join(d,n); files.append({"name":n,"url":"","sha256":hashlib.sha256(open(p,'rb').read()).hexdigest(),"size":os.path.getsize(p)})
cat={"version":1,"packs":[{"id":"test","tier":0,"name":"Test pack","files":files}]+[p for p in real["packs"] if p["id"]=="builtin"]+more,
 "models":[
  {"id":"t-subject","pack":"test","task":"subject","quality":1,"files":{"model":"subject.onnx"},"input":{"size":64},"output":{"index":0}},
  {"id":"t-up","pack":"test","task":"upscale","scale":4,"tile":32,"overlap":4,"files":{"model":"up.onnx"},"input":{},"output":{"range":1}},
  {"id":"t-inpaint","pack":"test","task":"inpaint","files":{"model":"inpaint.onnx"},"input":{"size":64},"output":{"range":255}},
  {"id":"t-depth","pack":"test","task":"depth","files":{"model":"depth.onnx"},"input":{"size":56},"output":{}},
  {"id":"t-colorize","pack":"test","task":"colorize","files":{"model":"colorize.onnx"},"size":64},
  {"id":"t-jpeg","pack":"test","task":"jpeg","scale":1,"tile":64,"overlap":8,"multiple":8,"files":{"model":"jpeg.onnx"},"input":{},"output":{"range":1}},
  {"id":"t-restoreface","pack":"test","task":"restoreface","files":{"model":"restoreface.onnx"}},
  {"id":"t-style","pack":"test","task":"style","tile":256,"files":{"model":"style.onnx"}},
  {"id":"t-names","pack":"test","task":"names","files":{"model":"names.onnx"},"input":{"size":32}},
  {"id":"t-search","pack":"test","task":"search","engine":"cpu","files":{"model":"look.onnx","text":"words.onnx","tokenizer":"words.model"},
   "input":{"size":32,"mean":[0.5,0.5,0.5],"std":[0.5,0.5,0.5]},"words":8,"minScore":0.5,"nearBest":0.65},
  {"id":"t-find","pack":"test","task":"find","vramMB":2500,"files":{"vision":"find_vision.onnx","visionProcessor":"find_vision_cpu.onnx","text":"find_text.onnx",
     "detector":"find_detector.onnx","vocab":"vocab.json","merges":"merges.txt"},"input":{"size":32,"mean":[0.5]*3,"std":[0.5]*3},"tokens":8,"minScore":0.25,
     "visionOutputs":["features_288","features_144","features_72"],"visionProcessorOutputs":["fpn_hidden_state_0","fpn_hidden_state_1","fpn_hidden_state_2"],
     "features":["features_288","features_144","features_72"]}]
  +[{"id":"t-"+k,"pack":"test","task":k,"engine":"flux2","label":"FLUX test","vramMB":10000,"size":256,"steps":2,"files":{"tokenizer":"tokenizer.json","text":"text.onnx",
     "transformer":"transformer.onnx","vaeEncoder":"vae_encoder.onnx","vaeDecoder":"vae_decoder.onnx"}} for k in ("generate","edit")]
  +more_models+[m for m in real["models"] if m["pack"]=="builtin"]}
json.dump(cat,open(os.path.join(root,'models.json'),'w'),indent=1)
print("ok")
