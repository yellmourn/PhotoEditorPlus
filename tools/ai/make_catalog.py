#!/usr/bin/env python3
# Builds resources/ai/models.json: the offline AI packs and models. Every file is pinned to a
# Hugging Face commit, with its size and SHA-256 taken from the Hub, so setup can check downloads.
# Usage: python3 tools/ai/make_catalog.py > resources/ai/models.json
import hashlib, json, os, sys, urllib.request

def hub(repo):
    with urllib.request.urlopen(f"https://huggingface.co/api/models/{repo}?blobs=true", timeout=60) as r:
        return json.load(r)

_cache = {}
def file(repo, path, name):
    if repo not in _cache:
        _cache[repo] = hub(repo)
    info = _cache[repo]
    sha = info["sha"]
    for s in info["siblings"]:
        if s["rfilename"] == path:
            lfs = s.get("lfs") or {}
            url = f"https://huggingface.co/{repo}/resolve/{sha}/{path}"
            digest = lfs.get("sha256", "")
            if not digest:  # small files aren't in LFS: hash them here
                with urllib.request.urlopen(url, timeout=120) as r:
                    digest = hashlib.sha256(r.read()).hexdigest()
            return {"name": name, "url": url, "size": s.get("size") or lfs.get("size"), "sha256": digest}
    sys.exit(f"{repo}: no {path}")

IMAGENET = {"mean": [0.485, 0.456, 0.406], "std": [0.229, 0.224, 0.225]}

packs = []
models = []

def pack(pid, tier, name, desc, vram, ram, files, **more):
    packs.append({"id": pid, "tier": tier, "name": name, "description": desc, "minVramMB": vram, "minRamMB": ram, **more,
                  "license": ", ".join(sorted({f.pop("license") for f in files})), "files": files})

def F(repo, path, name, lic):
    f = file(repo, path, name)
    f["license"] = lic
    return f

# Comes with the program (aimodels/builtin): small, and used by several tools.
def B(name, lic):
    path = os.path.join(os.path.dirname(__file__), "../../aimodels/builtin", name)
    with open(path, "rb") as f:
        data = f.read()
    return {"name": name, "url": "", "size": len(data), "sha256": hashlib.sha256(data).hexdigest(), "license": lic}

pack("builtin", 0, "Built in", "Harmonize, and finding faces and license plates.", 0, 4096, [
    B("pctnet/pctnet.onnx", "MPL-2.0"),  # github.com/rakutentech/PCT-Net-Image-Harmonization, exported by tools/ai/export_pctnet.py
    B("yunet/yunet.onnx", "MIT"),        # github.com/opencv/opencv_zoo, face_detection_yunet_2023mar
    B("facemesh/facemesh.onnx", "Apache-2.0"), # Google MediaPipe Face Mesh V2, huggingface.co/naklitechie/face-landmarks-onnx
    B("plates/plates.onnx", "MIT"),      # github.com/ankandrew/open-image-models, yolo-v9-s-608; made smaller by tools/ai/half_weights.py
], bundled=True)
models += [
    {"id": "harmonize-pctnet", "pack": "builtin", "task": "harmonize", "label": "PCT-Net", "quality": 10, "vramMB": 300, "size": 256,
     "files": {"model": "pctnet/pctnet.onnx"}},
    {"id": "faces-yunet", "pack": "builtin", "task": "faces", "label": "YuNet", "quality": 10, "vramMB": 200, "size": 640,
     "files": {"model": "yunet/yunet.onnx", "mesh": "facemesh/facemesh.onnx"}},
    {"id": "plates-yolo9s", "pack": "builtin", "task": "plates", "label": "YOLOv9 s plates", "quality": 10, "vramMB": 300, "size": 608, "minScore": 0.3,
     "engine": "cpu",  # quick there; the last step (how many plates) isn't work for a graphics card
     "files": {"model": "plates/plates.onnx"}},
]

# Tier 0: runs on the processor.
pack("t0", 0, "Tier 0 - Essentials (processor)",
     "Select Subject, Remove Background, Object Selection, Remove tool and 4x Upscale. Runs on any PC.", 0, 8192, [
    F("onnx-community/BiRefNet_lite-ONNX", "onnx/model.onnx", "birefnet-lite/model.onnx", "MIT"),
    F("Carve/LaMa-ONNX", "lama_fp32.onnx", "lama/lama_fp32.onnx", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/vision_encoder.onnx", "sam2-tiny/vision_encoder.onnx", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/vision_encoder.onnx_data", "sam2-tiny/vision_encoder.onnx_data", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/prompt_encoder_mask_decoder.onnx", "sam2-tiny/prompt_encoder_mask_decoder.onnx", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-tiny-ONNX", "onnx/prompt_encoder_mask_decoder.onnx_data", "sam2-tiny/prompt_encoder_mask_decoder.onnx_data", "Apache-2.0"),
    F("TheGuy444/Real-ESRGAN-ONNX", "onnx/model.onnx", "realesr-general/model.onnx", "BSD-3-Clause"),
    F("TheGuy444/Real-ESRGAN-ONNX", "onnx/model.data", "realesr-general/model.data", "BSD-3-Clause"),
])
models += [
    {"id": "subject-birefnet-lite", "pack": "t0", "task": "subject", "label": "BiRefNet lite", "quality": 10, "vramMB": 1500,
     "files": {"model": "birefnet-lite/model.onnx"}, "input": dict(size=1024, **IMAGENET), "output": {"index": 0, "activation": "sigmoid"}},
    {"id": "remove-lama", "pack": "t0", "task": "inpaint", "label": "LaMa", "quality": 10, "vramMB": 1500,
     "files": {"model": "lama/lama_fp32.onnx"}, "input": {"size": 512}, "maskValue": "hole", "output": {"range": 255}},
    {"id": "object-sam2-tiny", "pack": "t0", "task": "object", "label": "SAM 2.1 tiny", "quality": 10, "vramMB": 1200,
     "files": {"encoder": "sam2-tiny/vision_encoder.onnx", "decoder": "sam2-tiny/prompt_encoder_mask_decoder.onnx"},
     "input": dict(size=1024, resize="stretch", **IMAGENET), "prompt": "sam2"},
    {"id": "upscale-realesr-general", "pack": "t0", "task": "upscale", "label": "Real-ESRGAN general", "quality": 10, "style": "photo",
     "vramMB": 300, "scale": 4, "tile": 128, "overlap": 8, "files": {"model": "realesr-general/model.onnx"}, "input": {}, "output": {"range": 1}},
]

