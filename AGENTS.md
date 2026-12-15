# vulkan-nouveau-aliveos Agent Instructions

## 1. Mandatory Pre-Commit & Packaging Hygiene

- **Always sync `PKGBUILD` & `.SRCINFO` before committing:** Run `updpkgsums && makepkg --printsrcinfo > .SRCINFO` whenever any patch (`0001`–`00xx`) or the Mesa tarball changes.
- **Clean `src/build` on every `pkgver` bump:** Always build with `makepkg -C` (fresh `$srcdir`) when bumping Mesa versions (e.g. `26.3.1 -> 26.3.2`) so `meson setup` never silently reuses a stale `src/build` from the old tarball.
- **Verify `--fuzz=0` patch queue:** All patches in `source=()` must apply cleanly with `patch -Np1 --fuzz=0` onto the upstream Mesa tarball.
- **Clean `pkgrel` on new `pkgver`:** Reset `pkgrel=1` when releasing a new upstream Mesa `pkgver` (e.g. `1:26.3.2-1`).
- **No stray artifacts:** Never commit `scratch/`, `tmp/`, `pkg/`, `src/`, `mesa-*.tar.xz`, or built `*.pkg.tar.zst` files; check `git status` before committing.

## 2. Fermi (`SM20`) & Maxwell 1 (`SM50`) Cross-Generation Safety

- **Strict SM gating in NAK:** Gate `SM50+`-only instruction/constant-bank optimizations explicitly (e.g. `self.sm() < 50` keeps the `SM20`/`SM32` path untouched) so Fermi (`NVC3` / `GF106` / `GF108`) never regresses.
- **Strict UVMM / alignment discipline:** Keep image-plane and ZCULL VAs aligned to the device bind/compressed-page alignment (`NOUVEAU_GETPARAM_COMPRESSION` `0x1000` / `COMP_PAGE_SHIFT` `0x1001`).

## 3. Release, AUR & Work Queue

- **AUR sync:** When tagging a release (e.g. `v26.3.2-1`), copy `PKGBUILD`, `.SRCINFO`, and all `00*.patch` files to `~/Projects/aur-vulkan-nouveau-aliveos`, commit, and push `master` to `ssh://aur@aur.archlinux.org/vulkan-nouveau-aliveos.git`.
- **Verify CI before announcing:** Confirm the `Build Arch Linux Package` GitHub Actions workflow is green before announcing a release.
- **Work queue & file safety:** Update `TODO.md` + `/home/twilight/Projects/NOUVEAU.md` after milestones. Never delete duplicate or untracked files automatically without explicit user confirmation.
