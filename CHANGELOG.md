# Changelog

All notable changes to **vulkan-nouveau-aliveos** will be documented in this file.

---

## [1:26.3.2-5] - 2026-12-28

### Fermi Multisample Storage Gate & SM20 Shuffle Loop (`0048`–`0049`)
- **`0048-nouveau-nvk-gate-storage-image-multisample-kepler.patch`** (`nvk_physical_device.c`):
  - Gates `shaderStorageImageMultisample` to `info->cls_eng3d >= KEPLER_A`. Fermi uses bound `SU` descriptors without `GLSL_SAMPLER_DIM_MS` lowering, which panicked in `from_nir.rs::get_image_dim()` (`Unsupported image dimension: 8`) and returned `VK_ERROR_UNKNOWN`.
  - Fixes all 4 failures in `dEQP-VK.synchronization.op.single_queue.*.write_image_compute_multisample_read_resolve_image.image_64x64_r32_uint` (all 5 now cleanly report `NotSupported`, `0` fail, `0` panic).
- **`0049-nouveau-nak-loop-sm20-shuffle-ballot.patch`** (`nak_nir.c`):
  - Replaces the unrolled 32/64-`nir_ballot()` expansion in `build_sm20_shuffle_scalar()` with a `nir_loop_control_dont_unroll` loop for `16`/`32`/`64`-bit scalars (combining 64-bit `lo`/`hi` halves into a single 32-iteration loop), keeping `<= 8`-bit unrolled, collecting intrinsics before mutating CF, and reporting `nir_metadata_none`.
  - Fixes the Milestone 4 `subgroups.{clustered,arithmetic}.*` 64-bit compile-time blowup (`GF106`):
    - `subgroups.clustered.compute.*u64vec4*`: **`7/7`** supported `PASS` in **`17.1s`** (previously timed out at `30s`).
    - `subgroups.arithmetic.compute.*u64vec4*`: **`21/21`** supported `PASS` in **`23.1s`** (previously timed out at `45s`).
    - `subgroups.shuffle.compute.*{u64vec4,uvec4,u16vec4}*`: **`14/14` each** (`1.6s` for `u64vec4`).
    - `subgroups.clustered.compute.*uvec4*`: **`7/7`** supported `PASS` (`0` fail).
  - Zero kernel faults.

### Rebased PR `#21`/`#22`/`#24` Patches (`0050`–`0053`)
- **`0050-nouveau-nvk-fermi-tex-cache-flush-invalidate.patch`** (rebased from PR `#24`):
  - Adds atomic table version counters to `nvk_descriptor_table` (bumped on write/clear) and stamps Fermi cached `TIC`/`TSC` slots so `TSC_FLUSH`/`TIC_FLUSH` only fire on bind change or stale version, plus usage-gated cross-engine invalidation (`fermi_tex_used`).
- **`0051-nouveau-nak-prepass-reject-cycle-worse-orders.patch`** (rebased from PR `#21`):
  - Rejects `opt_instr_sched_prepass` candidate orders whose simulated dependency-graph issue cycles exceed the original schedule.
- **`0052-nouveau-nak-phi-web-home-persistence.patch`** (rebased from PR `#21`):
  - Keeps `phi_webs` home register stable across blocks instead of overwriting it with transient fallback assignments.
- **`0053-nouveau-nak-cycles-stats-logging.patch`** (rebased from PR `#22`):
  - Makes `NAK_DEBUG=cycles` print the per-shader summary (without hex dumps) and adds optional `NAK_STATS_FILE` logging (`instrs >= 100`).

### Fermi `SM20` `BAR.SYNC` `$r0` Clobber Fix (`0054`) — Fixes `realesrgan-ncnn-vulkan`
- **`0054-nouveau-nak-sm20-bar-dst-rz.patch`** (`sm20.rs`):
  - `SM20Op for OpBar` left encoding bits `14..20` at `0` (`$r0`) instead of `63` (`rZ` / `Dst::None`). `envydis` confirmed `fff01c04 50ee0000 -> bar popc 0x1 $r0 0x0 0x0 0x1`, causing every `bar.sync` on Fermi to overwrite `$r0` with the barrier popcount (e.g. `0x40 = 64` for an `8×8` workgroup).
  - Adding `e.set_dst(14..20, &Dst::None);` encodes `ffffdc04 50ee0000 -> bar popc 0x1 0x0 0x0 0x0 0x1`.
  - **Verified on `GF106` (`0` kernel faults)**:
    - `t_r0` (bare `barrier()`): `64/64` bad → **`0/64`**
    - `test_sh64` (`4096 B` shared): `42/64` bad → **`0/64`**
    - `test_sh64_dbg` (`4096 B` copy): `504/512` bad → **`0/512`**
    - `realesr-animevideov3-x4` (`flat128.png`): `72.8%` zero `(22.7,13.5,29.3)` → **`0.0%` zero `(92.3,123.1,162.8)`** (expected `(90,120,160)`)
    - `realesr-animevideov3-x2` (`flat128.png`): `100.0%` zero → **`0.0%` zero `(92.5,123.0,163.0)`**
    - `realesr-animevideov3-x4` (RGB gradient): **`0.0%` zero, `MAD=5.89/255`**
    - `realesrgan-x4plus -t 32` (`flat128.png`): `100.0%` zero → **`0.0%` zero `(92.3,122.3,161.2)`**
    - `realesrgan-x4plus-anime -t 32` (`flat128.png`): **`0.0%` zero `(89.0,119.0,159.7)`**
    - *(Note: `realesrgan-x4plus` with default `-t 0` still hits a 10s kernel job timeout on its single giant RRDBNet submission; `-t 32` completes cleanly with zero faults.)*

### Packaging
- `pkgrel` bumped (`1:26.3.2-4` -> `1:26.3.2-5`), `0048`–`0054` added to `source`, checksums and `.SRCINFO` updated.

