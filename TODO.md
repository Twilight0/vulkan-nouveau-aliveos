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
