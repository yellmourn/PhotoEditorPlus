#!/usr/bin/env python3
# Builds resources/ai/models.json: the offline AI packs and models. Every file is pinned to a
# Hugging Face commit, with its size and SHA-256 taken from the Hub, so setup can check downloads.
# Usage: python3 tools/ai/make_catalog.py > resources/ai/models.json
import json, sys, urllib.request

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
                import hashlib
                with urllib.request.urlopen(url, timeout=120) as r:
                    digest = hashlib.sha256(r.read()).hexdigest()
            return {"name": name, "url": url, "size": s.get("size") or lfs.get("size"), "sha256": digest}
    sys.exit(f"{repo}: no {path}")

IMAGENET = {"mean": [0.485, 0.456, 0.406], "std": [0.229, 0.224, 0.225]}

packs = []
models = []

def pack(pid, tier, name, desc, vram, ram, files):
    packs.append({"id": pid, "tier": tier, "name": name, "description": desc, "minVramMB": vram, "minRamMB": ram,
                  "license": ", ".join(sorted({f.pop("license") for f in files})), "files": files})

def F(repo, path, name, lic):
    f = file(repo, path, name)
    f["license"] = lic
    return f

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
     "files": {"model": "detr-panoptic/model.onnx"}, "input": dict(short=800, long=1066, **IMAGENET), "minScore": 0.8,
     "sky": 187, "things": {str(k): v for k, v in THINGS.items()}, "surroundings": {str(k): v for k, v in SURROUNDINGS.items()}},
    {"id": "denoise-scunet", "pack": "t0s", "task": "denoise", "label": "SCUNet", "quality": 10, "vramMB": 1500, "scale": 1,
     "tile": 256, "overlap": 16, "multiple": 64, "files": {"model": "scunet/scunet_color_real_psnr.onnx"}, "input": {}, "output": {"range": 1}},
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
pack("t2", 2, "Tier 2 - Generative (8 GB graphics card)",
     "Generative Fill and Generative Expand at 512 pixels, and depth maps for Relight. Uses the graphics card heavily.", 7680, 16384,
     sd(SD15, "sd15", "CreativeML-OpenRAIL-M") + [
    F("onnx-community/depth-anything-v2-small", "onnx/model.onnx", "depth-small/model.onnx", "Apache-2.0"),
])
models += [
    sdModel("generate-sd15", "t2", "sd15", "Stable Diffusion 1.5 inpainting", 20, 6000, 512,
            {"type": "ddim", "trainSteps": 1000, "betaStart": 0.00085, "betaEnd": 0.012, "prediction": "epsilon"}),
    {"id": "depth-anything-small", "pack": "t2", "task": "depth", "label": "Depth Anything V2 small", "quality": 20, "vramMB": 800,
     "files": {"model": "depth-small/model.onnx"}, "input": dict(size=518, multiple=14, keepAspect=True, **IMAGENET),
     "output": {"normalize": "minmax"}},
]

# Tier 3: Stable Diffusion 2 inpainting at 768 pixels, 16 GB graphics card.
pack("t3", 3, "Tier 3 - Generative HD (16 GB graphics card)",
     "Generative Fill and Expand with the larger Stable Diffusion 2 model (better detail and prompt following).", 15360, 16384, sd(SD2, "sd2", "CreativeML-OpenRAIL++-M"))
models += [
    sdModel("generate-sd2", "t3", "sd2", "Stable Diffusion 2 inpainting", 30, 9000, 512,
            {"type": "ddim", "trainSteps": 1000, "betaStart": 0.00085, "betaEnd": 0.012, "prediction": "epsilon"}, pad="!"),
]

# CUDA engine (NVIDIA only, Windows): ONNX Runtime's CUDA build plus NVIDIA's CUDA 12 / cuDNN 9 libraries.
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
    nv("cuda", "libcublas", ["cublas64_12.dll", "cublasLt64_12.dll"]),
    nv("cuda", "libcufft", ["cufft64_11.dll"]),
    nv("cudnn", "cudnn", ["cudnn*.dll"]),
]})

json.dump({"version": 1, "packs": packs, "models": models}, sys.stdout, indent=1, ensure_ascii=False)
print()
