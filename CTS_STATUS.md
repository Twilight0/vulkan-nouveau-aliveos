# `nvk-fermi` Vulkan 1.0/1.1 Conformance & Test Status (`CTS_STATUS.md`)

**Target Hardware:** NVIDIA GeForce GT 555M (`GF106M`, `NVC3`, Fermi `SM21`, `0x9097` 3D, `0x90c0` Compute, `0x90b5` PCOPY, `0x9039` M2MF)  
**Driver Build:** `src/mesa-26.3.1/build-nvk` (enabled by default on Fermi; `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1` no longer required as of `0009`)  
**CTS Binary:** `/usr/bin/deqp-vk` (`vulkan-cts-1.4.7.1`)

---

## 1. Local Smoke & Application Verification

| Suite / App | Result | Notes |
|---|---|---|
| `testing/vk_smoke` | **17/17 Passed** | Includes `compute_ssbo`, `compute_tex_dyn_txs`, `compute_storage_image`, `graphics_indexed_ubo`, `compute_image_rw`, `d24_s8_depth_bounds`, `instanced_divisor`, `instanced_divisor_u32`, `sampler_lod_cts`, `zink_shader_object` |
| Mesa Zink (`MESA_LOADER_DRIVER_OVERRIDE=zink`) | **Passing** | `glxinfo -B` enumerates OpenGL 4.5 / GLES 3.2 on `NVK GF106` |
| `mpv --vo=gpu --gpu-api=vulkan` | **Passing** | Renders and exits cleanly |
| DXVK 1.10.3 (`testing/d3d11_smoke`) | **Passing** | FL `11_0`, `ClearRenderTargetView`, `Draw` `vs_4_0`/`ps_4_0`, `Dispatch` `cs_5_0` `RWStructuredBuffer` UAV |

---

## 2. `dEQP-VK` CTS Suites — Passing (0 Failures)

