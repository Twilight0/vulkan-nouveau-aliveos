#!/usr/bin/env python3
"""Run an ONNX upscaler through OpenCV DNN on an OpenCL device.

Compares OpenCL vs CPU for the same model so the GPU path can be judged
against the existing onnxruntime CPU path.

Usage:
    RUSTICL_ENABLE=nouveau python3 cl_dnn_upscale.py <model.onnx> [scale]
"""

import sys
import time
from pathlib import Path

import cv2
import numpy as np

MODELS = Path("/home/twilight/Projects/abliterated-image-gen/models")


def run(model_path, scale, backend, target, label):
    cv2.ocl.setUseOpenCL(target == cv2.dnn.DNN_TARGET_OPENCL)
    net = cv2.dnn.readNetFromONNX(str(model_path))
    net.setPreferableBackend(backend)
    net.setPreferableTarget(target)

    img = np.full((256, 256, 3), 120, dtype=np.uint8)
    blob = img.astype(np.float32) / 255.0
    blob = np.transpose(blob, (2, 0, 1))[np.newaxis, ...]

    net.setInput(blob)
    try:
        out = net.forward()
    except Exception as e:
        print(f"  {label}: FAILED — {e}")
        return None

    # warm up, then time
    net.setInput(blob)
    net.forward()
    t0 = time.perf_counter()
    reps = 3
    for _ in range(reps):
        net.setInput(blob)
        net.forward()
    dt = (time.perf_counter() - t0) / reps
    print(f"  {label}: {dt*1000:8.2f} ms  out={out.shape}")
    return dt


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    model_path = Path(sys.argv[1])
    if not model_path.exists():
        model_path = MODELS / sys.argv[1]
    scale = int(sys.argv[2]) if len(sys.argv) > 2 else 2

    print(f"model: {model_path.name}")
    print(f"OpenCL available: {cv2.ocl.haveOpenCL()}")
    if cv2.ocl.haveOpenCL():
        try:
            print(f"OpenCL device  : {cv2.ocl.Device_getDefault().name()}")
        except Exception:
            pass

    cpu = run(model_path, scale, cv2.dnn.DNN_BACKEND_OPENCV, cv2.dnn.DNN_TARGET_CPU, "CPU   ")
    gpu = run(model_path, scale, cv2.dnn.DNN_BACKEND_OPENCV, cv2.dnn.DNN_TARGET_OPENCL, "OpenCL")
    if cpu and gpu:
        print(f"  speedup: {cpu/gpu:.2f}x")


if __name__ == "__main__":
    sys.exit(main())