# Tier 0, second pack: added later, so PCs that already have "t0" keep working without it.
# The names DETR (trained on COCO panoptic) gives to what it finds; ids above 90 are surroundings.
THINGS = {1: "Person", 2: "Bicycle", 3: "Car", 4: "Motorcycle", 5: "Airplane", 6: "Bus", 7: "Train", 8: "Truck", 9: "Boat",
          10: "Traffic light", 11: "Fire hydrant", 13: "Stop sign", 14: "Parking meter", 15: "Bench", 16: "Bird", 17: "Cat",
          18: "Dog", 19: "Horse", 20: "Sheep", 21: "Cow", 22: "Elephant", 23: "Bear", 24: "Zebra", 25: "Giraffe", 27: "Backpack",
          28: "Umbrella", 31: "Handbag", 32: "Tie", 33: "Suitcase", 34: "Frisbee", 35: "Skis", 36: "Snowboard", 37: "Ball",
          38: "Kite", 39: "Baseball bat", 40: "Baseball glove", 41: "Skateboard", 42: "Surfboard", 43: "Tennis racket",
          44: "Bottle", 46: "Wine glass", 47: "Cup", 48: "Fork", 49: "Knife", 50: "Spoon", 51: "Bowl", 52: "Banana", 53: "Apple",
          54: "Sandwich", 55: "Orange", 56: "Broccoli", 57: "Carrot", 58: "Hot dog", 59: "Pizza", 60: "Donut", 61: "Cake",
          62: "Chair", 63: "Couch", 64: "Potted plant", 65: "Bed", 67: "Table", 70: "Toilet", 72: "TV", 73: "Laptop", 74: "Mouse",
          75: "Remote", 76: "Keyboard", 77: "Phone", 78: "Microwave", 79: "Oven", 80: "Toaster", 81: "Sink", 82: "Refrigerator",
          84: "Book", 85: "Clock", 86: "Vase", 87: "Scissors", 88: "Teddy bear", 89: "Hair dryer", 90: "Toothbrush"}
SURROUNDINGS = {95: "Bridge", 125: "Gravel", 128: "House", 148: "River", 149: "Road", 151: "Roof", 154: "Sand", 155: "Sea",
                159: "Snow", 166: "Tent", 171: "Wall", 175: "Wall", 176: "Wall", 177: "Wall", 178: "Water", 181: "Window",
                184: "Tree", 185: "Fence", 187: "Sky", 191: "Pavement", 192: "Mountain", 193: "Grass", 194: "Dirt",
                197: "Building", 198: "Rock", 199: "Wall"}
pack("t0s", 0, "Tier 0 - Photo helpers (processor)",
     "Finds the sky, people and other things in a picture (Select Sky, Sky Replacement, Find Distractions) and removes noise.", 0, 8192, [
    F("Xenova/detr-resnet-50-panoptic", "onnx/model.onnx", "detr-panoptic/model.onnx", "Apache-2.0"),
    F("Heliosoph/scunet-onnx", "scunet_color_real_psnr.onnx", "scunet/scunet_color_real_psnr.onnx", "Apache-2.0"),
    F("Heliosoph/scunet-onnx", "scunet_color_real_psnr.onnx.data", "scunet/scunet_color_real_psnr.onnx.data", "Apache-2.0"),
])
models += [
    {"id": "scene-detr", "pack": "t0s", "task": "scene", "label": "DETR panoptic", "quality": 10, "vramMB": 1200,
     "engine": "cpu",  # DirectML crashes on it (seen on an RTX 4070 Ti)
     "files": {"model": "detr-panoptic/model.onnx"}, "input": dict(short=800, long=1066, **IMAGENET), "minScore": 0.8,
     "sky": 187, "things": {str(k): v for k, v in THINGS.items()}, "surroundings": {str(k): v for k, v in SURROUNDINGS.items()}},
    {"id": "denoise-scunet", "pack": "t0s", "task": "denoise", "label": "SCUNet", "quality": 10, "vramMB": 1500, "scale": 1,
     "tile": 256, "overlap": 16, "multiple": 64, "files": {"model": "scunet/scunet_color_real_psnr.onnx"}, "input": {}, "output": {"range": 1}},
]

