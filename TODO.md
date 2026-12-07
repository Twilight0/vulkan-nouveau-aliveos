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