| CTS Pattern | Passed | Failed | Not Supported | Total | Notes |
|---|---:|---:|---:|---:|---|
| `dEQP-VK.api.info.*` (Vulkan 1.0/1.1) | 6,876 | 0 | — | 6,876 | Full `api.info.*` including 1.2+ reports `6,874/10,490` passed, `2` failed in `vulkan1p2_limits_validation.{ext_descriptor_indexing,general}`, `3,614` not supported |
| `dEQP-VK.draw.renderpass.simple_draw.*` | 4 | 0 | 0 | 4 | — |
| `dEQP-VK.draw.renderpass.basic_draw.*` | 331 | 0 | 0 | 331 | — |
| `dEQP-VK.draw.renderpass.multi_draw.*` | 9,024 | 0 | 0 | 9,024 | — |
| `dEQP-VK.draw.renderpass.shader_draw_parameters.*` | 24 | 0 | 0 | 24 | — |
| `dEQP-VK.draw.renderpass.depth_bias.*` | 6 | 0 | 0 | 6 | Fixed by `lower_sm20_image_load()` in `nak_nir_lower_tex.c` |
| `dEQP-VK.draw.renderpass.depth_clamp.*` | 82 | 0 | 36 | 118 | — |
| `dEQP-VK.draw.renderpass.scissor.*` | 22 | 0 | 0 | 22 | — |
| `dEQP-VK.draw.renderpass.linear_interpolation.*` | 12 | 0 | 9 | 21 | — |
| `dEQP-VK.draw.renderpass.inverted_depth_ranges.*` | 10 | 0 | 2 | 12 | — |
| `dEQP-VK.draw.renderpass.clipping.*` | 308 | 0 | 0 | 308 | — |
| `dEQP-VK.draw.renderpass.rasterization.primitives.*` | 211 | 0 | 0 | 211 | — |
| `dEQP-VK.draw.renderpass.indirect_draw.indexed.*` | 13 | 0 | 28 | 41 | CPU-written indirect draws; `VK_KHR_draw_indirect_count` not supported |
| `dEQP-VK.geometry.basic.*` | 14 | 0 | 0 | 14 | — |
| `dEQP-VK.memory.allocation.*` | 202 | 0 | 0 | 202 | — |
| `dEQP-VK.compute.pipeline.indirect_dispatch.*` | 36 | 0 | 0 | 36 | Fixed via `NVK_MME_LAUNCH_GRID_INDIRECT` |
| `dEQP-VK.compute.pipeline.basic.*` | 74 | 0 | 7 | 81 | Fixed via `LDSLK`/`STUL` shared atomics |
| `dEQP-VK.pipeline.monolithic.push_constant.*` | 60 | 0 | 1 | 61 | Fixed via Fermi post-compute `CB0` restoration |
| `dEQP-VK.pipeline.monolithic.depth.format.d24*` | 934 | 0 | 2 | 936 | — |
| `dEQP-VK.pipeline.monolithic.stencil.format.*` | 16,708 | 0 | 12,531 | 29,239 | — |
| `dEQP-VK.image.load_store.with_format.1d.*` | 39 | 0 | 39 | 78 | `_linear` storage images gated off on Fermi (`nvk_image.c`) |
| `dEQP-VK.image.load_store.with_format.1d_array.*` | 78 | 0 | 78 | 156 | Fixed via `array_stride_256B` scaling + 3-comp `(x, 0, z)` coords |
| `dEQP-VK.image.load_store.with_format.2d.*` | 39 | 0 | 39 | 78 | Fixed via `lower_sm20_image_load()` + `_linear` gating |
| `dEQP-VK.image.load_store.with_format.2d_array.*` | 78 | 0 | 78 | 156 | Fixed via `array_stride_256B` z-scaling (`nvk_nir_lower_descriptors.c`) |
| `dEQP-VK.image.load_store.with_format.cube.*` | 78 | 0 | 78 | 156 | Fixed via `array_stride_256B` z-scaling for `GLSL_SAMPLER_DIM_CUBE` |
| `dEQP-VK.image.load_store.with_format.cube_array.*` | 78 | 0 | 78 | 156 | Fixed via `array_stride_256B` z-scaling |
| `dEQP-VK.image.load_store.with_format.buffer.*` | 117 | 0 | 117 | 234 | Fixed via `fermi_su.width` pitch + 256B texel buffer offset alignment |
| `dEQP-VK.image.store.*2d.r8g8b8a8_unorm*` | 3 | 0 | 3 | 6 | `_linear` gated off as NotSupported |
| `dEQP-VK.subgroups.vote.*` | 343 | 0 | 462 | 805 | — |
| `dEQP-VK.subgroups.quad.*` | 1,320 | 0 | 2,095 | 3,415 | — |
| `dEQP-VK.subgroups.shuffle.*` | 3,696 | 0 | 5,866 | 9,562 | — |
| `dEQP-VK.ubo.*` | 8,944 | 0 | 4,296 | 13,240 | — |
| `dEQP-VK.ssbo.layout.single_basic_type.std140.*` | 303 | 0 | 0 | 303 | — |
| `dEQP-VK.texture.filtering.2d.formats.*` | 74 | 0 | 166 | 240 | — |
| `dEQP-VK.tessellation.geometry_interaction.*` | 18 | 0 | 0 | 18 | — |
| `dEQP-VK.fragment_operations.early_fragment.*` | 27 | 0 | 27 | 54 | — |
| `dEQP-VK.memory.mapping.*` | 4,466 | 0 | 0 | 4,466 | — |
| `dEQP-VK.pipeline.monolithic.depth.format.d32*` | 1,401 | 0 | 3 | 1,404 | — |
| `dEQP-VK.pipeline.monolithic.blend.format.r8g8b8a8_unorm.*` | 100 | 0 | 0 | 100 | — |
| `dEQP-VK.pipeline.monolithic.blend.format.r16g16b16a16_sfloat.*` | 100 | 0 | 0 | 100 | — |
| `dEQP-VK.pipeline.monolithic.vertex_input.*` | 8,574 | 0 | 4,722 | 13,296 | Fixed in `0010` by lowering `nir_intrinsic_al2p_nv` to `iadd` on `SM20` (`sm < 30`). |

---

## 3. `dEQP-VK` CTS Suites — Known Failures & Gaps

