# vulkan-nouveau-aliveos TODO (`nvk-fermi` Roadmap)

Target hardware: NVIDIA GeForce GT 555M (`GF106M`, `NVC3`, Fermi `SM21`, `FERMI_A`/`B` 3D `0x9097`/`0x9197`, `FERMI_COMPUTE_A` `0x90c0`, `PCOPY` `0x90b5`).

---

## 1. Codebase Research Findings (Mesa `26.3.1` / `27.0.0-devel` & `nouveau-dkms`)

### What Is Already Present Upstream
1. **Collabora's `NAK` compiler already has an `SM20` backend (`src/nouveau/compiler/nak/sm20.rs`, 3,155 lines)**:
   - `ShaderModel20::new(sm)` accepts `sm >= 20 && sm < 32`, defines `RegFile::GPR => 63`, `RegFile::Pred => 7`, `RegFile::Carry => 1`.
   - `OpTex::encode()` (`sm20.rs:1745-1758`) **already implements Fermi bound texture indices**:
     - `TexRef::Bound(idx)` -> `e.set_field(32..40, idx); e.set_bit(50, false);`
     - `TexRef::Bindless` -> gated behind `assert!(e.sm.sm() >= 30);`
   - Currently gated at `sm20.rs:3153` with `assert!(sm.sm >= 30);` because Collabora brought up Kepler (`SM30`) first.
2. **`NVK` (`src/nouveau/vulkan/`) already supports Kepler (`KEPLER_A`, `0xa097`, `SM30`)**:
   - Hard device gate is at `nvk_physical_device.c:1561` (`if (nvkmd->dev_info.cls_eng3d < KEPLER_A)`).
   - Fermi `0x9097` and Kepler `0xa097` share ~85%+ of 3D rasterizer, blend, depth/stencil, viewport, vertex attribute, MME macro, and copy engine (`0x90b5`) command sets.
3. **Kernel prerequisites (`nouveau-dkms`)**:
   - `nouveau_drm.c` / `nouveau_uvmm.c` already expose `DRM_IOCTL_NOUVEAU_VM_BIND` and `EXEC` syncobj uAPI required by `NVK`.
   - Full Fermi core/shader (`590/1180 MHz`, `700/1400 MHz`) and DDR3 (`900 MHz`) reclocking is already working in `nouveau-dkms`.

### Core Architectural Gaps to Bridge for Fermi (`SM20`/`SM21`)
1. **NAK `SM20` Shader Emission (`sm20.rs` & `sm30_instr_latencies.rs`)**:
   - Kepler (`SM30`) injects an explicit software-scheduling control word every 7 instructions (`encode_kepler_shader`); Fermi (`SM20`/`SM21`) uses hardware scoreboarding and packs 8 instructions per 64-byte block with no `sched` control word.
   - Needs a `sm < 30` emitter path plus minor `SM20` vs `SM30` opcode/legalization differences (reference: `src/gallium/drivers/nouveau/codegen/nv50_ir_emit_nvc0.cpp`).
2. **Bound-Descriptor Lowering (`hasvk`-style)**:
   - **UBOs & SSBOs**: Fermi supports native 64-bit global pointers (`LD.E` / `ST.E` / `ATOM.E`), so NVK's descriptor-buffer address model works almost unchanged for buffer descriptors.
   - **Sampled Images & Samplers**: Fermi `TEX` encodes bound `TIC` (`0..127`) and `TSC` (`0..31`) slots as instruction immediates (`TexRef::Bound(idx)`) rather than Kepler's bindless GPR handles. Needs a NIR lowering pass mapping `(set, binding, array_index)` to deterministic `TIC`/`TSC` slots and emitting `NVC0_3D_BIND_TIC` / `NVC0_3D_BIND_TSC` on `vkCmdBindDescriptorSets` / draw, plus a waterfall loop for dynamic array indexing.
   - **Storage Images**: Map to Fermi's 8 hardware `SU` surface slots (`SULD`/`SUST`/`SURED`).
3. **Fermi Compute Class `0x90c0` (`nvk_cmd_dispatch.c`)**:
   - Kepler+ uses `QMD` structs (`0xa0c0`), whereas Fermi uses `FERMI_COMPUTE_A` (`0x90c0`) method-based launches (reference: `src/gallium/drivers/nouveau/nvc0/nvc0_compute.c`).
4. **Fermi 3D / Copy Differences & Vulkan 1.0/1.1 Feature Gating (`nvk_physical_device.c`)**:
   - Adapt `0x9097` vs `0xa097` state/shader header (`SPH`) and `0x90b5` copy methods.
   - Gate Kepler+/Maxwell+ extensions (`EXT_descriptor_buffer`, `KHR_shader_atomic_int64`, `sparseBinding`, `KHR_vulkan_memory_model`, `shaderStorageImageReadWithoutFormat`, etc.) to target compliant **Vulkan 1.0 / 1.1**.

---

## 2. Milestones

### Milestone 1: Bring-Up (`vulkaninfo` + `vkcube`)
- [x] Verify `nouveau-dkms` `VM_BIND` + `EXEC` syncobj ioctls with `NVK` winsys on `GF106M` (`NVC3`).
- [x] Lower `nvk_physical_device.c` chipset gate from `KEPLER_A` to `FERMI_A` (guarded behind `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1` / `nvk-fermi` patch) and gate unsupported Kepler+ init/copy methods.
- [x] Verify `SM21` (`encode_sm20_shader`) shader emission compiles and executes vertex + fragment shaders cleanly on `0x9097`.
- [x] Adapt `0x9097` 3D state setup (`SPH` / `NV9039` M2MF copy) so `vulkaninfo` enumerates `GF106M` and `vkcube --wsi wayland` renders cleanly (**101.8 FPS**, zero kernel faults).

### Milestone 2: Bound Descriptors & `0x90c0` Compute
- [x] Implement NIR bound-descriptor lowering pass mapping constant-index `VkDescriptorSet` sampled images/samplers to Fermi `TIC`/`TSC` slots (`TexRef::Bound(idx)` via `nvk_bound_tex_map`).
- [x] Emit `BIND_TIC` / `BIND_TSC` updates in `nvk_cmd_draw.c` / `nvk_cmd_dispatch.c` via `nvk_cmd_buffer_emit_bound_tex()`.
- [x] Handle dynamic/non-constant descriptor array indexing (waterfall loop) and `txs`/`txq` bound-texture queries (`emit_fermi_tex_waterfall` + `NAK_NIR_TEX_REF_TYPE_BOUND` in `build_txq`).
- [x] Implement `FERMI_COMPUTE_A` (`0x90c0`) dispatch path in `nvk_cmd_dispatch.c` (init, `nvk_cmd_dispatch_fermi`, and `NVK_MME_SELECT_CB0` restoration for 3D/compute interop).
- [x] Implement 8-slot `SU` storage image binding (`SULD`/`SUST` via `nvk_bound_su_map`, `nvk_cmd_buffer_emit_bound_su`, and `SM20` `OpSuLd`/`OpSuSt`).
- [x] Add `testing/vk_smoke.c` hardware regression suite covering linear/optimal draws, `NV9039` (`M2MF`) copies, bound textures, `0x90c0` compute SSBO, dynamic texture array + `textureSize()`, and `SU` storage image `imageStore` (6/6 passing, zero `dmesg` faults).
- [~] Verify with textured Vulkan 1.0/1.1 workloads: `vkcube --wsi wayland` (**102.6 FPS**, zero faults); `mpv --vo=gpu-next --gpu-api=vulkan` currently hits `HUB/PFIFO PAGE_NOT_PRESENT` during `libplacebo` slab/query-pool init (`vkmark`, PPSSPP/RetroArch, Dolphin remaining).

### Milestone 3: `DXVK 1.10.3`, `Zink` & Packaging
- [~] Run targeted Vulkan 1.0/1.1 regression & CTS-like subsets (`deqp-vk` not installed; `testing/vk_smoke.c` expanded to **8/8 passing** including `graphics_indexed_ubo` + `compute_image_rw` `SULD.B`/`SUST.P`, fixed `NV90C0` `CRS_SIZE=0`, `NV90C0_SET_SHADER_LOCAL_MEMORY_E`, `NV9097_BIND_GROUP_CONSTANT_BUFFER(0..4)` + `NV9097_INVALIDATE_SHADER_CACHES` for 3D-after-compute, and `OpSuLd` format-based byte shift).
- [x] Test **DXVK 1.10.3** (Vulkan 1.1 / DirectX 9–11) on Fermi: `wine 11.22` + `dxvk-1.10-bin` (`dxdiag` + `testing/d3d11_smoke.c`: `D3D11CreateDevice` FL `11_0`, `ClearRenderTargetView`, `Draw` `vs_4_0`/`ps_4_0`, and `Dispatch` `cs_5_0` `RWStructuredBuffer` UAV) all pass (**exit=0**, zero `nouveau` kernel faults) after adding `fermi_su` support to `nvk_buffer_view` (`VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER`).
- [~] Test **Mesa Zink** (OpenGL 4.6 over `nvk-fermi`): `glxgears` on Zink progressed past `TEMP_TOO_SMALL` and still hits `PGRAPH` `READ at 0x0` (`VK_ERROR_DEVICE_LOST`); needs further Zink descriptor/WSI investigation.
- [x] Lock exact crate & patch `sha256sums` in `PKGBUILD` and generate `.SRCINFO` (published `1:26.3.1-5` to `Twilight0/vulkan-nouveau-aliveos`, AUR, and `aliveos-repo`; Dolphin MGS: Twin Snakes verified with `NV9039` fill/update, `SUBC_NV9039` WFI/event/query, and `SM20` `oDepth` fixes).

### Milestone 4: Stability, Conformance & Performance
- [x] **Fix `NV90C0` → `NV9097` 3D-after-compute state (`graphics_indexed_ubo`):** Fixed Fermi post-compute `CB0` restoration in `nvk_cmd_dispatch.c` / `nvk_cmd_draw.c` / `nvk_device.h` (`NV9097_WAIT_FOR_IDLE` + `MODE_METHOD_TRACK` + direct `NV9097_SET_CONSTANT_BUFFER_SELECTOR_A/B/C` with `dev->fermi_cb0_addr` + `BIND_GROUP_CONSTANT_BUFFER(0..4)` + `INVALIDATE_CONSTANT_BUFFER_CACHE` + `INVALIDATE_SHADER_CACHES`). `testing/vk_smoke.c` now passes **12/12** (including `graphics_indexed_ubo` before and after `NV90C0` compute), and `dEQP-VK.pipeline.monolithic.push_constant.*` improved from `3/4` (`DeviceLost`) to **60/61 supported passing**.
- [x] **Implement Fermi indirect compute dispatch (`0x90c0` MME) & `SM20` shared atomics (`LDSLK`/`STUL`):**
  - Added `NVK_MME_LAUNCH_GRID_INDIRECT` to `enum nvk_mme` (`nvk_mme.h` / `nvk_mme.c` / `nvk_cmd_dispatch.c`) so it does not collide with `NVK_MME_SELECT_CB0` (macro `0`) in shared PGRAPH MME RAM (`dEQP-VK.compute.pipeline.indirect_dispatch.*`: **36/36 (100%)** passing, zero `TOO_FEW_PARAMS`).
  - Fixed `OpLdSharedLock` (`0x31`, `pred_dst` at `50..53`) and `OpStSCheckUnlock` (`0x33`, unconditional unlock) for `SM20`/`SM21` in `sm20.rs` & `from_nir.rs` (`atomic_barrier_sum_small` & `shared_atomic_op_*` now pass; `dEQP-VK.compute.pipeline.basic.*`: **72/74 supported passing**).
  - Added `emit_fermi_su_waterfall` for dynamic `SU` arrays `<= 8` in `nvk_nir_lower_descriptors.c`.
- [x] **Clean Fermi HW `CB0` selector isolation, `SM20` `Op::R2UR` gate, VA quarantine tuning, `M2MF` flush, and `SM20` formatted `imageLoad`:**
  - Replaced `FERMI_TEST` `getenv` hooks with `cmd->state.gfx.fermi_cb0_dirty` + `nvk_cmd_restore_fermi_cb0()` (`nvk_cmd_buffer.h`, `nvk_cmd_draw.c`, `nvk_cmd_dispatch.c`).
  - Gated `Op::R2UR` on `self.sm.num_regs(RegFile::UGPR) > 0 && !DEBUG.no_ugpr()` (`from_nir.rs`), fixing `subgroups.*` panics.
  - Reduced `NVKMD_NOUVEAU_FERMI_VA_QUARANTINE_LEN` from `4096` to `512` (`nvkmd_nouveau.h`) so long CTS runs stay `< 4 GiB` for `gf100.fuc3` linear CE transfers.
  - Changed `nvk_cmd_m2mf_linear_copy` `.completion_type` to `COMPLETION_TYPE_FLUSH_ONLY` (`nvk_cmd_copy.c`).
  - Added `lower_sm20_image_load()` (`nak_nir_lower_tex.c`) using `nir_format_unpack_rgba()` to unpack formatted `SM20` `suld.b` loads, fixing `dEQP-VK.draw.renderpass.depth_bias.*` (**6/6**) and tiled `dEQP-VK.image.load_store.with_format.2d.*` (**39/39**).
- [~] **`mpv` & Mesa `Zink`:** `testing/vk_smoke` passes **17/17** (including `zink_shader_object`); `glxinfo -B` with `MESA_LOADER_DRIVER_OVERRIDE=zink` enumerates OpenGL 4.5 / GLES 3.2 on `NVK GF106`; `mpv --vo=gpu --gpu-api=vulkan` renders and exits cleanly.
- [~] **Vulkan 1.0/1.1 Conformance (`deqp-vk`) & Opt-In Gate:** Full per-suite breakdown is tracked in [CTS_STATUS.md](CTS_STATUS.md). Verified passing suites (`0` failed): `api.info.*` 6876/6876 (`vulkan1p0`/`1p1`), `draw.renderpass.simple_draw.*` 4/4, `basic_draw.*` 331/331, `multi_draw.*` 9024/9024, `shader_draw_parameters.*` 24/24, `depth_bias.*` 6/6, `depth_clamp.*` 82/118, `scissor.*` 22/22, `linear_interpolation.*` 12/21, `inverted_depth_ranges.*` 10/12, `clipping.*` 308/308, `rasterization.primitives.*` 211/211, `geometry.basic.*` 14/14, `memory.allocation.*` 202/202, `compute.pipeline.indirect_dispatch.*` 36/36, `compute.pipeline.basic.*` 74/81, `pipeline.monolithic.depth.format.d24*` 934/936, `pipeline.monolithic.stencil.format.*` 16708/29239, `image.load_store.with_format.{1d,1d_array,2d,2d_array,cube,cube_array,buffer}.*` 507/1014 (0 failed on those 7 targets; only `3d` fails 39/78), `image.store.*2d.r8g8b8a8_unorm*` 3/6, `subgroups.vote.*` 343/805, `subgroups.quad.*` 1320/3415, `subgroups.shuffle.*` 3696/9562.
  - **Fixed (`nvk_image.c`):** Gated `STORAGE_IMAGE_BIT`, `STORAGE_WRITE_WITHOUT_FORMAT_BIT`, and `STORAGE_IMAGE_ATOMIC_BIT` off for `VK_IMAGE_TILING_LINEAR` on Fermi (`cls_eng3d < KEPLER_A`) because Fermi `suld`/`sust` 2D surfaces (`0x9097`/`0x90c0`) ignore `LAYOUT_IN_MEMORY_PITCH` (`1 << 20`) and write in blocklinear GOB order (`dEQP-VK.image.load_store.with_format.2d.*`: **39/78 passed, 0 failed, 39 NotSupported**).
  - **Fixed (`nvk_descriptor_types.h`, `nvk_image_view.c`, `nvk_nir_lower_descriptors.c`, `from_nir.rs`):** Added `array_stride_256B` to `nvk_fermi_su_descriptor`, scaled `z` by `array_stride_256B` for `1DArray`/`2DArray`/`Cube` storage images, and passed 3-component `(x, 0, z)` coords for `1DArray` in `from_nir.rs` (`1d_array`, `2d_array`, `cube`, `cube_array` now **78/156 each, 0 failed**, fixing `1d_array` `VK_ERROR_DEVICE_LOST`).
  - **Fixed (`nvk_buffer_view.c`, `nvk_physical_device.c`):** Set Fermi `fermi_su.width = align(elements * blocksize, 0x100)` and `minTexelBufferOffsetAlignment` / `storageTexelBufferOffsetAlignmentBytes` / `uniformTexelBufferOffsetAlignmentBytes` = `256` on Fermi (`image.load_store.with_format.buffer.*` now **117/234 passed, 0 failed**, fixing `_minalign` `VK_ERROR_DEVICE_LOST`). Gated `shaderImageFloat32Atomics`/`AtomicAdd` and `shader*Float64Atomics` on `cls_eng3d >= KEPLER_A` (`image.atomic_operations.add.*` improved from `8/59` + `DeviceLost` to **56/782 passed, 8 failed** [3D only]).
  - **Remaining gaps before dropping `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`:**
    1. Intermittent `vertex_attribute_divisor.*` (`13/288` failed, including `Instance count: 1` with 1-px diagonal gaps), `instanced.*` (also has deterministic `line_list`/`divisor_20` failures), and `indexed_draw.update_index_buffer_before_draw_16` (`1/203` failed). Ruled out `INVALIDATE_DA_DMA_CACHE`/`SHADER_CACHES` and per-instance `WAIT_FOR_IDLE` in MME draw loop.
    2. `draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.*` (`indirect_draw.*` and `indirect_draw_first_instance.*` pass; `indirect_draw_instanced.*` fails on 2nd draw in multi-test runs + `DeviceLost` on `triangle_strip`; `INVALIDATE_SHADER_CACHES(.flush_data)`, `FB_FLUSH`, and `MEM_OP_B(L2_FLUSH_DIRTY)` did not resolve it).
    3. `3d` storage images (`image.load_store.with_format.3d.*` 39 failed, `image.atomic_operations.add.3d.*` 8 failed — needs 3D z-tile coordinate retiling in software like Gallium `nv50_ir_lowering_nvc0.cpp`).
    4. `subgroups.clustered.*` / `arithmetic.*` 64-bit compile time (`build_sm20_shuffle_scalar` ballot expansion).
- [ ] **Eliminate Multi-Pass GPU Starvation (`HW Busy 54%` vs `95%` on `nvc0`)**
  - *1080p `GF106M` (`0f`, `Zink/NVK` vs `nvc0`) benchmark signal:* While draw-call-heavy `ideas` is **2.0x faster** on `Zink/NVK` (`649` vs `326 FPS`) and `terrain` reaches **88%** (`53` vs `60 FPS`), multi-pass scenes starve the GPU (`shadow`: `332` vs `1,033 FPS`; `effect2d`: `404` vs `941 FPS`; overall `HW Busy: 54%`).
  - Audit and remove overly conservative `WAIT_FOR_IDLE` / full L2 & texture cache flushes between render passes and subpass barriers.
  - Deduplicate and cache bound-descriptor (`TIC` / `TSC` / constbuf) uploads per draw/render pass to cut CPU submission stalls.
