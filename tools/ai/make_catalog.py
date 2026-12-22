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
            return {"name": name, "url": f"https://huggingface.co/{repo}/resolve/{sha}/{path}",
                    "size": s.get("size") or lfs.get("size"), "sha256": lfs.get("sha256", "")}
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

json.dump({"version": 1, "packs": packs, "models": models}, sys.stdout, indent=1, ensure_ascii=False)
print()