# Tier 0, third pack: Neural Filters and Layer Cleanup.
LP = "myn0908/Live-Portrait-ONNX"
CLIP = "Xenova/clip-vit-base-patch32"
pack("t0n", 0, "Tier 0 - Neural Filters (processor)",
     "Colorize, Smile and Gaze, Style Transfer, Photo Restoration and JPEG repair, and naming layers by what they show.", 0, 8192, [
    F("asdfljku/ddcolor-tiny-onnx", "ddcolor_tiny.fp32.onnx", "ddcolor/ddcolor_tiny.fp32.onnx", "Apache-2.0"),
    F(LP, "appearance_feature_extractor.onnx", "liveportrait/appearance_feature_extractor.onnx", "MIT"),
    F(LP, "motion_extractor.onnx", "liveportrait/motion_extractor.onnx", "MIT"),
    F(LP, "stitching.onnx", "liveportrait/stitching.onnx", "MIT"),
    F(LP, "generator_fix_grid.onnx", "liveportrait/generator_fix_grid.onnx", "MIT"),
    F("neurobytemind/GFPGANv1.4.onnx", "GFPGANv1.4.onnx", "gfpgan/GFPGANv1.4.onnx", "Apache-2.0"),
    F("julienkay/FBCNN-onnx", "onnx/fbcnn_color.onnx", "fbcnn/fbcnn_color.onnx", "Apache-2.0"),
    F("nkyygitt/magenta-style-transfer-onnx", "style_transfer.onnx", "magenta-style/style_transfer.onnx", "Apache-2.0"),
    F(CLIP, "onnx/vision_model_quantized.onnx", "clip/vision_model_quantized.onnx", "MIT"),
])
models += [
    {"id": "colorize-ddcolor-tiny", "pack": "t0n", "task": "colorize", "label": "DDColor tiny", "quality": 10, "vramMB": 1000,
     "files": {"model": "ddcolor/ddcolor_tiny.fp32.onnx"}, "size": 512, "colorScale": 0.85, "maxChroma": 45},
    {"id": "face-liveportrait", "pack": "t0n", "task": "face", "label": "LivePortrait", "quality": 10, "vramMB": 1500,
     "files": {"appearance": "liveportrait/appearance_feature_extractor.onnx", "motion": "liveportrait/motion_extractor.onnx",
               "stitching": "liveportrait/stitching.onnx", "generator": "liveportrait/generator_fix_grid.onnx"}},
    {"id": "restoreface-gfpgan", "pack": "t0n", "task": "restoreface", "label": "GFPGAN 1.4", "quality": 10, "vramMB": 1500,
     "files": {"model": "gfpgan/GFPGANv1.4.onnx"}},
    {"id": "jpeg-fbcnn", "pack": "t0n", "task": "jpeg", "label": "FBCNN", "quality": 10, "vramMB": 1500, "scale": 1,
     "tile": 256, "overlap": 16, "multiple": 8, "files": {"model": "fbcnn/fbcnn_color.onnx"}, "input": {}, "output": {"range": 1}},
    {"id": "style-magenta", "pack": "t0n", "task": "style", "label": "Magenta arbitrary style", "quality": 10, "vramMB": 800,
     "files": {"model": "magenta-style/style_transfer.onnx"}, "tile": 256},
    {"id": "names-clip", "pack": "t0n", "task": "names", "label": "CLIP ViT-B/32", "quality": 10, "vramMB": 300,
     "files": {"model": "clip/vision_model_quantized.onnx"},
     "input": {"size": 224, "mean": [0.48145466, 0.4578275, 0.40821073], "std": [0.26862954, 0.26130258, 0.27577711]}},
]

# Tier 0, fourth pack: Browse Photos finds photos by what they show, from a sentence in any language.
# The picture half as q4 and not "quantized" (8 bits): that one finds only half as much (tried on 1000 COCO photos, mean average precision for its
# 80 kinds of things: full size 0.67, q4 0.65, 8 bits 0.40; CLIP ViT-B/32 0.52). The text half loses nothing with 8 bits.
# A photo counts as found from minScore on (cosine), and when it is at least nearBest as good as the best one.
SIGLIP = "onnx-community/siglip2-base-patch32-256-ONNX"
pack("t0p", 0, "Tier 0 - Photo search (processor)",
     "Finds photos in File > Browse Photos by what they show: type \"dog on a beach\", no keywords needed.", 0, 8192, [
    F(SIGLIP, "onnx/vision_model_q4.onnx", "siglip2/vision_model_q4.onnx", "Apache-2.0"),
    F(SIGLIP, "onnx/text_model_quantized.onnx", "siglip2/text_model_quantized.onnx", "Apache-2.0"),
    F(SIGLIP, "tokenizer.model", "siglip2/tokenizer.model", "Apache-2.0"),
])
models += [
    {"id": "search-siglip2-b32", "pack": "t0p", "task": "search", "label": "SigLIP 2 base", "quality": 10, "vramMB": 500,
     "engine": "cpu",  # quick there (about 30 ms for a photo), and the graphics card stays free for the editor
     "files": {"model": "siglip2/vision_model_q4.onnx", "text": "siglip2/text_model_quantized.onnx", "tokenizer": "siglip2/tokenizer.model"},
     "input": {"size": 256, "mean": [0.5, 0.5, 0.5], "std": [0.5, 0.5, 0.5]}, "words": 64, "vector": "pooler_output",
     "minScore": 0.07, "nearBest": 0.65},
]

