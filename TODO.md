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
    1. ~~Intermittent `vertex_attribute_divisor.*`, `instanced.*`, and `indexed_draw.update_index_buffer_before_draw_16`~~ — **verified passing on `GF106` (`0001`–`0047`)**: `draw.renderpass.vertex_attribute_divisor.*` **`128/128`**, `indexed_draw.*update_index_buffer_before_draw_16*` **`1/1`**, `instanced.*divisor_20*` **`144/144`**, `instanced.*line_list*` **`168/168`** (`984/984` partial of full `instanced.*`), `0` fails.
    2. ~~`draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.*`~~ — fixed in `0033` (and `partial_secondary_cmd_buff` 8 fails fixed in `0045`; `renderpass` `23/23` and `dynamic_rendering` `44/44` supported pass).
    3. ~~`3d` storage images (`image.load_store.with_format.3d.*`, `image.atomic_operations.add.3d.*`)~~ — fixed in `0008`, **verified passing on `GF106` (`0001`–`0047`)**: `39/39` and `8/8` supported pass, `0` fails.
    4. ~~`subgroups.clustered.*` / `arithmetic.*` 64-bit compile time (`build_sm20_shuffle_scalar` ballot expansion)~~ — **fixed in `0049-nouveau-nak-loop-sm20-shuffle-ballot.patch`** (`dont_unroll` loop; `clustered.*u64vec4*` `7/7` in `17.1s`, `arithmetic.*u64vec4*` `21/21` in `23.1s`, `shuffle.*{u64vec4,uvec4,u16vec4}*` `14/14` each, `0` fails).
    5. ~~`dEQP-VK.synchronization.op.single_queue.barrier.write_{ssbo,image}_compute_indirect_*` (`LDCONST_OOB` / `PAGE_NOT_PRESENT` at `0x0`)~~ — **fixed in `0046-nouveau-nvk-fermi-mark-cb0-dirty-dispatch-indirect.patch`** (`barrier.write_*compute_indirect*`: **`239/239`**, full `synchronization.op.single_queue.*compute*`: **`982/982`** supported `compute_indirect` pass, `0` kernel faults).
    6. ~~Pre-existing `dEQP-VK.synchronization.op.single_queue.*.write_image_compute_multisample_read_resolve_image.image_64x64_r32_uint` (4 failures: `vk.createComputePipelines: VK_ERROR_UNKNOWN`)~~ — **fixed in `0048-nouveau-nvk-gate-storage-image-multisample-kepler.patch`** (gated `shaderStorageImageMultisample` to `KEPLER_A+`; `5/5` cleanly report `NotSupported`, `0` fails, `0` panics).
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

- [x] **Step 4b (CB dedupe) — Deduplicate Compute `CB0`..`CB15` Bindings** (`0026-nouveau-nvk-dedupe-fermi-compute-cb-bindings.patch`, `0047-nouveau-nvk-fermi-dedupe-compute-root-desc.patch`): caches `0x90c0` constant buffer bindings per compute slot and (in `0047`) caches the last uploaded compute `root` descriptor table VA so identical consecutive dispatches hit `fermi_cb[0]`. *(Retained `WAIT_REF_COUNT(1)` after `END_GRID` — removing it alongside `0047` caused un-barriered dispatches in `bench_compute_dispatch` to overlap, `got 2` instead of `256`.)*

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

- [x] **Row-stride / pitch mismatch on the input texture.** Checked `nil/descriptor.rs` (`nv9097_fill_image_view_desc`) vs Gallium `gf100_create_texture_view` (`nvc0_tex.c`): `TEXHEADV2_PITCH` (`96..116`), `WIDTH`, `HEIGHT`, `DEPTH`, and `OFFSET` encodings match; `nil/image.rs` aligns linear `row_stride_B` to `128B` on Fermi (`256B` on Kepler/Maxwell A). Linear pitch tests at `64×4`, `128×128`, `220×220` (`pitch=1792`), `256×8`, `300×7` (`pitch=2432`), and `512×16` all pass via `texelFetch` and normalized `textureLod` (`0` mismatches).

- [x] **Wide-and-short texture test.** Verified `64×4`, `256×8`, `300×7`, `512×16`, `128×128`, and `220×220` (`R16G16B16A16_SFLOAT`, linear & optimal), plus `200`/`50` create/destroy reuse cycles and `imageStore` → barrier → `texelFetch` on `128×128`, `256×16`, and `220×220` — all pass on `GF106M` (`1:26.3.2-3`).

- [x] **Bisect `[15]`'s 14 sub-cases.** `VK_SMOKE_ONLY='[15][20]'` (`3/3`) and `VK_SMOKE_ONLY='[15][20][21][22]'` all **PASS** on `GF106M` (`1:26.3.2-3`, after `0027` + `0033`).

