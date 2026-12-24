# QuetzUI

A self-contained, controller-first UI replacement addon for **FINAL FANTASY XI** under **Windower 4**.

- Zero edits to FFXI, PlayOnlineViewer, or Windower core files — everything lives inside `addons\QuetzUI\`.
- Prebuilt 32-bit DLLs (`libs\_QuetzUI.dll` and `libs\_QuetzUI_ui.dll`) are included so **no Visual Studio or build tools are required** to install.
- Hot-reloadable architecture: UI updates apply live via `//lua reload QuetzUI` or `//quetz hotreload`.

## Features

- **QuetzUI Mode (`F10`)**: Hides the legacy FFXI UI and intercepts controller buttons/triggers (left/right sticks pass through for movement & camera). Toggle OFF anytime to restore the legacy UI and hide all QuetzUI overlays cleanly.
- **Target Reticles, Soft-Targeting & Context Action Menu**: Live 3D-projected reticles, cycle with `LB`/`RB` or `Tab`, open bottom-left action menu (Magic, JA, WS, Items, Trusts, Engage/Talk/Check/Follow/Assist).
- **Custom Macro Bars (`F8`)**: 10 sets × CTRL/ALT (`LT`/`RT`) × 10 slots at the top of the screen with smart auto-macro targeting (`<me>`, `<stpc>`, `<t>`).
- **Persistent HUD**: Bold fantasy-font Party List (`F6`), Buffs & Timers, Recast Bars, Cast Time Bar, and a focused Special-Ability Battle Log (adjustable hold time).
- **Modifiable Main Menu (`F5` / `-` / `Start` / `Y`)**: Reorder, hide, or add custom commands directly with controller (`X` for Edit Mode).
  - **Equipment & GearSwap Set Architect**: 4×4 grid, live full item stats inspector (`[EQUIPPED]` / `[PREVIEW]`), Inv + Wardrobes 1–8 picker, auto-return to grid on equip, enchanted item use (`Y`), and live GearSwap set export/equip.
  - **GearSwap Modes**: Dynamically loads available `gs c` commands and stance/tier modes for your active job.
  - **Mounts**: Instant dismount when mounted; searchable callable mount picker when unmounted.
  - **Trusts, Magic, Abilities, Items, Macros, Status, Map**: Full controller (`A` confirm, `B` cancel, `X`/`Y`/`LB`/`RB`) and software mouse cursor support.
- **Minimap & Full Map (`F4`)**: FFXIDB-style circular or square radar (scroll to zoom, drag to move, double-click for Full Map, click dots to target) with `PC`/`NPC`/`Mob` toggles, optional rotation, exact `map.ini` floor/coordinate projection, and 4-tier map loading: PNG/FFXIDB overrides (`data/maps/png/` or `plugins/FFXIDB/map/maps/`) > Remapster HD DATs > Wiki-Annotated DATs > XIPivot / Client DATs.

## Keybinds

| Key / Button | Action |
|---|---|
| `F10` | Toggle QuetzUI Mode ON/OFF (hide/restore legacy UI & all overlays) |
| `F9` | Open QuetzUI Settings & Diagnostics (Party font switcher, log hold, minimap) |
| `F8` | Pin/unpin top Macro Bar |
| `F7` | Toggle Nearby Targets list |
| `F6` | Toggle Party List |
| `F5` / `-` / `Start` / `Y` | Open Main Menu |
| `F4` | Toggle Minimap (off by default; circle/square, drag, scroll zoom) |
| `A` / `B` (default) | Confirm / Cancel (swappable in `F9`) |

## Quick Install

1. Find your Windower 4 `addons` directory (commonly `C:\Windower4\addons` or `C:\windower\addons`).
2. Clone this repository into `<Windower>\addons\QuetzUI`:
   ```powershell
   cd "<Windower>\addons"
   git clone https://github.com/tresino-maker/QuetzUI.git QuetzUI
   ```
   *(If you don't have Git, download the ZIP from GitHub and extract it so `QuetzUI.lua` sits at `<Windower>\addons\QuetzUI\QuetzUI.lua`.)*
3. In FFXI chat, run:
   ```
   //lua load QuetzUI
   ```
4. *(Optional)* Add `lua load QuetzUI` to `<Windower>\scripts\init.txt` to load automatically on startup.

> **Notes:**
> - **No build step needed** — prebuilt x86 DLLs are already in `libs\`.
> - **Install path independent** — FFXI, Windower, and optional XIPivot paths are detected automatically at runtime.
> - **Recommended:** Unload legacy UI addons you no longer need (e.g., `Timers`, `TParty`) to avoid duplicate HUD elements.

### Optional: Install High-Res & Annotated Maps
QuetzUI includes `data\map.ini` for accurate coordinates and automatically uses your vanilla FFXI client maps or any `FFXIDB` PNG pack. To download **Remapster 1024px HD Map Pack 1+2** (402 maps) + **xurion/ffxi-map-dats** (38 annotated maps) locally into `data\maps\`:
```powershell
cd "<Windower>\addons\QuetzUI"
powershell -ExecutionPolicy Bypass -File .\install_maps.ps1
```
Then run `//lua reload QuetzUI` in-game.

## Updating

Inside `<Windower>\addons\QuetzUI`:
```powershell
git pull
```
Then run `//lua reload QuetzUI` in-game (no FFXI restart required for UI or Lua updates).

## Uninstall / Rollback

1. Run `//lua unload QuetzUI` in-game (and remove `lua load QuetzUI` from `scripts\init.txt` if added).
2. Delete the `<Windower>\addons\QuetzUI` folder.

## Building from Source (Optional)

Requires Visual Studio 2022/2026 with C++ x86 tools, CMake, and Ninja:
```cmd
native\build.cmd ui   :: Rebuild hot-reloadable UI payload (_QuetzUI_ui.dll)
native\build.cmd      :: Rebuild both Host (_QuetzUI.dll) and Payload (_QuetzUI_ui.dll)
```