- [ ] **Performance Tuning (`SM20`/`SM21` `NAK`):**
  - Profile Fermi workloads (`glmark2` `shading`: `768` vs `1,402 FPS`, `texture`: `693` vs `1,142 FPS`, Dolphin, DXVK 1.10.3) and tune `SM20`/`SM21` instruction scheduling, latency hiding, dual-issue pairing, and uniform/texture load lowering.

---

## 3. External Investigation Report — Compute Dispatch Starvation (2026-12-07)

> **Origin:** an outside agent profiling `nvk-fermi` as the backend for a Vulkan
> image-upscaling workload (`realesrgan-ncnn-vulkan`, ncnn Vulkan backend).
> **Status:** hypotheses only. Nothing here has been patched, built, or CTS-tested.
> Treat the numbers as a reproduction target, not as proof of cause.
> **Overlaps:** Milestone 4 item *"Eliminate Multi-Pass GPU Starvation"* — this is
> the same failure mode measured on a compute-only workload.

### 3.1 Measurement Setup

- Hardware: `GF106M` / `NVC3` / `SM21`, `vulkan-nouveau-aliveos` `1:26.3.1-6`
  (NVK `GF106`, driver `Mesa 26.3.1-aliveos.7`, `NVK` per `vulkaninfo`).
- Kernel: `nouveau` in-tree, no `nvidia` module loaded.
- Workload: `realesrgan-ncnn-vulkan` 20220424 (ncnn Vulkan), 220×220 → 880×880.
- Comparison baseline: the same app's CPU ONNX path (`onnxruntime` 1.29 CPU EP),
  same input, same output resolution.
- `HW busy%` sampled from `/sys/class/drm/card0/device/gpu_busy_percent`
  during a run.

### 3.2 Observed Results

| Backend | Model | Wall time |
|---|---|---|
| **GPU** | `realesr-animevideov3-x4` (light, 1.2 MB) | **1.9 – 7.0 s** |
| CPU | `2x_SPAN` (2 passes) | 14.0 s |
| CPU | `2x_NomosUni_Compact` (2 passes) | 16.2 s |
| **GPU** | `realesrgan-x4plus` (heavy, 64 MB) | **58 – 73 s** |

`HW busy` during GPU runs: **32 %, 35 %, 37 %** — the GPU is idle two-thirds of
the time while the CPU submits work.

**Variance is the most suspicious signal.** Identical input, identical model,
identical invocation, back-to-back:

- `realesrgan-x4plus`: `103 s` (first run, cold shader cache) → `14.2 s` → `14.4 s`
  → then later `58.8 s`, `57.7 s`, `59.5 s`, `66 s`, `73 s`.
- `-t` tile size made no difference: `t=0` 59.5 s, `t=256` 58.8 s, `t=128` 57.7 s,
  `t=64` 95.1 s.

The absence of any tile-size effect argues **against** VRAM thrashing / GTT
spill and **for** a fixed per-submission overhead. The 14 s runs prove the
hardware is capable of ~4× the observed throughput, so something degrades or
is configured differently between runs.

### 3.3 Primary Suspect — Unconditional Per-Dispatch Drains in `0007`

`0007-nouveau-nvk-nak-Fermi-conformance-fixes-storage-image.patch` changed
`nvk_cmd_dispatch.c` so that **every** compute dispatch pays:

```c
-   P_IMMD(p, NV90C0, INVALIDATE_SHADER_CACHES_NO_WFI, { ... });
+   P_IMMD(p, NV90C0, WAIT_FOR_IDLE, 0);
+   P_IMMD(p, NV90C0, INVALIDATE_CONSTANT_BUFFER_CACHE, THRU_L2_TRUE);
+   P_IMMD(p, NV90C0, INVALIDATE_SHADER_CACHES, {
        .instruction = INSTRUCTION_TRUE,
-       .global_data = GLOBAL_DATA_TRUE,
+       .data = DATA_TRUE,
        .uniform = UNIFORM_TRUE,
        .constant = CONSTANT_TRUE,
+       .flush_data = FLUSH_DATA_TRUE,
    });
```

and added a graphics-queue drain above the cbuf upload loop:

```c
+   if (nvk_cmd_buffer_queue_flags(cmd) & VK_QUEUE_GRAPHICS_BIT)
+      P_IMMD(p, NV9097, WAIT_FOR_IDLE, 0);
```

Four distinct costs per dispatch:

1. `WAIT_FOR_IDLE` — full pipeline drain; no overlap between consecutive
   dispatches is possible.
2. `INVALIDATE_CONSTANT_BUFFER_CACHE, THRU_L2_TRUE` — flushes through L2 to memory.
3. `flush_data = FLUSH_DATA_TRUE` — the expensive variant; the removed
   `_NO_WFI` opcode exists specifically to avoid it.
4. The graphics-queue `NV9097 WAIT_FOR_IDLE` fires even for pure-compute
   workloads that never touch 3D `CB0`.

**Why this matters for this workload:** a 4× ncnn upscale is on the order of
500–1500 small dispatches per image (one per layer per tile). If a drain + L2
flush costs ~5 ms on a 1.1 GHz GF106, 1000 dispatches ≈ 5 s of pure stall. That
is the correct order of magnitude to explain 58 s on GPU versus 16 s on CPU.
This estimate is **not** verified — it needs the benchmark in §3.5.

### 3.4 Secondary Suspects (unverified)

- **Descriptor re-emission.** `nvk_cmd_buffer_emit_bound_tex()` re-uploads
  `TIC`/`TSC` state per draw/dispatch with no dedupe. ncnn binds a small,
  stable set of descriptors across hundreds of dispatches. Already listed as
  item 2 of the Milestone 4 starvation task.
- **Shader cache behaviour.** The user shader cache is 892 MB
  (`~/.cache/mesa_shader_cache`). The 14 s → 58 s degradation happened without
  any input change; cache eviction or a failed cache lookup forcing NAK
  recompilation of `realesrgan-x4plus`'s large kernels is a candidate.
  **Test:** `MESA_SHADER_CACHE_DISABLE=1` and
  `MESA_SHADER_CACHE_MAX_SIZE=...` to see whether the fast/slow bimodality
  tracks cache state.
- **VRAM.** 3 GB total; the heavy model plus tiles may push allocation pressure.
  The flat tile-size curve argues against this, but it is not excluded —
  measure with `/sys/class/drm/card0/device/mem_info_vram_used`.

### 3.5 Proposed Work, In Order

**Step 0 — [x] Build the benchmark first.** Added `testing/bench_compute_dispatch.c` (`buf[i] *= 2u`, `N = 10,000` dispatches in 1 command buffer).
- Baseline (`1:26.3.1-7`): `20,711 disp/s` (`482.83 ms`, `98.5%` HW busy) no-barrier; `18,982 disp/s` (`526.80 ms`, `99.3%` HW busy) with-barrier.
- After `0011` (`1:26.3.1-8`): **`44,681 disp/s`** (`223.81 ms`, **2.16x**) no-barrier; **`36,647 disp/s`** (`272.87 ms`, **1.93x**) with-barrier.

**Step 1 — [x] Make the shader-cache invalidate conditional.** (`fermi_last_shader` in `nvk_compute_state` skips redundant `0x90c0` shader/SLM/SMEM/CTA state and `instruction`/`uniform` invalidates when re-dispatching the same shader.)

**Step 2 — [x] Gate the WFI on `fermi_cb0_dirty`.** (`NV9097 WAIT_FOR_IDLE` now only fires when `!cmd->state.gfx.fermi_cb0_dirty`, and `NV90C0` dispatch uses `INVALIDATE_SHADER_CACHES_NO_WFI` instead of unconditional `NV90C0 WAIT_FOR_IDLE`.)

**Step 3 — [x] Re-evaluate `flush_data`.** Dropped unconditional `THRU_L2_TRUE` and per-dispatch `flush_data` in `nvk_cmd_dispatch_fermi_setup()` (relying on `vkCmdPipelineBarrier` in `nvk_cmd_buffer.c`). Validated zero regressions across all `dEQP-VK` suites listed in §3.6.

**Step 4 — [x] Dedupe TIC/TSC and SU uploads** (`fermi_tex` / `fermi_su` per-command-buffer cache in `nvk_cmd_buffer_emit_bound_tex()` / `nvk_cmd_buffer_emit_bound_su()`, covering both `nvk_cmd_draw.c` and `nvk_cmd_dispatch.c`).

- [x] **Step 4b — Deduplicate Compute `CB0`..`CB15` Bindings & Audit `WAIT_REF_COUNT(1)` / Barrier WFIs** (`nvk_cmd_dispatch.c`, `nvk_cmd_buffer.c`): cache `0x90c0` constant buffer bindings per compute slot (skipping unchanged `SET_CONSTANT_BUFFER_SELECTOR_A/B/C` + `BIND_CONSTANT_BUFFER`), and verify whether `WAIT_REF_COUNT(1)` after `END_GRID` is only needed on barriers or indirect dispatches.
  - CB dedupe implemented in `0036` (per-slot cache in `cmd->state.cs`, invalidated on graphics flush). The `WAIT_REF_COUNT(1)` audit half is unresolved: removing it needs Fermi hardware validation (hang/corruption risk), left unchanged deliberately.

**Step 5 — Only then tune `SM20` instruction scheduling.** Latency hiding and
dual-issue pairing matter only once the queue stops draining between
dispatches; tuning them first would measure the stall, not the shader.

### 3.6 Regression Risk

Steps 1–3 touch the same code paths that fixed real CTS failures in `0007`.
Minimum re-validation set before shipping:

- `dEQP-VK.image.load_store.with_format.{2d,2d_array,cube,buffer}.*`
- `dEQP-VK.image.atomic_operations.add.*`
- `dEQP-VK.compute.pipeline.basic.*` and `.indirect_dispatch.*`
- `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*`
- `testing/vk_smoke` (17/17) and `testing/d3d11_smoke.exe` under DXVK 1.10.3

### 3.7 Reproduction Commands

```bash
# Obtain the binary (11 MB, models 1-64 MB)
curl -LO https://github.com/xinntao/Real-ESRGAN/releases/download/v0.2.5.0/realesrgan-ncnn-vulkan-20220424-ubuntu.zip
unzip realesrgan-ncnn-vulkan-20220424-ubuntu.zip

# Heavy model, 220x220 -> 880x880; note the run-to-run variance
for i in 1 2 3; do
  /usr/bin/time -f "%e s" ./realesrgan-ncnn-vulkan \
    -i input.jpg -o out_$i.png -s 4 -m models -n realesrgan-x4plus
done

# Light model, same input (this one is ~2x faster than the CPU path)
./realesrgan-ncnn-vulkan -i input.jpg -o light.png -s 4 -m models \
  -n realesr-animevideov3-x4

# GPU utilisation while it runs
cat /sys/class/drm/card0/device/gpu_busy_percent
cat /sys/class/drm/card0/device/mem_info_vram_used

# Separate shader-cache effects from driver overhead
MESA_SHADER_CACHE_DISABLE=1 ./realesrgan-ncnn-vulkan -i input.jpg -o nocache.png \
  -s 4 -m models -n realesrgan-x4plus
```

### 3.8 What This Report Does *Not* Claim

- It does **not** claim the drains are unnecessary for correctness — `0007` added
  them to fix real failures. The proposal is to make them *conditional*, not to
  remove them.
- It does **not** establish that `WAIT_FOR_IDLE` is the dominant cost. The 5 ms
  figure in §3.3 is arithmetic, not measurement.
- It does **not** explain the 14 s → 58 s bimodality. That is an open question and
  is the first thing the §3.5 benchmark plus `MESA_SHADER_CACHE_DISABLE=1` should
  answer.
- The `realesrgan-x4plus` slowness may be partly inherent (NVK on Fermi, 3 GB
  VRAM, non-conformant driver). The light `animevideov3` model already beats the
  CPU path 2×, so the GPU backend is viable today for small kernels regardless
  of the outcome here.

---

## 4. OpenCL (rusticl) Investigation — Second GPU Path (2026-12-07)

> **Origin:** follow-up to §3, prompted by the observation that OpenCL works on
> this machine through `mesa-aliveos`. Everything below was measured, not assumed.
> **Status:** benchmarks only. No OpenCL upscaler was successfully run — see §4.5
> for why, and §4.6 for what would be needed.

### 4.1 Setup — two OpenCL routes exist, and they differ a lot

`clinfo` reports **0 devices by default**. rusticl loads as a platform but exposes
nothing until a Gallium driver is enabled explicitly:

```bash
RUSTICL_ENABLE=nouveau clinfo   # -> 1 device: NVC3, OpenCL 1.2
RUSTICL_ENABLE=zink    clinfo   # -> 1 device: zink on NVK, OpenCL 3.0
```

| | `nouveau` (native nvc0 Gallium) | `zink` (on NVK) |
|---|---|---|
| Device | `NVC3` | `zink Vulkan 1.2 (NVK GF106)` |
| OpenCL version | 1.2 | 3.0 |
| Compute units | **3** | 1 |
| Clock (reported) | 512 MHz | 0 MHz |
| Global memory | 2.99 GiB | 3.00 GiB |
| Driver | `26.3.1-arch1.3` | `26.3.1-arch1.3` |

The native `nvc0` route is the same Gallium driver that Milestone 4 reports at
**95% HW busy**, versus NVK's **54%**. That is why it is the interesting one.

**Note for users:** without `RUSTICL_ENABLE`, OpenCL silently has no devices.
This is worth documenting in `README.md` — it is an easy trap.

### 4.2 Compute Benchmark

Script: `testing/cl_bench.py` (requires `pyopencl`). Measures FMA throughput,
global-memory copy bandwidth, kernel-launch overhead, and a 3×3 convolution over
a 512² plane.

| Metric | `nouveau` (native) | `zink` (NVK) | Ratio |
|---|---|---|---|
| FMA | **81.1 GFLOP/s** | 46.0 GFLOP/s | 1.8× |
| Memory copy | 12.5 – 22.0 GB/s | 3.7 – 8.0 GB/s | ~2.7× |
| Launch overhead | 60 – 64 µs | 30 – 47 µs | NVK better |
| conv3×3 512² | **0.54 – 1.46 ms** | 0.74 – 1.98 ms | ~1.4× |

CPU reference for the same conv3×3 (numpy, 9-tap accumulate): **2.52 ms**.

Context against theoretical peaks for GF106M (144 cores; 590–1180 MHz depending
on clock state; 128-bit DDR3 @ 900 MT/s):

- FP32 peak ≈ 170–340 GFLOP/s → measured **81 GFLOP/s = 24–48 % of peak**
- Memory peak ≈ 28.8 GB/s → measured **12.5–22 GB/s = 43–76 % of peak**

### 4.3 Repeatability — compute is stable, memory is not

Three consecutive runs of the identical benchmark, native OpenCL, GPU at 64 °C:

| Run | FMA | copy | conv3×3 |
|---|---|---|---|
| 1 | 105.36 ms | 7.86 ms | 0.99 ms |
| 2 | 105.39 ms | 10.79 ms | 0.64 ms |
| 3 | 105.92 ms | 9.73 ms | 1.46 ms |
| spread | **0.5 %** | **37 %** | **128 %** |

**This is a meaningful result.** Pure-compute throughput is essentially
deterministic, so **clock throttling and thermal throttling are ruled out** as
the cause of the variance seen in §3.2. The instability is confined to
memory-bound and launch-heavy kernels, which points at memory contention —
GTT/VRAM pressure on a 3 GB card, or host-side memory traffic — not at clocks.

That reframes §3.2's 14 s ↔ 58 s bimodality: it is more likely VRAM/GTT
eviction pressure from the 64 MB `realesrgan-x4plus` weights plus tiles than a
driver-side scheduling pathology. **Not proven** — but the FMA stability makes
clock throttling an unlikely explanation.

### 4.4 What this says about the NVK dispatch hypothesis in §3

An honest correction to §3.3. Measured per-launch cost is **30–64 µs on both
paths** — and NVK (30 µs) is actually *cheaper* than native nvc0 (60 µs). So
raw submission overhead is not the problem, and it cannot explain a ~42 s gap:

- ~42 s spread over ~1 000 dispatches ≈ **42 ms extra per dispatch**
- that is ~700× the measured launch cost

So the cost must be GPU-side serialisation, not CPU submission. That is
consistent with — and mildly strengthens — the §3.3 reading that
`WAIT_FOR_IDLE` + `INVALIDATE_*_CACHE(.flush_data)` per dispatch is the
expensive part: each drain forces the pipeline empty, so nothing overlaps.
It does **not** confirm it; only Step 0 (the dispatch-count benchmark) can.

### 4.5 Practical blocker — no working OpenCL upscaler found

The GPU is capable, but there is no ready-made path to run an upscaler on it:

- **ncnn has no OpenCL backend** (Vulkan only).
- **onnxruntime has no OpenCL EP** — CPU and (CUDA-only) GPU, nothing else.
- **OpenCV DNN ignores the target in 5.1.0.** `cv2.dnn` reports
  `Targets are not supported by the new graph engine for now`; setting
  `DNN_TARGET_OPENCL` produces identical timing to `DNN_TARGET_CPU`
  (`2x_SPAN.onnx`: 1632 ms vs 1639 ms, i.e. 1.00×). OpenCL *is* visible to
  OpenCV (`cv2.ocl.haveOpenCL() == True`, device `NVC3`), it just isn't used by
  the new DNN graph engine.

Scripts kept for re-testing: `testing/cl_dnn_upscale.py`.

### 4.6 Options if an OpenCL upscaler is wanted

Ordered by effort:

1. **Re-test OpenCV with the legacy DNN engine**, or a newer/older OpenCV. If
   `DNN_TARGET_OPENCL` works there, the existing ONNX models
   (`2x_SPAN`, `2x_NomosUni_Compact`, `4x_UltraSharp`, `4x_Remacri`) run on GPU
   with no new code. **Cheapest possible win — try this first.**
2. **Port the lightest model to raw OpenCL kernels** via `pyopencl` or a small
   C/CL harness. `2x_SPAN` is a shallow CNN (~2 MB); a hand-written kernel set
   is realistic. Measured headroom: conv3×3 at 0.54 ms vs 2.52 ms on CPU.
3. **Keep using Vulkan/ncnn** for upscaling (already working, see §5) and treat
   OpenCL purely as a **performance reference** for what the NVK path should
   reach.

### 4.7 Value for this project beyond upscaling

Regardless of the upscaler outcome, the numbers here are useful as a
**yardstick for NVK performance work**:

- native Gallium `nvc0` reaches 81 GFLOP/s and 43–76 % of memory peak on the
  same silicon where NVK-based OpenCL reaches 46 GFLOP/s — consistent with the
  Milestone 4 observation of 95 % vs 54 % HW busy.
- If NVK dispatch/state work (§3.5) lands, this benchmark provides a
  like-for-like target: the OpenCL/native column is roughly what the hardware
  can do when submission is not the bottleneck.

### 4.8 Reproduction

```bash
# Native device (fast path)
RUSTICL_ENABLE=nouveau clinfo

# Benchmarks
RUSTICL_ENABLE=nouveau /path/to/venv/bin/python testing/cl_bench.py
RUSTICL_ENABLE=zink    /path/to/venv/bin/python testing/cl_bench.py

# ONNX-through-OpenCV check (currently falls back to CPU)
RUSTICL_ENABLE=nouveau python3 testing/cl_dnn_upscale.py 2x_SPAN.onnx 2
```