| CTS Pattern | Passed | Failed | Not Supported | Total | Root Cause / Diagnostic Notes |
|---|---:|---:|---:|---:|---|
| `dEQP-VK.image.load_store.with_format.*` (full) | 546 | 0 | 546 | 1,092 | **Fixed in `0008`:** `3d.*` now passes **39/78** (`0` failed, `39` NotSupported) via software 3D z-tiling. |
| `dEQP-VK.image.atomic_operations.add.*` | 64 | 0 | 718 | 782 | **Fixed in `0008`:** `1d`, `1d_array`, `2d`, `2d_array`, `3d`, `cube`, `cube_array` all pass (`0` failed) for `r32i`/`r32ui`; `r32f` gated off on Fermi. |
| `dEQP-VK.draw.renderpass.vertex_attribute_divisor.*` | 115 | 13 | 160 | 288 | **Intermittent (~1–12/72 in `dynamic_pipeline.*`):** Even `Instance count: 1` (`draw.zero.0`) shows 1-px diagonal gaps `(2k, 2k+1)` in 16×16 quads. Ruled out `INVALIDATE_DA_DMA_CACHE`/`SHADER_CACHES` and per-instance `NV9097_WAIT_FOR_IDLE` in MME draw loop. |
| `dEQP-VK.draw.renderpass.instanced.*` | — | ~215 | — | 1,016 | Partial run (`261` tests, `56` failed) shows deterministic `line_list`/`line_strip` & `attrib_divisor_20` failures plus intermittent failures. |
| `dEQP-VK.draw.renderpass.indexed_draw.*` | 186 | 1 | 16 | 203 | `update_index_buffer_before_draw_16` fails in full suite (`254/256` pixels black), passes `5/5` solo. |
| `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*` | 6 | 3 | 12 | 21 | **⚠️ Known GPU hang risk without guard.** `indirect_draw.*` & `indirect_draw_first_instance.*` pass; `indirect_draw_instanced.first_instance.*` passes solo but drops Draw 2 (`5776/13225` px) and hits `VK_ERROR_DEVICE_LOST` on `triangle_strip` in multi-test runs. `INVALIDATE_SHADER_CACHES(.flush_data)`, `FB_FLUSH`, and `MEM_OP_B(L2_FLUSH_DIRTY)` did not resolve it. |
| `dEQP-VK.subgroups.clustered.*` / `arithmetic.*` | — | — | — | — | 64-bit shaders have very long compile times due to `build_sm20_shuffle_scalar()` expanding each 64-bit shuffle into 64 `nir_ballot` ops (`nak_nir.c:1580-1609`). |
| `dEQP-VK.api.info.vulkan1p2_limits_validation.*` | 12 | 2 | 7 | 21 | Vulkan 1.2 mandates `EXT_descriptor_indexing` update-after-bind limits `>= 500,000` (bindless Kepler+); Fermi has hardware-bound `TIC`/`SU` (`32`/`8`), so Vulkan 1.1 is the conformant ceiling. |
| `dEQP-VK.dynamic_state.*` | 36 | 2 | 27 | 65 | `compute_transfer.multi.compute.{after,before}` fail / `DeviceLost` (`PGRAPH` `PT_NOT_PRESENT` `[WRITE]` at `0x01_01379000`) after `cb_state.*` in the same `VkDevice` (pass `96/124`, `0` failed when `compute_transfer.*` runs alone). |
| `dEQP-VK.query_pool.*` | 54 | 1 | 0 | 55 | `copy_reset_results_conservative_size_32_wait_query_with_availability_draw_triangles` hits `DeviceLost` (`MISALIGNED_ADDR` + `PT_NOT_PRESENT` `[READ]` at `0x01_fffff000`) after 54 tests (passes `1/1` standalone). |
| `dEQP-VK.synchronization.op.single_queue.binary_semaphore.*` | 104 | 2 | 2 | 108 | `write_clear_attachments_read_image_fragment.image_128_r32_uint` / `r16_uint` fail / `DeviceLost` (`PAGE_NOT_PRESENT` `[WRITE]` at `0x00_00a0c000`) after 104 tests (pass `6/6` standalone). |
| `dEQP-VK.pipeline.monolithic.timestamp.*` | 32 | 1 | 0 | 33 | `basic_compute_tests.all_commands_stage_out_of_render_pass` hits `DeviceLost` (`PT_NOT_PRESENT` `[READ]` at `0x01_004c3000`) after 32 graphics tests (passes `1/1` standalone). |