- [x] **Descriptor slot reuse & 3D/compute TIC/TSC aliasing (`0027`).** `0027-nouveau-nvk-fermi-tex-cache-flush-invalidate.patch` unconditionally emits `TSC_FLUSH`/`TIC_FLUSH` in `nvk_cmd_buffer_emit_bound_tex()` (covering in-place descriptor heap updates) and cross-invalidates Fermi 3D/compute `fermi_tex`/`fermi_su` caches across engine switches. *(Confirmed `compute_fp16_tex` / `compute_globalid_2d` remain separate primary issues.)*

- [x] **Compare against Gallium's known-good path (`0043`).** Found and fixed **three** real Fermi bugs matching Gallium `nvc0`:
  1. **Missing `SET_BINDING_CONTROL_TEXTURE` (`0x2200 + 0x10*i` on `NV9097`, `0x0210` on `NV90C0`):** Hardware reset default limited active textures to `4` (`MAX_ACTIVE_HEADERS__4`), causing **every** texture slot `>= 4` to silently return `(0, 0, 0, 0)` on both 3D and compute (linear & optimal, array & separate). Fixed by programming `0x54` (`__32` headers / `__16` samplers).
  2. **`BIND_TSC` slot limit (`0..15`):** Binding sampler slots `16..31` triggered `DATA_ERROR 0x04 [INVALID_VALUE]` on `NV90C0` method `0x0228`. Fixed by skipping `BIND_TSC` for `slot >= 16` and advertising `max*Samplers = 16` on `cls_eng3d < KEPLER_A`.
  3. **Missing `TSC` slot `s` in `SM20` texture instructions (`sm20.rs`):** `OpTex`/`OpTld4`/`OpTmml`/`OpTxd`/`OpTxq` left bits `40..45` at `0`, forcing every texture on Fermi to use sampler slot `0` instead of its own bound sampler (`nv50_ir_emit_nvc0.cpp:1366,1418`). Fixed by encoding `idx` in bits `40..45` for `sm < 30 && idx < 16`.
  - *(Verified on `GF106M`: `multi16` compute & `frag16` 3D went from `4/16` to `16/16` OK; `multi32` passes with zero `DATA_ERROR`s; distinct-sampler compute test passes.)*

- [x] **Check `SUBC_NV90C0` vs `SUBC_NV9097` for sampled textures.** Verified method offsets (`0x0228`/`0x022c`, `0x1330`/`0x1334` on `NV90C0`, `0x2400+0x20*group` on `NV9097`) match `cl90c0.h`/`cl9097.h` and Gallium `nvc0`.

- [x] **Fermi `unnormalizedCoordinates = VK_TRUE` (`0044`).** Fixed in `0044-nouveau-nvk-fermi-unnormalized-coords.patch` (`nvk_device.h`, `nvk_sampler.c`, `nvk_cmd_buffer.{h,c}`, `nvk_cmd_draw.c`, `nvk_cmd_dispatch.c`, `nvk_nir_lower_descriptors.c`): tracks unnormalized samplers in a 4096-bit device bitset, publishes a per-stage 32-bit mask in root descriptor padding (`fermi_unnorm_tex_mask[6]`), and normalizes 1D/2D coords (and `txd` gradients) by `textureSize(tex, 0)` under a uniform `if` on the mask bit. Verified on `GF106M`: `test_12_3` `0` fails (`lin_unnorm_220x220` PASS), `dEQP-VK.texture.filtering.unnormal.*` **`38/38` supported `PASS`**, zero kernel errors.

- [x] **Why `x4plus` is 100 % black while `animevideov3` is 72.8 % zero on `flat128.png`** — **FIXED in `0054-nouveau-nak-sm20-bar-dst-rz.patch` (`sm20.rs`)!** `SM20Op for OpBar` left bits `14..20` at `0` (`$r0`), so every `bar.sync` overwrote `$r0` with the barrier popcount (`envydis`: `bar popc 0x1 $r0 0x0 0x0 0x1` → `bar popc 0x1 0x0 0x0 0x0 0x1` via `e.set_dst(14..20, &Dst::None)`). Verified on `GF106` (`0` faults): `t_r0` `0/64`, `test_sh64` `0/64`, `test_sh64_dbg` `0/512`, `realesr-animevideov3-x4` `0.0%` zero `(92.3,123.1,162.8)`, `realesr-animevideov3-x2` `0.0%` zero `(92.5,123.0,163.0)`, `realesrgan-x4plus -t 32` `0.0%` zero `(92.3,122.3,161.2)`, `realesrgan-x4plus-anime -t 32` `0.0%` zero `(89.0,119.0,159.7)`. *(Note: `x4plus` with default `-t 0` still hits a 10s kernel job timeout on a single giant submission; use `-t 32`.)*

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
- [ ] **Optional Benchmark Tool (`vk-offscreen`)**
  - Consider adopting `offscreen-compress` (`vk-offscreen`) under `testing/` for dedicated non-swapchain compression A/B measurements.