# Tier 0, fifth pack: Edit Text in Photo. The .yml file has the list of letters the reading model knows.
OCR = "PaddlePaddle/PP-OCRv6_small_%s_onnx"
pack("t0w", 0, "Tier 0 - Words in photos (processor)",
     "Edit Text in Photo: finds and reads the words on signs, labels and posters. Reads about 50 languages.", 0, 4096, [
    F(OCR % "det", "inference.onnx", "ppocr6/find.onnx", "Apache-2.0"),
    F(OCR % "rec", "inference.onnx", "ppocr6/read.onnx", "Apache-2.0"),
    F(OCR % "rec", "inference.yml", "ppocr6/read.yml", "Apache-2.0"),
])
models += [
    {"id": "read-ppocr6", "pack": "t0w", "task": "read", "label": "PP-OCRv6 small", "quality": 10, "vramMB": 500,
     "engine": "cpu",  # quick there, and every line has another length (a graphics card would prepare anew for each)
     "files": {"find": "ppocr6/find.onnx", "read": "ppocr6/read.onnx", "alphabet": "ppocr6/read.yml"}, "size": 1600,
     "input": dict(bgr=True, **IMAGENET), "readInput": {"bgr": True, "mean": [0.5, 0.5, 0.5], "std": [0.5, 0.5, 0.5]}},
]

# Tier 1: better models for a graphics card with 4 GB or more.
pack("t1", 1, "Tier 1 - Quality (4 GB graphics card)",
     "Finer subject edges and hair, a stronger SAM 2 object selection and sharper Real-ESRGAN upscaling.", 3584, 8192, [
    F("onnx-community/BiRefNet-ONNX", "onnx/model_fp16.onnx", "birefnet/model_fp16.onnx", "MIT"),
    F("onnx-community/sam2.1-hiera-small-ONNX", "onnx/vision_encoder.onnx", "sam2-small/vision_encoder.onnx", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-small-ONNX", "onnx/vision_encoder.onnx_data", "sam2-small/vision_encoder.onnx_data", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-small-ONNX", "onnx/prompt_encoder_mask_decoder.onnx", "sam2-small/prompt_encoder_mask_decoder.onnx", "Apache-2.0"),
    F("onnx-community/sam2.1-hiera-small-ONNX", "onnx/prompt_encoder_mask_decoder.onnx_data", "sam2-small/prompt_encoder_mask_decoder.onnx_data", "Apache-2.0"),
    F("imgdesignart/realesrgan-x4-onnx", "onnx/model.onnx", "realesrgan-x4plus/model.onnx", "BSD-3-Clause"),
])
models += [
    {"id": "subject-birefnet", "pack": "t1", "task": "subject", "label": "BiRefNet", "quality": 20, "vramMB": 3000,
     "files": {"model": "birefnet/model_fp16.onnx"}, "input": dict(size=1024, **IMAGENET), "output": {"index": 0, "activation": "sigmoid"}},
    {"id": "object-sam2-small", "pack": "t1", "task": "object", "label": "SAM 2.1 small", "quality": 20, "vramMB": 1500,
     "files": {"encoder": "sam2-small/vision_encoder.onnx", "decoder": "sam2-small/prompt_encoder_mask_decoder.onnx"},
     "input": dict(size=1024, resize="stretch", **IMAGENET), "prompt": "sam2"},
    {"id": "upscale-realesrgan-x4plus", "pack": "t1", "task": "upscale", "label": "Real-ESRGAN x4plus", "quality": 20, "style": "photo",
     "vramMB": 1500, "scale": 4, "tile": 64, "overlap": 8, "files": {"model": "realesrgan-x4plus/model.onnx"}, "input": {}, "output": {"range": 1}},
]

SD15 = "RanaLLC/stable-diffusion-v1-5-inpainting-onnx-fp16"
SD2 = "RanaLLC/stable-diffusion-2-inpainting-onnx-fp16"
def sd(repo, folder, lic):
    return [F(repo, p, f"{folder}/{p}", lic) for p in ("tokenizer/vocab.json", "tokenizer/merges.txt", "text_encoder/model.onnx",
            "unet/model.onnx", "vae_encoder/model.onnx", "vae_decoder/model.onnx")]
def sdModel(mid, pk, folder, label, quality, vram, size, scheduler, pad="<|endoftext|>"):
    return {"padToken": pad, "id": mid, "pack": pk, "task": "generate", "label": label, "quality": quality, "vramMB": vram,
            "files": {"vocab": f"{folder}/tokenizer/vocab.json", "merges": f"{folder}/tokenizer/merges.txt",
                      "text": f"{folder}/text_encoder/model.onnx", "unet": f"{folder}/unet/model.onnx",
                      "vaeEncoder": f"{folder}/vae_encoder/model.onnx", "vaeDecoder": f"{folder}/vae_decoder/model.onnx"},
            "size": size, "latentScale": 0.18215, "steps": 25, "guidance": 7.5, "scheduler": scheduler}

