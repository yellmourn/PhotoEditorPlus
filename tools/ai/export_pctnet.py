#!/usr/bin/env python3
# Makes aimodels/builtin/pctnet/pctnet.onnx (Harmonize) from PCT-Net's published weights.
# Usage: python3 tools/ai/export_pctnet.py <folder of github.com/rakutentech/PCT-Net-Image-Harmonization> <out.onnx>
# (needs torch, onnx and what that repository needs). Inputs: image 1x3x256x256 (0..1), mask 1x1x256x256;
# output: 12 numbers per place, a 3x3 colour matrix and an offset, which the AI helper applies at full size.
import sys
import torch

sys.path.insert(0, sys.argv[1])
from iharm.model.modeling.vit_base import ViT_Harmonizer


class ColorFormulas(torch.nn.Module):
    def __init__(self):
        super().__init__()
        self.encoder = ViT_Harmonizer(output_nc=12)
        self.get_params = torch.nn.Conv2d(12, 12, 1)

    def forward(self, image, mask):
        return self.get_params(self.encoder(torch.cat((image, mask), 1), None))


net = ColorFormulas()
weights = torch.load(sys.argv[1] + "/pretrained_models/PCTNet_ViT.pth", map_location="cpu", weights_only=True)
net.load_state_dict(weights, strict=False)
net.eval()
torch.onnx.export(net, (torch.rand(1, 3, 256, 256), torch.zeros(1, 1, 256, 256)), sys.argv[2],
                  input_names=["image", "mask"], output_names=["params"], opset_version=17, dynamo=False)