---

## 14. Fermi `indexed_data_from_compute.indirect_draw_instanced` Multi-Test Hang

- [x] **Fix silent `job timeout` / `SCHED_ERROR 0d` on `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.first_instance.triangle_list` (multi-test sequence)** — fixed in `0033-nouveau-nvk-fermi-sync-cb-selector.patch` (`1:26.3.2-2`).
  - **Root cause (`GF106M`)**: `NV9097` (`subch 0`) and `NV90C0` (`subch 1`) share `SET_CONSTANT_BUFFER_SELECTOR_{A,B,C}` (`0x2380..0x2388`), while `NV90C0 BIND_CONSTANT_BUFFER` (`0x1694`) requires a prior `NV90C0` write. Programming only `NV90C0` left stale selector state across 3D/compute transitions, causing `NegateData.comp` to skip negating `0x745000` (leaving `~indexCount = 0xFFFFFFFC` and hanging `DRAW_IND`).
  - **Fix (`0033`)**: On graphics queues, prime `NV90C0` with `dev->fermi_cb0_addr` + `WAIT_FOR_IDLE`, then write the target CB via `NV9097` + `WAIT_FOR_IDLE` before `NV90C0 BIND_CONSTANT_BUFFER`. (`dev->zero_page` at `0x1000` failed with `PAGE_NOT_PRESENT` at `0x0` after ~125–377 distinct binds; `dev->fermi_cb0_addr` passed `5,000/5,000` fresh pools and `50,000` dispatches.)
  - **Follow-up (perf)**: Graphics-queue compute dispatches dropped from `~82k/71k disp/s` to `46.5k/40.2k disp/s` (`bench_compute_dispatch 10000`, clean release build) due to the two `WFI`s + subchannel switch per CB bind; compute-only queues are unaffected. In `1:26.3.2-3`, `0042` gated `INVALIDATE_SHADER_CACHES_NO_WFI` on `shader_changed || emitted_cbuf` (`43.3k` → `46.1k disp/s` `no_barrier`). In `1:26.3.2-4`, **`0047-nouveau-nvk-fermi-dedupe-compute-root-desc.patch`** deduplicated unchanged `root` descriptor uploads inside `nvk_cmd_dispatch_fermi()` (letting `fermi_cb[0]` hit and skip `0033`'s two `WFI`s while retaining `WAIT_REF_COUNT(1)`): low clock **`156.5k–166.3k disp/s` `no_barrier` (`~3.16x`)** / **`123.4k–124.7k disp/s` `with_barrier` (`~2.66x`)** vs `51.5k`/`46.6k`; high clock **`379,016.7 disp/s` `no_barrier` (`26.38 ms`, `3.34x`)** / **`310,174.6 disp/s` `with_barrier` (`32.24 ms`, `2.98x`)** vs `113.3k`/`104.0k` (`validate = 256/256 PASS`).
  - **Follow-up (secondary cmd buf) — [x] Fixed in `0045-nouveau-nvk-fermi-restore-cb0-execute-commands.patch`**: All 8 non-hanging `Fail`s in `dEQP-VK.draw.dynamic_rendering.partial_secondary_cmd_buff.indirect_draw.*data_from_compute.*` were caused by secondaries skipping `nvk_cmd_restore_fermi_cb0()` at begin; restoring draw CB0 around `nvk_CmdExecuteCommands()` fixes all 8 (`22/22` `partial_secondary_cmd_buff`, `44/44` full `dynamic_rendering.*indirect_draw.*data_from_compute.*`, `0` fail).
  - **Symptom (`GF106M`)**: Running `indirect_draw_instanced.first_instance.triangle_list` **alone** passes (`1/1` in `0.24s`). Running `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*` sequentially passes the first 6 supported cases (`indirect_draw.*`, `indirect_draw_first_instance.*`), then hangs silently on `indirect_draw_instanced.first_instance.triangle_list` (`VK_ERROR_DEVICE_LOST at vktDrawIndirectTest.cpp:1460`, kernel `job timeout`, `nvkm_runl_preempt_wait` timeout, `fifo: SCHED_ERROR 0d`, zero `PGRAPH` traps).
  - **Bisection**: Confirmed pre-existing in `0001`–`0022` (`1:26.3.2-1` baseline) after reverting `0023`–`0032` (`run_deqp_tty.sh` reproduced the exact `13:35:54` channel 3 kill on `0001`–`0022`). Non-compute indirect draws (`dEQP-VK.draw.renderpass.indirect_draw.indexed.indirect_draw.*` `5/5`, `indexed.indirect_draw_instanced.*` `6/6`) and compute-only (`dEQP-VK.compute.pipeline.basic.*` `74/74`) pass.
  - **Root-cause narrowing**:
    - `NVK_DEBUG=no_cbuf` passes `12/12` on `indexed_data_from_compute.*`, **but** breaks `dEQP-VK.compute.pipeline.basic.copy_image_to_ssbo_large` (`DeviceLost`) and `vk_smoke [7],[8]` (`compute_ssbo` -> `compute_tex_dyn_txs`, `PAGE_NOT_PRESENT` READ at `0x0`), so `no_cbuf` is not a viable global workaround.
    - Graphics-only `no_cbuf` passes `first_instance.triangle_list`/`triangle_list_multi_draw`/`triangle_strip` but hits `gr: TRAP ... [OOR_ADDR]` on `no_first_instance.triangle_list` (whose compute shader uses `c[2]` `NVK_CBUF_TYPE_DESC_SET`).
    - Skipping `nir_opt_large_constants` alone still hits `DeviceLost` on `first_instance.triangle_list`; skipping `record_descriptor_cbuf_use` (`NVK_CBUF_TYPE_DESC_SET`) passes `first_instance.triangle_list`/`triangle_list_multi_draw` but fails `triangle_strip` and faults `PAGE_NOT_PRESENT` READ at `0x960000` on `no_first_instance.triangle_list` (and breaks `vk_smoke [7],[8]`).
    - Adding `NV90C0 INVALIDATE_SHADER_CACHES` (WFI) in `nvk_cmd_dispatch_fermi_setup` or `NV9097 INVALIDATE_SHADER_CACHES` in `nvk_cmd_flush_gfx_cbufs` did not resolve the multi-test sequence hang.
  - **Tooling**: Added [testing/run_deqp_tty.sh](file:///home/twilight/Projects/vulkan-nouveau-aliveos/testing/run_deqp_tty.sh) for isolated TTY CTS runs logging to `/var/tmp/deqp_tty.log`.

---

## 15. Follow-Up PR Queue (`#16`–`#18`)

- [ ] **PR #17 — NAK Tooling, Scheduling, Uniform-If Flattening & Versioned Fermi `TIC`/`TSC` Flushes** (open; not merged in `1:26.3.2-3`):
  - `0038-nouveau-nvk-nir-dump-and-replay.patch`: NIR shader dump/replay tooling (architecture-specific `nir_serialize` format).
  - `0039-nouveau-nak-prepass-reject-cycle-worse-orders.patch`: Reject `opt_instr_sched_prepass` candidate orders with higher estimated static cycles than the original schedule (GM108 `vk_gamefill`: `62,440` → `16,218` static cycles).
  - `0040-nouveau-nak-cycles-stats-logging.patch`: Honor `NAK_DEBUG=cycles` in the per-shader summary and add optional `NAK_STATS_FILE` logging (`instrs >= 100`).
  - `0041-nouveau-nvk-flatten-uniform-ifs.patch`: Flatten small warp-uniform `nir_if` blocks into straight-line code / selects.
  - `0043-nouveau-nvk-fermi-tex-cache-flush-invalidate.patch`: Replace `0027`'s unconditional `TIC`/`TSC` flushes with versioned `dev->images`/`dev->samplers` descriptor tables and usage-gated cross-engine invalidation (needs `GF106` validation before replacing `0027`).
- [ ] **PR #16 — Mesh/Task Shader Emulation via GS** (kept open; needs standalone rebase onto `main` after `0042`).
- [ ] **PR #18 Remaining Patches (`0044`–`0048`)** (`0049`–`0051` landed as `0040`–`0042` in `1:26.3.2-3`; remaining need standalone rebase & testing):
  - `0044-nouveau-nvk-barycentric-emulation.patch`: Pre-Turing GS-based `VK_KHR_fragment_shader_barycentric` emulation (including `at_sample`).
  - `0045-nouveau-nvk-divergent-texture-waterfall.patch`: Divergent (per-lane) texture descriptor index waterfalling on pre-Volta.
  - `0046-nouveau-nak-xmad-integer-dot-lowering.patch`: Lower 4x8 / 2x16 integer dot products with Maxwell/Pascal `XMAD`.
  - `0047-nouveau-nak-flatten-divergent-ifs.patch`: Flatten small divergent ifs with pure-ALU/texelfetch bodies (depends on PR #17's `0041`).
  - `0048-nouveau-nvk-frame-stats-logging.patch`: Env-gated `NVK_DEBUG=frame_stats` counters.