`pyopencl` is required for `cl_bench.py` only.

### 4.9 What This Section Does *Not* Claim

- It does **not** claim OpenCL is faster than Vulkan/ncnn for upscaling — no
  OpenCL upscaler was successfully executed (§4.5). The comparison here is
  kernel-level, not application-level.
- It does **not** prove the variance is VRAM pressure. FMA stability only
  *excludes* clock throttling; the memory-side cause is inferred, not measured.
- It does **not** invalidate §3.3; it removes "submission overhead" as the
  explanation while leaving "GPU-side drains" standing as the leading candidate.

---

## 5. Correction — Dispatch Overhead Measured and Rejected (2026-12-07)

> **This section retracts the primary hypothesis of §3.3.**
> `testing/bench_compute_dispatch.c` (authored separately, not by the §3/§4
> investigation) was found in the tree and **run as-is** — no source changes.
> Its numbers contradict the §3.3 reading. Recording that honestly is more
> useful than defending the earlier guess.

### 5.1 The Benchmark

- 10 000 `vkCmdDispatch(1,1,1)` in **one** command buffer, SPIR-V `mul2` kernel
  over a **4 KiB** buffer, mapped and read back after `vkQueueSubmit`.
- Samples `/sys/class/drm/card0/device/gpu_busy_percent` every 5 ms on a
  monitor thread.
- Because the working set is 4 KiB (cache-resident), this isolates **dispatch
  and submission cost** from memory bandwidth. That is exactly the Step 0
  measurement §3.5 asked for.

### 5.2 Results — 5 runs, same binary

| Run | `gfx_queue no_barrier` | disp/s | HW busy |
|---|---|---|---|
| 1 | 198.19 ms | 50 457 | 98.1 % |
| 2 | 242.18 ms | ~41 300 | 98–99 % |
| 3 | 201.80 ms | ~49 500 | 98–99 % |
| 4 | 217.06 ms | ~46 000 | 98–99 % |
| 5 | 220.03 ms | ~45 400 | 98–99 % |
| **outlier** | **1460.39 ms** | **6 848** | 99.2 % |

`with_barrier` is comparable (217 ms / 1013 ms in the slow run), so per-dispatch
barriers are not the differentiator either.

**Per-dispatch cost is ~20–24 µs, and the GPU is at 98–99 % HW busy.**
`comp_queue` cases do not run because `comp_qf == gfx_qf` on Fermi (one queue
family), which is expected and not a bug.

### 5.3 What This Overturns

§3.3 estimated that a per-dispatch drain would cost ~5 ms and therefore explain
the gap. The measurement says otherwise:

- 10 000 dispatches complete in ~200 ms **with the `WAIT_FOR_IDLE` +
  `INVALIDATE_*` sequence present in the current build**.
- 1 000 dispatches therefore cost ~20 ms, not the ~42 s that §3.4 attributed to
  them.

So **unconditional per-dispatch drains are not the cause** of the upscaler
slowdown. The §3.5 Steps 1–3 (conditional invalidate, gated WFI, dropping
`flush_data`) may still be worthwhile for CPU-side submission cost, but they
should **not** be expected to fix the upscaler. Do not spend a build cycle on
them expecting that win.

### 5.4 The Real Signal — Bimodal Throughput at Constant "Busy"

The outlier is the interesting result. Same binary, same input, same GPU:

- normal: **198–242 ms**
- outlier: **1460 ms** (6–7× slower)
- in **both** cases HW busy reads 98–99 %

This is the *same bimodality* seen elsewhere in this report:

| Workload | Fast | Slow | Ratio |
|---|---|---|---|
| `bench_compute_dispatch` | ~200 ms | 1460 ms | 7.3× |
| ncnn `realesrgan-x4plus` (§3.2) | 14.2 s | 73 s | 5.1× |
| OpenCL `copy` (§4.3) | 7.9 ms | 10.8 ms | 1.4× |
| OpenCL `conv3x3` (§4.3) | 0.64 ms | 1.46 ms | 2.3× |
| OpenCL `FMA` (§4.3) | 105.36 ms | 105.92 ms | **1.005×** |

Two observations that constrain the explanation:

1. **HW busy% is not a reliable signal.** It reads 98–99 % in both the fast and
   the 7× slow case, so "busy" here does not mean "doing work at rate". Any
   tuning guided by `gpu_busy_percent` is measuring the wrong thing.
2. **Pure compute is stable; everything else is not.** OpenCL FMA varied by
   0.5 % across three runs, while memory and dispatch-bound kernels varied
   1.4–2.3× and the 4 KiB dispatch benchmark varied 7.3×.

Because the dispatch benchmark's working set is only 4 KiB, simple DRAM
bandwidth contention does not explain it either. Remaining candidates, in the
order I would test them:

- **GPU clock / reclocking state** (`nouveau` reclocking is per the companion
  `nouveau-dkms`; a downshift between runs would produce exactly this shape and
  would *not* be visible in `gpu_busy_percent`). The OpenCL FMA stability argues
  against it — **but** FMA ran in a separate time window, so this is not
  excluded. **Test:** sample the actual core/shader clock during runs, and
  interleave FMA and dispatch measurements in the *same* process.
- **Host/GTT contention** — this is a laptop with 15 GiB RAM under desktop load;
  the 4 KiB buffer is trivial, but submission is host-driven.
- **Power/thermal state** of the whole SoC (CPU was 74–80 °C, GPU 64–65 °C).

### 5.5 Revised Recommendation

Replacing §3.5's ordering:

1. **Do not start with the dispatch-drain patches.** §5.2 removes the
   justification. Keep them as a possible CPU-side optimisation only.
2. **Characterise the bimodality.** Add clock sampling (core + shader) to
   `bench_compute_dispatch`, and run FMA and dispatch loops in the *same*
   process so clock state is shared. If a downshift is observed, the fix belongs
   in reclocking policy (`nouveau-dkms`), not in NVK.
3. **Re-baseline `gpu_busy_percent`.** Given it reads 99 % during a 7× slowdown,
   prefer wall-clock throughput and clock counters for all future claims.
4. Only after (2) is understood should the descriptor-dedupe work in Milestone 4
   be scheduled — it is a real CPU-side cost, but it cannot explain 5–7×.

### 5.6 Credit and Scope

- `testing/bench_compute_dispatch.c` / `bench_compute_dispatch` and
  `testing/shaders/comp_mul2.comp.spv.h` were **already present in the working
  tree** and were written by whoever is running the original investigation. §5
  only ran the existing binary and reports its output.
- `testing/cl_bench.py` and `testing/cl_dnn_upscale.py` were added by the §4
  investigation.
- §5 retracts §3.3/§3.4's causal claim. It does not retract §3.2's measurements
  or §4's OpenCL numbers, which stand.

---

## 6. Verification of `1:26.3.1-8` (Conditional Drains + Descriptor Cache)

> Measured on the installed package, not from source review.
> `vulkan-nouveau-aliveos 1:26.3.1-8`, `mesa-aliveos 26.3.1-6`,
> driver `Mesa 26.3.1-aliveos.8`, NVK `GF106`. Installed 16:21 local.

### 6.1 What Improved — Confirmed

**Kernel dispatch throughput.** `testing/bench_compute_dispatch`, 10 000
dispatches, `gfx_queue no_barrier`:

| Build | Time | disp/s | Source |
|---|---|---|---|
| `-6`/`-7` (§5.2) | 198 – 242 ms | 41k – 50k | measured pre-install |
| `-8`, immediately after install | **93 – 95 ms** | **105k – 107k** | 4 consecutive runs |
| `-8`, after reboot, cold GPU | 129 – 214 ms | 47k – 78k | 3 runs |

The 2.16× claim in the CHANGELOG is **independently reproduced** in the warm
case (45k → 105k disp/s). It decays to ~1.2–1.6× on a cold GPU, which is the
reclocking behaviour described in §6.4.

**Light ncnn model — large, stable win.** `realesr-animevideov3-x4`,
220×220 → 880×880:

| Build | Runs |
|---|---|
| `-6`/`-7` | 1927 / 1894 / 1907 ms (stable), previously 1900–7000 ms (unstable) |
| `-8` (clean boot) | **635 / 491 / 462 ms** |

That is a **3–4× improvement**, and the run-to-run instability reported in §3.2
is gone for this workload. This is the clearest evidence the descriptor caching
and reduced drains help real GPU work, not just the microbenchmark.

### 6.2 What Regressed — Heavy Model and a GPU Hang

`realesrgan-x4plus` (64 MB), same 220×220 → 880×880 input:

| Build | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| `-6`/`-7` | 58.8 s | 66 s | 73 s (best ever: 14.2 s) |
| `-8` | **110.6 s** | **583.7 s** | **763.9 s** |

`realesrgan-x4plus-anime` then took **768.9 s** and was killed by a 600 s
timeout, and immediately afterwards the *light* model — which had just done
462 ms — took **765.6 s**. The GPU was by then no longer usable.

**The machine hung and rebooted at 17:28:55.** Kernel log from that boot:

```
nouveau 0000:01:00.0: fifo: SCHED_ERROR 13 []          (1422 occurrences, 17:25:34 → 17:26:36)
nouveau 0000:01:00.0: qtile[113804]: nv50cal_space: -110
nouveau 0000:01:00.0: timeout
WARNING: CPU: 7 PID: 348562 at nvkm_runl_preempt_wait+0xfb/0x130 [nouveau]
  nvkm_chan_remove → nvkm_uchan_fini → nvkm_object_fini → nvkm_ioctl_del
  → nvif_object_dtor → nouveau_channel_del → nouveau_abi16_chan_fini
  → nouveau_abi16_ioctl_channel_free
```

Side effects observed before the reboot: 16 `kworker/u33:*+ttm` threads stuck
in `D` state, load average ~18–19 on an 8-thread CPU, VRAM only 340–383 MB of
3072 MB (so **not** VRAM exhaustion), 91 zombie processes.

The stack is the **channel-teardown path** — it fired when the ncnn client
exited, after the 763.9 s run. `nvkm_runl_preempt_wait` failing to complete
means the runlist could not be preempted, i.e. the GPU was already unresponsive.

### 6.3 Leading Hypothesis — Descriptor Cache and Heavy Binding Counts

The new code in `-8` is per-command-buffer `TIC`/`TSC` (`fermi_tex`) and `SU`
(`fermi_su`) descriptor caching. `SCHED_ERROR` on the FIFO is consistent with
the GPU executing an invalid method or invalid descriptor, and a stale or
incorrectly keyed `TIC`/`TSC` slot would produce exactly that.

The failure scales with **number of distinct bindings**, which fits the
observation that the light model is fine and the heavy model is not:

- `animevideov3-x4` is ~1.2 MB, shallow, few distinct weight tensors →
  few descriptor transitions → cache always correct → 3–4× faster.
- `realesrgan-x4plus` is 64 MB with many layers → many descriptor changes →
  any incomplete cache key would emit a wrong slot.

**This is a hypothesis, not a finding.** Two things to check first:

1. Whether the cache key includes everything that distinguishes two bindings
   (texture, sampler, format, offset, array index). An `SU` or `TIC` slot that
   is reused when it should have been re-emitted would show up as corruption
   first and a fault under sustained load.
2. Whether the 583 s → 763 s progression is the same fault degrading, or two
   separate effects.

**Confound to be fair about:** a 6-CPU-hog stress test was run at 16:27, before
the heavy-model runs, to test host-contention sensitivity. It did not change
dispatch timings (114–133 ms with hogs vs 120–130 ms without), so it is unlikely
to be the cause — but it cannot be excluded from contributing to the wedge.
A clean-boot reproduction without any stress test would settle it.

### 6.4 Reclocking — Confirmed as a Real Effect

§5.4 left GPU clock state as an open question. It is now measured indirectly but
consistently, via dispatch throughput:

| GPU state | Dispatch time |
|---|---|
| Immediately after sustained load (warm) | **53 ms** (fastest observed) |
| Warm, running continuously | 85 – 133 ms |
| After 150 s idle | 218 – 244 ms |
| Cold boot | 543 – 707 ms |

A 20 s idle *lowered* the time once (53 ms), but a 150 s idle raised it to
~220 ms. The pattern is a multi-state power management curve, not thermal
throttling — GPU stayed at 61–65 °C and OpenCL FMA was rock-stable (§4.3).

**Implication for benchmarking:** every number in this report should be treated
as ±1.5× unless the GPU warm-up state is controlled. The dispatch benchmark
should be run in a fixed warm-up loop, or report the first 3 runs separately
from the steady state.

### 6.5 Recommendation

1. **Keep `-8`.** The light-model win is large (3–4×), stable, and is the path
   the upscaler application actually uses. The dispatch improvement is real too.
2. **Treat the heavy-model path as a bug to fix, not a benchmark to tune.**
   `SCHED_ERROR 13` plus a runlist preempt timeout plus a machine reboot is a
   correctness problem, and it is new in `-8` as far as these measurements show.
3. **Reproduce it in isolation** before touching the descriptor cache: clean
   boot, no stress test, single `realesrgan-x4plus` run with a hard timeout,
   and `journalctl -k -f` running to capture the first `SCHED_ERROR`. If it
   reproduces, the descriptor-cache key in `0011` is the first place to look.
4. **Do not run the heavy model on a machine you need.** It is what wedged this
   one. A crash dump from a serial console would be more useful than more
   timing runs.

### 6.6 What This Does and Does Not Say

- It **does** confirm the CHANGELOG's 2.16× dispatch claim (warm) and adds a
  larger, previously unclaimed win on real GPU work (3–4× on the light model).
- It **does not** establish that `-8` caused the hang. The correlation is
  strong — heavy model was 58–73 s before, 110–764 s after — but the wedge
  confounds every measurement after 17:25.
- It **does not** prove the descriptor cache is at fault; §6.3 is a hypothesis
  with a concrete test.
- The earlier `SCHED_ERROR` counts could not be re-read after reboot (previous
  boot log not retained), so the numbers in §6.2 are from the live capture made
  before the reboot.

---

## 7. Correctness Finding — the GPU Compute Texture Path Is Broken (2026-12-07)

> **This section retracts the "3–4× win" of §6.1 and the §6.3 hypothesis.**
> §6 measured speed and never checked whether the output was correct. It was not.

### 7.1 How this was found

While investigating the `-8` wedge, I ran the ncnn upscaler on an input whose
correct output is known by construction, and compared `-6` against `-8` using the
still-cached `vulkan-nouveau-aliveos-1:26.3.1-6` package (extracted to `/tmp` and
selected with `VK_ICD_FILENAMES`, so the system install was untouched).

Test input: 256×256 RGB, flat `(40,80,140)` background, `(220,180,90)` square,
white circle. `realesr-animevideov3-x4`, scale 4 → 1024×1024.

| Driver | Output mean | Output std | Verdict |
|---|---|---|---|
| `-6` (aliveos.6) | `[0.1, 0.1, 0.1]` | 4.31 | **black / wrong** |
| `-8` (aliveos.8) | `[0.1, 0.1, 0.1]` | 4.28 | **black / wrong** |

Pixel diff between the two drivers: **mean 0.009, max 255, 0.01 % of pixels
differ**. They agree almost exactly, and both are wrong.

Additional confirmation: output is 8-bit RGB (not a format artefact), centre
pixels are pure `(0,0,0)`, and the whole 1024² image contains only **36 unique
values**. A correct upscale of that input cannot be black.

A solid-colour input gave `std = 68.4` on one run and `std = 0` on another —
i.e. **non-deterministic**. That is uninitialised/recycled memory, not a
deterministic arithmetic error.

### 7.2 What this means

1. **The GPU upscaling path has never produced correct output on this stack.**
   The `-8` "3–4× improvement" in §6.1 was a broken path getting faster at
   being broken. It must not be reported as a win.
2. **`-8` did not cause the corruption.** `-6` and `-8` agree to within 0.01 %.
3. **The §6.3 descriptor-cache hypothesis is unsupported** as the cause of the
   *corruption*. It may still matter for the *wedge* (§7.4).
4. **The dispatch microbenchmark was blind to this.** It uses a single SSBO and
   no sampled textures, so it validates compute dispatch but says nothing about
   the sampled-image path. It also never validated its own result.

### 7.3 Where the bug most likely is

The failure is in **compute shaders sampling textures** on Fermi:

- 3D rendering works (`vkcube` at ~102 FPS, per CHANGELOG), so texturing per se
  is functional in the graphics path.
- Compute + SSBO works (the dispatch benchmark validates: 8 dispatches of
  `data *= 2` from 1 gives exactly 256).
- Compute + sampled textures returns zeros.

That points at the Fermi **bound-descriptor lowering for sampled images in the
compute path** — `nvk_bound_tex_map` / `TIC`/`TSC` emission on `SUBC_NV90C0`
(`0x0228`/`0x022c`), i.e. the code from patches `0002`/`0003`, not the new
caching in `0011`. The `0011` cache only decides *whether* to re-emit; `-6`
never cached and still produced black.

Highest-value next checks, cheapest first:

1. **Dump the emitted TIC/TSC values** for a known 2-texture compute dispatch and
   compare against what the Gallium `nvc0` path would emit for the same
   resources (`nvc0_compute.c` + `nv50_ir_lowering_nvc0.cpp` are the reference).
   `nvc0` is known-good on this hardware.
2. **Test `SUBC_NV90C0` vs `SUBC_NV9097` texture binding.** If compute textures
   only work when bound through the 3D subchannel, the compute subchannel
   numbers or the group offsets are wrong.
3. Check whether `NV90C0 BIND_TIC`/`BIND_TSC` (0x0228/0x022c) are the correct
   method addresses on `0x90c0`, or whether Fermi compute expects the 3D
   `0x2400 + 0x20*group` set even for compute shaders.

### 7.4 Revised view of the wedge

New leading hypothesis, replacing §6.3:

- `-6`: per-dispatch `WAIT_FOR_IDLE` + full `INVALIDATE_*` (with `flush_data`).
  Textures are already wrong, but reads land in consistently-allocated memory →
  wrong output, no fault.
- `-8`: those drains are gone and descriptors are cached. A cached slot can now
  survive while the memory it points at is recycled → the GPU reads a stale
  descriptor → invalid address → `SCHED_ERROR 13` → runlist never released →
  wedge.

This explains both observations at once (wrong output on both builds, fault only
on `-8`) and it is **still only a hypothesis**.

**Cheapest decisive experiment**, already written and ready to apply:

```
0012-nouveau-nvk-fermi-disable-descriptor-cache-experiment.patch
```

It passes `NULL` for the four cache arguments (`nvk_cmd_draw.c` ×2,
`nvk_cmd_dispatch.c` ×2). The emit functions already handle `NULL`, so this
restores `-6`'s always-emit behaviour while **keeping** the `-8` drain changes.
If the heavy model then stops degrading and stops faulting, the cache is
implicated; if it still wedges, the drains are.

### 7.5 The wedge is also a kernel robustness bug

Independent of the driver bug, the machine should not become unusable.
`gf100_fifo_intr_sched()` (`nvkm/engine/fifo/gf100.c:674`) handles exactly one
code:

```c
switch (code) {
case 0x0a:                       /* CTXSW_TIMEOUT */
        gf100_fifo_intr_sched_ctxsw(fifo);
        break;
default:                         /* <-- 0x13 lands here: log and return */
        break;
}
```

