# Games Compatibility

## Wine/Proton

**Arch Linux – Proton & Wine ecosystem**

| Source | Package(s) | What it provides | Typical use |
|--------|-----------|------------------|-------------|
| **Official repos** (`extra`, `multilib`) | `wine`<br>`wine-staging`<br>`wine-mono`<br>`wine-gecko`<br>`steam` (includes Valve’s official Proton) | Full Windows‑API implementation (32‑bit & 64‑bit). `wine-staging` adds experimental patches. `wine-mono` / `wine-gecko` supply .NET and HTML support. `steam` ships the upstream Proton binaries (currently Proton 7.x). | General Windows applications; gaming via Steam/Proton. |
| **AUR – custom Proton builds** | `proton-ge-custom-bin`<br>`protonup-qt` (helper)<br>`proton-launcher`<br>`protonlaunch` | **Proton‑GE** – community‑patched Proton with extra game‑specific fixes. `protonup-qt` lets you download/manage Proton‑GE (and other Proton versions) directly into your Steam/Lutris prefixes. `proton‑launcher`/`protonlaunch` are tiny wrappers to start a Windows exe with a selected Proton version from the command line. | When you need newer patches than the Steam‑provided Proton, or want to run non‑Steam games via Proton. |
| **AUR – Wine‑based hybrids** | `wine-dwproton`<br>`dwproton-bin`<br>`wine-valve` | Packages that combine Wine with specific Proton patches (e.g., “DW‑Proton” for compatibility with certain titles). | Niche cases where a particular game works better with a Wine + Proton mix. |
| **AUR – helpers / managers** | `bottles` (AUR variant)<br>`lutris` (AUR) | GUI front‑ends for creating and managing Wine/Proton prefixes, installing runtimes, applying tweaks. | Easier handling of per‑game configurations. |
| **AUR – other related tools** | `proton-mail`, `proton-drive-*`, `lumo-bin` | Community wrappers for Proton‑AG services (mail, drive, VPN). Not related to gaming. | If you need Proton’s privacy suite on Arch. |

### Installing the basics

```bash
# Enable the multilib repo in /etc/pacman.conf if not already
sudo pacman -Syu
sudo pacman -S wine wine-staging steam   # official packages

yay -S proton-ge-custom-bin   # gets the latest Proton‑GE build
yay -S protonup-qt           # optional GUI to switch versions
```

Or manually (no AUR helper):

```bash
git clone https://aur.archlinux.org/proton-ge-custom-bin.git
cd proton-ge-custom-bin
makepkg -si          # builds and installs the package
```

### Running **Heroes & Generals (revival)** with the NVK‑Fermi driver

* **Do not use current Proton / DXVK 2.x.** DXVK 2.x requires Vulkan 1.3 and VKD3D-Proton requires D3D12-class features; neither works on Fermi. Use **DXVK 1.10.x** (D3D9/10/11 over Vulkan 1.1), as shipped with Proton 7.x / Proton-GE 7-x, or install `dxvk-1.10-bin` into a plain Wine prefix (the method verified in `testing/d3d11_smoke.exe`: Wine 11.22 + DXVK 1.10.3).
* The driver must be enabled explicitly: `NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`.
* Whether Heroes & Generals (revival) actually runs is **untested**. It is a D3D11 title, so DXVK 1.10.x is the right layer, but expect rendering bugs (see `CTS_STATUS.md`: intermittent instancing/divisor failures, no 3D storage images).

Plain Wine prefix with DXVK 1.10.x (verified approach):

```bash
export NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1
export WINEPREFIX=~/.wine-hag
winecfg                                  # create prefix
# copy DXVK 1.10.x x64/*.dll -> $WINEPREFIX/drive_c/windows/system32
#      DXVK 1.10.x x32/*.dll -> $WINEPREFIX/drive_c/windows/syswow64
WINEDLLOVERRIDES="dxgi,d3d9,d3d10core,d3d11=n" wine /path/to/game.exe
```

Steam (Proton 7.x) per-game launch option:

```bash
NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1 %command%
```

and pick "Proton 7.0-x" under Properties → Compatibility. Do not set `PROTON_USE_WINED3D=1`: it replaces DXVK with WineD3D (OpenGL) and bypasses this driver.

> Note: package names in the tables above come from a web search and were not verified against the AUR; check with `yay -Ss` / `pacman -Ss` before relying on them.

### Quick take‑away

* **Official repo** gives you the stable, tested Wine + Steam + Proton combo.
* **AUR** provides newer or customized Proton builds (GE) and helper tools to manage multiple versions.
* For the NVK‑Fermi driver, **stick to the Proton version that ships DXVK 1.10.x (Proton 7)** or a matching Proton‑GE build; newer Proton releases will likely refuse to start on this hardware.

---

*This section records the Arch‑specific Wine/Proton landscape relevant for running games on the `vulkan-nouveau-aliveos` driver.*