---

## [1:26.3.2-4] - 2026-12-28

### Fermi Texture Limits, Multi-Sampler & Unnormalized Coords (`0043`–`0044`)
- **`0043-nouveau-nvk-nak-fermi-tex-limits-and-tsc-slot.patch`** (`sm20.rs`, `nvk_cmd_buffer.c`, `nvk_cmd_dispatch.c`, `nvk_cmd_draw.c`, `nvk_physical_device.c`):
  - Programs `NV9097_SET_BINDING_CONTROL_TEXTURE(0..4)` (`0x2200 + 0x10*i`) and `NV90C0_SET_BINDING_CONTROL_TEXTURE` (`0x0210`) to `__32` headers / `__16` samplers (`0x54`, matching Gallium `nvc0_screen.c`). Without this, the hardware reset default (`MAX_ACTIVE_HEADERS__4`) silently returned `(0, 0, 0, 0)` for every texture slot `>= 4` on both 3D and compute.
  - Skips `BIND_TSC` for `slot >= 16` in `nvk_cmd_buffer_emit_bound_tex()` (preventing `DATA_ERROR 0x04 [INVALID_VALUE]` on `NV90C0` method `0x0228`) and advertises `max*Samplers = 16` on `cls_eng3d < KEPLER_A`.
  - Encodes `idx` into bits `40..45` (`TSC` slot `s`) for `sm < 30 && idx < 16` in `SM20` `OpTex`/`OpTld4`/`OpTmml`/`OpTxd`/`OpTxq` (`nv50_ir_emit_nvc0.cpp:1366,1418`). Previously every texture on Fermi sampled with sampler slot `0`.
- **`0044-nouveau-nvk-fermi-unnormalized-coords.patch`** (`nvk_device.h`, `nvk_sampler.c`, `nvk_cmd_buffer.{h,c}`, `nvk_cmd_dispatch.c`, `nvk_cmd_draw.c`, `nvk_nir_lower_descriptors.c`):
  - Emulates `unnormalizedCoordinates = VK_TRUE` on Fermi (`< KEPLER_A`), whose `NV9097_TEXSAMP1` has no `FLOAT_COORD_NORMALIZATION` field and whose `TEXHEADV2_NORMALIZED_COORDS` is hardcoded `true`.
  - Tracks unnormalized samplers in a 4096-bit device bitset (`fermi_unnorm_samplers`), publishes a per-stage 32-bit mask in root descriptor padding (`fermi_unnorm_tex_mask[6]`, no size change to `nvk_root_descriptor_table`), and scales 1D/2D coords (and `txd` gradients) by `1 / textureSize(tex, 0)` under a uniform `if` on the mask bit.
- **Verification on `GF106` (`NVC3`)**:
  - `test_12_3` (linear/optimal wide & odd textures, `lin_unnorm_220x220`, reuse loops, `imageStore`→sample, `multi16`, `multi32`): `0` failures (`multi16`/`multi32` zero `DATA_ERROR`s).
  - `multi16` compute (array/separate, linear/optimal, `texelFetch` & `textureLod`): `16/64` → **`64/64` OK**; `frag16` 3D (`NV9097`): `4/16` → **`16/16` OK**.
  - Distinct-sampler compute test (`NEAREST`/`CLAMP_TO_EDGE` vs `LINEAR`/`REPEAT`): **`PASS`** (all 4 samples exact).
  - `vk_smoke`: `20/20` `PASS`, `1` skipped (`compute_fp16_ssbo`).
  - `dEQP-VK`: `texture.filtering.unnormal.*` **`38/38`**, `texture.explicit_lod.2d.sizes.*nearest*` `126/126`, `texture.filtering.2d.formats.r16g16b16a16_sfloat.*` `6/6`, `texture.filtering.2d.sizes.128x128.*` `6/6`, `draw.renderpass.indirect_draw.*` `118/118`, `compute.pipeline.basic.*` `74/74`, `compute.pipeline.indirect_dispatch.*` `36/36`, `image.load_store.with_format.2d.*` `39/39` — zero failures, zero kernel errors.