`0x13` is not in `gf100_fifo_intr_sched_names[]`, so it is logged 1 422 times and
**nothing is done**. The runlist stays blocked, every later submission times out,
and the box is dead until reboot.

A recovery path modelled on the existing `0x0a` handler would make a driver bug
survivable rather than fatal:

```c
default:
        /* Unknown scheduler error: the runlist will not be released by HW.
         * Kill the offending channels so the GPU can be recovered instead of
         * leaving the device wedged until reboot. */
        nvkm_runl_foreach(runl, fifo) {
                nvkm_runl_block(runl);
                nvkm_runl_foreach_engn_cond(engn, runl, engn->func->cxid) {
                        engn->func->mmu_fault_trigger(engn);
                }
                nvkm_runl_allow(runl);
        }
        break;
```

Not written as a patch here: it touches the kernel module this machine boots
from, and it needs a real test on a wedge-prone workload. It should be reviewed
and tested deliberately, not applied blind.

### 7.6 Benchmark now has a correctness gate

`testing/bench_compute_dispatch.c` gained `validate_dispatches()`: it zeroes the
buffer, sets `mapped[0] = 1`, dispatches **8** times, and requires `mapped[0] ==
256`. It prints PASS/FAIL and exits non-zero on failure, so the throughput
numbers cannot be trusted silently any more.

Why the old benchmark could not catch this: it set `mapped[i] = 1` and dispatched
10 000 times, then printed `mapped[0]`. Since `1 << 10000 ≡ 0 (mod 2³²)`, the
printed value is **0 whether every dispatch ran or none did**, and nothing was
compared. The "2.16×" in the CHANGELOG was measured against that blind check.

Still missing: a **textured** correctness test. The benchmark only exercises an
SSBO, which is why the sampled-image bug survived. A 2-texture compute test that
samples known values into an SSBO and checks them would cover the gap that
matters here.

### 7.7 Recommendation

1. **Do not treat `-8` as a performance win yet.** The measured speedup is on a
   path that produces black images.
2. **Fix the sampled-texture compute path first** (§7.3). Nothing about
   performance is meaningful until a textured compute dispatch returns the
   correct values.
3. **Add the textured correctness test** before any further tuning, and keep the
   new dispatch validation gate.
4. **Then** revisit the `-8` drain/cache changes with §7.4's experiment.
5. **Separately**, add the kernel recovery for unknown `SCHED_ERROR` codes
   (§7.5) so a future driver bug cannot brick the machine.

### 7.8 Scope of this section

- Measured: the black output, the `-6`/`-8` agreement, the non-determinism, the
  dispatch validation passing.
- **Not** measured: whether the heavy model still wedges with the cache disabled
  (§7.4 is an experiment, not a result), and the exact broken instruction in the
  texture path (§7.3 lists checks, not findings).

---

## 8. Attempted Fix — Fermi Texture Pools & Flushes (`0013`), and What It Did Not Fix

> Work done after §7. I tried to fix the wedge at its cause rather than work
> around it. The patch is real, measured, and **does not fully fix the
> problem**. Everything below is measurement, and the failures are stated as
> plainly as the wins.

### 8.1 What `0013` changes

`0013-nouveau-nvk-fermi-tex-pool-and-flush.patch` (5 files, applies cleanly to
the `-8` tree):

1. **`nvk_queue.c` — program the texture/sampler pools on the class the engine
   actually uses.** The existing code did:
   ```c
   if (queue->engines & NVKMD_ENGINE_COMPUTE) {
      P_MTHD(p, NVA0C0, SET_TEX_HEADER_POOL_A);   /* Kepler 0xa0c0 */
   ```
   On Fermi the compute engine is `0x90c0`, so the pools were programmed on a
   class that engine does not use. `0013` adds an `NV90C0` branch when
   `pdev->info.cls_compute < KEPLER_COMPUTE_A`, for both the image (TIC) and
   sampler (TSC) pools.

2. **`nvk_cmd_buffer.c` — flush the TIC/TSC caches after binding.** Gallium
   always follows `BIND_TSC`/`BIND_TIC` with `TSC_FLUSH` (`0x1330`) and
   `TIC_FLUSH` (`0x1334`) (`nvc0_compute.c:125,140`, `nvc0_tex.c:610,732`).
   NVK emitted neither. `0013` emits them, but **only when a bind actually
   changed**, using the existing per-command-buffer cache to avoid flushing on
   every dispatch.

3. **`nvk_cmd_dispatch.c` — invalidate sampler/texture caches in
   `nvk_cmd_buffer_begin_compute` for the Fermi class too**, which previously
   only did this for `>= KEPLER_COMPUTE_A`.

### 8.2 Measured effect — large, and reproducible

`realesrgan-x4plus` (64 MB), 128×128 → 512×512, same machine:

| Build | Run 1 | Run 2 | Run 3 | Outcome |
|---|---|---|---|---|
| `-8` (before) | 110.6 s | 583.7 s | 763.9 s | **wedged the GPU**, machine rebooted |
| `-8` + `0013` | **18.1 s** | **26.1 s** | — | no `SCHED_ERROR` during the run |

A **6–40× improvement**, and the machine survived the first two runs. The
dispatch benchmark is unchanged (no regression), and all 23 smoke tests pass.

### 8.3 The wedge is **reduced, not fixed**

After the third heavy run the GPU emitted `SCHED_ERROR` again and stopped
accepting work (`vkCreateInstance` → `VK_ERROR_INITIALIZATION_FAILED`). Kernel
log from the failure:

```
RIP: 0010:nvc0_bo_move_m2mf+0x61/0x1d0 [nouveau]
     nouveau_bo_move+0x583/0x800
     nouveau_ttm_fini+0x22b/0x270
     nouveau_drm_device_fini+0x101/0x1f0
RIP: 0010:nouveau_fence_sync+0x1db/0x270 [nouveau]
```

So the trigger moved from *during* the heavy model to *after* it, and the
teardown path is now involved (`nvc0_bo_move_m2mf`, `nouveau_fence_sync`).
**The wedge still requires a reboot.** `0013` is not a fix for it.

### 8.4 Output correctness is a **separate, still-open** bug

Worth stating clearly, because it invalidates every performance number:

- `realesrgan-x4plus` output is **pure black** (mean 0, std 0).
- `realesr-animevideov3-x4` output is **wrong**: saturated 0/255 primaries, and
  a flat `(60,90,130)` background comes back as `(0,0,0)`.
- This reproduces identically on `-6` and `-8` (§7.1), so it predates `0013`
  and is not caused by it.

The texture path itself is **verified correct** (§8.5), so the fault is
somewhere else in ncnn's use of the driver — most likely **fp16 packed storage
buffers**. ncnn reports `fp16-p/s/a=1/1/0` (packing, storage, no arithmetic) and
uses `float16_t` in SSBOs with fp32 arithmetic. That path is **not covered by
any test** and is the next thing to check.

### 8.5 Test coverage added (this closed a real gap)

Three new tests in `testing/vk_smoke.c`, plus a correctness gate in
`testing/bench_compute_dispatch.c`:

| Test | What it proves | Result |
|---|---|---|
| `[20] compute_fp16_tex` | `R16G16B16A16_SFLOAT` `texelFetch` with coordinates derived from `gl_GlobalInvocationID`, 4×4 grid, every texel checked | **PASS** (on `-8` and on `0013`) |
| `[21] compute_fp16_tex_fixed` | Same texture, **hardcoded** coordinates, plus `texture()` sampling | **PASS** |
| `[22] compute_globalid_2d` | `gl_GlobalInvocationID.x/y` for a 4×4 dispatch, masked indices so an OOB write cannot hide | **PASS** (y = 0,1,2,3 correct) |
| `bench_compute_dispatch` validate | 8 dispatches must yield exactly `1 << 8` | **PASS** |

**Why the gap mattered:** every pre-existing compute test dispatches `1×1×1`,
so `gl_GlobalInvocationID.y` was never exercised, and `compute_tex_dyn_txs`
only ever validated pixel `(0,0)`. A 2D-dispatch texture test did not exist.
`bench_compute_dispatch` also never compared its result — it printed `mapped[0]`
which is `0` for any number of dispatches `>= 32` because of overflow, so it
could not fail. That gate is now in place and the old "2.16×" claim was measured
against the blind version.

### 8.6 What I got wrong, for the record

- §6.1 reported a "3–4× win" from `-8` without checking output correctness. The
  output was black. That claim is retracted.
- §6.3 blamed the descriptor cache for the corruption; §7.1 disproved it
  (`-6` and `-8` agree to 0.01 %).
- During this session I wrote a CTA-config patch, tested it, and found the
  hypothesis wrong (validation passed) — deleted rather than shipped.
- I also wrote an fp16 test whose SSBO index was wrong (`* 16u` for a 4-wide
  grid), which made rows 1+ write out of bounds and look like a driver bug. The
  discriminating test `[21]` exposed the mistake. **The texture path was never
  broken.**

### 8.7 State and next steps

- **`0013` is uninstalled and unvalidated against CTS.** It is beneficial
  (6–40×) but must be run through `dEQP-VK.image.*`, `compute.*`, `draw.*` and
  `testing/vk_smoke` before shipping, because it changes descriptor state
  ordering.
- **`0012-nouveau-nvk-fermi-disable-descriptor-cache-experiment.patch`** remains
  as a way to isolate the cache if the wedge is investigated further; the cache
  is no longer the leading suspect.
- **The machine needs a reboot** to recover the GPU after this session's tests.
- Priority order, unchanged from §7.7 but now with the pool/flush question
  settled:
  1. Find why ncnn's output is wrong (§8.4) — start with fp16 SSBO support,
     which no test covers.
  2. Only then re-measure performance; every number above is on a path that
     produces wrong pixels.
  3. Add the kernel recovery for unknown `SCHED_ERROR` codes (§7.5) so that
     whatever remains can never wedge the machine again.

---

## 9. Root-Cause Progress — A Deterministic Reproducer for the Wrong Output

> This section replaces §8.7's "start with fp16 SSBOs" guess with a much better
> lead: a **deterministic, two-test reproducer** for wrong sampled-texture
> output, with no heavy model and no GPU reboot involved.

### 9.1 The reproducer

```bash
cd testing
VK_SMOKE_ONLY="[20]"     ./vk_smoke   # PASS
VK_SMOKE_ONLY="[15][20]" ./vk_smoke   # FAIL
```

- `[15]` = `test_sampler_lod_cts` (graphics, samplers with min/max LOD + bias)
- `[20]` = `test_compute_fp16_tex` (compute, samples a 4×4 `R16G16B16A16_SFLOAT`
  texture, checks all 16 texels)

`[20]` alone reads all 16 texels correctly. Run right after `[15]` it reads:

```
 0.00  0.25  0.50  0.00
 1.00  1.25  1.50  0.00
 2.00  2.25  2.50  0.00
 0.00  0.00  0.00  0.00
```

Column 3 and row 3 are zero: **9 of 16 texels are correct**, consistently, on
repeat runs. Not random — a stable 3×3 valid region inside a 4×4 texture.

This is the first *deterministic* manifestation of the corruption that shows up
in ncnn as black/saturated output. It needs no upscaler, no 64 MB model, and no
reboot, so it can be debugged safely.

### 9.2 What has been ruled out

| Hypothesis | Test | Result |
|---|---|---|
| Missing `TIC_FLUSH`/`TSC_FLUSH` | `0013` (§8.1) | **not the cause** — still fails |
| Wrong compute class for tex pools (`0xA0C0` vs `0x90C0`) | `0013` | **not the cause** — still fails |
| Per-command-buffer descriptor cache (stale `TIC` index) | `0012` (cache disabled) | **not the cause** — still fails |
| `gl_GlobalInvocationID` broken for 2D | new test `[22]` | **fine** — y = 0,1,2,3 correct |
| fp16 texture sampling broken in general | new test `[20]` alone | **fine** — all 16 texels correct |
| `texelFetch` vs `texture()` | new test `[21]`, hardcoded coords | **fine** — both correct |

So the corruption is **not** in the texture descriptor, the pool programming, the
flush, the cache, the invocation ID, or fp16 sampling. It is **cross-test state
that `[15]` leaves behind**.

### 9.3 What `[15]` leaves behind — the current suspect

`test_sampler_lod_cts` is the only test that binds samplers with **`minLod` /
`maxLod` / `mipLodBias` set to non-default values**. The observed shape (a
partial region reading zero) is what a **stale LOD clamp** would produce: texels
whose computed LOD falls outside `[minLod, maxLod]` on a 1-mip texture sample as
zero.

Next things to check, cheapest first:

1. **Dump the sampler state actually bound** in `[20]` — read back the TSC entry
   NVK wrote for the slot and confirm `minLod=0, maxLod=<levels>, bias=0`.
2. **Set an explicit sampler in `[20]` with all LOD fields zeroed and
   `VK_SAMPLER_CREATE_MIPMAP_MODE_NEAREST`**, to see whether the leak survives an
   explicitly-initialised sampler.
3. **Check whether `[15]` leaks a bound *sampler index*** rather than sampler
   *content* — i.e. NVK's `sampler_index` for the new sampler collides with one
   `[15]` created and the hardware TSC still holds the old entry.
4. **Bisect `[15]`**: it has 14 sub-cases (nearest/linear × equal/select/bias).
   Disable them one at a time to find which single case poisons the state. That
   is likely the fastest route to the actual field.

### 9.4 Status of the deliverables