# Tier 2: generative fill (Stable Diffusion 1.5 inpainting) and depth for Relight, 8 GB graphics card.
pack("t2", 2, "Older Tier 2 - Stable Diffusion 1.5 (8 GB graphics card)",
     "Generative Fill and Generative Expand at 512 pixels, and depth maps for Relight. Uses the graphics card heavily.", 7680, 16384,
     sd(SD15, "sd15", "CreativeML-OpenRAIL-M") + [
    F("onnx-community/depth-anything-v2-small", "onnx/model.onnx", "depth-small/model.onnx", "Apache-2.0"),
], old=True)
models += [
    sdModel("generate-sd15", "t2", "sd15", "Stable Diffusion 1.5 inpainting", 20, 6000, 512,
            {"type": "ddim", "trainSteps": 1000, "betaStart": 0.00085, "betaEnd": 0.012, "prediction": "epsilon"}),
    {"id": "depth-anything-small", "pack": "t2", "task": "depth", "label": "Depth Anything V2 small", "quality": 20, "vramMB": 800,
     "files": {"model": "depth-small/model.onnx"}, "input": dict(size=518, multiple=14, keepAspect=True, **IMAGENET),
     "output": {"normalize": "minmax"}},
]

# Tier 3: Stable Diffusion 2 inpainting at 768 pixels, 16 GB graphics card.
pack("t3", 3, "Older Tier 3 - Stable Diffusion 2 (16 GB graphics card)",
     "Generative Fill and Expand with the larger Stable Diffusion 2 model (better detail and prompt following).", 15360, 16384, sd(SD2, "sd2", "CreativeML-OpenRAIL++-M"), old=True)
models += [
    sdModel("generate-sd2", "t3", "sd2", "Stable Diffusion 2 inpainting", 30, 9000, 512,
            {"type": "ddim", "trainSteps": 1000, "betaStart": 0.00085, "betaEnd": 0.012, "prediction": "epsilon"}, pad="!"),
]

# Tiers 2 and 3 since Batch V: FLUX.2 [klein] 4B fills areas, changes pictures from a sentence and needs only 4 steps.
KLEIN = "moonbox-dev/FLUX.2-klein-4B-ONNX"
KLEINVAE = "hlhc/FLUX.2-klein-4B-onnx-int4"  # its picture coder has the normalisation built in
def klein(bits):
    return [F(KLEINVAE, "tokenizer/tokenizer.json", "klein/tokenizer.json", "Apache-2.0"),
            F(KLEINVAE, "vae_encoder.onnx", "klein/vae_encoder.onnx", "Apache-2.0"),
            F(KLEINVAE, "vae_decoder.onnx", "klein/vae_decoder.onnx", "Apache-2.0")] + [
            F(KLEIN, f"{bits}/{part}/{name}", f"klein/{part}/{name}", "Apache-2.0")
            for part in ("text_encoder", "transformer") for name in ("model.onnx", "model.onnx.data")]
def kleinModels(pk, bits, quality, vram, size):
    files = {"tokenizer": "klein/tokenizer.json", "text": "klein/text_encoder/model.onnx", "transformer": "klein/transformer/model.onnx",
             "vaeEncoder": "klein/vae_encoder.onnx", "vaeDecoder": "klein/vae_decoder.onnx"}
    return [{"id": f"{task}-klein-{bits}", "pack": pk, "task": task, "engine": "flux2", "label": f"FLUX.2 klein 4B ({bits})", "quality": quality,
             "hint": "Quick, and good at everything.",
             "vramMB": vram, "files": files, "size": size, "steps": 4} for task in ("generate", "edit")]
DEPTH = F("onnx-community/depth-anything-v2-small", "onnx/model.onnx", "depth-small/model.onnx", "Apache-2.0")
def depthModel(pk, quality):
    return {"id": "depth-anything-small-" + pk, "pack": pk, "task": "depth", "label": "Depth Anything V2 small", "quality": quality, "vramMB": 800,
            "files": {"model": "depth-small/model.onnx"}, "input": dict(size=518, multiple=14, keepAspect=True, **IMAGENET), "output": {"normalize": "minmax"}}

pack("t2e", 2, "Tier 2 - FLUX.2 image model (8 GB graphics card)",
     "Describe a Change, Generative Fill and Expand, Remove Reflections and depth maps for Relight. Uses the graphics card heavily.",
     7680, 16384, klein("int4") + [dict(DEPTH)], choice="FLUX.2 klein")
models += kleinModels("t2e", "int4", 40, 6000, 768) + [depthModel("t2e", 21)]
pack("t3e", 3, "Tier 3 - FLUX.2 image model HD (12 GB graphics card)",
     "The same generative tools with a finer version of the model: closer to what you ask for, with cleaner detail.",
     11776, 16384, klein("int8") + [dict(DEPTH)], replaces="t2e", choice="FLUX.2 klein")
models += kleinModels("t3e", "int8", 50, 9000, 1024) + [depthModel("t3e", 22)]

