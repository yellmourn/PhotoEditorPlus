Small AI models that come with the program (they are installed only together with the offline AI helper).

| File | What it does | From | Licence |
| --- | --- | --- | --- |
| `pctnet/pctnet.onnx` | Harmonize | [PCT-Net](https://github.com/rakutentech/PCT-Net-Image-Harmonization) (Rakuten Institute of Technology), converted with `tools/ai/export_pctnet.py`, weights unchanged | [MPL 2.0](https://www.mozilla.org/MPL/2.0/) |
| `yunet/yunet.onnx` | Finds faces | [YuNet](https://github.com/opencv/opencv_zoo/tree/main/models/face_detection_yunet) (Shiqi Yu, OpenCV Zoo) | MIT |
| `facemesh/facemesh.onnx` | Outlines of eyes, mouth and face | [MediaPipe Face Mesh V2](https://github.com/google-ai-edge/mediapipe) (Google), converted to ONNX by [naklitechie](https://huggingface.co/naklitechie/face-landmarks-onnx), weights unchanged | Apache 2.0 |
| `plates/plates.onnx` | Finds license plates | [open-image-models](https://github.com/ankandrew/open-image-models) (ankandrew), `yolo-v9-s-608`; the weights are stored in half precision (`tools/ai/half_weights.py`), it works in full precision | MIT |

All other models are downloaded from their makers' pages; `resources/ai/models.json` lists each one with its licence.