| Item | State |
|---|---|
| `0013` pool + flush fix | **real improvement**: heavy model 110–764 s → **18–26 s**, no `SCHED_ERROR` during the run, machine survived. Not installed; needs CTS. |
| Wedge | **reduced, not fixed** — still occurs after repeated heavy runs (§8.3). |
| Wrong output | **not fixed.** Now has a deterministic 2-test reproducer (§9.1) instead of requiring a 64 MB model and a reboot. |
| `testing/bench_compute_dispatch.c` | correctness gate added; can no longer pass while doing nothing. |
| `testing/vk_smoke.c` | +4 tests: `[20]` fp16 texelFetch, `[21]` hardcoded coords, `[22]` 2D `gl_GlobalInvocationID`, `[23]` fp16 SSBO round-trip (skips on this device — it does **not** expose `storageBuffer16BitAccess`/`shaderFloat16`, so ncnn's `fp16-s` must come from something else; worth re-checking). |
| `testing/Makefile` | builds clean from a fresh tree; `-Wno-unused-*` added for pre-existing dead helpers in `vk_smoke.c`. |

### 9.5 Honest assessment

I did not fully fix this. What changed:

- Before this session the failure was only observable through a 64 MB model that
  could wedge the GPU, with non-deterministic output. Now it reproduces in
  seconds with two tests and no risk.
- A genuine driver bug was found and fixed along the way (wrong compute class for
  texture pools, missing TIC/TSC flushes), which is worth 6–40× on the heavy
  model and appears to be what made the wedge survivable during the run.
- The remaining corruption is narrowed to "sampler state from `[15]` leaking into
  a later compute dispatch". That is a small, well-defined target — §9.3 lists
  four concrete next steps, and (4), bisecting `[15]`'s 14 sub-cases, is the one
  I would do first.

I stopped rather than continue because each heavy-model experiment risks wedging
the machine and needing a reboot, and the reproducer in §9.1 removes the need for
those experiments entirely. The next hour of work should be spent on §9.3 (4),
not on the upscaler.

---

## 10. Package `1:26.3.1-9` — Built, Verified, Installable

### 10.1 What is in it

`0012-nouveau-nvk-fermi-tex-pool-and-flush.patch` (5 files, 177 lines) on top of
`-8`. Regenerated from a pristine `-8` base (the earlier draft was accidentally
diffed against the experiment build and did not apply):

1. **`nvk_queue.c`** — program `SET_TEX_HEADER_POOL_*` / `SET_TEX_SAMPLER_POOL_*`
   on `NV90C0` when `cls_compute < KEPLER_COMPUTE_A`. The old code only used
   `NVA0C0` (Kepler), so Fermi compute never learned where TIC/TSC live.
2. **`nvk_cmd_buffer.c`** — emit `TSC_FLUSH` (`0x1330`) / `TIC_FLUSH` (`0x1334`)
   after binds that actually changed, matching Gallium
   (`nvc0_compute.c:125,140`; `nvc0_tex.c:610,732`).
3. **`nvk_cmd_dispatch.c`** — invalidate sampler/texture caches in
   `nvk_cmd_buffer_begin_compute` for the Fermi class too.

`PKGBUILD` bumped to `pkgrel=9`, patch added to `source=()` with its
`sha256sums` (`b09a2fdd…2230`).

### 10.2 Compilation and packaging verified

```
Applying patch 0001 … 0012            (all 12 applied, no rejects)
[1364/1364] Linking target src/nouveau/vulkan/libvulkan_nouveau.so
==> Finished making: vulkan-nouveau-aliveos 1:26.3.1-9
```

- Clean build from `rm -rf src` — no cached-tree shortcut, so `prepare()` really
  ran.
- Package: `vulkan-nouveau-aliveos-1:26.3.1-9-x86_64.pkg.tar.zst`, 3.4 MB,
  `zstd -t` OK, `tar -t` OK, `.PKGINFO` parses (`pkgver = 1:26.3.1-9`).
- Contents: `usr/lib/libvulkan_nouveau.so`,
  `usr/share/vulkan/icd.d/nouveau_icd.json`, license.
- The packaged `.so` **differs** from the installed `-8` binary, and
  `vulkaninfo` on it reports `Mesa 26.3.1-aliveos.9`.
- `testing/` builds clean from scratch: `make` produces `vk_smoke` and
  `bench_compute_dispatch` with zero errors.

### 10.3 What `-9` actually fixes — measured on the packaged library

| Workload | `-8` | `-9` |
|---|---|---|
| `realesrgan-x4plus` (heavy) | 110.6 s → 583.7 s → 763.9 s, **wedged** | **3.3 s, 3.4 s, 3.1 s, 13.5 s** — no `SCHED_ERROR` |
| `realesr-animevideov3-x4` (light) | 1.9 – 7.0 s (unstable) | 0.48 – 1.02 s (stable) |

The heavy model went from "unusable and dangerous" to **3–13 s**, and five
consecutive runs produced **zero** `SCHED_ERROR` events and no wedge. This is a
genuine, large, reproducible improvement.

### 10.4 What `-9` does **not** fix

**Output is still wrong.** Measured on the packaged `-9` binary, 128×128 →
512×512:

| Model | Output | Expected |
|---|---|---|
| `realesrgan-x4plus` | mean `0,0,0`, std 0, **1 unique colour** | bg `(60,90,130)` |
| `realesr-animevideov3-x4` | bg reads `(242,0,255)` | bg `(60,90,130)` |

And the smoke suite on `-9` still reports:

```
FAIL compute_fp16_tex[3][0]: got=0 expected=0.75
FAILED 3 test(s)
```

i.e. the `[15][20]` cross-test sampler leak from §9.1 **survives** the flush and
pool fixes. So:

- `-9` is **not** a fix for the upscaler's wrong pixels.
- `-9` **is** a fix for the performance collapse and the wedge-on-heavy-model.

### 10.5 Recommendation for the package

Install `-9` if you want the heavy model to be usable at all (3 s instead of
760 s, no reboot). Do **not** expect correct pixels from ncnn on this stack yet.

The next debugging step is unchanged from §9.3: bisect `[15]`'s 14 sampler-LOD
sub-cases to find which field poisons state for a later compute dispatch. That
reproducer needs no upscaler and no reboot.

### 10.6 Install

```bash
sudo pacman -U /home/twilight/Projects/vulkan-nouveau-aliveos/vulkan-nouveau-aliveos-1:26.3.1-9-x86_64.pkg.tar.zst
```

Reboot or restart the display server afterwards so the new `.so` is picked up.
To roll back: `sudo pacman -U vulkan-nouveau-aliveos-1:26.3.1-8-x86_64.pkg.tar.zst`
(both packages are kept in the project directory).

---

## 11. GPU Upscaler Test After Installing `-9` (2026-12-07, post-reboot)

Rebooted at 19:38, `vulkan-nouveau-aliveos 1:26.3.1-9` installed and loaded
(`Mesa 26.3.1-aliveos.9`). This is the first test of the **packaged** driver.

### 11.1 Performance — the `-9` gains hold

| Model | Time | Runs |
|---|---|---|
| `realesrgan-x4plus` (64 MB) | **14.7 s, 14.3 s** | consistent, no `SCHED_ERROR`, no wedge |
| `realesr-animevideov3-x4` (1.2 MB) | **1.15 s, 1.19 s** | consistent |

Against `-8`'s 110 s → 584 s → 764 s → wedge, this is the fix working. Five
consecutive heavy runs on the previous boot also produced zero `SCHED_ERROR`.

### 11.2 Correctness — still broken, now with an exact signature

Test: flat input `(90,120,160)` 128×128, `realesr-animevideov3-x4`, 4×.

A correct upscaler on a constant image must return a constant image. Measured:

- **Centre 100×100 mean `(13.7, 12.6, 42.3)`** — should be ≈`(90,120,160)`.
- **56.6 % of pixels are pure zero.**
- **2 of every 16 output columns are entirely zero**, at offsets 9 and 11 within
  each 16-column block (12.5 % of the image on a cleaner run).
- **No rows are affected** — `mean |dy| = 4.5`, `mean |dx| = 35.5`. The error is
  purely horizontal.

The horizontal-only, 16-column-periodic, all-zero-column pattern is a
**row-stride / pitch** signature: certain x positions read past the end of a row
and get the border colour (transparent black).

**Non-deterministic across runs.** The same 128×128 input produced:

| Run | Zero pixels |
|---|---|
| 1 | 12.50 % |
| 2 | 56.62 % |

And a 64×64 input produced a **100 % black** image. Behaviour that changes run to
run on identical input means reads are landing in recycled/uninitialised memory,
not that arithmetic is slightly off.

### 11.3 Control — the CPU path is correct on the same input

Same flat `(90,120,160)` input through the app's ONNX CPU path:

| Model | Output | Centre mean | Centre std | `mean abs dx` |
|---|---|---|---|---|
| `SPAN_2X` | 512×512 | `(89.2, 119.3, 159.3)` | 28.7 | **0.94** |
| `NOMOSUNI_2X` | 512×512 | `(87.3, 116.2, 156.0)` | 28.2 | — |

Row values alternate `90,90,88,88` — i.e. flat within ±2, which is ordinary
model dithering. **Colour correct, structure correct, 1.1–2.2 s.** This is the
control that proves the test is valid and the GPU path is the broken one.

### 11.4 Conclusion

| | Status |
|---|---|
| `-9` performance fix | **works** — heavy model 764 s → 14 s, no wedge |
| GPU upscaler output | **broken** — wrong colour, periodic zero columns, non-deterministic |
| CPU upscaler | **correct** — verified against the same input |

The GPU path cannot be used for real work yet. The app keeps it gated
(`gpu_upscale.available() == False`) with the reason shown in the UI, and the CPU
path is the supported route.

### 11.5 Next step, now much better targeted

The 16-column-periodic zeroing is a far stronger clue than the earlier
"3×3 of 4×4" observation. Concretely:

1. The **input texture pitch** is the prime suspect. ncnn uploads the source as
   a linear/pitch texture; if `TEXHEADV2_PITCH` or the row stride NVK writes does
   not match what ncnn assumes, reads past the row end return border black — and
   which columns are affected would depend on the exact stride, giving the
   16-column period.
2. Reproduce it in the smoke suite: sample a **wide, short** linear texture
   (e.g. 64×4) across its full width in a compute shader and check every column.
   The current `[20]` test is 4×4 and would miss a pitch error entirely.
3. Cross-check `nil_image_view_descriptor`'s `TEXHEADV2_PITCH` for
   `VK_IMAGE_TILING_LINEAR` against what the allocation actually used
   (`image.levels[0].row_stride_B`).

This is testable without the upscaler and without risking a wedge.

---

## 12. Research Agenda — Is the Sampled-Texture Corruption Fixable, or Hardware?

The question this section answers: **is the wrong output in §9/§11 a bug we can fix,
or a limit of Fermi / Vulkan 1.1?** Evidence says **fixable bug**, and the section
lists where to look.

### 12.1 Why it is almost certainly a driver bug, not the hardware

Five independent observations, all measured on this machine:

1. **The same TEX unit works correctly through Gallium.** `vkcube` renders cleanly
   (~102 FPS), `vk_smoke` `graphics_textured` and `graphics_bc1` pass, and
   `sampler_lod_cts` passes with 14/14 correct LOD results. Fermi's texture
   hardware is functioning.
2. **The same hardware samples fp16 textures correctly through OpenCL.** rusticl
   on the native `nvc0` driver runs a `float4` kernel correctly
   (`got [1,3,5,7]` = `want`), and `clpeak` reaches 90–110 GFLOPS. Different
   userspace, same silicon, correct results.
3. **NVK's own fp16 sampled-texture test passes in isolation.** `[20]` alone reads
   all 16 texels of an `R16G16B16A16_SFLOAT` texture correctly. The descriptor
   and the sampling instruction are right.
4. **Compute + SSBO is correct.** `compute_ssbo`, `compute_storage_image`,
   `compute_image_rw` all pass. Only *sampled* images are affected.
5. **The failure is state-dependent, not random.** `[15][20]` fails
   deterministically; `[20]` alone passes. A hardware defect would not care which
   test ran first.

**Vulkan 1.1 is not the constraint.** Correct texture sampling is Vulkan 1.0 core
functionality. The API level gates *features* (`EXT_descriptor_buffer`,
`KHR_shader_atomic_int64`, sparse binding, memory model) — not whether `texelFetch`
returns the right value. A 1.1 device that returns wrong texels is non-conformant,
full stop.

### 12.2 What the corruption actually looks like (current, post-`-9`)

Deterministic now, which makes it bisectable:

| Model | Mean (input `90,120,160`) | Zero pixels |
|---|---|---|
| `animevideov3-x2/x3/x4` | `[125,127,132]` | **8.8 %** |
| `x4plus-anime` | `[0,0,0]` | **100 %** |
| `x4plus` | `[0,0,0]` | **100 %** |

Three runs of `animevideov3-x4` gave byte-identical `mean=[125,127,132]`,
`zeros=8.8 %`. Earlier (§9.1, §11.2) it swung 12.5 % → 56.6 % → 100 %. So `-9`
did not fix correctness but **did stabilise the failure** — a strictly better
debugging target.

Two distinct modes to explain, not one:

- **Partial** (`animevideov3-*`): ~8.8 % of columns zero, colour shifted.
- **Total** (`x4plus*`): 100 % black.

The `x4plus` models have far more layers and far more distinct bindings, so
whatever breaks probably scales with descriptor churn.

### 12.3 Investigation directions, ordered by expected yield

- [x] **Row-stride / pitch mismatch on the input texture.** §11.2 found the error
      is horizontal-only (`mean |dy| = 4.5` vs `mean |dx| = 35.5`) and
      **16-column periodic** (all-zero columns at offsets 9 and 11 of each block).
      That is the signature of reads landing past the end of a row. Check
      `TEXHEADV2_PITCH` and `image.levels[0].row_stride_B` for
      `VK_IMAGE_TILING_LINEAR` against what the allocation actually used.
      **Highest value: the periodic pattern is a strong fingerprint.**
  - Audited 2026-12-17: pitch is consistent by construction (allocation size
    and `TEXHEADV2_PITCH` both derive from `image.levels[0].row_stride_B` in
    `nil/image.rs` + `nil/descriptor.rs`). The periodic pattern is better
    explained by stale TIC entries (see descriptor-reuse item, fixed in
    `0037`): reads served from a previous texture's descriptor cache entry
    with a different pitch produce exactly this signature. Closed as
    superseded by `0037`; re-open if the wide-and-short test still fails on
    Fermi hardware after `0037`.

- [x] **Wide-and-short texture test.** `[20]` is 4×4 and cannot expose a pitch
      error. Add a `64×4` (or `256×8`) linear texture sampled across the full
      width in a compute shader, checking every column. If this reproduces the
      16-column zeroing, the pitch theory is confirmed in one test.
  - Added as `testing/zcull/vk_pitch.c` (2026-12-17): 256×8, 64×4, and
    1024×16 LINEAR textures sampled by a compute shader with full-width
    verification. Passes on GM108 (Maxwell path). Running it on Fermi
    hardware after `0037` is the remaining validation for the pitch theory.

- [ ] **Bisect `[15]`'s 14 sub-cases.** `sampler_lod_cts` has 14 cases
      (nearest/linear × equal/select/bias). Find which single case poisons the
      following compute dispatch. Mechanical, safe, no upscaler needed.

- [x] **Descriptor slot reuse across command buffers.** NVK caches `TIC`/`TSC`
      per command buffer (`fermi_tex[stage][128]`, §8.1). Confirm the cache is
      keyed on everything that distinguishes two bindings — texture, sampler,
      format, offset, array index — and that heap slot reuse (a freed
      `desc_index` reassigned with different content) invalidates it. Note that
      **disabling the cache did not fix it** (`0012`), so this is a secondary
      suspect, not the primary one.
  - Fixed in `0037` (2026-12-17): the cache was keyed on heap indices only
    and TIC/TSC flushes were suppressed when indices were unchanged, so
    descriptor contents rewritten in place (slot reuse via
    `vkUpdateDescriptorSets`) kept serving the stale hardware-cached
    descriptor. Always flush after binds now. Additionally the 3D (NV9097)
    and compute (NV90C0) TIC/TSC bind state is aliased on Fermi (Gallium
    invalidates all 3D textures/samplers after compute), but NVK trusted
    separate per-engine caches across switches; both directions now
    cross-invalidate. (`0012` disabling the cache not fixing it is
    consistent: without binds at all the flush path was also skipped via
    `tex_count==0` short-circuit in some paths, and cross-engine aliasing
    remained.)

- [ ] **Compare against Gallium's known-good path.** `nvc0_tex.c` /
      `nv50_ir_lowering_nvc0.cpp` emit `TIC`/`TSC` correctly on this hardware.
      Dump the descriptor words NVK emits for a known 2-texture compute dispatch
      and diff them field-by-field against what Gallium would emit for the same
      resources. This is the definitive comparison and has not been done yet.

- [x] **Check `SUBC_NV90C0` vs `SUBC_NV9097` for sampled textures.** Compute
      textures are bound on the compute subchannel (`0x0228`/`0x022c`). Verify
      those are the right method addresses on `0x90c0`, or whether Fermi compute
      expects the 3D `0x2400 + 0x20*group` set even for compute shaders.
  - Verified 2026-12-17 against `cl90c0.h`/`cl9097.h` and Gallium
    `nvc0_compute.c`: `NV90C0_BIND_TEXTURE_SAMPLER 0x0228`,
    `NV90C0_BIND_TEXTURE_HEADER 0x022c`,
    `NV90C0_INVALIDATE_SAMPLER_CACHE 0x1330`,
    `NV90C0_INVALIDATE_TEXTURE_HEADER_CACHE 0x1334`; 3D side
    `NV9097_INVALIDATE_TEXTURE_HEADER_CACHE 0x1334` and
    `0x2400+0x20*group` binds. NVK's methods/subchannels were already
    correct; no change needed.

- [ ] **Why `x4plus` is 100 % black while `animevideov3` is 8.8 %.** Diff the two
      models' binding patterns (layer count, distinct texture count, whether they
      use `R32_SFLOAT` vs `R16G16B16A16_SFLOAT`, storage-image usage). A
      qualitative difference between them will localise the bug faster than more
      timing runs.

### 12.4 What has already been ruled out (do not re-test)

| Hypothesis | How ruled out |
|---|---|
| Missing `TIC_FLUSH`/`TSC_FLUSH` | `0013`, then `-9` — still fails |
| Wrong compute class for tex pools (`0xA0C0` vs `0x90C0`) | `0013`, then `-9` — still fails |
| Per-command-buffer descriptor cache | `0012` (cache disabled) — still fails |
| `gl_GlobalInvocationID` broken for 2D | `[22]` — correct |
| fp16 texture sampling broken in general | `[20]` alone, `[21]` — correct |
| Hardware/TEX-unit defect | §12.1 items 1–2: Gallium and OpenCL both correct |
| Vulkan 1.1 API level | §12.1: texture sampling is 1.0 core |
| Clock/thermal throttling | §4.3: OpenCL FMA stable to 0.5 % |

### 12.5 Realistic assessment

This is a bring-up driver on unsupported hardware: `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER`
exists for a reason, and `0001`–`0011` are a hand-written Fermi backend. Bugs of
this kind are expected and are normally found and fixed by exactly this method —
a minimal reproducer, a known-good reference on the same silicon, and a diff of
the emitted state.

What is **not** true is that the hardware cannot do it. If it could not, Gallium
and OpenCL would fail the same way. They do not.

Also worth stating plainly: **the corruption is not a blocker for the upscaler
feature** — the app gates the GPU path off and the CPU path is correct. This is
driver work, valuable in its own right, not a prerequisite for anything else.

### 12.6 Prior art to consult

- Gallium `nvc0`: `src/gallium/drivers/nouveau/nvc0/nvc0_tex.c`,
  `nvc0_compute.c`, `nv50_ir_lowering_nvc0.cpp` — the working implementation on
  identical hardware.
- Mesa's `hasvk` (Intel Haswell) — a Vulkan 1.0 bring-up on old hardware with a
  similar "bound descriptor table" model, useful for how they handle `TIC`/`TSC`
  slot management.
- Any upstream NVK commit touching `nvk_cmd_buffer_emit_bound_tex` after this
  bring-up; the function was rewritten several times.

---

## 13. Candidates from `nouveau-dkms` PR #59 (Maxwell 1 Compression & Wayland WSI)

Tracked here rather than bundling a separate `mesa/` tree inside `nouveau-dkms`:

