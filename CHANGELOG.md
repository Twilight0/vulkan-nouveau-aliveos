# Changelog

All notable changes to **vulkan-nouveau-aliveos** will be documented in this file.

---

## [Unreleased] - 2026-12-16

### Pre-Volta Uniform-If Reconvergence Elision and Jump Threading (`0023`)
- `0023-nouveau-nak-elide-uniform-if-sync-and-thread-jumps.patch`: drops the `SSY`/`SYNC` reconvergence pair around an `if` whose arms NIR marks non-divergent, since a uniform condition never diverges. On Maxwell this removes the `SSY` instruction, the `NOP` NAK emits after every exec-latency op, and turns the arm-exit `SYNC` into a plain branch that the jump-threading pass can fold.
- Runs NAK's existing jump-threading and fall-through pass on pre-Volta shaders too: the CFG rewriter learns about `Sync`/`Brk`/`Cont` edges, trivial-block threading skips non-`Bra` terminators, and the pass iterates to a fixed point and always performs fall-through conversion.

### Post-RA GPR Copy Propagation (`0024`)
- `0024-nouveau-nak-post-ra-mov-prop.patch`: adds `opt_mov_prop` after `lower_copy_swap`, which forwards scalar GPR copies and constant aliases within each basic block, drops self and no-op moves, and uses CFG liveness (including the implicit fragment and geometry output registers live at `Exit`) to delete moves whose destinations are dead.
- Synthetic shaders on GM108, identical readback hashes: `vk-dense` 1257 -> 691 instructions, `vk-branch` 911 -> 485, `vk-dense2` 418 -> 258, `vk-loop` 157 -> 127.

### Conservative Depth Hints for ZCULL Bounds (`0025`)
- `0025-nouveau-nvk-zcull-conservative-depth-hints.patch`: backports upstream Mesa `6d4d60f1` ("nvk,nak: Use conservative depth hints for zcull", MR 46195). `layout(depth_less)` and `layout(depth_greater)` propagate from NIR through `nak_shader_info` into the `z_min_unbounded_enable` and `z_max_unbounded_enable` flags of `SET_ZCULL_BOUNDS`.
- A fragment shader that writes `gl_FragDepth` with a known direction no longer marks both ZCULL bounds unbounded; only the bound it can actually move is.

### Constant Copy CSE Before Scheduling (`0026`)
- `0026-nouveau-nak-constant-copy-cse.patch`: `legalize()` gives every immediate that does not fit an instruction encoding its own copy. A shader that folds the same constant into many instructions presents the pre-RA list scheduler with hundreds of copies that it hoists to the top of the block, inflating the live register count and pushing the scheduler into its register-pressure mode. Identical unpredicated copies of an immediate within a block are merged so the scheduler sees one copy per constant.
- Synthetic checks on GM108 (800x450, warm clocks), identical readback hashes: 500-FFMA dependent-chain shader 784 -> 999 FPS and 24 instead of 32 GPRs, `vk-dense` 263 -> 380 FPS, discard 8-layer 173 -> 238 FPS. A 24-light shader with few repeated constants is unchanged (1062 vs 1145 FPS is run-to-run noise at 32 GPRs).

### NAK Pass Gating by Generation (`0031`)
- `0031-nouveau-nak-gate-new-passes-by-sm.patch`: `opt_copy_cse`, `opt_mov_prop`, `opt_jump_thread` and `opt_crs` run only on Maxwell 1 and newer, where they were measured; Fermi and Kepler keep the pipeline they were tested with. Head-to-head over `vk-stress64`, `vk-dense`, `vk-loop` and `vk-gr-stress64`: identical hashes, medians within run-to-run noise.

### ZCULL Maximum Region Width (`0030`)
- `0030-nouveau-nvk-zcull-max-region-width.patch`: never programs a ZCULL region wider than 16384 pixels, the 14-bit register limit. Rounding a 16369..16384 pixel wide image up to the alignment asked for 16416 and the GM108 answered `DATA_ERROR INVALID_VALUE`; the image is covered exactly instead. Unclamped build faults at 16369/16384, clamped build clean with exact depth readback.

### ZCULL Across Transfer-Written Depth (`0029`)
- `0029-nouveau-nvk-zcull-transfer-invalidate.patch`: depth images with `TRANSFER_DST` usage (every queue family that can copy can also render here) now get a ZCULL plane, and every transfer into the depth aspect is followed by an internal `DONT_CARE` render pass that discards the stale summaries. Stencil x depth x ZCULL probe, 4 seeds, D32 model-checked and D24 hashed, with and without transfer writes: ZCULL on vs forced off identical, no mismatches; the build without it shows the stale-depth row.
- Without this, DXVK-style depth buffers (`DEPTH_STENCIL_ATTACHMENT | TRANSFER_SRC | TRANSFER_DST`) never got ZCULL storage, so every region was emitted empty.

### NIR Dump and Replay Tooling (`0027`)
- `0027-nouveau-nvk-nir-dump-and-replay.patch`: adds a `nak-replay` build-tree executable that reads NIR dumps and runs them through NAK offline.
- Debug aid in `nvk_shader.c`: when the directory `/tmp/nvk-dump-nir` exists, the pre-NAK NIR of every compiled shader is written there (checked once per process, at most 4096 shaders). The dump header is read field by field so dumps from the 32-bit driver can be replayed, and NIR dumps are architecture-specific, so replay 32-bit dumps with a 32-bit build.

### Packaging
- `pkgrel` bumps `1:26.3.2-1` -> `1:26.3.2-9` across 8 commits, each adding its patch to `source` and `sha256sums`.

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