---

## 4. Intentionally Unsupported / Gated on Fermi (`cls_eng3d < KEPLER_A`)

- **`VK_IMAGE_TILING_LINEAR` storage images & atomics** (`nvk_image.c`): Fermi `0x9097`/`0x90c0` 2D `suld`/`sust` ignores `LAYOUT_IN_MEMORY_PITCH` (`1 << 20`) and writes in 1-GOB blocklinear order.
- **Texel buffer offset alignment < 256 B** (`nvk_physical_device.c`): Fermi `SET_SU_LD_ST_TARGET_B` requires 256-byte alignment (`minTexelBufferOffsetAlignment = 256`, `*SingleTexelAlignment = false`).
- **64-bit buffer/shared atomics & 32-bit float image atomics** (`nvk_physical_device.c`): `shaderBufferFloat64Atomics*`, `shaderSharedFloat64Atomics*`, `shaderImageFloat32Atomics*`, `sparseImageFloat32Atomics*` gated to `cls_eng3d >= KEPLER_A`.
- **Kepler+ / Maxwell+ features** (`nvk_physical_device.c`): `EXT_descriptor_buffer`, `KHR_shader_atomic_int64`, `sparseBinding`, `KHR_vulkan_memory_model`, `shaderStorageImageReadWithoutFormat`, `KHR_draw_indirect_count`, etc.

## Update 2026-11-30: divisor flakiness and test-environment pitfall

- **Run against the in-tree build.** Without `VK_DRIVER_FILES` pointing at `build-nvk/.../nouveau_devenv_icd.x86_64.json`, `vk_smoke`/`deqp-vk` load the system-installed `/usr/lib/libvulkan_nouveau.so` (built 2025-11-25, older than the source tree), which fails 5 of 17 smoke tests. `make -C testing check` now sets this. With the in-tree build `vk_smoke` is 17/17.
- **`vertex_attribute_divisor.*` is non-deterministic.** Three runs on the in-tree build failed 17, 13 and (with `NVK_DEBUG=push_sync`) 23 of 288 cases. The failing sets of the first two runs had no case in common. `push_sync` does not help, so this is not a CPU/GPU submission race. The cause is still open (suspect: hardware per-stream instance counter / `SET_VERTEX_STREAM_A_FREQUENCY` handling on Fermi, which Gallium nvc0 does not rely on).
- The installed package and `000N-*.patch` files predate the current source edits; regenerate the patches and rebuild the package before release.

### Divisor flakiness: experiments (2026-11-30, in-tree build, `vertex_attribute_divisor.*`, 288 cases)

Failures per run (variance is large, so only big differences mean anything):

| Condition | Failures per run |
|---|---|
| baseline | 17, 13, 17, 16, 12 |
| `NVK_DEBUG=push_sync` | 23 |
| `NVK_DEBUG=force_coherent` | 17 |
| `NVK_DEBUG=force_gart` | 10 |
| `NVK_DEBUG=no_compression` | 5, 22, 7 |

None of the flags removes the failures. Ruled out: submission races (`push_sync`), memory type (`force_coherent`/`force_gart`), and surface compression. Next ideas: instance-counter handling in the vertex fetch unit, and ROP/colour-cache behaviour around the readback.

## Update 2026-12-01: 3D storage images fixed (`0008`) & failure triage

