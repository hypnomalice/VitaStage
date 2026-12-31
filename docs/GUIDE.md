# VitaStage Developer Guide

## 1. Architecture at a Glance
`VitaStage` separates **game simulation (Core 0)** from **GPU command building (Core 1)** and enforces an **SGX543 TBDR-safe pass graph** so ports never trigger mid-scene 960×544 framebuffer flushes:

1. **Pre-Main Pass:** `512×512` depth-only directional shadow map (`shadow_dctx` recorded on Core 1; skipped automatically if no shadow casters or `shadow.enabled == false`).
2. **Main Scene Pass:** Opaque draws (strictly zero-`discard` FP16 shaders for full hardware HSR), alpha cutouts, then transparent/water/ghost draws (`main_dctx` recorded on Core 1). Targets swapchain directly when all post-FX are off.
3. **Post-Main TBDR Chain:** Hardware 2D blitter (`vgxm_transfer_downscale`) downscales 960×544 → 480×272 → 240×136 at zero 3D scene cost, feeds quarter-res bloom / DoF / depth AO, then finishes with a single fullscreen composite pass (including soft mist + exposure/tonemap).

## 2. Native Pre-Baked Assets
- **Meshes (`.vmsh`):** Convert `.obj` files offline with `python tools/vstage_pack.py pack model.obj -o model.vmsh`. Loaded once via `vstage_mesh_load_file()` directly into CDRAM VBO/IBOs with per-submesh bounding spheres for Core-1 frustum culling.
- **Textures (`.vgxt`):** Bake textures offline with `VitaBake` (`vitabake textures ...`) and load zero-swizzle into CDRAM with `vstage_texture_load_vgxt("app0:tex.vgxt", "name", filter, wrap)`.
- **Shaders (`.vgxb`):** All 20 built-in shaders are precompiled offline via `shaders/bake_shaders.py` (`VitaBake`), 100% SGX543 `parallel` USSE mode, embedded in `libVitaStage.a` (~8.7 KB).

## 3. 30 Hz → 60 FPS Interpolation
Configure `cfg.cadence = VSTAGE_CADENCE_30_TO_60` (or `VSTAGE_CADENCE_AUTO` for hysteresis fallback to locked 30 FPS under heavy load), and pass both `now` and `before` transforms in `VstagePose` and `vstage_camera()`. Rotation cuts > 60° snap cleanly to `now`.

## 4. Opt-In `VitaGCX` Bridge (For Static Recomps)
Include `<vitastage/vitastage_gcx_bridge.h>`, call `vstage_gcx_bridge_attach()`, wrap each frame with `vstage_gcx_bridge_begin_frame()` / `vstage_gcx_bridge_end_frame()`, and submit `VstageGcxPacket` draws to gain Core-1 deferred command building, TBDR post-FX, and PC frame-record inspection without rewriting `GX*` calls.

## 5. PC Host Rendering & Visual CI
Build with `-DVITASTAGE_HOST_BUILD=ON -DVITASTAGE_BUILD_TESTS=ON`. The pure-C11 host software renderer executes the exact same step buffer and writes deterministic PNGs via `vstage_host_save_png()` in milliseconds.
