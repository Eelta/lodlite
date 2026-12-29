# EasyLod - lodlite

Local v0.10.0-alpha integration for **Skyrim SE 1.5.97** + **MO2 2.4.4 / 2.5.x**, based on lodlite by **Mentally0Unstable**. The merged upstream source is `2a4f778`, tag `v0.10.0-alpha` (v0.8.6 through v0.10.0 on top of the previously merged `6021379` v0.8.5-alpha), with the fork's SE 1.5.97 ABI port, PyQt5/MO2 2.4.4 compatibility (also runs on PyQt6/MO2 2.5.x), Cabbage Rift/CurrentProfile rules, `--terrain-only` and high-resolution terrain options retained. Upstream 0.8.6–0.10.0 adds tree-atlas streaming / per-world image cache release, skips spline/skeletal animated NIFs in AutoLod, runtime TVDT clone culling, audit fixes, and Seasons of Skyrim LOD (`WIN`/`SPR`/`SUM`/`AUT`) plus runtime seasonal switching; see [SE-1597.md](SE-1597.md) for the fork's SE 1.5.97 notes. The upstream feature list below is kept for reference; this fork only ships the SE 1.5.97 runtime.

> **Skyrim SE 1.5.97 / MO2 fork:** the offline builder (`lodlite_cli.exe`), the MO2 plugin
> (PyQt5/MO2 2.4.4 through PyQt6/MO2 2.5.x) and the SKSE runtime (CommonLibSSE-NG, SE-only
> 1.5.97 build with load-time ABI checks) target SE 1.5.97. See [SE-1597.md](SE-1597.md).

lodlite automatically builds object, tree, terrain, and occlusion LOD directly from your active MO2 load order before the game launches — rebuilding only what changed (~2 seconds when nothing changed) — replacing the manual TexGen / DynDOLOD / xLODGen output workflow with **no generated `.esm`/`.esp` plugins**.

## Features

