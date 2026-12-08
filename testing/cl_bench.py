#!/usr/bin/env python3
"""OpenCL compute benchmark for rusticl on GF106M.

Measures three things that matter for an upscaling workload:
  1. FMA throughput (shader-bound layers)
  2. Global memory bandwidth (large tensor passes)
  3. Kernel launch overhead (ncnn-style many-small-dispatches pattern)

Run with the Gallium driver selected, e.g.:
    RUSTICL_ENABLE=nouveau python3 cl_bench.py
    RUSTICL_ENABLE=zink    python3 cl_bench.py
"""

import sys
import time

import numpy as np
import pyopencl as cl

SRC = """
__kernel void fma_bench(__global float *out, const int iters) {
    float a = (float)get_global_id(0) * 1e-6f + 1.0f;
    float b = a * 0.5f;
    float c = a + b;
    for (int i = 0; i < iters; i++) {
        a = fma(a, b, c);
        b = fma(b, c, a);
        c = fma(c, a, b);
        a = fma(a, c, b);
    }
    out[get_global_id(0)] = a + b + c;
}

__kernel void copy_bench(__global float4 *dst, __global const float4 *src) {
    size_t i = get_global_id(0);
    dst[i] = src[i];
}

__kernel void noop(__global float *out) {
    if (get_global_id(0) == 0xFFFFFFF0u) out[0] = 1.0f;
}

__kernel void conv3x3(__global float *dst, __global const float *src,
                      const int w, const int h) {
    int x = get_global_id(0);
    int y = get_global_id(1);
    if (x >= w || y >= h) return;
    float acc = 0.0f;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            int sx = min(max(x + dx, 0), w - 1);
            int sy = min(max(y + dy, 0), h - 1);
            acc += src[sy * w + sx] * 0.111111f;
        }
    }
    dst[y * w + x] = acc;
}
"""


def pick_platform():
    for plat in cl.get_platforms():
        if "rusticl" in plat.name.lower():
            return plat
    raise SystemExit("no rusticl platform")


def main():
    plat = pick_platform()
    devs = plat.get_devices()
    if not devs:
        raise SystemExit(
            "no devices: set RUSTICL_ENABLE=nouveau (native nvc0) "
            "or RUSTICL_ENABLE=zink (NVK)"
        )
    dev = devs[0]
    ctx = cl.Context([dev])
    queue = cl.CommandQueue(ctx)
    prg = cl.Program(ctx, SRC).build()

    print(f"device      : {dev.name}")
    print(f"version     : {dev.version}")
    print(f"compute units: {dev.max_compute_units}")
    print(f"clock       : {dev.max_clock_frequency} MHz")
    print(f"global mem  : {dev.global_mem_size / 2**30:.2f} GiB")
    print()

    # ── 1. FMA throughput ────────────────────────────────
    n = 1 << 18
    out = cl.Buffer(ctx, cl.mem_flags.WRITE_ONLY, n * 4)
    iters = 4096
    fma_bench = prg.fma_bench
    fma_bench.set_scalar_arg_dtypes([None, np.int32])
    # warm up (compiles + uploads)
    fma_bench(queue, (n,), None, out, iters)
    queue.finish()

    t0 = time.perf_counter()
    reps = 5
    for _ in range(reps):
        fma_bench(queue, (n,), None, out, iters)
    queue.finish()
    dt = (time.perf_counter() - t0) / reps
    flops = n * iters * 4 * 2  # 4 fma chains per iteration, 2 flops per fma
    print(f"FMA         : {dt*1000:8.2f} ms  {flops/dt/1e9:7.1f} GFLOP/s")

    # ── 2. memory bandwidth ──────────────────────────────
    n4 = 1 << 22  # 4M float4 = 64 MB
    a = cl.Buffer(ctx, cl.mem_flags.READ_ONLY, n4 * 16)
    b = cl.Buffer(ctx, cl.mem_flags.WRITE_ONLY, n4 * 16)
    host = np.zeros(n4 * 4, dtype=np.float32)
    cl.enqueue_copy(queue, a, host)
    queue.finish()
    prg.copy_bench(queue, (n4,), None, b, a)
    queue.finish()
    t0 = time.perf_counter()
    for _ in range(5):
        prg.copy_bench(queue, (n4,), None, b, a)
    queue.finish()
    dt = (time.perf_counter() - t0) / 5
    gb = n4 * 16 * 2 / 1e9  # read + write
    print(f"copy        : {dt*1000:8.2f} ms  {gb/dt:7.1f} GB/s")

    # ── 3. launch overhead ───────────────────────────────
    noop = prg.noop
    noop.set_scalar_arg_dtypes([None])
    small = cl.Buffer(ctx, cl.mem_flags.WRITE_ONLY, 4)
    noop(queue, (64,), None, small)
    queue.finish()
    launches = 2000
    t0 = time.perf_counter()
    for _ in range(launches):
        noop(queue, (64,), None, small)
    queue.finish()
    dt = time.perf_counter() - t0
    print(f"launch      : {dt/launches*1e6:8.2f} us/launch  ({launches/dt:7.0f}/s)")

    # ── 4. realistic conv3x3 over a 512x512 tensor ───────
    w = h = 512
    src_buf = cl.Buffer(ctx, cl.mem_flags.READ_ONLY, w * h * 4)
    dst_buf = cl.Buffer(ctx, cl.mem_flags.WRITE_ONLY, w * h * 4)
    plane = np.random.rand(w * h).astype(np.float32)
    cl.enqueue_copy(queue, src_buf, plane)
    queue.finish()
    conv = prg.conv3x3
    conv.set_scalar_arg_dtypes([None, None, np.int32, np.int32])
    conv(queue, (w, h), None, dst_buf, src_buf, w, h)
    queue.finish()
    t0 = time.perf_counter()
    reps = 20
    for _ in range(reps):
        conv(queue, (w, h), None, dst_buf, src_buf, w, h)
    queue.finish()
    dt = (time.perf_counter() - t0) / reps
    print(f"conv3x3 512²: {dt*1000:8.2f} ms  ({reps/dt:7.1f} conv/s)")


if __name__ == "__main__":
    sys.exit(main())
