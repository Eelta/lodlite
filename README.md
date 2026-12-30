# EasyLod - Lodlite

**The zero-plugin, incremental distant LOD engine and universal SKSE runtime for Skyrim SE / AE / GOG + Mod Organizer 2**, by **Mentally0Unstable**.

> **Version 0.11.0 — Full Release Candidate**
> One universal SKSE DLL covering **Skyrim SE 1.5.97, AE 1.6.x, GOG (1.6.659 / 1.6.1179), and AE 1.7.x (1.7.99 / 1.7.104+)** + **Mod Organizer 2**.
> All core features are implemented and audited; `0.11.0-rc` is soaking in the wild for a few weeks to catch any remaining edge cases before `1.0.0`.

---

## What is EasyLod - Lodlite?

**EasyLod - Lodlite** replaces the entire traditional **xLODGen + TexGen + DynDOLOD + Occlusion** toolchain with a single, automatic, plug-and-play C++ engine built directly for Mod Organizer 2. It generates your **Object LOD, Terrain & Water LOD, Billboard-Cloud Tree LOD, Dynamic LOD, Seasons of Skyrim LOD, Community Shaders Grass Optimizations LOD, and Runtime Occlusion** straight from your active load order — with **zero generated `.esm`/`.esp` plugins**, zero manual configuration spreadsheets, and automatic **~1–2 second** incremental checks every time you hit Play.

---

## Why EasyLod? (Key Advantages Over Traditional LOD Tools)

- **Zero Generated Plugins — Ever:** No `DynDOLOD.esm`, no `DynDOLOD.esp`, no `Occlusion.esp`, no 254-master splitting, and no save-baked dependencies. Enable, disable, update, or reorder mods mid-playthrough without ever touching your save's plugin list.
- **True Incremental Updates in ~1–2 Seconds:** Hashes only LOD-relevant FormKeys, conflict winners, BSAs, BOS rules, and per-world asset dependencies. Unchanged launches finish in **~1–2 seconds**; editing a landscape, tree, or city mod rebuilds *only* the exact chunks and tiles affected — running at Below Normal CPU & GPU priority so your desktop stays responsive even during a cold build.
- **2-Second Zero-Plugin Occlusion (TVDT) — For Terrain, Objects AND Clones:** Computes conservative 4×4 sub-cell terrain, water, and object visibility for all of Tamriel in **~2–3 seconds** (`Data\lodlite\<world>.tvdt`) and injects it directly into `BGSTerrainNode::CheckVisibility` at runtime — fixing vanilla ocean/terrain holes like Winterhold's Sea of Ghosts while also **occlusion-culling hidden MidRing and Dynamic LOD clones behind mountains and ridges** for free FPS across Tamriel and modded worldspaces alike.
- **MidRing — Full-Detail Landmarks Without Large-Reference Z-Fighting:** Replaces Skyrim's buggy Large References loader with a multithreaded, Havok-safe background clone ring that works across **every plugin** (ESM, ESP, and ESL alike — zero ESMifying ever required), preserves TruePBR materials, applies directional snow/ash shaders, runs native `MODS` alternate texture swaps, registers distant water shaders (ponds, pools, streams), and culls cleanly once the real cell fades in.
- **Full Seasons of Skyrim Support Out of the Box:** Automatically detects `po3_SeasonsOfSkyrim.dll` and generates incremental `WIN` / `SPR` / `SUM` / `AUT` terrain, object, tree, MidRing, Dynamic LOD, Stand-In, and Grass LODs — including Winter dynamic snow shaders and automatic snow swaps — while sharing seasonal atlases and fast-copying identical tiles/chunks (zero overhead when Seasons is not installed).
- **Built-In Dynamic LOD & Walled-City Stand-Ins (Zero Scripts, Zero ESP):** Quest-stage and enable-parent switching, night-glow windows, spinning windmills, waterwheels, waterfalls, fires, ships, and `NAVM`-bounded walled-city exterior stand-ins are all driven natively in C++ by `lodlite.dll` — with World Map safety and a `BSOrderedNode` cap preventing engine alpha-pool crashes on dense vistas.
- **VRAM-Friendly by Design:** Automatically mip-slices oversized 2K/4K/8K non-atlased tiling LOD textures down to ≤ 512 px without re-encoding (preventing 4–5 GB VRAM spikes on wide basins), enforces opaque alpha on opaque diffuses, packs multi-page 4K BC7 atlases with GPU TDR protection, and streams atlas pages cleanly so massive multi-world modlists never run out of memory.
- **Truly Universal — Vanilla, ENB, Community Shaders & TruePBR:** Community Shaders is **not** required. Works out of the box on vanilla shaders, ENB, Community Shaders, Open Shaders, and Bottled Shaders; reads `PBRNifPatcher` / PGLite rules natively; derives TexGen stitch rules automatically without requiring DynDOLOD installed; and ships **one universal SKSE DLL** for SE 1.5.97, AE 1.6.x, GOG, and AE 1.7.x.