- **One-button incremental LOD in MO2:** Runs automatically before `skse64_loader.exe` / `SkyrimSE.exe` starts (or on demand from MO2's Tools menu → `lodlite: Update LOD`). Rebuilds only chunks/tiles whose plugins, meshes, textures, or BOS swaps changed.
- **Zero generated plugins:** No `DynDOLOD.esm`, `DynDOLOD.esp`, or `Occlusion.esp`. Safe to enable, disable, or update mid-playthrough without affecting save plugin order.
- **Object LOD + AutoLod:** Uses shipped `_lod` models from vanilla/mods when available and automatically simplifies full models with `meshoptimizer` when none exist (with refraction shader filtering, ground-blend skirt removal, MODS alternate textures, BOS `_SWAP.ini` support, optional Level 32 map LOD, and BC7 object atlasing).
- **Tree LOD:** GPU-baked billboard clouds (each leaf on exactly one small flat card, so airy crowns keep their gaps), cached by content hash, matching the active modlist's exact tree meshes and textures.
- **Terrain LOD:** Generates `.btr` terrain & water meshes (including water-only ocean tiles) plus linear-light diffuse and normal maps directly from `LAND` records, matching TruePBR / Community Shaders landscapes.
- **Zero-plugin TVDT Occlusion:** Computes conservative per-world `.tvdt` visibility tables and injects them at runtime (fixing ocean/terrain holes and culling hidden MidRing/DynamicLod clones behind ridges without an `Occlusion.esp`).
- **Seasons of Skyrim support:** Automatically detects `po3_SeasonsOfSkyrim.dll` and generates incremental seasonal terrain, object, tree, MidRing, DynamicLod, and StandIn LODs (`WIN`/`SPR`/`SUM`/`AUT`) plus Winter snow shaders (`objsnow` + runtime single-pass snow projection), sharing atlases and fast-copying unchanged chunks/tiles with zero overhead when Seasons is not installed.
- **PGLite / TruePBR aware:** Reads `PBRNifPatcher` configs directly so distant object and terrain LOD follow your PBR setup without needing pre-patched meshes.
- **Standalone texture stitching:** Automatically derives stitch rules from shipped LOD textures and synthesizes `*noalpha` textures without requiring `DynDOLOD` to be installed (if `Tools\DynDOLOD\Configs` is present, its rules are used as an optional bonus).
- **SKSE Runtime (`lodlite.dll`):**
  - **MidRing:** Replaces Skyrim's buggy large-reference loader with a multithreaded Havok-safe full-model clone ring across all plugins (fixes non-ESM / overridden large refs and gives TruePBR across `uLargeRefLODGridSize`).
  - **StandIns:** Keeps child-world city LOD visible in loaded exterior cells without an ESP.
  - **Dynamic LOD:** Runtime quest-stage / enable-parent switching, night-glow windows, and animated landmarks (windmills, waterwheels, waterfalls, fires, ships).
  - **Occlusion Hook:** Serves generated `Data\lodlite\<world>.tvdt` to `BGSTerrainNode::CheckVisibility` and optionally culls occluded MidRing & DynamicLod clones.

## Requirements

- **Skyrim Special Edition 1.5.97** for this fork's runtime build and plugin (SE build in `SE-1597.md`); upstream's
  official runtime builds target **AE/GOG 1.6.x / AE 1.7.x** — this fork ships only the SE 1.5.97 runtime.
- **SKSE64 2.0.20** for 1.5.97.
- **Address Library for SKSE Plugins** for 1.5.97 (`version-1-5-97-0.bin`) for the SE runtime.
- **Mod Organizer 2** 2.4.4 (PyQt5) or 2.5.x (PyQt6) for this fork's plugin; the plugin resolves both scoped and flat Qt enum names.
- **Recommended:** **LOD Refresh Bug Fix** (`SkyrimLODFixes.dll`) — fixes vanilla engine LOD manager cleanup on fast-travel/worldspace changes and a tree-LOD culling race crash.
- **Recommended asset packs (keep enabled):** `DynDOLOD Resources SE` and any static `_lod` mesh packs your modlist uses (`Far Object LOD Improvement Project`, `ERM`, `Mountain LOD Helper`, etc.). These are input mesh libraries, not tool outputs.

## Installation

There are two files to install:

1. **SKSE Plugin (`EasyLod-lodlite-SKSE-<version>.zip`)**
   - Install with **Mod Manager Download** in MO2 like any regular SKSE mod (provides `SKSE\Plugins\lodlite.dll` and `lodlite.ini`) and enable it.
2. **MO2 Plugin (`EasyLod-lodlite-MO2-Plugin-<version>.zip`)**
   - **Manual Download**: extract the `lodlite` folder (`__init__.py` and `lodlite_cli.exe`) into `<Your MO2 Instance>\plugins\lodlite\`.
   - Restart Mod Organizer 2 so it loads the plugin.
3. **Disable old generated LOD outputs** (so they don't conflict with `lodlite - Output`):
   - Disable `DynDOLOD Output` (and `DynDOLOD.esm` / `DynDOLOD.esp` / `Occlusion.esp` if starting a new save or after cleaning).
   - Disable `DynDOLOD DLL NG`.
   - Disable `TexGen Output`.
   - Disable `xLODGen Output`.
4. **Launch Skyrim via MO2:**
   - On first launch, lodlite automatically creates and enables the mod `lodlite - Output` at highest priority and builds LOD for all worldspaces in your load order (~5–10 minutes cold on large modlists; ~2 seconds on subsequent launches with no changes).
   - You can also run updates manually via MO2's **Tools → lodlite: Update LOD**.

## Configuration

- **Runtime (`Data\SKSE\Plugins\lodlite.ini`):**
  - `[MidRing]`: `bEnabled` (uses `SkyrimPrefs.ini` `[General] uLargeRefLODGridSize`; setting `0` falls back to vanilla engine large refs).
  - `[StandIns]`: `bEnabled`.
  - `[Dynamic]`: `bEnabled`, `fDistanceScale`, `fNightStart`, `fNightEnd`, `iMaxActive`, `iMaxOrderedNodes`.
  - `[Occlusion]`: `bEnabled`, `bCullClones`.
  - `[Seasons]`: `bEnabled` (queries `po3_SeasonsOfSkyrim.dll`'s public `GetCurrentSeason` API with INI+Calendar fallback).
  - `[Debug]`: `bProfileStutters`, `fSpikeThresholdMs`.
- **MO2 plugin settings:** In MO2 **Settings → Plugins → lodlite**, configure `executables`, `output_mod`, `runtime_mod`, `terrain_vertex_colors`, `terrain_only`, `terrain_texture_size`, `terrain_repeats_per_cell`, `terrain_normal_bc5`, `map_lod32`, `seasons`, `exclude_worlds`, and `warn_missing_runtime`. Unchecking the `lodlite - Output` mod in MO2 turns lodlite builds off cleanly.
- **Logs:**
  - Build log: `<MO2 Instance>\logs\lodlite.log` (previous run kept in `lodlite.prev.log`)
  - Runtime SKSE log: `Documents\My Games\Skyrim Special Edition\SKSE\lodlite.log`

## Current Alpha Limitations

- **MO2 only** (no Vortex plugin or Skyrim VR build yet).
- **Grass LOD** is not implemented yet.
- **This fork ships the SE 1.5.97 runtime only** (load-time ABI gates; not for AE 1.6.x/1.7.x). New 0.9.0/0.10.0 runtime features (TVDT clone culling, Seasons switching) are compiled into the SE build but not yet validated in game; see [SE-1597.md](SE-1597.md).
- **City LOD sheets without `TexGen Output`:** Far city sheets beyond `MidRing` fall back to `DynDOLOD Resources SE` textures rather than 3D-rendered TexGen sheets.

## Building From Source

Windows, Visual Studio 2022 (MSVC), CMake, Ninja, and vcpkg (manifest mode):

- CLI: `build.cmd Release` → `build\Release\lodlite_cli.exe`
- SKSE runtime: clone [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) into `runtime\extern\CommonLibSSE-NG` (or set `COMMONLIB_SSE_PATH`), then run `runtime\build.cmd Release` → `runtime\build\Release\lodlite.dll`
- Release archives: `tools\package.ps1` → `out\release\EasyLod-lodlite-SKSE-<version>-alpha.zip` & `EasyLod-lodlite-MO2-Plugin-<version>-alpha.zip`

## Credits

- **nifly** by ousnius (GPL-3.0) — NIF reading and writing.
- **meshoptimizer** by Arseny Kapoulkine (MIT) — terrain and AutoLod mesh simplification.
- **xatlas** by Jonathan Young (MIT) — UV unwrapping.
- **DirectXTex** (MIT) — DDS encoding/decoding and linear-light mip generation.
- **CommonLibSSE-NG** (MIT) — universal SKSE SE/AE runtime integration.
- Terrain LOD material selection and texture baking logic ported from **PenguLOD** (GPL-3.0). Occlusion TVDT layout learned from **PenguLOD** and **AnvilLOD** (GPL-3.0) and validated against xLODGen / DynDOLOD by Sheson.

## License

**GNU General Public License v3.0** — see [LICENSE](LICENSE) (required by [nifly](https://github.com/ousnius/nifly) and terrain bake portions ported from PenguLOD).