# Other image models the person can add and choose in the AI windows. They run with the second engine, stable-diffusion.cpp
# (ai/sdcpp, comes with the program), which keeps what doesn't fit on the graphics card in main memory.
# Z-Image can only make pictures: its editing version (Z-Image-Edit) was announced but isn't out (December 2026).
# Not Qwen Image 2.1: its licence allows research and private use only.
pack("t2z", 2, "Image model - Z-Image Turbo (6 GB graphics card)",
     "Generative Fill and Expand with realistic people and photos. Can't change a picture from a sentence (Describe a Change).",
     5632, 16384, [
    F("leejet/Z-Image-Turbo-GGUF", "z_image_turbo-Q8_0.gguf", "zimage/z_image_turbo-Q8_0.gguf", "Apache-2.0"),
    F("Qwen/Qwen3-4B-GGUF", "Qwen3-4B-Q6_K.gguf", "zimage/Qwen3-4B-Q6_K.gguf", "Apache-2.0"),
    F("Comfy-Org/Z-Image-Turbo", "split_files/vae/ae.safetensors", "zimage/ae.safetensors", "Apache-2.0"),
    dict(DEPTH)], extra=True, choice="Z-Image Turbo")
models += [
    {"id": "generate-zimage", "pack": "t2z", "task": "generate", "engine": "sdcpp", "label": "Z-Image Turbo", "quality": 35, "vramMB": 7500,
     "hint": "Strong at realistic photos and people. Describe what the area should show.",
     "files": {"diffusion": "zimage/z_image_turbo-Q8_0.gguf", "text": "zimage/Qwen3-4B-Q6_K.gguf", "vae": "zimage/ae.safetensors"},
     "size": 1024, "multiple": 16, "steps": 8, "fill": "picture",
     "strength": 0.8}, # = 7 of the 8 steps: from pure noise the new part came out paler than the photo around it
    depthModel("t2z", 19)]
pack("t2q", 2, "Image model - Qwen Image Edit (8 GB graphics card, 32 GB memory)",
     "Describe a Change, Remove Reflections, Generative Fill and Expand. Follows long sentences closely, also with text in the picture. "
     "Slower than FLUX.2: what doesn't fit on the graphics card waits in main memory.",
     7680, 24576, [
    F("unsloth/Qwen-Image-Edit-2511-GGUF", "qwen-image-edit-2511-Q4_K_M.gguf", "qwen/qwen-image-edit-2511-Q4_K_M.gguf", "Apache-2.0"),
    F("lightx2v/Qwen-Image-Edit-2511-Lightning", "Qwen-Image-Edit-2511-Lightning-4steps-V1.0-bf16.safetensors", "qwen/lightning-4steps.safetensors", "Apache-2.0"),
    F("unsloth/Qwen2.5-VL-7B-Instruct-GGUF", "Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "qwen/Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "Apache-2.0"),
    F("unsloth/Qwen2.5-VL-7B-Instruct-GGUF", "mmproj-F16.gguf", "qwen/mmproj-F16.gguf", "Apache-2.0"),
    F("Comfy-Org/Qwen-Image", "split_files/vae/qwen_image_vae.safetensors", "qwen/qwen_image_vae.safetensors", "Apache-2.0"),
    dict(DEPTH)], extra=True, choice="Qwen Image Edit")
