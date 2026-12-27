# `deqp-vk` Indirect Draw Hang Report (2026-12-25)

## 1. Environment

- **Machine:** Dell XPS L702X, NVIDIA GeForce GT 555M (`GF106M` / Fermi)
- **Kernel:** `6.18.68-x64v2-xanmod1` (`nouveau(OE)`)
- **Package Under Test:** `vulkan-nouveau-aliveos-1:26.3.2-2-x86_64.pkg.tar.zst` (built `2026-12-25 12:25`, notably including `0029-nouveau-nvk-draw-indirect-count-pre-turing.patch` and `0028`–`0032`)
- **Triggering Command (`PID 315404`):**
  ```bash
  /usr/lib/vulkancts/deqp-vk \
    --deqp-archive-dir=/usr/lib/vulkancts \
    --deqp-log-filename=/tmp/deqp_indirect.qpa \
    -n dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*
  ```

---

## 2. What Happened

1. **GPU Channel Hang (`12:35:58`):**
   `deqp-vk` (PID `315404`) hung the GPU on channel 11 with **no preceding `PGRAPH` trap or page fault**—the hardware simply stopped making forward progress until the job timed out:
   ```text
   nouveau 0000:01:00.0: deqp-vk[315404]: job timeout, channel 11 killed!
   ```
2. **Fermi FIFO Runlist Wedged (`12:36:08` onward):**
   Killing channel 11 wedged the Fermi FIFO runlist, causing:
   - `nv50_runl_wait` / `nvkm_runl_preempt_wait` 10-second timeouts during `deqp-vk` channel/object teardown (`nouveau_abi16_ioctl_del` and `nouveau_abi16_ioctl_channel_free`).
   - `nouveau 0000:01:00.0: fifo: SCHED_ERROR 0d []`.
   - `swaync[1444]: job timeout, channel 7 killed!` at `12:36:12`.
3. **Why the Desktop Became Unresponsive:**
   - **Display commit stalls:** `qtile` (PID `758`) stayed alive (`do_epoll_wait`, IPC still responded `"2"`), and `nouveau-dkms`'s fence-timeout guard prevented a permanent `D`-state deadlock on Qtile—but every atomic display commit stalled waiting on the fence timeout before releasing (`nouveau 0000:01:00.0: drm: atomic commit fence wait timed out on plane base-0; releasing fence`).
   - **`D`-state pileup:**
     - `deqp-vk` (`315404`) stuck in `nv50_runl_wait` (`D` state) during teardown.
     - `vivaldi-bin` (`317488`) and `vulkaninfo` (`317720`) stuck in `D` state inside `nvkm_chan_insert`.
     - ~16 `kworker/u33:*` (`ttm`) workers and `kworker/u32:3` (`315452`) stuck in `D`/`D<` state.
4. **Ruled Out:**
   - **PCIe link drop:** `01:00.0` `COMMAND=0407` and `BAR0=d4000000` remained intact.
   - **OOM / swap thrashing:** `5.3 GiB` used / `10 GiB` available out of `15 GiB` RAM.

---

## 3. Post-Reboot Investigation Leads

1. **Check `0029-nouveau-nvk-draw-indirect-count-pre-turing.patch` & Fermi `indirect_draw`:**
   - The hang occurred specifically in `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*` right after building `1:26.3.2-2` (which introduced `0029-nouveau-nvk-draw-indirect-count-pre-turing.patch`, `0028`, `0030`–`0032`).
   - Because there was no `PGRAPH` trap/MMU fault—only a silent hang until `job timeout`—check:
     - Whether the indirect draw / `indexed_data_from_compute` path on Fermi (`NVC0`/`GF106M`) emits an invalid `MME`/macro loop, unaligned/corrupt indirect draw count/argument read, or missing `WFI`/barrier between the compute dispatch and the indirect `DRAW_INDEX` / `MME` fetch.
2. **Isolate future `indirect_draw` CTS runs:**
   - Run `dEQP-VK.draw.renderpass.indirect_draw.indexed_data_from_compute.*` one subcase at a time (or with `qtile` stopped from a TTY) to pinpoint the exact failing test case without wedging the live desktop.