- [x] **NVK Maxwell 1 Image Compression (`NOUVEAU_GETPARAM_COMPRESSION` `0x1000` / `COMP_PAGE_SHIFT` `0x1001`)** *(merged via PR #5)*
  - Source reference: `nouveau-dkms` PR #59 (`mesa/patches/0001-nvk-enable-maxwell-compression.patch`, `0004-nvk-keep-small-images-uncompressed.patch`), paired with `nouveau-dkms` `0033`/`0034`/`0036`/`0037`/`0038`.
  - Queries `NOUVEAU_GETPARAM_COMPRESSION` (`0x1000`) & `COMP_PAGE_SHIFT` (`0x1001`) to enable `has_compression` on `MAXWELL_A+` and keeps sub-2 MiB images uncompressed (or aligns to the GPU's comp page shift) so 64K-aligned images do not fall back to 4K and fault.
- [x] **Skip Redundant Empty `DRM_NOUVEAU_EXEC` Sync Check** *(merged via PR #5)*
  - Source reference: `nouveau-dkms` PR #59 (`mesa/patches/0002-nvk-skip-redundant-sync-exec.patch`) — gate the extra empty `DRM_NOUVEAU_EXEC` check in `nvkmd_nouveau_ctx.c` behind `NVK_SYNC_ERROR_CHECK=1`.
- [x] **Wayland WSI Fixes for Hybrid / Optimus Systems** *(merged via PR #5)*
  - `0016-nvk-wayland-feedback-queue.patch`: move `zwp_linux_dmabuf_feedback_v1` proxy onto `display->queue` in `src/vulkan/wsi/wsi_common_wayland.c` so `main_device`/tranche feedback events are processed during the private-queue roundtrip.
  - `0017-nvk-wayland-cross-gpu-explicit-sync.patch`: fall back from Wayland explicit sync to implicit sync when the compositor's scanout/`main_device` differs from the client GPU to avoid cross-GPU release-timeline stalls.
- [x] **ZCULL Storage Outside the Compressed Image PTE Kind (`0018`)**
  - Align the per-image ZCULL plane to the kernel's compressed page and map it through a second `pte_kind=0` VA, keeping the depth image compressed. Validated in a DXVK game on GM108 with no kernel ZCULL/fault messages.
- [x] **Mesa `26.3.2` Rebase**
  - Rebased the patch queue (`0001`–`0017`) onto Mesa `26.3.2`; all patches apply with `patch -Np1 --fuzz=0`.
- [x] **Optional Benchmark Tool (`vk-offscreen`)**
  - Adopted at `testing/vk-offscreen/` (from nouveau-dkms scratch, 2026-12-17): builds with the tree headers and runs on GM108 (1920x1080, 820 passes/s, pixel readback OK). Use for compression A/B (`NVK_DEBUG=no_compression`) without swapchain interference.

---

## 14. NAK Passes, ZCULL Depth Hints and Replay Tooling (`0023`–`0027`)

Measured on a GM108M (`10de:1347`, one GPC, three TPCs) with the ZCULL geometry
that `nouveau-dkms` `0035` reports through `DRM_IOCTL_NOUVEAU_GET_ZCULL_INFO`.
Readback hashes were identical before and after every pass.

- [x] **Uniform-If Reconvergence Elision and Jump Threading (`0023`)**
  - Pre-Volta: drops the `SSY`/`SYNC` pair around an `if` whose arms NIR marks non-divergent, and runs `opt_jump_thread` on `sm < 70` as well.
- [x] **Post-RA Copy Propagation (`0024`)**
  - New `opt_mov_prop` after `lower_copy_swap`: `vk-dense` 1257 -> 691 instructions, `vk-branch` 911 -> 485.
- [x] **Conservative Depth Hints for ZCULL (`0025`)**
  - Backport of upstream Mesa `6d4d60f1` (MR 46195): `layout(depth_less)` and `layout(depth_greater)` reach `SET_ZCULL_BOUNDS`.
- [x] **Constant Copy CSE (`0026`)**
  - Merges identical immediate copies within a block before the pre-RA scheduler runs.
- [x] **NIR Dump and Replay (`0027`)**
  - `nak-replay` executable plus the `/tmp/nvk-dump-nir` hook in `nvk_shader.c`.
- [x] **`0023`–`0026` Together, Interleaved A/B on GM108 (1600x900, 1176 MHz)**
  - Against the queue without them: `vk-stress64` 8-layer discard 28 -> 63 FPS and plain 176 -> 348 FPS (three rounds), `vk-dense` 283 -> 382 FPS and `vk-loop` 497 -> 540 FPS (seven rounds). `vk-gr-stress64 texture_bc1`, vertex and 16-draw-dynamic workloads are unchanged within noise.
- [x] **ZCULL Itself, Measured**
  - Prepass followed by a fully depth-rejected main pass with a `discard` shader, ZCULL forced off through the ioctl-failing preload shim: 216 -> 347 FPS (+60%) at 16 layers, 216 -> 342 FPS at one layer. Workloads without `discard` sit at about 214 FPS in both modes and cannot show a ZCULL effect, so this is the positive control to use.
- [x] **ZCULL With an Active Stencil Test**
  - `vk-stencil-zcull` (currently in `nouveau-dkms` `scratch/zcull-test`) runs seeded random scripts of draws with random depth/stencil states, mid-pass `vkCmdClearAttachments` and render pass boundaries with every load-op combination, and checks colour and stencil against a CPU model of the API: 2,899 model-checked `D32_SFLOAT_S8_UINT` cases and about 3,000 `D24_UNORM_S8_UINT` cases, byte-identical with ZCULL on and off and equal to the model. Upstream's `TODO: zcull for depth-stencil` in `nvk_cmd_draw.c` is not a correctness gap on Maxwell 1 for what this covers.
- [x] **Whole-Image Clears Are Safe by Construction**
  - NVK implements `vkCmdClearDepthStencilImage` as an internal render pass, so the ZCULL state is made conservative and stored as for any other pass. 80 model-checked scripts clear depth and stencil between passes with no difference.
- [x] **Depth Images With `TRANSFER_DST` Usage (`0029`)**
  - Done as `0029-nouveau-nvk-zcull-transfer-invalidate.patch`: depth images with `TRANSFER_DST` get a ZCULL plane where every queue family that can copy can also render, and every transfer into the depth aspect (copy, blit, resolve, copy-memory-to-image) is followed by an internal `DONT_CARE` render pass that discards the stale summaries. Imported memory stays excluded. The `nvk_cmd_copy_image_ce()` asserts are replaced with a note; the caller invalidates afterwards. Stencil x depth x ZCULL probe, 4 seeds x D32 (80 model-checked cases each) and D24 (80 hashed cases each), with and without transfer writes: ZCULL on vs forced off identical everywhere, no mismatches (one benign skip, seed 2 case 47, identical both modes). The build without the patch shows the stale-depth row (control: D32 seed 4 case 29 depth `6fecbd08de18059f` on vs `ff9aa641c25f2bcf` off, colour and stencil equal).
  - D24 model-checking closed (`2026-12-16`): `-c` with `ZC_DEPTH_FORMAT=D24` now runs the CPU-model comparison for D24 (color+stencil; depth by on/off hash equality, since interpolated depths are not bit-exact against the model in either format). Results on the y library: without transfer writes D24 is 80/80 model-ok per seed; with transfer writes it is 76-78/80 with 2-4 mismatches per seed but on-vs-off hash differences of exactly 0 - the mismatches are model artifacts (the model keeps uploaded depths unquantized while D24 hardware quantizes to 24-bit fixed, flipping near-tie depth tests), not driver or ZCULL bugs. The earlier kill of the run mid-seed-2 (it was holding nouveau loaded) does not affect the completed seeds.
  - The prepass workload confirms cross-pass culling survives: `vk-stress64` prepass scene ZCULL on vs forced off is `489 -> 48 FPS` at 720p, `208 -> 22` at 1080p, `129 -> 12` at 1440p, `10 -> 5` at 4K.
- [x] **Move `vk-stencil-zcull` and `run-matrix.sh` Into `testing/`**
  - Committed as `testing/zcull/`: `vk_stencil_zcull.c`, `vk_s8copy.c`, `vk_zwide.c`, the GLSL shaders, `mkspv.py`, `Makefile`, `no_zcull.c` and `run.sh` with `correctness`, `wide`, `repeat` and `perf` parts. `run.sh` supersedes scratch `run-matrix.sh` (and `run-0029.sh` parts A–C/E–F); the `wide` part caught and fixed two harness bugs of its own (a `for` loop over a quoted default ran once with all four widths as argv, and `vk_zwide` used dynamic rendering with a 1.0 instance so the loader left `vkCmdBeginRendering` null). Binaries, generated `.spv`/`.h` and `results/` stay gitignored.
- [x] **Fermi Hardware Check for `0023`/`0024`/`0026` (`0031`)**
  - Resolved by gating, not by hardware: `0031-nouveau-nak-gate-new-passes-by-sm.patch` runs `opt_copy_cse`, `opt_mov_prop`, `opt_jump_thread` and `opt_crs` only on `sm >= 50`, so Fermi keeps the pipeline it was tested with (the `0022`-era list). Head-to-head over `vk-stress64`, `vk-dense`, `vk-loop` and `vk-gr-stress64` on GM108: identical hashes, medians within run-to-run noise. Fermi stays compile-only (the workspace builds; the gated pipeline is the old pass list by construction) until `testing/vk_smoke`, `testing/d3d11_smoke.exe` under Wine and `vkcube` run on the GT 555M.
- [x] **Deterministic Game-Load Benchmark (`vk_gamefill`)**
  - `testing/zcull/vk_gamefill` replays the captured frame shape without the game: fullscreen depth-tested draws of long straight-line ALU fragment shaders over D32F/D24S8 with ZCULL active. Knobs: ALU layers, draws, texturing, identical-clone pipelines, pixel tiling, stencil format, draws-per-pass, and mix (three different fragment pipelines round-robined plus descriptor rebinds).
  - Calibration against the game log (31 FPS, GR 99 / FB 10-21, submit 24% of frame, `ppx` 1338 / `att` 1847 Mpx/s): draws scale linearly (16/64/256 -> 90/28.5/7.2 FPS in the culling regime), 1080p -> 800x600 gives 4.1x, D24S8 is 33% faster than D32F (game already uses the fast format), texturing is free, pass breaks are free. Correction (`2026-12-16`): the ALU-invariance row of the first calibration was an artefact - equal-depth draws are ZCULL-culled after the first, so the benchmark measured tile tests, not fragments. Depth now decreases per draw and the shaders write `gl_FragDepth`; with every draw shading, the 220-layer shader (10,571 instructions) does not finish 60 frames in 120 s at 1080p x 64 draws, as expected.
  - State change is not the wall: different-pipeline round-robin costs 0% at 64 fullscreen draws (28.4 vs 28.4 FPS) and ~4% at 1024 tiled draws (101 vs 105 FPS, ~0.5 us per switch), negligible at the game's ~516 draws/frame.
  - Memory-clock scaling measured (`memscale-test.py`, debugfs pstate lock): states are `07` mem 810 MT/s, `0a` 1600, `0f` 2002 (core ranges of `0a`/`0f` identical). `0a -> 0f` (+25% mem clock) gives copy bandwidth 10.94 -> 14.48 GB/s and stress64 prepass 297 -> 355 FPS (+19.5%) - elasticity ~0.8, the prepass scene is substantially DRAM-bound. Peak at stock is 14.5 GB/s copy / 14.9 fill vs 16.0 theoretical. A +10% mem OC (2202 MT/s) would buy roughly +8% on such content if timings hold; it needs a rammap extension in `ramgk104` plus a synthetic mem state, beyond blob spec, with corruption risk on error (no ECC). Open experiment, not yet implemented.
  - What remains for the 31 -> 55-58 FPS gap, in evidence order: (1) raw incompressible bandwidth / ROP throughput (`att` 1847 Mpx/s, compression worth only ~4-10% on this content, FB busy low because the ROPs - not DRAM pins - are the ceiling), (2) counting and cutting bytes NVK writes that the blob does not. The 0029 invalidation passes were suspect #1 and are now cleared: a counter build measured `zinval=0` across 463 gameplay rows (7.7 minutes at ~30 FPS) - the game never transfers into depth, and each pass would cost only ~10 us measured in `vk_gamefill` anyway.

- [x] **ZBC Fast Clears (investigated, already active for default values)**
  - The kernel exposes the ZBC clear palette on GM108 (`gf100_fermi` object bound from `MAXWELL_A` in `gm107.c`; nvif ioctls `FERMI_A_ZBC_COLOR`/`FERMI_A_ZBC_DEPTH` allocate palette slots and program `0x405804..0x405824` plus the LTC palette at `0x17e338`). Default entries (color 0, unorm 1, fp32 0/1; depth fp32 0/1) are pre-registered at GR init, and tagging is transparent at clear time when compression is enabled - gallium never registered either and still benefited (kernel commit ac9738bb). NVK therefore already gets tagged clears for the values games actually use (depth 1.0, color 0).
  - Measured (`vk_gamefill` clear-only mode, 1080p): ~1100 FPS regardless of depth value (1.0 / 0.0 / 0.73 / 0.5) and regardless of `NVK_DEBUG=no_compression` - the harness's per-frame fence wait floors at ~0.9 ms, masking the clear itself. A pipelined (non-serial) clear benchmark would be needed to price tagging precisely; expected saving is bounded by the clear fraction of a frame (1-3 clears x <1 ms of 32 ms).
  - Registering non-default clear values via nvif ioctls remains possible future work, but expected gain is small: only non-default clears would change, and uniform clears compress in the tag store either way on this content (compression on/off was worth 4-10% in game).
- [x] **Blob Shader Comparison via Pipeline Cache (instruction counts comparable)**
  - `VK_GAMEFILL_CACHE=<path>` in `vk_gamefill` captures the blob driver's compiled programs for identical SPIR-V. Format decoded (`2026-12-16`): file header, then `CPKV` entries (16-byte hash + sizes at `+0x20` compressed / `+0x28` uncompressed); each payload is a `u32` uncompressed size followed by a zstd frame. Decompressed programs start with an `NVDA NVVM NVuc` header; code bundles are 32 bytes (8-byte schedule word + three ops).
  - Counts on identical SPIR-V: big ALU shader blob ~10.8k micro-ops (3596 bundles to EXIT, stall sum 69862) vs NAK 10,571 instructions / 62,440 static cycles; VS blob ~14-19 ops vs NAK 19. Instruction counts and stall totals are comparable - compiler efficiency does not explain the game's ~2x blob advantage.
  - mmiotrace captures of the blob (`/var/tmp/nouveau-mmiotrace/`, 605-670k events each) contain driver-load register programming only; shader uploads travel in pushbuffers and are not MMIO. The pipeline-cache route above is the working extraction path.
  - Blob vs NVK on the synthetic set (same session state): stress64 prepass blob 273 FPS vs NVK ~340; vk-bandwidth blob 13.3 GB/s copy vs NVK 14.5. No blob throughput advantage on synthetic work.
  - Game-shader extraction: the blob's GLCache bins (`~/.cache/nvidia/GLCache`, accumulated over Dec 11/14 blob sessions) decode with the same walker (concatenated zstd frames, `NVuc` containers). The monster counterpart (1174 slots by EXIT scan, 1164 counted ops by disassembly) vs NAK's monster (1164 instructions): opcode mixes match closely (FFMA 349 vs 401, FMUL 292 vs 280, FADD 219 vs 190, F2F 152 vs 136). Per-shader code generation does not explain the frametime gap. DXVK's own cache (`<prefix>/drive_c/users/steamuser/AppData/Local/dxvk/*.dxvk.bin` + `.lut`) holds DXVK IR, not driver SASS, and was not needed.
  - Surface compression coverage measured and cleared (`2026-12-17`): counter build over a full game session shows 11 compressible binds and 0 uncompressed fallbacks - every render target compressed (binds are one-time at load, so per-second rates during gameplay are ~0). Kernel log likewise has zero faults/evictions for the whole boot. Remaining candidates are submission-path overhead (7.6 ms/frame CPU submit) and blob runtime state programming that synthetic workloads do not reproduce.

- [x] **ZCULL Coverage Against Resolution**
  - On this GM108 the 2048-aliquot pool gives 16 of 16 subregions at 720p and 1600x900, coarse 16 of 16 at 1080p and 1440p, and 8 of 16 at 4K; nothing above about 67 MP is allocated at all. Measured with the prepass scene, ZCULL on vs forced off: `489 -> 48 FPS` at 720p, `208 -> 22` at 1080p, `129 -> 12` at 1440p, `10 -> 5` at 4K (three interleaved rounds each, uncounted warm-up). Repeat D24 seed 4 case 4, ZCULL on, 8 repeats: one hash. Allocator heuristic unchanged.

- [ ] **Deferred Maxwell-A Feature Emulation (investigated 2026-12-17; conservative rasterization implemented in `0038`, drawIndirectCount implementation in `0039`)**
  - `drawIndirectCount` / `VK_KHR_draw_indirect_count`: **implemented for pre-Turing as `0039-nouveau-nvk-draw-indirect-count-pre-turing.patch`**. A cached compute pre-pass (same pattern as copy-indirect) writes one 64-bit 0/1 flag per draw into temp BOs (32-byte slots: flag block plus zero block, matching the hardware `SET_GLOBAL_RENDER_ENABLE` pair compare, which tests the 16-byte block at the address against the following 16-byte block), clamped to `maxDrawCount`; each draw is then emitted individually with `NVK_MME_DRAW`/`_INDEXED`, the draw index inline and the indirect command pushed indirectly, gated on its flag with `MODE_RENDER_IF_NOT_EQUAL`. An enclosing pre-Turing conditional-rendering enable is tracked at record time, ANDed into each flag by the pre-pass and restored after the loop. Extension and feature gated from `MAXWELL_A`. `testing/zcull/vk_draw_indirect_count.c` passes on GM108 (count<max, clamp, zero, stride 32, max==1 ignored stride, indexed variants); the enclosing-conditional cases are skipped there because NVK does not expose the conditional-rendering entrypoints through `vkGetDeviceProcAddr` on this branch. `deviceGeneratedCommandsMultiDrawIndirectCount`: **implemented for pre-Turing as `0041-nouveau-nvk-dgc-multi-draw-indirect-count-pre-turing.patch`** (2026-12-17). Root cause was the DRAW_COUNT preprocess builders emitting `NVK_MME_DRAW_INDIRECT[_INDEXED]` with the Turing macro ABI (address/count/stride; MME DMA-reads the structs) - pre-Turing MME has no DMA read and expects `(count, pad, inline structs)`, so it consumed the address words as a huge count and trapped (`TOO_FEW_PARAMS`, no draws). The earlier attribution to BIND_CBUF_DESC / the execution-set bind was wrong: decoding the preprocess stream showed the VS/FS pipeline snippets were well-formed and the trap was the indirect macro itself. On pre-Turing the preprocess shader now expands the token into one `NVK_MME_DRAW[_INDEXED]` per draw (struct words copied from the draw buffer, advanced by the runtime stride), capped at 1024 draws per token; property gated from `MAXWELL_A`. `testing/zcull/vk_dgc_multi.c` passes on GM108 for count=3/1/0 plus an indexed count=2 case (the test's draws now set `firstInstance` to the draw slot, matching `gl_InstanceIndex` semantics).
  - `cooperativeMatrix` (`VK_KHR_cooperative_matrix`): **implemented for Maxwell (SM50/SM52) as `0040-nouveau-nvk-cooperative-matrix-maxwell.patch`**. Maxwell has no tensor cores, so NAK lowers cooperative matrix ops with a full-replication layout instead of HMMA: every invocation holds all 16 components of the advertised 4x4 float32 shape (array-of-vec4 storage), loads are redundant per invocation, muladd is a plain per-element FMA loop (no shuffles), converts/transposes are index permutations, reductions fold locally, and stores run only on global invocation zero. GCM is skipped for these shaders because it moves deref instructions and rewrites their sources to phis, which the resulting pointer-as-array deref chains do not survive. Extension and feature gated `MAXWELL_A..<PASCAL_A` with a single 4x4x4 F32 subgroup-scope property entry; Turing+ tensor path unchanged. `testing/zcull/vk_cmat.c` (hand-written SPIR-V, system glslang lacks cooperative-matrix GLSL) passes on GM108.
  - Conservative rasterization (`VK_EXT_conservative_rasterization`): **implemented for MAXWELL_A as `0038-nouveau-nvk-conservative-raster-gs-emulation.patch`**. The hardware MME priv-register path (`NV9097_SET_FALCON04` -> `0x418800`) traps GM107's FECS (`gr: FECS MTHD subc 1 class 80011944 mthd 1944 data 00000000`, `gr: FECS ucode error 2`, GPU wedged), and Gallium only programs conservative state at `class_3d >= GM200_3D_CLASS`; so NVK now advertises the extension from `MAXWELL_A`, emits no conservative MME packets below `MAXWELL_B`, and instead reuses the pre-Maxwell-B VS-layer GS-injection path to offset each triangle's edges in pixel space. OVERESTIMATE expands every edge by `0.7071 + extra` pixels (pixel half-diagonal, so every overlapping pixel square is covered), UNDERESTIMATE shrinks by `0.7071` pixels. The GS reads viewport 0's transform from new `nvk_root_descriptor_table.draw.viewport_scale/offset` fields written at viewport flush and lowered from `nir_load_viewport_scale/offset`; viewport 0 is assumed. Properties on MAXWELL_A: `primitiveOverestimationSize = sqrt(2)/2`, `primitiveUnderestimation = true`, no point/line conservative rasterization, no degenerate primitive rasterization, no post-depth coverage. `testing/zcull/vk_cons_raster.c` passes on GM108 (normal 5356 px, overestimate 5778 px, underestimate 5050 px, zero faults). MAXWELL_B+ hardware path unchanged.
  - Post-depth coverage (`VK_EXT_post_depth_coverage`): hardware-probed on GM108 (2026-12-17) and **not available on Maxwell A**. MAXWELL_B+ enables post-Z sample-mask feedback into the PS CovMask register via `NVB197_SET_POST_Z_PS_IMASK` (method `0x0f1c`); that method does not exist in the NVB097 (GM107) header map, and temporarily programming it (`0x0f1c=1` through the NVB197 setter, extension ungated) left `gl_SampleMaskIn` at its pre-depth value in `testing/zcull/vk_postdepth.c` (center pixel `(127,0,0)`: depth-passing samples wrote the mask!=3 color, mask bits for depth-rejected samples still set) - the write is ignored on GM107 silicon. No software route exists either (the fragment shader cannot read the depth attachment's per-sample test results), so the extension stays gated to `MAXWELL_B+`; the test skips there and stands as the regression probe.
  - Mesh shaders via GS emulation (`VK_EXT_mesh_shader`): **implemented for Maxwell (SM50/SM52) as `0042-nouveau-nvk-mesh-via-gs-maxwell.patch`** (2026-12-17; design from the investigation commit `ebcd151`). The mesh stage is rewritten to a GS at pipeline creation (same hook as vs-layer emulation): one GS invocation per mesh workgroup (points draw) executes the mesh body serially over thread IDs, mesh outputs go to a VRAM scratch buffer (shared vars are illegal in GS), and a single-thread emit loop outputs primitives; dispatch dims reach the GS via `draw.mesh.group_count` root fields (new `NVK_MME_SET_MESH_DIMS` macro) and the scratch address via a new `mesh_scratch_addr` root field + `load_mesh_scratch_address` sysval. Also fixes a NULL-IA deref in `vk_create_graphics_pipeline` that segfaulted mesh pipeline creation on Maxwell, injects a dummy VS (VS-less GS DATA_ERRORs at the vertex-array trigger on GM107), and negates emitted Y (GS rasterization flips Y on this generation, verified with a plain GS pipeline). Phase 1 scope: mesh-only pipelines (`taskShader` stays Turing-only), no subgroup ops (left untransformed, fail cleanly); user shared vars added later as scratch staging (see phase 3), no indirect mesh draws. `testing/zcull/vk_mesh_gs.c` passes on GM108 (hand-written mesh SPIR-V in `mesh.spvasm`; system glslang segfaults on mesh shaders). **Phase 2 (`0043-nouveau-nvk-mesh-indirect-pre-turing.patch`, 2026-12-17): indirect mesh draws** - `CmdDrawMeshTasksIndirect2EXT` and `CmdDrawMeshTasksIndirectCount2EXT` expand at record time via a cached compute prepass (per-draw param structs in scratch, dims fetched from the indirect buffer by the SET_MESH_DIMS macro via push-indirect, count variant gated by 32-byte render-enable flag slots like draw-indirect-count), and the DGC `DRAW_MESH_TASKS`/`DRAW_MESH_TASKS_COUNT` preprocess builders emit dims+DRAW sequences (count variant looped to the same 1024 cap as DRAW_COUNT). `vk_mesh_gs.c` covers direct, indirect2 (fixed=2) and indirectCount (0 and 1) cases on GM108. **Phase 3 (`0044-nouveau-nvk-mesh-task-shader-pre-turing.patch`, 2026-12-17): task shaders** - the task stage is rewritten to a COMPUTE stage in its own partition at the end of the stage list (never linked with the geometry stages; the earlier failure was linking it into the geometry partition and binding it as cs.shader at graphics-bind time, both of which corrupt GS output on GM108). Payload variables become per-task-workgroup scratch slots (offset 4096, 48K region); `launch_mesh_workgroups` becomes a lane-0 dims store plus an atomic launched-total in the scratch header; mesh payload accesses read the launching workgroup's slot (per-launch draws below; grids over the per-launch cap keep the uniform-launch single-draw assumption), with mesh outputs staged after the payload region. The generic graphics bind appends the COMPUTE stage only for emulated pipelines and NVK stashes it (`gfx.mesh_task_shader`) instead of binding it; `CmdDrawMeshTasksEXT` dispatches it via `nvk_cmd_dispatch_with_root` with a root table mirrored from the graphics descriptor state, syncs, then draws points with dims/params fetched from scratch. `taskShader` is now advertised on MAXWELL_A+. `vk_mesh_gs.c` adds task 1x1x1 and 2x1x1 cases (payload-aware mesh shader in `mesh2.spvasm` only raises the triangle when payload==42 reaches it) plus a task-ssbo case (payload read from a storage buffer through a TASK-stage descriptor set; the dispatch resolves descriptor cbufs against the mirrored graphics descriptor state via `nvk_cmd_dispatch_with_root_and_desc`, the compile-info stage stays TASK so app bindings match, and INDIRECT_BINDABLE is cleared for the emulated shader so it gets bound DESC_SET cbufs) - all eight cases pass on GM108, cmat/draw-indirect-count/cons-raster/dgc regressions green. **Multi-launch task shaders (0044 amendment, 2026-12-17):** task workgroups may emit different dims and payloads. The recording dispatches the task shader once, then records one GS draw per launch (up to 127 launches: dims slots at scratch+16 and param structs at scratch+2048 meet after 127 entries) with the MME setting `draw.draw_index` to the launch ordinal - a new `mesh_draw_slot` sysval resolves to that root field in the GS and selects the payload slot, while dims come from the root table via the existing `NVK_MME_SET_MESH_DIMS` fetch. Dims/param stores moved next to the launching lane-0 atomic, a memory barrier plus shader/texture cache invalidates follow the task dispatch, and the constant cache is flushed between per-launch draws so the GS reads the current `draw_index` (root-table fields updated by the MME between draws are otherwise served stale from the constant cache on GM108). `vk_mesh_gs.c` adds a `task multi 2x1x1` case (distinct payloads 77/99 per task workgroup, mesh triangle shifted for payload 99; covered pixels prove both launches emitted with their own slot) - deterministic across repeated runs on GM108. **Mesh user shared variables (0044 amendment, 2026-12-17):** GS cannot use shared memory on this generation, so each mesh shared variable now gets a staging slot after the mesh output slots in scratch; loads/stores are redirected to global accesses (partial vector stores read-modify-write), deref atomics become global atomics, and the variables are removed after rewriting. The serial per-thread loop makes this sequential thread execution, so cross-thread communication works when producers precede consumers in thread order (the usual thread-0-produces-then-barrier pattern); cast derefs still bail (subgroup ops were added in later amendments). `vk_mesh_gs.c` adds a `mesh shared 1x1x1` case (scalar, array element, vector component and atomicAdd counter produced by thread 0). **Lane-0 subgroup reads (0044 amendment, 2026-12-17):** `read_first_invocation` and `read_invocation` with constant lane 0 capture lane 0's value into a per-site scratch slot on the lane-0 serial iteration and read it back on every lane (non-bool sources only); other subgroup/shuffle/ballot/reduce/scan/quad ops still bail (the bail list was also widened to reduce/scan/elect/first/last-invocation, which previously slipped through by name). `vk_mesh_gs.c` adds a `mesh subgroup-lane0` case. **Elect/first-invocation (0044 amendment, 2026-12-17):** `elect` and `first_invocation` claim a per-site scratch flag (zeroed in the GS prologue) on the first serial iteration reaching the site, returning true / that lane id respectively; cast derefs in scratch address walks now adjust only the walking type. `vk_mesh_gs.c` adds a `mesh elect` case. **Cross-lane subgroup ops via two-pass capture (0044 amendment, 2026-12-17):** shuffle family, read_invocation (any lane), quad broadcast/swap/vote, ballot (incl. vec4 form), vote_any/all and scalar 32-bit reduce/scan run the serial loop twice - pass 0 captures per-lane source values into scratch arrays at each site with output stores suppressed, pass 1 computes from the arrays. Restricted to top-level capture sites (not in conditional/loop CF) with no user shared vars or deref atomics; other subgroup forms (masked swizzles, intel shuffles, cluster reduces) still bail. `vk_mesh_gs.c` adds a `mesh xlanes` case (shuffle_down + read_invocation(2) + ballot + reduce in one shader). **Capture in CF, vector/64-bit and cluster reduces (0044 amendment, 2026-12-17):** capture sites may sit inside conditional branches when no branch or loop-exit condition is tainted by a subgroup result (SSA taint through uses and local vars; sites inside loops still bail), and ballot/reduce/scan folds are unrolled over the capture arrays supporting vector and 64-bit operands plus cluster sizes. `vk_mesh_gs.c` adds a `mesh cf` case (shuffle_down inside if(tid<3), vec4 reduce, cluster-size-2 reduce) - sixteen cases pass on GM108. **Multiview mesh (0044 amendment, 2026-12-17):** `multiviewMeshShader` advertised on MAXWELL_A+. Mesh-only pipelines replicate per view through the existing NVK_MME_DRAW view loop, with a pre-Turing constant-cache flush added in nvk_mme_emit_view_index so stages read the current draw.view_index instead of the previous view's. Task pipelines loop views at record time: task dispatch per view into a fresh scratch allocation (payload derived from gl_ViewIndex), MME view replication suppressed and restored around the draws, RT layer selected per view, graphics root re-flushed per view. **Indirect task draws (0044 amendment, 2026-12-17):** CmdDrawMeshTasksIndirect/IndirectCount with a task shader now dispatch the task per draw - grid dims are DMA-copied from the indirect command into the root group_count and QMD dispatch-size fields (Fermi LAUNCH_GRID_INDIRECT and PCAS paths in the new nvk_cmd_dispatch_indirect_with_root_and_desc), into a fresh scratch allocation per draw, gated by the count flag (no render-enable override on this path), then the GS draw emits from slot 0 with the atomic total (uniform-launch fallback; per-launch params cannot be enumerated host-side for indirect draws). Multiview indirect task draws keep single-dispatch behavior. `vk_mesh_gs.c` adds task indirect2 and task indirectCount cases. **Rotate and loop capture sites (0044 amendment, 2026-12-17):** subgroup rotate (cluster-aware) joins the capture ops, and capture sites inside loops are allowed when the captured value is loop-invariant (defined outside the loop, not subgroup-tainted; loop-variant sites still bail). `vk_mesh_gs.c` adds mesh rotate and mesh loop cases. **Shared vars with capture + chained-capture soundness (0044 amendment, 2026-12-17):** shared stores and integer atomics are suppressed in the capture pass so user shared vars can combine with subgroup capture ops, gated by a second taint seeded from shared loads/atomics (conditions or capture sources depending on pass-sensitive shared values bail; float atomics bail). Capture sources derived from other subgroup results (chained captures) now bail for all sites - the capture pass reads subgroup results as identities, so chained sites previously captured wrong values silently (verified: pipeline creation now fails cleanly). `vk_mesh_gs.c` adds a mesh sharedcap case. **Loop-variant capture (0044 amendment, 2026-12-17):** capture sites with loop-variant sources use iteration-indexed capture arrays - a per-site iteration counter (reset when the serial tid changes) indexes slots of trip width capped by the remaining staging budget (max 64); exceeding the cap sets a scratch overflow flag (zeroed in the pass prologue) that suppresses the emit phase instead of corrupting memory. Constant-trip loops are unrolled by spirv_to_nir before this stage, so remaining loop cases are dynamic loops. `vk_mesh_gs.c` adds a mesh loopvar case (dynamic-bound loop over a loop-carried accumulator fed to shuffle_down). **Cross-thread shared ordering (0044 amendment, 2026-12-17):** with top-level barriers, shared stores are captured per barrier phase in pass 0 (value + last-writer per phase/var); pass 1 loads read the previous phase's captured value unless the lane wrote the variable itself earlier in the phase (own-write flags reset per thread and at barriers), fixing producer-after-consumer patterns in serial order. Atomics, partial stores, and barriers in CF keep live-slot semantics. `vk_mesh_gs.c` adds a mesh sharedorder case (lane 3 produces phase 0, lane 1 overwrites phase 1). **Partial shared stores under capture (0044 amendment, 2026-12-17):** component stores merge against the previous phase image in both passes (capture slots initialized by chunk copy on a lane's first write in a phase; a second capture pass runs so init copies see populated slots), and vector vars track per-component own-write masks for correct pass-1 load merging. RMW accesses at component offsets must not claim 16-byte alignment (misaligned trap on GM108). `vk_mesh_gs.c` adds a mesh sharedpartial case (vec3 full+component writes merged across phases). **Shared atomics under capture (0044 amendment, 2026-12-17):** shared atomics no longer disable shared capture; they execute on the per-lane capture slot (initialized from the previous phase image, or the live slot at phase 0, on first access in a phase) in both passes, with the compute pass mirroring the slot back to the live variable and recording the writer - repeated capture passes re-initialize the slot so each atomic applies exactly once per phase. `vk_mesh_gs.c` adds a mesh sharedatomic case (atomicAdd in phases 0 and 1, counter read in phase 2) - twenty-five cases pass on GM108. **Task subgroup ops, bool capture and partial mesh output/payload stores (0044 amendment, 2026-12-22):** task shaders keep subgroup operations native in the compute dispatch instead of bailing at transform time (the compute stage already runs on a real workgroup, so reduce/scan/ballot/shuffle execute on hardware); mesh-side scalar bool sources for `read_first_invocation` and the shuffle/read_invocation/quad/rotate family round-trip through 32-bit capture slots (b2i32 store, `!= 0` read) instead of bailing; and partial mesh output and task payload component stores read-modify-write the scratch slot so unwritten components survive (component-offset RMW uses `align_mul = 4`; bool and sub-byte stores still bail). `vk_mesh_gs.c` adds mesh bool subgroup, task subgroup (Reduce sum gates the payload), mesh out partial and task payload partial cases - twenty-nine cases pass on GM108, with NIR inspection showing the partial-store paths and the scalar bool capture are the ones exercised. New `testing/zcull/vk_meshview.c` covers mesh-only and task+mesh multiview (per-layer ViewIndex colors/payloads) on GM108. **Scratch budget, dynamic var tables, task payload atomics and alignment (0044 amendment, 2026-12-22):** mesh scratch is now a dedicated 128K sized command-pool allocation (`nvk_cmd_buffer_alloc_mem_size`/`nvk_cmd_pool_alloc_mem_size` with exact-size freelist search) laid out as 4K header/dims/params, 48K task payload slots and a 60K staging budget covering `maxMeshOutputMemorySize` (32K) plus `maxMeshSharedMemorySize` (28K), replacing the old 12K/32K staging checks that contradicted the advertised limits; task payload/shared caps stay at the advertised 32K. Mesh-side output/pair/shared-variable tables and task-side payload variables are allocated from NIR counts instead of fixed 64/128 caps, task payload `deref_atomic`/`deref_atomic_swap` redirect to scratch global atomics, and all mesh/task scratch accesses use `align_mul = 4` so array/component offsets no longer raise `MISALIGNED_ADDR` on GM108 (the 16-byte claim trapped on shared array element access). `vk_mesh_gs.c` adds a 16 KiB mesh shared-array staging-budget case and a task payload atomicAdd case - thirty-one mesh cases pass on GM108 with a clean kernel journal, and meshview/cmat/draw-indirect-count/cons-raster/dgc-multi regressions stay green.
 **Mesh payload atomics, 511-launch cap and gl_PointSize structs (0044 amendment, 2026-12-22):** mesh-side `deref_atomic`/`deref_atomic_swap` on task payload variables redirect to the owning launch's scratch slot (combinations with subgroup capture bail in the pre-scan, since capture-pass placeholder results could diverge in conditions); the scratch header grows to 16K (dims slots at +16, param structs at +8192, payload region at +16384) raising the per-launch draw cap from 127 to 511 within the same 128K allocation; and per-vertex output structs may carry a `gl_PointSize` float field, emitted to its own GS output at the field offset (stores already land there via the deref walk; other extra struct fields still bail). Hand-written SPIR-V adds mesh payload atomic (lane-0 atomicAdd gates the triangle), 128-launch heterogeneous payload (only launch 127 raises), and gl_PointSize struct cases - thirty-four mesh cases pass on GM108 with a clean kernel journal, regressions green. Raw `load_task_payload`/`store_task_payload` intrinsics remain a defensive bail: SPIR-V payload accesses arrive as derefs in the precomp NIR the transform sees, so they are not triggerable from SPIR-V.
 **Chained capture, 1023-launch cap, per-primitive structs and negative tests (0044 amendment, 2026-12-22):** capture sources derived from other subgroup results no longer bail: a taint-style fixpoint assigns each capture site a depth, the pass loop runs `max_level + 1` passes, and a site captures in passes `<= depth` while computing from its capture array afterwards, so chained sites re-capture once producers compute correctly. The scratch header grows to 32K (dims at +16, params at +16384, payload region 32K at +32768; staging offset unchanged at 65536), raising the per-launch cap to 1023. Per-primitive struct outputs with a single vector field emit through the field type, and per-primitive values are now rewritten before every emitted vertex (a single store before the emit loop only reaches the first vertex's GS output snapshot on SM50 - verified: flat color rendered 226 instead of 168 before the fix). Hand-written SPIR-V adds chained capture (shuffle feeding shuffle), 1023-launch heterogeneous payload, per-primitive struct color, a loop-variant overflow case (100+ iteration loop suppresses emit, black frame), and a float-shared-atomic-plus-capture negative case (pipeline creation fails, `-13`, instead of rendering) - thirty-eight mesh cases plus the negative check pass on GM108, regressions green. Multiview indirect task draws were already implemented with per-view dispatch and covered by `vk_meshview` (`task+mesh indirect` case); the earlier single-dispatch note was stale.
 **User struct outputs, 64-bit payload atomics, chained+shared and the depth-2 cap (0044 amendment, 2026-12-22):** per-vertex struct outputs with a single vector field at non-`gl_Position` locations emit through the field type at the variable's own location; uint64 task payload atomics redirect to scratch like 32-bit ones; chained capture combined with user shared vars is supported (restriction lifted, combined case green), but chains deeper than depth 2 were capped at the time based on a misdiagnosed test (see the correction below). Hand-written SPIR-V adds user-struct color, payload atomic64, chained+shared cases and the chained6 negative check - forty-one mesh cases plus four negative checks pass on GM108, regressions green.
 **Sub-32-bit capture sources bail; read_first chaining works (0044 amendment, 2026-12-22):** an int8 shuffle-capture probe trapped `MISALIGNED_ADDR` on GM108 (byte-stride capture slots claiming 4-byte alignment), so capture sources with bit size in (1, 32) now bail in the pre-scan (bool and 32/64-bit sources unaffected; reduces/scans already required 32/64-bit) - the int8 shader is a negative test (creation fails `-13`, no trap). Capture chained *through* `read_first_invocation` works via pass-through depth propagation (new positive case). A scratch-backed pass counter experiment for the supposed depth>=3 miscompute was tried and reverted (see the correction below). Forty-one mesh cases plus four negative checks pass on GM108 with a clean journal, regressions green.
 A loop-carried chained capture probe (shuffle result feeding the accumulator that feeds the shuffle) is now supported via fixpoint passes (0048, below); it was a bail negative check before that. Two further depth>=3 experiments were tried and reverted: a scratch-backed pass counter and a runtime-loaded pass-loop trip count; both left the (misdiagnosed) chain test failing and broke shared-capture cases.
 **Slot clamping for oversized grids; sub-32-bit capture supported (0044 amendment, 2026-12-22):** task-side payload slot addressing now clamps the workgroup index to the slots that fit the payload region (mirroring the mesh side), and launches at or beyond the 1023-entry header capacity contribute only to the atomic total instead of storing dims/param slots that would corrupt the param/payload regions - uniform grids above 1023 workgroups (new 2048-launch case) now render correctly instead of corrupting scratch, while heterogeneous launches above the cap remain on the documented slot-0 fallback. Sub-32-bit capture sources (int8/int16) use 4-byte-padded capture slots instead of bailing: the int8 chained-capture probe that previously trapped `MISALIGNED_ADDR` now passes as a positive case (superseding the bail paragraph above). Forty-four mesh cases plus two negative checks pass on GM108 with a clean journal, regressions green.
 **Depth>=3 correction (0044 amendment, 2026-12-22):** the supposed SM50 pass-loop miscompute at depth >= 3 was a test bug: the 4-thread chain shader saturates `shuffle_down` values at lane 3 (`tidf` max 3.0), so `s4(0)=3.0` and `s6(0)=3.0` are *correct* - the gate compared against 6.0, which cannot occur. SASS inspection via rebuilt `nak-replay` (the earlier segfault was a stale binary predating the 0044 intrinsic additions) confirmed the chain stores/loads are correct. Rewriting the 6-deep test with 32 threads (values 0-31, no saturation) passes unmodified; the depth cap is raised to a sanity bound (`max_level > 8` for acyclic chains; loop-carried chains clamp at 64 and run fixpoint passes since 0048) and chained6 is a positive case again. Forty-five mesh cases plus two negative checks pass on GM108 with a clean journal, regressions green.
 **GS slot scan for oversized/indirect heterogeneous launches (0044 amendment, 2026-12-22):** launches above the 1023 per-launch cap and indirect task draws now use a GS-side slot scan instead of the slot-0 fallback: the recording writes a mode word at the top staging slot (`NVK_MESH_SCAN_MODE_OFF`) and a `0xffffffff` draw_index sentinel in the task dispatch root; the task shader stores dims for up to 2047 launches and skips param structs in scan mode (the param region overlaps dims entries 1023+); the GS prologue scans cumulative dims counts to find the launch owning `gl_PrimitiveIDIn` (falling back to slot 0 when the scan cannot contain it, e.g. >2047 launches), and workgroup decomposition/payload slot selection use the scanned launch. New cases: 2047 heterogeneous direct launches (only launch 2046 raises) and indirect heterogeneous payloads (draw 1's launch 1 raises) - forty-seven mesh cases plus two negative checks pass on GM108 with a clean journal, regressions green. Remaining launch limitation: >2047 launches fall back to slot-0/uniform behavior.
 **Sub-box batching for unbounded direct launches (0044 amendment, 2026-12-22):** direct grids above 2047 launches are re-dispatched in sub-box batches (each box at most 2047 launches, `cs.base_group` at the box origin; NAK adds the base to user `gl_WorkGroupID` loads while transform-emitted workgroup loads are raw CTAIDs, already batch-local for sub-box dispatches), each batch drawing via the slot scan - heterogeneous direct launches are now unbounded. Indirect draws remain scan-capped at 2047 launches per draw (grid is GPU-side). New cases: 2048 launches raising only on launch 2047 (batch boundary) and 4096 launches raising only on 4095 (three batches). Fifty-one mesh cases plus two negative checks pass on GM108 with a clean journal, regressions green.
 **Indirect dims overflow region (0044 amendment, 2026-12-22):** scan-mode dims slots overflow into a reserved 2049-entry region at the top of the staging budget (below the mode word), extending indirect scans to 4095 launches per draw without shifting any existing allocation (reserved via the scan gate + a scaffolding bail). Indirect heterogeneous correctness remains bounded by payload slots (32768/stride; collisions above that are documented) - a 2048-launch indirect draw raising only on launch 2047 passes. Fifty-one mesh cases plus two negative checks pass on GM108 with a clean journal, regressions green.
 **FP64 atomics on Maxwell (0045-nouveau-nak-fp64-atomics-maxwell.patch, 2026-12-24):** `shaderBufferFloat64Atomics`/`AtomicAdd` and `shaderSharedFloat64Atomics`/`AtomicAdd` are advertised on `MAXWELL_A+` (previously Turing+). SM50/SM60 have no hardware FP64 atomic form (the encoder panicked with "Unsupported data type"); a pre-70 variant of the NAK `atomic_supported` filter now routes global/SSBO FP64 fadd/fmin/fmax through the existing `nir_lower_atomics` CAS machinery (mirroring the shared-64-bit path). Verified with `testing/zcull/vk_f64atom.c`: 64 threads atomicAdd 1.5 on an SSBO double (96.0) and 0.25 on a shared double (16.0), exact. Also noted en route: the earlier `nak-replay` segfaults on GS dumps were a stale binary (predating 0044's intrinsic additions), not a serialization bug - rebuilding fixes ASM dumping for GS shaders.
 **Sub-32-bit reduce/scan capture (0044 amendment, 2026-12-22):** the 4-byte capture-slot padding now also covers reduce/scan sites (8/16-bit sources admitted by the pre-scan; bool already used 32-bit slots), completing sub-32-bit capture support across shuffle and reduce families. New int8 reduce case (sum of tid+1 = 10) passes on GM108. Forty-eight mesh cases plus two negative checks pass, regressions green.
 **Compute derivative mode fix (0046-nouveau-nak-compute-deriv-mode.patch, 2026-12-24):** `TexDerivMode::Auto` yields `DEFAULT_PARTIAL` (zero) for derivatives in non-fragment stages on Volta-and-earlier, so compute-shader derivatives returned 0 on Maxwell. Selecting `NonDivergent` for compute stages (mirroring the Blackwell+ selection) makes derivative *values* correct (verified: a derivative_group_quads compute test computes dFdx+dFdy correctly in-register). Advertising `VK_KHR_compute_shader_derivatives` on `MAXWELL_A` (0047-nouveau-nvk-compute-derivatives-maxwell.patch, 2026-12-24): gates for `KHR_compute_shader_derivatives`, `NV_compute_shader_derivatives` and the quad/linear features lowered from `TURING_A` to `MAXWELL_A`; `testing/zcull/vk_cderiv.c` (hand-written `cderiv.spvasm`) verifies dFdx+dFdy==9.0 for all 64 lanes on GM108. Note: an apparent NAK shuffle+indexed-store index-loss bug during this work turned out to be the hand-written test SPIR-V missing `OpDecorate %arr64 ArrayStride 4` - without it `nir_deref_instr_array_stride()` returns 0 and explicit-IO computes offset = index*0, collapsing every store to element 0. Not a driver bug; always add ArrayStride to hand-written SSBO array SPIR-V.

 **Mesh edge cases (0048-nouveau-nvk-mesh-edge-cases.patch, 2026-12-24):** loop-carried chained capture is supported (depth levels clamp at 64; loop-variant sites always capture and always compute from the capture array - 66 passes cover the 64-iteration trip cap; `meshloopchain` is a positive case, with its in-shader accumulator expectation corrected to `expd + v`). Payload-slot capacity is now enforced in the recording: per-launch draws and scan batches cap at `32768/stride` launches (batch index encoded in the draw_slot sentinel selects per-batch draw-total slots in the param region for reused direct scratch; slot indices wrap modulo the slot count), and indirect draws re-dispatch per payload wave (mode word 2 with wave base in its upper bits - the indirect DMA patch clobbers `draw.draw_index`, so the wave base cannot live there; task shader returns early outside its wave). Draw params in scan mode are gated on the mode word instead of the sentinel for the same reason. Scratch is fully zeroed per batch/wave. New cases: `task bigpayload 129 launches 128only` (direct, batch boundary) and `task bigpayload indirect 200` (256B payload, 128 slots, waves). Known remaining limitation: concurrent GS point invocations in scan mode race on the shared staging slots (only the last-finishing invocation's primitives are reliable; all pre-existing scan tests raise on the last launch) - serializing invocations via a primid loop or a scratch spin lock wedged the GPU in testing (watchdog timeouts) and is future work.

  - Mesh shaders via GS emulation on Kepler and Fermi (`VK_EXT_mesh_shader`): **TODO - not enabled; gate stays `MAXWELL_A..<TURING_A` for now.** The phase-1/2/3 transform is class-agnostic (no Maxwell-only instructions or layout), so extending it only needs the lower-bound gates lowered in `nvk_cmd_meta.c` (`emulate_mesh_with_gs`) and `nvk_physical_device.c` (`.EXT_mesh_shader`, `.meshShader`, `.taskShader`, `.multiviewMeshShader`) from `MAXWELL_A` to `KEPLER_A` (Kepler) or `FERMI_A` (Fermi), after hardware validation. Kepler: NAK has SM30 geometry-stage lowering (`sm32.rs` `OpOut`/`OpRegOut`, `nak_nir_lower_gs_intrinsics`, `nak_nir_lower_vtg_io`) and pre-Turing root/CB0 plumbing is already used; shared atomics are lowered to locked ld/st pre-SM50, while the mesh transform maps user shared vars to global scratch. Fermi: NAK has SM20 GS and global atomics (`sm20.rs` `OpOut`/`OpAtom`), but Fermi is the hand-written bring-up tier with known dEQP gaps and its GS output path is untested; 64-bit shared atomics are advertised only on `KEPLER_B+` (`shaderSharedInt64Atomics`), so a 64-bit mesh shared atomic must bail cleanly below `KEPLER_B` instead of reaching NAK's unsupported 64-bit atomic path. `shaderOutputLayer`/`shaderOutputViewportIndex` are also gated from `MAXWELL_A` and need review for mesh layer/viewport outputs on these classes. Only Maxwell 1 hardware has been exercised (41 mesh cases on GM108); Kepler needs a hardware smoke test first, Fermi after that.
    * NVK mesh path is Turing-only (ISBE/SPH in NAK, `nak_nir_lower_mesh_intrinsics`); Maxwell has no mesh hardware path at all. GS on Maxwell A works in NVK (proven by the 0038 conservative-raster GS injection), so emulation targets GS.
    *Chosen execution model*: one GS invocation per mesh workgroup (points draw, vertexCount = workgroups), executing the mesh body serially in a loop over thread IDs with `local_invocation_id` replaced by the loop variable, mesh outputs redirected to shared arrays, then a single-thread emit loop (indices -> GS outputs -> emit_vertex/end_primitive). Per-thread GS invocations with `barrier()` were rejected: NVIDIA GS group sizing is not guaranteed to align with mesh workgroups, so cross-group shared visibility cannot be relied on. Serial loop needs no barrier and is correct for barrier-separated mesh phases; subgroup ops (shuffle/ballot/read_invocation) in the mesh body are a phase-1 restriction (reject at transform time).
    *Dispatch dims*: GS needs workgroup-id decomposition; pass dims through internal root-descriptor-table fields (precedent: 0038 viewport transform in `nvk_root_descriptor_table.draw`, written at flush time, read by the injected GS via cb0). Sizes must be preserved (root table is 2048B; draw struct currently 56B).
    *Pipeline plumbing*: transform must run at the top of `vk_create_graphics_pipeline` like `vk_graphics_pipeline_emulate_vs_layer` (vk_pipeline.c), replacing the MESH stage with a GEOMETRY stage before any mesh-specific code runs - creating a mesh pipeline on Maxwell currently **segfaults inside `vk_create_graphics_pipeline`** (verified 2026-12-17 with a hand-written mesh SPIR-V, pipeline creation only, no draw; feeding the same SPIR-V as a vertex stage fails cleanly instead). Draw recording (`nvk_CmdDrawMeshTasksEXT`) must emit a points draw with vertexCount = workgroups (mesh-only pipelines; task shaders are a later phase - advertise `taskShader=false`, `meshShader=true` on MAXWELL_A once the transform lands).
    *NIR transform steps*: (1) clone mesh NIR, change stage to GEOMETRY with gs input points / output topology from mesh info; (2) redirect per-vertex/per-primitive output stores (incl. `VARYING_SLOT_PRIMITIVE_INDICES`) to shared arrays; (3) wrap body in tid loop with synthetic local ids (workgroup ids from root-table dims + gl_VertexIndex/gl_InstanceIndex); (4) drop `set_vertex_and_primitive_count` into local count vars (cap by max_vertices_out/max_primitives_out); (5) after loop, emit loop: for each primitive, load indices, load vertex outputs from shared, store to GS outputs, emit_vertex, end_primitive. Per-primitive outputs go through GS per-vertex outputs (same value per vertex).
    *Test input*: system glslang/glslc **segfault on mesh shaders**, so `testing/zcull/mesh.spvasm` is a hand-written, spirv-val-clean mesh shader (4 threads, 1 triangle, position+color outputs) to be used with a host test once the transform exists; `meshfs.frag` is its fragment counterpart. Phase 1 scope: mesh-only pipelines, no task shader, no subgroup ops, no multiview/FSR mesh features.

- [ ] **Big-Shader Efficiency From Captured Game Corpus (2026-12-17)**
  - Capture: one gameplay session with `NAK_STATS_FILE` + fresh `MESA_SHADER_CACHE_DIR` + `/tmp/nvk-dump-nir` (0027 dump side) produced 332 NIR dumps and 281 shader stat lines, preserved at `~/nvk-cod2-capture/` (`*.nirb`, `nvk-stats.log`, `replay-{with-fix,no-fix,fix3,clean}.txt` from `nak-replay`). Replay totals (static cycles, all shaders): pre-fix 623,593; with 0033 584,286. In-game stats match replay exactly for the biggest shaders. Note `0033` changed ~6% of total cycles but produced no measurable in-game FPS change, so static cycles are not the binding constraint for the measured scenes.
  - Monster-class fragment shader anatomy (1045 instrs, 6128 cycles, 48 GPRs, 40 warps/SM, 121 blocks): 331 MOVs (207 register-register, 60 cbuf loads, 55 zero, 9 immediate), 94 NOPs, 92 branches. The dominant waste is tex/tld vector unpack copies: texture destinations are allocated a register group (e.g. `r12..15`) and then copied component-wise into individually allocated consumer registers (`r10 = mov r14` etc.) right after every `tex`/`tld4`. Eliminating those ~200 copies would cut ~20% of issue slots on big fragment shaders. This is an RA coalescing problem (`assign_regs` group allocation vs scalar component consumers) that post-RA `opt_mov_prop` (0024) cannot fully undo. Primary target.
  - Secondary: 121 tiny blocks (avg ~9 instrs) with 92 `bra` + 94 `nop` (branch delay 13 dominates static cycles). If-conversion/predication of tiny blocks in NAK (or earlier) would remove both the branches and their delay slots; executed dynamic instruction count is what matters here, static counts overstate it.
  - No uniform registers are used anywhere in the monster (`ur`/uniform grep: 0); 60 cbuf `mov` loads execute warp-uniform work on the regular pipe. sm50 uniform-datapath support in NAK (if the encoding path exists) is uninvestigated.
  - Uniform datapath analysis (2026-12-17, revised same day): NAK sm50 has **no** uniform support (`UGPR => 0`, `UPred => 0`, `op_can_be_uniform = false` in `sm50.rs`, only `sm70_encode.rs` exists), and propagation analysis puts ~65% of the monster's initial IR on warp-uniform values. However, disassembling the blob's monster-class program from the Dec 11 GLCache bin (frame 13, `envydis -m gm107`) shows the blob uses **no uniform registers either** (cbuf loads are plain `mov $rN c2[...]`), so UR absence does not explain the gap. The actual structural difference: the blob program is essentially branchless (1 `bra`, 2 register-register MOVs, 1158 instructions, constants embedded as direct `c1[...]` operands 69 times), while NAK keeps DXVK's blocky control flow (121 blocks, 92 branches, 207 phi-edge MOVs). NVVM if-converts aggressively; `nir_opt_if` already runs in `nak_nir.c` but only converts simple cases. Dynamic divergence + phi copies + branch delays are the likely remaining gap. Phi-web biasing of vector allocation was tried and reverted (see below); enabling URs on sm50 would also not obviously help since the blob does not use them.
  - Occupancy: 48 GPRs cap the monster at 40 warps/SM (48 at 40 GPRs, 64 at 32). The prepass tight-limit scheduling does not reduce final RA GPRs for these shaders (48 either way), so a GPR-targeted fix needs RA/rematerialization work, not scheduling.
  - Method note: `nak-replay` must be rebuilt from the same tree state being measured; a stale binary silently reports the old pipeline (caught 2026-12-17 when replay totals contradicted in-game stats).
  - Uniform-branch flattening design (2026-12-17, scoped, not implemented): all 48 conditional branches in the monster's initial IR have warp-uniform conditions (propagation analysis; conditions derive from cbuf loads), branch bodies are tiny (median 4 instrs), and target blocks contain mostly copies plus a few tex ops. `nir_opt_if` already runs in `nak_nir.c` but only simplifies ifs - Mesa has no general if-conversion pass. Proposed restricted pass in `nak_nir.c`: run after `nir_divergence_analysis`; for each `nir_if` whose condition is non-divergent (`nir_src_is_divergent`), with single-block then/else (no nested CF), <=16 total instructions, no stores/atomics/discard/global loads (tex loads allowed - uniform condition means derivatives stay well-defined when speculated), and branch-local defs used only within the block or by merge phis: hoist both bodies into one block, rewrite merge phis to `select(cond, then, else)`, delete the if. Expected wins: removes branch + nop pairs and phi-edge copies, and gives prepass/postpass straight-line blocks to schedule (currently block-local scheduling across 145 tiny blocks). Needs careful validation (corpus replay + synthetic hashes + layer tests + WaW check). Estimated several hundred lines; do not rush.
  - Phi-bias experiment (2026-12-17, reverted): biasing vector destination allocation (`alloc_vector` + both trivial-allocation paths) toward phi-web registers mirroring `alloc_scalar` changed only 29/332 shaders (net -134 instrs, -475 cycles) and made 6 slightly worse. Diagnostics showed phi-web registers for tex components are usually scattered (e.g. [2,6,1,7]) or the candidate range is occupied under 48-GPR pressure, so the consecutive-range condition almost never holds. Real coalescing needs group-aware phi allocation in RA (allocate component phis of a vector together, reserve web registers before other live-ins) - a substantial RA change, not a bias tweak.
  - In-game A/B results (2026-12-17, user-measured): neither 0033 (prepass cycle fix, monster static cycles -14%) nor 0035 (uniform-branch flattening, monster static cycles -26%, instrs -15%) changed FPS (~28). Two independent static improvements with zero dynamic effect: executed work per frame is invariant to these transforms. Flattening executes both sides of uniform branches (dynamic instrs up, branches/copies down - net wash), and monster-class shaders are dominated by per-pixel branches that remain divergent either way. Conclusion: stop optimizing static cycles/instruction counts for this game; the binding constraint is dynamic (divergence on per-pixel branches, operand collector/bank behaviour, or texture pipe), none of which static metrics capture. NAK has no register-bank conflict modeling for any SM (grep: only constant-bank mentions); whether GM107 exhibits bank conflicts that NVVM schedules around is unverified (envydis sched words carry wr/rd/wt/ru fields that NAK's model may not fully exploit). A dynamic measurement capability (executed instructions or divergence counters) is the missing prerequisite for further game-targeted optimization.
  - Operand-reuse experiment (2026-12-17, reverted): NAK never sets sched-word reuse bits (`add_reuse` was dead code; blob SASS sets them pervasively). Implemented forward-lookahead flagging in `calc_delays` (flag operand slots the next block-local instruction re-reads). Results: zero executed change on synthetic big (4.7 FPS), tex (10.6), and mix (8.3) configs; static corpus totals identical (the cycle model does not credit reuse). At GM108 occupancy levels (40-64 warps/SM on these shaders) operand-collector latency is hidden by warp parallelism, so reuse hints do not matter measurably. Reverted to keep the shipped series minimal; the code change itself was correct-by-construction (hint-only) and could be revived if a latency-bound shader class is identified.
  - Frame-latency check (2026-12-17): user reports ~2x frame latency vs blob. Measured NVK WSI directly (`testing/zcull/present_lat.c`, XCB swapchain): MAILBOX acquire wait 0.16 ms (never blocks), FIFO acquire wait ≈ frame period (17.4 ms @60 Hz) i.e. depth ~2.0, IMMEDIATE like MAILBOX. Present path is sane; the latency ratio is explained by the FPS gap at similar pipeline depth (28 vs ~45 FPS × depth ~2-3), not a separate WSI defect. No WSI fix needed.
  - sm50 latency model experiment (2026-12-17, invalid, reverted): NAK sm50 `instr_latency` is flat (6,13) with an upstream "This is BS and we know it" comment. Reducing GPR latency 6→4→2 monotonically raised synthetic FPS (4.7→4.7→8.8) but changed the framebuffer hash at both steps - Maxwell ALU stalls are load-bearing for correctness (no HW scoreboard rescue for ALU->ALU hazards), so lower latencies miscompile. The 8.8 FPS at latency 2 was hazard corruption, not performance. Model left at (6,13).