models += [{"id": task + "-qwen-2511", "pack": "t2q", "task": task, "engine": "sdcpp", "label": "Qwen Image Edit 2511", "quality": 34, "vramMB": 13000,
            "hint": "Follows detailed sentences closely and can write text. Takes longer than FLUX.2.",
            "files": {"diffusion": "qwen/qwen-image-edit-2511-Q4_K_M.gguf", "lora": "qwen/lightning-4steps.safetensors",
                      "text": "qwen/Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "vision": "qwen/mmproj-F16.gguf", "vae": "qwen/qwen_image_vae.safetensors"},
            "size": 1024, "multiple": 32, "modelArgs": "qwen_image_zero_cond_t=true", "sigmas": [1.0, 0.9, 0.75, 0.5, 0.0], "fill": "reference", "pictureWord": "Picture"}
           for task in ("generate", "edit")] + [depthModel("t2q", 18)]

# The bigger FLUX.2 [klein]. Its license (FLUX Non-Commercial License v2.1) allows passing on quantized copies with the license, for
# non-commercial use only: "terms" makes Local Models show it and ask before the download, and keeps the pack out of setup.
# Q4_K_M and not a finer version: with Q6_K the model misses the room on a 12 GB card by 500 MB, and takes 20 times as long.
# Black Forest Labs' own page wants a sign-in, Unsloth's copies don't. The picture coder is the one of the 4B model (Apache 2.0, same file format).
pack("t3k", 3, "Image model - FLUX.2 klein 9B (12 GB graphics card, non-commercial use only)",
     "Describe a Change, Remove Reflections, Generative Fill and Expand with the bigger FLUX.2 klein. Slower than the 4B version. "
     "Only for non-commercial use: its license is shown before the download.",
     11776, 16384, [
    F("unsloth/FLUX.2-klein-9B-GGUF", "flux-2-klein-9b-Q4_K_M.gguf", "klein9/flux-2-klein-9b-Q4_K_M.gguf", "FLUX Non-Commercial License"),
    F("unsloth/Qwen3-8B-GGUF", "Qwen3-8B-Q4_K_M.gguf", "klein9/Qwen3-8B-Q4_K_M.gguf", "Apache-2.0"),
    F("black-forest-labs/FLUX.2-klein-4B", "vae/diffusion_pytorch_model.safetensors", "klein9/flux2-vae.safetensors", "Apache-2.0"),
    dict(DEPTH)], extra=True, choice="FLUX.2 klein 9B", terms="flux-non-commercial.txt", outdated=["klein9/flux-2-klein-9b-Q6_K.gguf"])
models += [{"id": task + "-flux2-9b", "pack": "t3k", "task": task, "engine": "sdcpp", "label": "FLUX.2 klein 9B", "quality": 33, "vramMB": 11000,
            "hint": "The bigger FLUX.2, for non-commercial use only. Takes longer than FLUX.2 klein.",
            "files": {"diffusion": "klein9/flux-2-klein-9b-Q4_K_M.gguf", "text": "klein9/Qwen3-8B-Q4_K_M.gguf", "vae": "klein9/flux2-vae.safetensors"},
            "size": 1024, "multiple": 16, "steps": 4, "fill": "reference",
            "workMB": [240, 0.225], # working memory on the card, measured on an RTX 4070 Ti: 1378 MB at 768, 2163 MB at 1024
            # Shown a gray area it often leaves it gray (tried on real pictures); green can't be mistaken for part of the photo.
            "gapColor": "#00ff00",
            "fillPlain": "Replace the solid green area by continuing the surrounding scene naturally, with nothing new in it. No green remains.",
            # A second round puts the new thing there: %1 = what was asked for, %2 = where the empty area is, %3 = how wide it may be, in percent
            "fillAdd": "Add %1 %2, close to the edge. It is small: it takes up at most %3 percent of the width of the picture, and there is free "
                       "space all around it. Match the light, perspective, shadow and style. Everything else stays exactly the same."}
           for task in ("generate", "edit")] + [depthModel("t3k", 17)]

# A flat picture as layers. The model draws all layers at once, at about 640 x 640; LayerSplit makes full-size ones of them.
# The speed-up was made for Qwen Image itself; it works here too (tried on real pictures) and nobody has made one for this model.
# Q3_K_S just fits on a 12 GB card and then spills (190 s a step); Q4_K_M goes through it in pieces (5 s). spareGB leaves room for other programs.
pack("t2l", 3, "Split into Layers (12 GB graphics card, 32 GB memory)",
     "Edit > Split into Layers: takes a flat picture apart into text, people, things and background.", 11776, 24576, [
    F("unsloth/Qwen-Image-Layered-GGUF", "qwen-image-layered-Q4_K_M.gguf", "layered/qwen-image-layered-Q4_K_M.gguf", "Apache-2.0"),
    F("lightx2v/Qwen-Image-Lightning", "Qwen-Image-Lightning-4steps-V2.0-bf16.safetensors", "layered/lightning-4steps.safetensors", "Apache-2.0"),
    F("unsloth/Qwen2.5-VL-7B-Instruct-GGUF", "Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "layered/Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "Apache-2.0"),
    F("Comfy-Org/Qwen-Image-Layered", "split_files/vae/qwen_image_layered_vae.safetensors", "layered/qwen_image_layered_vae.safetensors", "Apache-2.0"),
], extra=True)
models += [{"id": "layers-qwen", "pack": "t2l", "task": "layers", "engine": "sdcpp", "label": "Qwen Image Layered", "quality": 10, "vramMB": 11000,
            "files": {"diffusion": "layered/qwen-image-layered-Q4_K_M.gguf", "lora": "layered/lightning-4steps.safetensors",
                      "text": "layered/Qwen2.5-VL-7B-Instruct-Q4_K_M.gguf", "vae": "layered/qwen_image_layered_vae.safetensors"},
            "size": 640, "multiple": 32, "steps": 20, "cfg": 4, "flowShift": 3, "spareGB": 3,
            "quick": {"steps": 4, "cfg": 1}}] # the lora is for "quick" only

# On its own, because it is big: a flat object as a 3D model.
pack("t0o", 0, "Extra - Rotate Object (processor)",
     "Edit > Rotate Object: turns a cut-out object in 3D. 3.4 GB; needs 16 GB of memory, a graphics card isn't needed.", 0, 15360, [
    F("Heliosoph/triposr-onnx", "triplane.onnx", "triposr/triplane.onnx", "MIT"),
    F("Heliosoph/triposr-onnx", "triplane.onnx_data", "triposr/triplane.onnx_data", "MIT"),
    F("Heliosoph/triposr-onnx", "nerf.onnx", "triposr/nerf.onnx", "MIT"),
], extra=True)
models += [
    {"id": "object3d-triposr", "pack": "t0o", "task": "object3d", "label": "TripoSR", "quality": 10, "vramMB": 6000,
     "files": {"model": "triposr/triplane.onnx", "field": "triposr/nerf.onnx"}, "size": 512, "level": 25},
]

# Select by Typing. SAM 3 is free to use and pass on, but under Meta's own license, which has to come with it: "terms" shows it.
# Two versions of the part that reads the picture: half precision for graphics cards (0.4 s; many minutes on a processor), and
# 8 bits for processors (about 15 s on 4 cores; outlines 96 to 99 % the same as the full model). The detector fits both.
SAM3, SAM3Q = "wW-Ww/sam3-ONNX", "danilobukvic/sam3-text-onnx"
pack("t0f", 0, "Extra - Select by Typing (any PC)",
     "Select by Typing: finds what you describe, like \"the red car\" or \"windows\". Quickest with 6 GB of graphics memory or more; "
     "without that the processor does it.", 0, 12288, [ # (measured: 6.5 GB while the processor reads a picture)
    F(SAM3, "vision_fp16.onnx", "sam3/vision_fp16.onnx", "SAM License"),
    F(SAM3, "vision_fp16.onnx.data", "sam3/vision_fp16.onnx.data", "SAM License"),
    F(SAM3, "detector.onnx", "sam3/detector.onnx", "SAM License"),
    F(SAM3, "detector.onnx.data", "sam3/detector.onnx.data", "SAM License"),
    F(SAM3Q, "vision_encoder_int8.onnx", "sam3/vision_encoder_int8.onnx", "SAM License"),
    F(SAM3Q, "text_encoder_int8.onnx", "sam3/text_encoder_int8.onnx", "SAM License"),
    F("openai/clip-vit-base-patch32", "vocab.json", "sam3/vocab.json", "MIT"),
    F("openai/clip-vit-base-patch32", "merges.txt", "sam3/merges.txt", "MIT"),
], extra=True, terms="sam-license.txt")
FPN = ["fpn_hidden_state_0", "fpn_hidden_state_1", "fpn_hidden_state_2"]
FEATURES = ["features_288", "features_144", "features_72"]
models += [
    # (vramMB: small enough that the processor takes over when the graphics card fails)
    {"id": "find-sam3", "pack": "t0f", "task": "find", "label": "SAM 3", "quality": 10, "vramMB": 2500,
     "files": {"vision": "sam3/vision_fp16.onnx", "visionProcessor": "sam3/vision_encoder_int8.onnx", "text": "sam3/text_encoder_int8.onnx",
               "detector": "sam3/detector.onnx", "vocab": "sam3/vocab.json", "merges": "sam3/merges.txt"},
     "input": {"size": 1008, "mean": [0.5, 0.5, 0.5], "std": [0.5, 0.5, 0.5]}, "tokens": 32, "minScore": 0.25,
     "visionOutputs": FEATURES, "visionProcessorOutputs": FPN, "features": FEATURES},
]

# CUDA engine (NVIDIA only, Windows). The program checks that every "keep" file is there, so name them all. ONNX Runtime's CUDA build plus NVIDIA's CUDA 12 / cuDNN 9 libraries.
def nv(kind, path, keep):
    base = "https://developer.download.nvidia.com/compute/" + kind + "/redist/"
    info = json.load(urllib.request.urlopen(base + ("redistrib_12.9.1.json" if kind == "cuda" else "redistrib_9.14.0.json"), timeout=60))
    key = path
    w = info[key]["windows-x86_64"]
    w = w.get("cuda12", w)
    return {"name": w["relative_path"].split("/")[-1], "url": base + w["relative_path"], "size": int(w["size"]),
            "sha256": w["sha256"], "keep": keep}
ORT_GPU = "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.gpu.windows/1.24.4/microsoft.ml.onnxruntime.gpu.windows.1.24.4.nupkg"
packs.append({"id": "cuda", "tier": -1, "name": "CUDA engine (NVIDIA graphics cards)", "target": "engine:cuda", "os": "windows",
              "description": "Runs the AI tools with NVIDIA's CUDA instead of DirectML. Often faster on GeForce RTX cards.",
              "minVramMB": 3584, "minRamMB": 8192,
              "license": "MIT (ONNX Runtime), NVIDIA CUDA and cuDNN license",
              "files": [
    {"name": "microsoft.ml.onnxruntime.gpu.windows.1.24.4.nupkg", "url": ORT_GPU, "size": 172417405,
     "sha256": "e897a13d318483e71e1eef91005634846201ab50bc6a582ae913dc5a6ccc0240",
     "keep": ["onnxruntime.dll", "onnxruntime_providers_cuda.dll", "onnxruntime_providers_shared.dll"]},
    nv("cuda", "cuda_cudart", ["cudart64_12.dll"]),
    nv("cuda", "cuda_nvrtc", ["nvrtc64_120_0.dll", "nvrtc-builtins64_129.dll"]), # cuDNN compiles some steps while running
    nv("cuda", "libcublas", ["cublas64_12.dll", "cublasLt64_12.dll"]),
    nv("cuda", "libcufft", ["cufft64_11.dll"]),
    nv("cudnn", "cudnn", ["cudnn64_9.dll"] + ["cudnn_%s64_9.dll" % part for part in
        ("adv", "cnn", "engines_precompiled", "engines_runtime_compiled", "graph", "heuristic", "ops")]),
]})

json.dump({"version": 1, "packs": packs, "models": models}, sys.stdout, indent=1, ensure_ascii=False)
print()