- **Fixed (`0008`):** Implemented software 3D z-tiling for Fermi storage images (`nvk_descriptor_types.h`, `nvk_image_view.c`, `nvk_nir_lower_descriptors.c`, `nak/from_nir.rs`), matching Gallium's `nvc0_validate_suf` + `processSurfaceCoordsNVC0` layout with unsigned `(x, y, z)` bounds checking and `ImageDim::_2D` lowering:
  - `dEQP-VK.image.load_store.with_format.3d.*`: **39/78 passed, 0 failed, 39 NotSupported** (was 0/78 passed, 39 failed).
  - `dEQP-VK.image.atomic_operations.add.*`: **64/782 passed, 0 failed, 718 NotSupported** (was 56/782 passed, 8 failed).
  - `make -C testing check`: **17/17 PASS**.
- **Triaged intermittent 1-px diagonal gaps (`instanced.*`, `vertex_attribute_divisor.*`, `indexed_draw.update_index_buffer_before_draw_16`):**
  - Confirmed in `instanced.draw_indexed_vk_primitive_topology_triangle_strip` (`Instance count: 1, firstInstance: 0`, trivial `out_color = in_color` FS) that pixels `(2k+1, 2k)` along the triangle diagonal (and occasional `4x4`/`8x8` upper-right triangle blocks) are intermittently not drawn by `NV9097`. Not specific to vertex divisor or instancing.
  - `NVK_DEBUG=zero_memory` (`0/6`), `trash_memory` (`0/6`), `no_compression`, `force_gart`, `push_sync` do not eliminate the `vertex_attribute_divisor.*` failures.
- **Triaged `draw.renderpass.indirect_draw.indexed_data_from_compute.indirect_draw_instanced.*`:**
  - Single cases pass standalone (`triangle_list`, `triangle_strip`, `triangle_list_multi_draw`), but running a second `indirect_draw_instanced` test in the same `VkDevice` fails (`difference = 6602.58`, drawing `76x76` instead of `115x115`) and a third hits `PAGE_NOT_PRESENT` (`PGRAPH` `GPC0/`) on the freed `NV90C0` `CB0` VA of an earlier test. Unaffected by `push_sync` or `NV9097_INVALIDATE_SHADER_CACHES` inside `nvk_cmd_restore_fermi_cb0()`.

## Update 2026-12-03: Default enablement (`0009`), `NV9097` tile-gap experiments & package build

- **Enabled Fermi by default (`0009`):** `nvk_physical_device.c` now exposes `GF106M` (`FERMI_A`+) without requiring `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1` while preserving `vk_warn_non_conformant_implementation("NVK")` and `0.0.0.0`.
- **Ruled out `NV9097` init/flush knobs on `dEQP-VK.draw.renderpass.vertex_attribute_divisor.*` (baseline `100/288` passed, `28` failed, `160` NotSupported):**
  - `NV9097_SET_L1_CONFIGURATION = DIRECTLY_ADDRESSABLE_MEMORY_SIZE_48KB`: `104/288` passed, `24` failed.
  - `NV9097_SET_SINGLE_ROP_CONTROL = ENABLE_TRUE`: `89/288` passed, `39` failed.
  - `NV9097_SET_SHADER_SCHEDULING = MODE_ROUND_ROBIN`: `96/288` passed, `32` failed.
  - `NV9097_FLUSH_AND_INVALIDATE_ROP_MINI_CACHE` + `NV9097_FLUSH_PENDING_WRITES` before `NV9097_WAIT_FOR_IDLE`: `95/288` passed, `33` failed.
  - `NV9097_SET_MAX_TI_WARPS_PER_BATCH = 0`: `103/288` passed, `25` failed.
  - `NV9097_SET_SHADER_CACHE_CONTROL = true`: `93/288` passed, `35` failed.
- **Additional failure inspection:**
  - `dEQP-VK.draw.renderpass.instanced.*line_list*` (`123/168` passed, `45` failed) also exhibits intermittent 7-px `8x8`-tile-edge gaps (e.g. `(24..30, 31)`).
  - `dEQP-VK.draw.renderpass.indexed_draw.update_index_buffer_before_draw_16` fails in the full `indexed_draw.*` suite (`186/203` passed, `1` failed; `253/256` pixels black with `(0,0)`, `(7,7)`, `(15,15)` blue) and passes standalone.
  - `dEQP-VK.draw.renderpass.basic_draw.*` passes `331/331`.
