# vulkan-nouveau-aliveos

AliveOS patched `vulkan-nouveau` (Mesa NVK + NAK) package targeting **Vulkan 1.0/1.1 support on NVIDIA Fermi (`GF100`–`GF119`, `SM20`/`SM21`)**, structured cleanly on top of official Mesa `26.3.1` tarballs and matching Arch Linux's `vulkan-nouveau` (`1:26.3.1-3`) version for easy rebasing.

Designed as a standalone companion to [`mesa-aliveos`](https://github.com/Twilight0/mesa-aliveos) and [`nouveau-dkms`](https://github.com/Twilight0/nouveau-dkms), keeping Rust and `rust-bindgen` build dependencies isolated from `mesa-aliveos` with zero file overlap.

## What Is Implemented

- **NAK Pass Gating by Generation (`0031`):**
  - Runs the newer NAK passes only on Maxwell 1 and newer, where they were measured; Fermi and Kepler keep their tested pipeline.
- **ZCULL Maximum Region Width (`0030`):**
  - Clamps the programmed ZCULL region to 16384 pixels wide so very wide depth images no longer ask the hardware for 16416 and trip `INVALID_VALUE`.
- **ZCULL Across Transfer Writes (`0029`):**
  - Depth images with transfer-destination usage get a ZCULL plane, and transfers into depth are followed by an internal pass that discards stale summaries, so later passes no longer cull against gone depth values.
- **NIR Dump and Replay (`0027`):**
  - Adds a `nak-replay` build-tree executable that runs dumped NIR shaders through NAK offline, and a debug aid that writes each compiled shader's pre-NAK NIR to `/tmp/nvk-dump-nir` when that directory exists.
- **Constant Copy CSE (`0026`):**
  - Merges identical immediate copies within a block before the pre-RA list scheduler runs, so it no longer hoists hundreds of copies, inflates live registers and serializes independent dependence chains.
- **Conservative Depth Hints for ZCULL (`0025`):**
  - Backports upstream Mesa `6d4d60f1` (MR 46195): `layout(depth_less)` and `layout(depth_greater)` now reach `SET_ZCULL_BOUNDS`, so a depth-writing shader only unbounds the ZCULL bound it can actually move.
- **Post-RA Copy Propagation (`0024`):**
  - Adds `opt_mov_prop` after `lower_copy_swap`: forwards scalar GPR copies and constant aliases within each block, drops no-op moves, and deletes moves whose destinations are dead across the CFG.
- **Uniform-If Reconvergence Elision (`0023`):**
  - Drops the pre-Volta `SSY`/`SYNC` pair around an `if` whose arms NIR marks non-divergent, and runs NAK's jump-threading and fall-through pass on pre-Volta shaders as well.
- **NAK `SM20`/`SM21` Shader Emission (`0001`):**
  - Fermi `SM20`/`SM21` instruction encoding (`encode_sm20_shader`), 8-instruction 64-byte block packing without Kepler software scheduling words, and `SM20` legalization/lowering fixes.
- **Vertex UBO Constant-Bank Promotion (`0022`):**
  - On pre-Turing GPUs, promotes vertex-shader UBO descriptors with at least 16 UBO loads into the hardware constant bank, amortizing the per-draw descriptor push and avoiding global UBO load latency.
- **Page-Aligned Image VAs (`0021`):**
  - Aligns image-plane VAs to the device bind alignment and binds the aligned ZCULL range, fixing `vkBindImageMemory()` `VK_ERROR_UNKNOWN` on depth/stencil images at 1600x900 and similar sizes.
- **Robust Bounded UBO Load Vectorization (`0020`):**
  - Defers bounded constant-load lowering until after NIR load/store vectorization and adds the bounded intrinsic to the vectorizer. On SM50 the resulting vector load is lowered with one predicate/branch instead of one per scalar component; `vk-vs-heavy` robust vertex shader falls from 1500 to 543 instructions and reaches non-robust throughput.
- **NAK Literal Constant Promotion (`0019`):**
  - Promotes 32-bit literals that cannot be encoded in the inline immediate field to the driver constant bank (`c[1]`), removing the `MOV32I` materialization from every consumer on SM50+ encodings. The pool is deduplicated and bounded by the cbuf offset range, with the old path as fallback.
- **NVK `0x9097` 3D & `0x9039` M2MF Copy (`0001`–`0002`):**
  - Lowers the `nvk_physical_device` chipset gate to `FERMI_A` (guarded by `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`), adapts `0x9097` 3D state and `SPH`, and implements `NV9039` (`M2MF`) buffer/image copies.
- **Bound Descriptors & `0x90c0` Fermi Compute (`0002`–`0003`):**
  - Bound `TIC`/`TSC` descriptor lowering (`nvk_bound_tex_map`), `BIND_TIC`/`BIND_TSC` emission, dynamic descriptor array waterfall loops (`emit_fermi_tex_waterfall`), and `txs`/`txq` support.
  - `FERMI_COMPUTE_A` (`0x90c0`) compute dispatch (`nvk_cmd_dispatch_fermi`), `NV90C0_SET_SHADER_LOCAL_MEMORY_E` + `CRS_SIZE` handling, and 3D-after-compute constant buffer / shader cache restoration.
  - 8-slot hardware `SU` surface binding (`SULD`/`SUST`, `nvk_bound_su_map`) for both storage images and `VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER` (`nvk_buffer_view`).

- **Maxwell 1 Compression & Wayland Presentation (`0013`–`0017`):**
   - Enables NVK image compression when the kernel advertises `NOUVEAU_GETPARAM_COMPRESSION`, reads the compressed page shift after `DRM_NOUVEAU_VM_INIT` so allocations align to the VMM's actual page (`128K` on GM10x, `64K` on GP100+), pads sub-page images up to one page (`NVK_COMPRESS_MIN_KB`, default `64`), and requires a dedicated allocation for compressed images. The extra sync-exec error probe is opt-in (`NVK_SYNC_ERROR_CHECK`).
   - Moves the Wayland dma-buf feedback proxy to the display queue and falls back to implicit sync when the compositor runs on a different GPU, so the cross-GPU release timeline does not stall.

## Status & Verification

Tested on NVIDIA GeForce GT 555M (`GF106M` / `NVC3`, `SM21`) with `nouveau-dkms` and `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`:

- **Native Vulkan (`testing/vk_smoke`):** 8/8 tests passing (linear/optimal draws, `NV9039` copy, textured draw, indexed UBO draw after compute, `0x90c0` compute SSBO, dynamic texture array + `textureSize()`, storage image `imageStore` and `imageLoad`+`imageStore`), zero `nouveau` kernel faults.
- **DXVK 1.10.3 (`testing/d3d11_smoke.exe` under Wine 11.22):** `D3D11CreateDevice` (`FL 11_0`), `ClearRenderTargetView`, `Draw` (`vs_4_0` + `ps_4_0`), and `Dispatch` (`cs_5_0` `RWStructuredBuffer` UAV) all passing, zero `nouveau` kernel faults.
- **`vkcube --wsi wayland`:** Renders cleanly at ~102 FPS, zero kernel faults.
- **Known Work in Progress:** Mesa Zink (`glxgears`) and `mpv --vo=gpu-next --gpu-api=vulkan` still hit GPU faults under investigation.

## Building & Installing

```bash
makepkg -si
```

Runtime usage on Fermi requires opting in to the non-conformant driver flag:

```bash
NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1 vulkaninfo --summary
```

## Test Suite (`testing/`)

The `testing/` directory contains standalone regression suites for both native Vulkan and DXVK 1.10.3:

```bash
cd testing
make vk_smoke
NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1 ./vk_smoke
```

To build and run the D3D11 DXVK 1.10.3 test (requires `mingw-w64-gcc`, `wine`, and `dxvk-1.10-bin`):

```bash
cd testing
make d3d11_smoke.exe
NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1 WINEDLLOVERRIDES="dxgi,d3d9,d3d10core,d3d11=n" wine ./d3d11_smoke.exe
```

## Companion Projects

- [`nouveau-dkms`](https://github.com/Twilight0/nouveau-dkms) — out-of-tree Nouveau kernel driver with Fermi reclocking, VBlank sync, and `VM_BIND` / `EXEC` syncobj uAPI
- [`mesa-aliveos`](https://github.com/Twilight0/mesa-aliveos) — Gallium OpenGL and VA-API drivers with Nouveau VP4/Fermi fixes