### Fermi Secondary CB0 Restore, Indirect Dispatch Sync & Root Desc Dedup (`0045`–`0047`)
- **`0045-nouveau-nvk-fermi-restore-cb0-execute-commands.patch`** (`nvk_cmd_buffer.{h,c}`, `nvk_cmd_draw.c`):
  - Exports `nvk_cmd_restore_fermi_cb0()`, restores draw CB0 in `nvk_CmdExecuteCommands()` on Fermi graphics queues when `fermi_cb0_dirty` is set (secondaries skip the begin restore and inherit the primary's live shared `NV9097`/`NV90C0` selector), and marks `fermi_cb0_dirty = true` afterwards.
  - Fixes all 8 failures in `dEQP-VK.draw.dynamic_rendering.partial_secondary_cmd_buff.indirect_draw.*data_from_compute.*` (`22/22` supported `PASS`, `44/44` across all `dynamic_rendering.*indirect_draw.*data_from_compute.*`).
- **`0046-nouveau-nvk-fermi-mark-cb0-dirty-dispatch-indirect.patch`** (`nvk_cmd_dispatch.c`):
  - Marks `cmd->state.gfx.fermi_cb0_dirty = true` on Fermi graphics queues in `nvk_CmdDispatchIndirect2KHR()`. Previously, a 3D meta op (`copy_buffer_to_image` / `blit_image`) following an indirect dispatch skipped `nvk_cmd_restore_fermi_cb0()` and read `c[0][0x700]` out of bounds of the small compute root buffer (`0x100`/`0x800`), triggering `CCACHE [INTR LDCONST_OOB]` and `PAGE_NOT_PRESENT` READ at `0x0` (channel killed).
  - Fixes `dEQP-VK.synchronization.op.single_queue.barrier.write_*compute_indirect*` (**`239/239`** `PASS`, `0` fail) and all `compute_indirect` cases in `dEQP-VK.synchronization.op.single_queue.*compute*` (**`982/982`** supported `PASS`, `1881` total `PASS`, `0` kernel faults; only 4 pre-existing `compute_multisample` `createComputePipelines: VK_ERROR_UNKNOWN` failures).
- **`0047-nouveau-nvk-fermi-dedupe-compute-root-desc.patch`** (`nvk_cmd_buffer.h`, `nvk_cmd_dispatch.c`):
  - Caches the last uploaded compute root descriptor snapshot and VA in `nvk_compute_state` (cleared by `memset` in `nvk_cmd_invalidate_compute_state()` and explicitly in `nvk_CmdDispatchIndirect2KHR()` because `NV9039` mutates `cs.group_count` on the GPU). Identical consecutive dispatches reuse the VA and hit `fermi_cb[0]`, skipping `0033`'s two `WAIT_FOR_IDLE`s (`NV90C0` + `NV9097`) and `INVALIDATE_SHADER_CACHES_NO_WFI(constant)`.
  - **`WAIT_REF_COUNT(1)` is retained after `END_GRID`** (dropping it alongside root dedup allowed un-barriered consecutive dispatches to overlap in `bench_compute_dispatch`: `expected 256, got 2`).
  - Measured on `GF106` (`bench_compute_dispatch 10000`, `validate = 256/256 PASS`): low clock `no_barrier` `51,512` → **`156,542–166,301 disp/s` (`~3.16x`, `194.13` → `60.13–63.88 ms`)** / `with_barrier` `46,610` → **`123,445–124,650 disp/s` (`~2.66x`, `214.55` → `80.22–81.01 ms`)**; high clock `no_barrier` `113.3k` → **`379,016.7 disp/s` (`26.38 ms`, `3.34x`)** / `with_barrier` `104.0k` → **`310,174.6 disp/s` (`32.24 ms`, `2.98x`)**.
- **`realesrgan-ncnn-vulkan` re-test (`GF106`)**:
  - Still reproduces the same pre-existing deterministic failure on `flat128.png` (`90,120,160`): `animevideov3-x4` `zero=72.8% center_mean=(22.7,13.5,29.3)` (identical to `1:26.3.2-3`); `x4plus` `zero=100%` (hit `job timeout` + `PAGE_NOT_PRESENT` READ at `0x1cdd000` / `0x1cac000` on channel 3). Confirmed via `NAK_DEBUG=print` that `animevideov3-x4` is **pure SSBO (`num_textures=0`, `num_images=0`)** with heavy register spills (`SLM size` up to `468`, `339` mem spills, `4096 B` shared); ruled out `16bit_storage` (`535/535`), `pack_unpack.*half*` (`4/4`), `NVK_DEBUG=sync`, `NVK_DEBUG=no_cbuf`, and basic SLM (`0/64` bad).
- **Verification on `GF106` (`NVC3`)**:
  - Full queue (`0001`–`0047`) applied cleanly with `--fuzz=0` on pristine `mesa-26.3.2`.
  - `vk_smoke`: `20/20` `PASS`, `1` skipped; `test_12_3`: `0` fails; `bench_count 2000 1 1 1`: `PASS`.
  - `dEQP-VK` (`0` fail): `texture.filtering.unnormal.*` `38/38`, `draw.dynamic_rendering.partial_secondary_cmd_buff.indirect_draw.*data_from_compute.*` **`22/22`**, `draw.dynamic_rendering.*indirect_draw.*data_from_compute.*` **`44/44`**, `draw.renderpass.indirect_draw.*data_from_compute.*` `23/23`, `draw.renderpass.vertex_attribute_divisor.*` **`128/128`**, `draw.renderpass.indexed_draw.*update_index_buffer_before_draw_16*` **`1/1`**, `draw.renderpass.instanced.*divisor_20*` **`144/144`**, `draw.renderpass.instanced.*line_list*` **`168/168`** (`984/984` partial), `image.load_store.with_format.3d.*` **`39/39`**, `image.atomic_operations.add.3d.*` **`8/8`**, `compute.pipeline.basic.*` `74/74`, `compute.pipeline.indirect_dispatch.*` `36/36`, `synchronization.op.single_queue.barrier.write_*compute_indirect*` **`239/239`**.

### Packaging
- `pkgrel` bumped (`1:26.3.2-3` -> `1:26.3.2-4`), `0043`–`0047` added to `source`, checksums and `.SRCINFO` updated.

---

## [1:26.3.2-3] - 2026-12-27

### Merged / Rebased Changes (PRs `#11`–`#15`, `#18`)
- **`testing/zcull/*` (from PR `#11`)**:
  - Cherry-picked all 20 ZCULL test files (conservative depth hints, stencil/zcull, `s8copy`, `zwide`, SPV fixtures, and `run.sh`).
- **`0029-nouveau-nvk-draw-indirect-count-pre-turing.patch` (updated from PR `#15`'s `0036`)**:
  - Adds the `maxDrawCount == 1` single-draw fast path (`NVK_MME_SET_DRAW_COUNT` + `NVK_MME_DRAW[_INDEXED]_IF_COUNTED`) avoiding the compute pre-pass when there is no enclosing conditional render, and folds in pre-Turing DGC `DRAW_COUNT`/`DRAW_INDEXED_COUNT` expansion (`deviceGeneratedCommandsMultiDrawIndirectCount` on `MAXWELL_A+`).
- **`0031-nouveau-nak-compute-deriv-mode.patch` (updated from PR `#14`'s `0035`)**:
  - Backported the `self.sm.sm() >= 50` gate on `TexDerivMode::NonDivergent` so `SM20`/`SM32` keep their prior `Auto` behavior (extension enablement stays separated in `0032`).
- **`0034`–`0037` (rebased from PR `#12`'s `0026`–`0029`, gated to `SM50+`)**:
  - `0034-nouveau-nak-elide-uniform-if-sync-and-thread-jumps.patch`
  - `0035-nouveau-nak-post-ra-mov-prop.patch` (adds `opt_mov_prop.rs`)
  - `0036-nouveau-nak-constant-copy-cse.patch` (adds `opt_copy_cse.rs`)
  - `0037-nouveau-nak-gate-new-passes-by-sm.patch`: gates `opt_copy_cse`, `opt_mov_prop`, and pre-Volta `opt_jump_thread` to `sm >= 50`; Fermi/Kepler keep their tested pipeline.
- **`0038`–`0039` (rebased from PR `#14`'s `0032`–`0033`, `MAXWELL_A`-only)**:
  - `0038-nouveau-nvk-conservative-raster-gs-emulation.patch`: GS-based `VK_EXT_conservative_rasterization` emulation on `MAXWELL_A` (preserving `0028`'s `&& state_tmp.ia` null guard in `vk_pipeline.c`).
  - `0039-nouveau-nvk-cooperative-matrix-replication.patch`: full-replication `4x4` float32 `VK_KHR_cooperative_matrix` lowering on `MAXWELL_A` (`< PASCAL_A`), preserving `0032`'s `MAXWELL_A` gate on `KHR_compute_shader_derivatives`.
- **`0040`–`0042` (rebased from PR `#18`'s `0050`, `0051`, `0049`)**:
  - `0040-nouveau-nvk-cache-sync-error-check.patch`: caches `NVK_SYNC_ERROR_CHECK` in a static tri-state per process.
  - `0041-nouveau-nvk-gate-literal-cbuf-reservation.patch`: gates `nir_has_promotable_literals()` cbuf slot reservation to `cls_eng3d >= MAXWELL_A`.
  - `0042-nouveau-nvk-gate-fermi-compute-invalidation.patch`: rebased onto `0033`; emits `NV90C0 INVALIDATE_SHADER_CACHES_NO_WFI` only when `shader_changed || emitted_cbuf`.
- **Verification on `GF106` (`NVC3`)**:
  - Full `0001`–`0042` queue verified `patch -Np1 --fuzz=0` on pristine `mesa-26.3.2` and packaged cleanly via `makepkg -Cf` (`vulkan-nouveau-aliveos-1:26.3.2-3-x86_64.pkg.tar.zst`).
  - `vk_smoke`: `20/20` `PASS`, `1` skipped (`compute_fp16_ssbo`) — `ALL SMOKE TESTS PASSED`.
  - `bench_compute_dispatch 10000`: `PASS` (`0001`–`0041`: `43,308.2` / `40,038.5 disp/s`; with `0042`: `46,120.0` / `39,039.6 disp/s`, `97.4%`/`98.1%` busy).
  - `bench_count 2000 1 1 1` (fresh pools): `PASS 2000/2000`.
  - `dEQP-VK.draw.renderpass.indirect_draw.*`: `118/118` supported `PASS` (`0` fail).
  - `dEQP-VK.draw.dynamic_rendering.primary_cmd_buff.indirect_draw.*data_from_compute.*`: `22/22` supported `PASS` (`0` fail).
  - `dEQP-VK.compute.pipeline.basic.*`: `74/74` supported `PASS` (`0` fail).
  - `dEQP-VK.compute.pipeline.indirect_dispatch.*`: `36/36` `PASS` (`0` fail).
  - `dEQP-VK.image.load_store.with_format.2d.*`: `39/39` supported `PASS` (`0` fail).
  - Zero GPU faults/traps/timeouts/`DATA_ERROR`/`SCHED_ERROR` in `journalctl -k`.

### Packaging
- `pkgrel` bumped (`1:26.3.2-2` -> `1:26.3.2-3`), `0034`–`0042` added to `source`, checksums and `.SRCINFO` updated.

---

## [1:26.3.2-2] - 2026-12-25

### Curated Tier 1 & Tier 2 Fixes (`0019` fix, `0023`–`0032`)
- **`0019-nouveau-nak-promote-literals-to-constant-bank.patch`** (`nvk_cmd_draw.c`):
  - Fixed a live constant-bank aliasing bug: `NVK_CBUF_TYPE_SHADER_DATA` keys are identical across shaders even though the bound buffer address is per-shader (driver constants + NAK-promoted literals). Always mark `NVK_CBUF_TYPE_SHADER_DATA` slots dirty on shader bind so `c[1]` never points at the previous shader's data.
- **`0023-nouveau-nvk-zcull-conservative-depth-hints.patch`** (backport of upstream Mesa MR `!46195` commit `6d4d60f1`):
  - Propagates `layout(depth_less)` / `layout(depth_greater)` through NAK into `SET_ZCULL_BOUNDS` min/max flags instead of always marking both bounds unbounded when writing `gl_FragDepth`.
- **`0024-nouveau-nvk-zcull-transfer-invalidate.patch`**:
  - Allows `TRANSFER_DST` depth images (e.g., DXVK depth buffers) to allocate ZCULL storage on devices where every transfer/compute queue also supports graphics, invalidating stale ZCULL summaries via an internal `DONT_CARE` pass after depth copies, blits, and resolves.
- **`0025-nouveau-nvk-zcull-max-region-width.patch`** (`nil/zcull.rs`):
  - Clamps `SET_ZCULL_REGION_SIZE` width to the 14-bit hardware limit (`16384`) so `16369..16384`-wide depth targets do not round up to `16416` and fault with `DATA_ERROR INVALID_VALUE`.
- **`0026-nouveau-nvk-dedupe-fermi-compute-cb-bindings.patch`** (`nvk_cmd_buffer.h`, `nvk_cmd_dispatch.c`, `nvk_cmd_draw.c`):
  - Deduplicates Fermi compute `CB0`..`CB15` (`NV90C0`) constant-buffer bindings across consecutive dispatches and invalidates the cache on `nvk_cmd_flush_gfx_state()` (`TODO.md` Step 4b).
- **`0027-nouveau-nvk-fermi-tex-cache-flush-invalidate.patch`** (`nvk_cmd_buffer.c`, `nvk_cmd_dispatch.c`, `nvk_cmd_draw.c`):
  - Always flushes Fermi `TIC`/`TSC` caches in `nvk_cmd_buffer_emit_bound_tex()` (covering in-place descriptor heap updates under unchanged indices) and cross-invalidates Fermi 3D/compute `fermi_tex`/`fermi_su` caches across engine switches.
- **`0028-nouveau-nvk-enable-vulkan-1.4-maxwell-host-image-copy.patch`**:
  - Enables Vulkan `1.4`, `VK_EXT_host_image_copy` (staging-buffer GPU path for tiled Maxwell images), `VK_EXT_device_generated_commands`, and `shaderOutputLayer`/`shaderOutputViewportIndex` (with pre-Maxwell-B GS forwarding emulation, guarded by `state_tmp.ia != NULL`) on `MAXWELL_A+`.
- **`0029-nouveau-nvk-draw-indirect-count-pre-turing.patch`**:
  - Implements `VK_KHR_draw_indirect_count` / `drawIndirectCount` on `MAXWELL_A+` via a cached compute pre-pass + `SET_GLOBAL_RENDER_ENABLE` + existing pre-Turing indirect draw macros.
- **`0030-nouveau-nak-fp64-atomics-maxwell.patch`**:
  - Routes pre-Turing (`SM50`/`SM60`) global/SSBO `float64` atomics through `nir_lower_atomics` CAS loops instead of hitting the SM50 encoder panic, advertising `shaderBufferFloat64Atomics`/`AtomicAdd` and `shaderSharedFloat64Atomics`/`AtomicAdd` on `MAXWELL_A+`.
- **`0031-nouveau-nak-compute-deriv-mode.patch` & `0032-nouveau-nvk-compute-derivatives-maxwell.patch`**:
  - Selects `TexDerivMode::NonDivergent` for compute stages in NAK and advertises `VK_KHR_compute_shader_derivatives` / `VK_NV_compute_shader_derivatives` (`computeDerivativeGroupQuads`/`Linear`) on `MAXWELL_A+`.
- **`0033-nouveau-nvk-fermi-sync-cb-selector.patch`** (`nvk_cmd_dispatch.c`):
  - Fixes **TODO §14**: Fermi (`GF106` / `NVC3`) multi-test hang (`job timeout` / `SCHED_ERROR 0d`) in `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*` and `draw.dynamic_rendering.primary_cmd_buff.indirect_draw.*data_from_compute.*` (pre-existing in `1:26.3.2-1`).
  - On graphics queues, primes `NV90C0` `SET_CONSTANT_BUFFER_SELECTOR_{A,B,C}` with `dev->fermi_cb0_addr` + `WAIT_FOR_IDLE`, then programs the target constant buffer through `NV9097` + `WAIT_FOR_IDLE` before binding on `NV90C0`. Uses `dev->fermi_cb0_addr` instead of `dev->zero_page` (`0x1000`), which triggered deterministic `PAGE_NOT_PRESENT` at `0x0` after ~125–377 distinct bindings.
  - Note: compute-only queues and Maxwell+ are untouched; graphics-queue compute dispatches trade throughput (`46.5k/40.2k disp/s` on `bench_compute_dispatch 10000` vs `~82k/71k disp/s`) for correctness/stability due to the two `WFI`s + subchannel switch per CB bind.
- **Verification on `GF106` (`NVC3`)**:
  - Full `0001`–`0033` queue verified `patch -Np1 --fuzz=0` on `mesa-26.3.2` and packaged cleanly via `makepkg -Cf` (`vulkan-nouveau-aliveos-1:26.3.2-2-x86_64.pkg.tar.zst`).
  - `dEQP-VK.draw.renderpass.indirect_draw.*`: `118/118` supported `PASS` (`0` fail; `indexed_data_from_compute.*` `12/12` ×3, `G1,C1` `2/2`).
  - `dEQP-VK.draw.dynamic_rendering.primary_cmd_buff.indirect_draw.*data_from_compute.*`: `22/22` supported `PASS` (`0` fail). Full `dynamic_rendering.*indirect_draw.*data_from_compute.*`: `36/44` supported `PASS`, zero hangs/faults (8 non-hanging failures all in `partial_secondary_cmd_buff`).
  - `dEQP-VK.compute.pipeline.basic.*`: `74/74` supported `PASS`; `dEQP-VK.compute.pipeline.indirect_dispatch.*`: `36/36` `PASS`.
  - `bench_compute_dispatch 10000` (clean build): `PASS` (`46,526.4 disp/s` no_barrier, `40,162.3 disp/s` with_barrier, `expected 256, got 256`, `97.4%/97.7%` busy, zero kernel errors). Probe build also passed `50000` dispatches (`34.9k/32.8k disp/s`).
  - `bench_count` (scratch): `2000/2000` `PASS` (`batch=1` new pool, clean build); `5000/5000` `PASS` across reuse pool and `batch=10` new pool (probe build).
  - `vk_smoke`: `20/20` `PASS`, `1` skipped (`compute_fp16_ssbo`) — `ALL SMOKE TESTS PASSED`.
  - Installed system ICD (`/usr/lib/libvulkan_nouveau.so`): `vk_smoke` `ALL SMOKE TESTS PASSED`, `G1,C1` `2/2` `PASS`, `bench_compute_dispatch 1000` `PASS` (`43,647.9/41,837.2 disp/s`), zero kernel errors.

---

## [1:26.3.2-6] - 2026-12-15

### Pre-Turing Vertex UBO Constant-Bank Promotion (`0022`)
- `0022-nouveau-nvk-cbuf-promote-vertex-ubo.patch`: on pre-Turing GPUs, promote vertex-shader UBO descriptors to the hardware constant bank when the shader performs at least 16 UBO loads. This amortizes the per-draw descriptor push and replaces global UBO loads with constant-cache loads.
- `vk-vs-heavy64 16 1048576 300 1` improves from `111.4` to `246.0` fps (non-robust `113.0` -> `247.7` fps) with the readback hash unchanged. `vk-stress64` and `vk-draw-storm64` are unchanged because their vertex shaders stay below the threshold.

### Packaging
- `pkgrel` bump (`1:26.3.2-5` -> `1:26.3.2-6`), with `0022` added to `source` and `sha256sums`.

---

## [1:26.3.2-5] - 2026-12-15

### Page-Aligned Image VAs and ZCULL Bind Range (`0021`)
- `0021-nouveau-nvk-page-align-image-va.patch`: align image-plane VAs to the device bind alignment and bind the aligned ZCULL range. nouveau UVMM rejects ranges that are not page-aligned, and depth/stencil planes at 1600x900 end at `0x9c620`, causing `VK_ERROR_UNKNOWN` from `vkBindImageMemory()`.
- Fixes the existing `vk-stress64` and `vk-draw-storm64` crashes at `vkBindImageMemory()`; the full synthetic suite now runs without `vulkan error -13`.

### Packaging
- `pkgrel` bump (`1:26.3.2-4` -> `1:26.3.2-5`), with `0021` added to `source` and `sha256sums`.

---

## [1:26.3.2-4] - 2026-12-15

### Robust Bounded UBO Load Vectorization (`0020`)
- `0020-nouveau-nvk-nak-vectorize-bounded-ubo-loads.patch`: defer `load_global_constant_bounded` lowering until after `nir_opt_load_store_vectorize()`, teach the vectorizer about bounded constant loads, and lower the resulting vector after vectorization. On SM50 the bounded load is emitted as one branch/zero-phi per vector instead of one branch per scalar.
- `vk-vs-heavy64 16 1048576 40 1` (CoD2-style robust vertex shader): vertex instructions `1500` -> `543`, FPS `37.7` -> `111.2` (non-robust `124` instructions / `113.1` FPS). Readback hash `5f9eb3fedcef8383` is unchanged.
- Existing NVK synthetic hashes remain unchanged (`vertex`, `texture_bc1`, `texture_bc3`, `texture_bc1_mip`, `dynamic`, `dynamic_load`).

### Packaging
- `pkgrel` bump (`1:26.3.2-3` -> `1:26.3.2-4`), with `0020` added to `source` and `sha256sums`.

---

## [1:26.3.2-3] - 2026-12-15

### NAK Literal Constants in the Driver Constant Bank (`0019`)
- `0019-nouveau-nak-promote-literals-to-constant-bank.patch`: NAK's legalizer materialized 32-bit literals that cannot be encoded in the 20-bit inline immediate field with `MOV32I`. Promote them to the shader-data constant bank (`c[1]`) using `CBufRef` sources. The pool is deduplicated by value, appended after any NIR constant data at the device cbuf alignment, and bounded by the 64 KiB cbuf offset range; when the range is exhausted, the old materialization path is used.
- Covers the IEEE-754 overflow paths (`copy_alu_src_if_f20_overflow()` / `copy_alu_src_if_i20_overflow()`) and the third `FFMA`/`IMAD` operand. 64-bit sources and SM20/SM32 encodings keep the old path.
- Shader data is reserved in the cbuf map (index 1) when the shader has driver constant data or any literal that NAK can promote, so NAK can append literals without taking a cbuf slot away from shaders that do not need it. `NVK_DEBUG=no_cbuf` disables promotion.
- Measured on GM108 (940M, 3 SMs) with the synthetic `vk-stress` workload at 1600x900: UBO shader `1019` -> `519` instructions and `173` -> `332` fps; 8-layer UBO `25.9` -> `59.8` fps; pure-ALU shader `1506` -> `1006` instructions and `141` -> `182` fps. Readback hashes match the unpatched driver; a compute SSBO test matches CPU `fmaf` exactly.

### Packaging
- `pkgrel` bump (`1:26.3.2-2` -> `1:26.3.2-3`), with `0019` added to `source` and `sha256sums`.

---

## [1:26.3.2-2] - 2026-12-15

### ZCULL Storage Outside the Compressed Image PTE Kind (`0018`)
- `0018-nouveau-nvk-zcull-comp-page.patch`: a ZCULL-eligible depth image carries a per-image ZCULL plane in the same BO as the compressed image. The plane was inheriting the image's compressed PTE kind/page. Align it to the kernel's compressed page and map it through a second VA with `pte_kind = 0`; the image plane stays compressed, the ZCULL storage is uncompressed, and the extra VA is freed with the image.
- Validated on GM108 with a Lutris/Proton/DXVK game: NVK was selected via `VK_DRIVER_FILES`, and the kernel log showed no `zcull`, `fault`, `PGRAPH`, or `channel` messages after the install.

### Packaging
- `pkgrel` set to `1:26.3.2-2`, with `0018` added to `source` and `sha256sums`.

---

## [1:26.3.2-1] - 2026-12-15

### Mesa `26.3.2` Rebase
- Rebased the `vulkan-nouveau-aliveos` patch queue (`0001`–`0017`) onto Mesa `26.3.2`.
- Updated `PKGBUILD` to `pkgver=26.3.2`, refreshed the patch and source checksums, and updated `.SRCINFO`.
- All patches apply with `patch -Np1 --fuzz=0` onto `mesa-26.3.2.tar.xz`.

---

## [1:26.3.1-11] - 2026-12-13

### Maxwell 1 Compression & Wayland Presentation (`0013`–`0017`)
- `0013-nouveau-nvk-enable-maxwell-compression.patch`: enable NVK/NIL image compression when the kernel advertises the local `NOUVEAU_GETPARAM_COMPRESSION` parameter, and read `NOUVEAU_GETPARAM_COMP_PAGE_SHIFT` after `DRM_NOUVEAU_VM_INIT`, so compressed allocations align to the VMM's actual compressed page (`128K` on GM10x, `64K` on GP100+). `NVK_DEBUG=no_compression` disables it for A/B testing.
- `0014-nouveau-nvk-skip-redundant-sync-exec.patch`: make the extra empty `DRM_NOUVEAU_EXEC` error probe opt-in via `NVK_SYNC_ERROR_CHECK`, so the normal fence-wait path issues one ioctl instead of two.
- `0015-nouveau-nvk-page-align-compression.patch`: align compressed allocations to the VMM's compressed page (`128K` on GM10x, `64K` on GP100+), pad the reported image size to one page, and compress sub-page images as well. `NVK_COMPRESS_MIN_KB` bounds the padding waste (default `64`, i.e. at most 2x; `0` compresses every compressible image). Compressed images now also require a dedicated allocation, so apps cannot silently fall back to a non-dedicated allocation and lose compression.
- `0016-nouveau-nvk-wayland-feedback-queue.patch`: move the dma-buf feedback proxy to the display event queue so private-queue roundtrips see `main_device`/tranche events.
- `0017-nouveau-nvk-wayland-cross-gpu-explicit-sync.patch`: skip explicit sync when the compositor's display device differs from the client. Prefer the compositor `SCANOUT` tranche, then `main_device`, then the first sampling tranche; the cross-GPU release timeline falls back to implicit sync instead of stalling.

### Packaging
- `pkgrel` bump (`1:26.3.1-10` -> `1:26.3.1-11`), with the new patches added to `source` and `sha256sums`.

---

## [1:26.3.1-10] - 2026-12-08

### Packaging
- Maintenance `pkgrel` rebuild bump (`1:26.3.1-9` -> `1:26.3.1-10`) synced across GitHub and AUR (`provides` updated to `1:26.3.1-10`).

---

## [1:26.3.1-9] - 2026-12-08

### Fixed & Changed
- `0012-nouveau-nvk-fermi-tex-pool-and-flush.patch`:
  - Program Fermi compute (`NV90C0`, `< KEPLER_COMPUTE_A`) `SET_TEX_HEADER_POOL` and `SET_TEX_SAMPLER_POOL` in `nvk_queue.c` + `INVALIDATE_{TEXTURE_HEADER,SAMPLER}_CACHE_NO_WFI` in `nvk_cmd_dispatch.c` instead of Kepler `NVA0C0` methods.
  - Emit `TSC_FLUSH` (`0x1330`) and `TIC_FLUSH` (`0x1334`) in `nvk_cmd_buffer_emit_bound_tex()` whenever descriptor slot bindings change.

### Testing & Documentation
- Added `validate_dispatches()` correctness gate to `testing/bench_compute_dispatch.c`, expanded `testing/vk_smoke.c` with `comp_fp16_{fetch,fetch_fixed,ssbo}` and `comp_globalid` compute tests, added `testing/cl_bench.py` / `testing/cl_dnn_upscale.py` and `EXPERIMENT-disable-descriptor-cache.patch`, and recorded Rusticl / upscaler / `TIC`/`TSC` findings in `TODO.md`.

## [1:26.3.1-8] - 2026-12-07

### Performance
- `0011-nouveau-nvk-conditional-fermi-drains-and-descriptor-cache.patch`:
  - Eliminated unconditional per-dispatch `NV9097 WAIT_FOR_IDLE`, `NV90C0 WAIT_FOR_IDLE`, `INVALIDATE_CONSTANT_BUFFER_CACHE(THRU_L2_TRUE)`, and `INVALIDATE_SHADER_CACHES(.flush_data=TRUE)` stalls in `nvk_cmd_dispatch_fermi_setup()` (`nvk_cmd_dispatch.c`).
  - Gated 3D `NV9097 WAIT_FOR_IDLE` on `!cmd->state.gfx.fermi_cb0_dirty` (only on 3D->compute transitions), cached static `0x90c0` shader state (`fermi_last_shader`), and switched per-dispatch cache invalidation to `NV90C0 INVALIDATE_SHADER_CACHES_NO_WFI` (leaving full `WFI` + `FLUSH_DATA` to explicit Vulkan barriers).
  - Added per-command-buffer `TIC`/`TSC` (`fermi_tex`) and `SU` (`fermi_su`) descriptor caching in `nvk_cmd_buffer_emit_bound_tex()` / `nvk_cmd_buffer_emit_bound_su()` (`nvk_cmd_buffer.h`, `nvk_cmd_buffer.c`, `nvk_cmd_draw.c`, `nvk_cmd_dispatch.c`), deduplicating redundant descriptor emissions across both compute dispatches and 3D draws.
  - Added `testing/bench_compute_dispatch.c` (`10,000` compute dispatches in 1 command buffer): improved throughput **2.16x** without barriers (`20,711 -> 44,681 disp/s`, `482.8 -> 223.8 ms`) and **1.93x** with `COMPUTE -> COMPUTE` SSBO barriers (`18,982 -> 36,647 disp/s`, `526.8 -> 272.9 ms`).
  - Verified zero regressions across `testing/vk_smoke`, `testing/d3d11_smoke.exe` (DXVK 1.10.3), `glmark2` (`Zink/NVK`: `ideas 717`, `shadow 872`, `terrain 94 FPS`), and `dEQP-VK` (`compute.pipeline.basic.*` `74/81`, `indirect_dispatch.*` `36/36`, `image.load_store.with_format.{2d,2d_array,cube,3d,buffer}.*`, `image.atomic_operations.add.2d.*` `8/126`, `push_constant.*` `61/65`, `indirect_draw.indexed_data_from_compute.indirect_draw.*` `4/4`, all `0` failed).

## [1:26.3.1-7] - 2026-12-03

### Fixed
- `0010-nouveau-nak-SM20-lower-al2p-to-iadd-on-Fermi.patch`:
  - Lower `nir_intrinsic_al2p_nv` to `b.iadd(offset, addr, 0)` on `SM20`/`SM21` (`self.sm.sm() < 30`) in `nak/from_nir.rs` because Fermi lacks Kepler's `AL2P` (`SM20Unit::Tex, 0x3`) instruction (`ILLEGAL_INSTR_ENCODING` MP trap). Fixes all 3 `dEQP-VK.pipeline.monolithic.vertex_input.max_attributes.query_max_attributes.*` failures (`8,574/13,296` passed, `0` failed).

## [1:26.3.1-6] - 2026-12-03

### Added
- `0006-nouveau-nvk-nak-Fermi-compute-3D-CB0-indirect-dispat.patch`:
  - Fermi compute (`0x90c0`) support, 3D `CB0` restoration after compute dispatches (`fermi_cb0_dirty`), `NVK_MME_LAUNCH_GRID_INDIRECT` indirect dispatch macro, and `SM20` lowering fixes.
- `0007-nouveau-nvk-nak-Fermi-conformance-fixes-storage-image.patch`:
  - Fermi Vulkan 1.0/1.1 conformance fixes, storage image (`fermi_su`) & `array_stride_256B` scaling, 256B texel buffer alignment, `SM20` `image_load`/subgroup fixes, and feature gating for unsupported Kepler+ capabilities.
- `0008-nouveau-nvk-nak-Fermi-3D-storage-image-z-tiling.patch`:
  - Software 3D z-tiling for Fermi 3D storage images and atomics (`dEQP-VK.image.load_store.with_format.3d.*` 39/78 passed, 0 failed; `dEQP-VK.image.atomic_operations.add.*` 64/782 passed, 0 failed).
- `0009-nouveau-nvk-enable-Fermi-by-default-without-opt-in-e.patch`:
  - Expose Fermi (`GF106M` / `FERMI_A`+) by default without requiring `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1` while preserving the non-conformant driver warning.
- Added [CTS_STATUS.md](CTS_STATUS.md) and [GAMES.md](GAMES.md).

### Testing
- Expanded `testing/vk_smoke.c` to 17 tests (including `instanced_divisor`, `instanced_divisor_u32`, `sampler_lod_cts`, `zink_shader_object`) and updated `testing/Makefile` `check` target (`17/17` passing without `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`).
- Verified DXVK 1.10.3 (`testing/d3d11_smoke.exe`) under Wine (`PASS` without `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`).

## [1:26.3.1-5] - 2026-11-25

### Fixed
- `0005-nouveau-nak-SM20-place-oDepth-immediately-after-colo.patch`:
  - Fix Fermi (`SM20`) fragment shader `oDepth` (`gl_FragDepth`) register placement in `nak/from_nir.rs` so `oDepth` immediately follows the last color output when `writes_sample_mask` is false (Kepler+ `SM30+` pads for `oMask`, Fermi does not). Fixes corrupted depth writes when Dolphin runs with Fast Depth Calculation unchecked.
- CI: Extract matching version notes from `CHANGELOG.md` into GitHub Release bodies.

### Testing
- Expanded `testing/vk_smoke.c` with `m2mf_blocklinear_64x64`, `graphics_bc1`, and `graphics_frag_depth` (all passing).

## [1:26.3.1-4] - 2026-11-25

### Fixed
- `0004-nouveau-nvk-Fermi-NV9039-M2MF-fill-update-and-subcha.patch`:
  - Route `nvk_cmd_fill_memory_ce` and `nvk_CmdUpdateMemoryKHR` through `NV9039` (`M2MF`) on Fermi (`cls_eng3d < KEPLER_A`), fixing `ce0: DISPATCH_ERROR [ILLEGAL_MTHD]` in Dolphin.
  - Handle `SUBC_NV9039` in `nvk_cmd_flush_wait_dep`, `nvk_event`, and `nvk_query_pool` (fixing `Unknown subc` assertion in Dolphin).
  - Emit `WFI` before 3D CB0 state restoration in `nvk_cmd_dispatch_fermi`.

## [1:26.3.1-3] - 2026-11-25

### Added
- `0001-nouveau-nvk-nak-initial-Fermi-NVC3-SM20-bring-up.patch`: Initial Fermi (`NVC3`, `SM20`/`SM21`) NAK shader emission and NVK `0x9097` bring-up.
- `0002-nouveau-nvk-nak-Fermi-bound-textures-and-NV9039-M2MF.patch`: Bound `TIC`/`TSC` descriptor lowering and `NV9039` (`M2MF`) copy engine support.
- `0003-nouveau-nvk-nak-Fermi-compute-dynamic-tex-txs-and-SU.patch`: `0x90c0` Fermi compute dispatch, dynamic texture array waterfall + `txs`/`txq`, 8-slot `SU` storage images and `VkBufferView` (`fermi_su`), and 3D-after-compute cache/CB0 restoration.
- `testing/`: Standalone Vulkan (`vk_smoke.c`) and DXVK 1.10.3 (`d3d11_smoke.c`) regression suites with precompiled SPIR-V shader headers.
- Aligned package version (`epoch=1`, `pkgver=26.3.1`, `pkgrel=3`) with Arch Linux `extra/vulkan-nouveau`.