---

## Design Philosophy: Trees & Grass LOD

### 1. Why Billboard-Cloud Tree LOD Instead of 3D / Hybrid Ultra Trees?
Traditional flat 2-plane billboards look thin and dark at angles, while hybrid 3D ultra tree LODs routinely push **1,500–7,000+ alpha-tested triangles per tree**, tanking forest FPS, inflating VRAM, and demanding mod-specific 3D LOD assets. EasyLod GPU-bakes **billboard clouds** directly from your active tree meshes and textures: k-means plane clustering assigns each leaf cluster to its own compact 3D card (16 leaf + 2 wood cards near at LOD4/stand-ins; 8 leaf + 2 wood cards far at LOD8+) with seamless 3D crown-envelope normals, per-tree game-shaded brightness matching, and coverage-preserving multi-page 4K atlases. You get airy, near-3D silhouettes across every tree mod automatically at a tiny fraction of the GPU cost.

### 2. Why Community Shaders Grass Optimizations (`_LOD0` / `_LOD1`) for Grass LOD?
**Community Shaders is not a hard requirement.** Vanilla shader and ENB users get every other EasyLod feature identically — without CS Grass Optimizations installed, EasyLod simply skips grass LOD mesh generation with zero overhead.

When **Community Shaders – Grass Optimizations** (or a fork such as **Open Shaders** or **Bottled Shaders**) is detected, EasyLod scans all active `GRAS` records (including Seasons of Skyrim variants) and incrementally generates `_LOD0.nif` (~65% fewer triangles) and `_LOD1.nif` (~88% fewer triangles) under `meshes\LOD\Grass\` in **~1 second**:
- **Better look & FPS than legacy `.bto` grass LOD:** GPU-driven extended grass (NGIO + CS Grass Optimizations) renders real grass instances using the exact same grass shaders, wind, lighting, and Seasons rather than static LOD4 `.bto` billboards that never match real grass lighting.
- **Geometry-only, same-texture LOD meshes:** Uses two-stage attribute-aware `meshoptimizer` simplification + 3D farthest-point component pruning while preserving exact source shaders, textures, PBR materials, vertex format, normals, canopy height, and wind sway alpha. It **never modifies full grass NIFs**, adds **0 MB** of texture VRAM, avoids PGLite/PGPatcher conflicts, preserves hand-crafted author `_LOD0`/`_LOD1` meshes, and works across every CS version and fork automatically.
- **`.cgid` grass caches stay decoupled:** Grass Optimizations works with or without a `.cgid` cache; if you want a pre-baked `.cgid` cache (faster cell loading, no road/object clipping, or Seasons), dedicated tools like **FasterNGIO** or **NGIO** handle that cleanly as a run-once step.

---

## Full Feature Summary

- **Universal SKSE Runtime (`lodlite.dll`):** Single DLL for **SE 1.5.97**, **AE 1.6.x**, **GOG (1.6.659 / 1.6.1179)**, and **AE 1.7.x (1.7.99 / 1.7.104+)** with Address Library format 1/2/5 support and dynamic call-site resolution.
- **Object LOD + AutoLod:** Shipped `_lod` models + `meshoptimizer` AutoLod fallback (spline/skinned creature exclusion, ground-blend skirt removal, terrain/water triangle clipping, `MODS` alternate textures, full **Base Object Swapper** `_SWAP.ini` & region filters, optional Level 32 map LOD, and stable-slot BC7 object atlasing).
- **Terrain & Water LOD:** `.btr` terrain & water meshes (including water-only ocean tiles) + linear-light diffuse & model-space normal maps from `LAND` + `VCLR`, with automatic terrain-only reading for unticked `SSE-Terrain-Tamriel(-Extend).esm`.
- **Tree LOD:** GPU-baked billboard clouds with seamless 3D crown normals, multi-page 4K BC7 atlases, and coverage-preserving mipmaps.
- **Grass Optimizations LOD:** Auto-detected incremental `_LOD0.nif` / `_LOD1.nif` mesh generation (`~1 s` cold, `< 0.1 s` unchanged) + standalone `grasslod` CLI command.
- **Seasons of Skyrim:** Full CLI + runtime seasonal LOD across terrain, objects, trees, MidRing, Dynamic LOD, Stand-Ins, and Grass LOD.
- **Runtime TVDT Occlusion:** 2-second offline visibility solver + runtime hook culling both terrain/object LOD and hidden MidRing/Dynamic LOD clones.
- **MO2 Integration:** Automatic pre-launch builds, Tools menu manual updates, world exclusions, Enderal SE support, Windows long-path (`> 260` char) and Unicode profile support, and preflight conflict checks.

---

## Requirements

- **Skyrim Special Edition / Anniversary Edition:** SE 1.5.97, AE 1.6.317–1.6.1170, GOG 1.6.659 / 1.6.1179, or AE 1.7.99 / 1.7.104+.
- **SKSE64** matching your Skyrim version.
- **Address Library for SKSE Plugins** matching your Skyrim version (v13+ for AE 1.7.x).
- **Mod Organizer 2** (MO2 2.5+ recommended).
- **Strongly Recommended:** **LOD Refresh Bug Fix** (`SkyrimLODFixes.dll`) — fixes vanilla engine LOD manager cleanup on worldspace changes and a tree-LOD culling race crash.
- **Recommended Input Asset Packs (keep enabled):** `DynDOLOD Resources SE` and any static `_lod` mesh packs your modlist uses (`Far Object LOD Improvement Project`, `ERM`, `Mountain LOD Helper`, etc.). These are input mesh libraries, not tool outputs.
- **Optional Beyond-Border Terrain:** Keep Sheson's `SSE Terrain Tamriel` (or `SSE Terrain Tamriel Extend`) enabled in MO2's left pane with its `.esm` **unticked** — EasyLod reads it for Tamriel terrain LOD only while the game never loads it. (If ticked, it is read like any active plugin.)
- **Optional Extended Grass LOD:** **Community Shaders – Grass Optimizations** (or Open Shaders / Bottled Shaders) + **No Grass In Objects**, with **Enable Mesh LOD** turned on in CS's in-game menu.

---

## Installation

There are two archives to install:

1. **SKSE Plugin (`EasyLod-lodlite-SKSE-<version>.zip`)**
   - Install with **Mod Manager Download** in MO2 like any regular SKSE mod (provides `SKSE\Plugins\lodlite.dll` and `lodlite.ini`) and enable it.
2. **MO2 Plugin (`EasyLod-lodlite-MO2-Plugin-<version>.zip`)**
   - **Manual Download:** extract the `lodlite` folder (`__init__.py` and `lodlite_cli.exe`) into `<Your MO2 Instance>\plugins\lodlite\`.
   - Restart Mod Organizer 2 so it loads the plugin.
3. **Disable old generated LOD outputs** (so they do not conflict with `lodlite - Output`):
   - Disable `DynDOLOD Output` (and `DynDOLOD.esm` / `DynDOLOD.esp` / `Occlusion.esp` if starting a new save or after cleaning).
   - Disable `DynDOLOD DLL NG`.
   - Disable `TexGen Output`.
   - Disable `xLODGen Output`.
   - *Keep* `DynDOLOD Resources SE`, `LOD Refresh Bug Fix`, and any static `_lod` mesh packs enabled.
4. **Launch Skyrim via MO2:**
   - On first launch, EasyLod automatically creates and enables `lodlite - Output` at highest priority and builds LOD for all worldspaces in your load order (~5–10 minutes cold on large modlists; ~1–2 seconds on subsequent launches when unchanged).
   - You can also run updates manually via MO2's **Tools → lodlite: Update LOD**.

---

## Configuration & Logs

- **Runtime (`Data\SKSE\Plugins\lodlite.ini`):**
  - `[MidRing]`: `bEnabled` (follows `SkyrimPrefs.ini` `[General] uLargeRefLODGridSize`; setting `0` falls back to vanilla large references).
  - `[StandIns]`: `bEnabled`.
  - `[Dynamic]`: `bEnabled`, `fDistanceScale`, `fNightStart`, `fNightEnd`, `iMaxActive`, `iMaxOrderedNodes`.
  - `[Occlusion]`: `bEnabled`, `bCullClones`.
  - `[Seasons]`: `bEnabled` (queries `po3_SeasonsOfSkyrim.dll`'s public `GetCurrentSeason` API with INI + Calendar fallback).
  - `[Debug]`: `bProfileStutters`, `fSpikeThresholdMs`.
- **MO2 Plugin Settings (`Settings → Plugins → lodlite`):**
  - `executables`, `output_mod`, `runtime_mod`, `terrain_vertex_colors`, `map_lod32` (leave off for FWMF / paper maps), `seasons`, `grass_lod`, and `exclude_worlds`. Unchecking `lodlite - Output` in MO2 disables automatic builds cleanly.
- **Logs (attach both when reporting issues):**
  - Build log: `<MO2 Instance>\logs\lodlite.log` (previous run kept in `lodlite.prev.log`)
  - Runtime SKSE log: `Documents\My Games\Skyrim Special Edition\SKSE\lodlite.log`

---

## Current Limitations

- **Mod Organizer 2 only** (no Vortex / standalone `Data\` launcher yet).
- **No Skyrim VR build** at this time.
- **No legacy static `.bto` Grass LOD** (grass LOD is provided via Community Shaders Grass Optimizations `_LOD0`/`_LOD1` meshes rather than legacy ENB/NGIO `.bto` grass billboards).
- **Far city LOD sheets without `TexGen Output`:** Distant city wall sheets beyond `MidRing` fall back to `DynDOLOD Resources SE` textures rather than 3D-rendered TexGen sheets.

---

## Building From Source

Windows, Visual Studio 2022 (MSVC), CMake, Ninja, and vcpkg (manifest mode):

- **CLI:** `build.cmd Release` → `build\Release\lodlite_cli.exe`
- **SKSE runtime:** clone [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG) into `runtime\extern\CommonLibSSE-NG` (or set `COMMONLIB_SSE_PATH`), then run `runtime\build.cmd Release` → `runtime\build\Release\lodlite.dll`
- **Release archives:** `tools\package.ps1` → `out\release\EasyLod-lodlite-SKSE-<version>-rc.zip` & `EasyLod-lodlite-MO2-Plugin-<version>-rc.zip`

---

## Credits

- **nifly** by ousnius (GPL-3.0) — NIF reading and writing.
- **meshoptimizer** by Arseny Kapoulkine (MIT) — terrain, AutoLod, and grass LOD mesh simplification.
- **xatlas** by Jonathan Young (MIT) — UV unwrapping.
- **DirectXTex** (MIT) — DDS encoding/decoding and linear-light mip generation.
- **CommonLibSSE-NG** (MIT) — universal SE / AE / GOG SKSE runtime integration.
- **PenguLOD** & **AnvilLOD** (GPL-3.0) — terrain LOD material selection and texture baking logic ported from PenguLOD; occlusion TVDT layout learned and validated against **xLODGen / DynDOLOD** by Sheson.

## License

**GNU General Public License v3.0** — see [LICENSE](LICENSE).
