"""Build AAA HD PBR "Frontier Composite" (Concept 2 — Colonial Hard-Surface) Outpost Prefab Models (.glb).

Generates all 12 modular outpost prefabs matching data/prefabs/build.wxprefab footprints and pivots,
realizing the rugged NASA-punk colonial hard-surface aesthetic (Starfield / Mass Effect):
weathered off-white composite hull plating, heavy dark-slate structural steel ribs & trusses,
burnt-orange hazard trim, brushed copper coils, dark armored glass, cyan plasma emitter, and
sculpted hardy colonial foliage.

  Structural modules (ids 0..5):
    0. outpost_frontier_foundation.glb   (FoundationSlab, 8 x 8 m, plinth -1.5..0.5)
    1. outpost_frontier_wall.glb         (WallSolid, 8 x 0.5 x 4 m)
    2. outpost_frontier_wall_window.glb  (WallWindow, 8 x 0.5 x 4 m)
    3. outpost_frontier_pillar.glb       (Pillar, 1 x 1 x 4 m)
    4. outpost_frontier_roof.glb         (RoofDeck, 8 x 8 x 0.4 m)
    5. outpost_frontier_ramp.glb         (Ramp, 4 x 8 x 4 m)

  Hero structures (ids 6..9, ~20k-38k tris each):
    6. outpost_frontier_habitat.glb      (HabitatPod, 10 x 10 x 4.5 m, stackable)
    7. outpost_frontier_watchtower.glb   (WatchTower, 6 x 6 x 21.8 m)
    8. outpost_frontier_landingpad.glb   (LandingPad, 32 x 32 x 1 m, flush top y=1.0)
    9. outpost_frontier_beacon.glb       (BeaconPylon, 2 x 2 x 12.2 m)

  Utility & Decor (ids 10..11):
   10. outpost_frontier_signboard.glb    (SignBoard, 6 x 0.5 x 3 m — field holo console)
   11. outpost_frontier_planter.glb      (ParkPlanter, 6 x 6 x 5.6 m — bolted composite planter + tree)

Usage:
  blender --background --python tools/build_outpost_frontier.py -- [out_dir]
"""
import json
import math
import os
import random
import sys
import tempfile
import urllib.request

import numpy as np
from PIL import Image

import bmesh
import bpy
from mathutils import Vector


CACHE_DIR = "/tmp/arch_polyhaven_cache"


# =============================================================================
# 1. CC0 POLY HAVEN 2K PHOTOGRAPHIC PBR TEXTURES + PROCEDURAL SYNTHESIS
# =============================================================================
def fnoise(n, beta, seed, ax=1.0, ay=1.0, kmax=None):
    rng = np.random.default_rng(seed)
    w = rng.standard_normal((n, n))
    fy = np.fft.fftfreq(n)[:, None] * n
    fx = np.fft.fftfreq(n)[None, :] * n
    k = np.sqrt((fx * ax) ** 2 + (fy * ay) ** 2)
    k[0, 0] = 1.0
    amp = k ** (-beta)
    amp[0, 0] = 0.0
    if kmax is not None:
        amp *= np.exp(-(k / kmax) ** 2)
    r = np.real(np.fft.ifft2(np.fft.fft2(w) * amp))
    return ((r - r.mean()) / (r.std() + 1e-9)).astype(np.float32)


def sstep(x, a, b):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def mix(a, b, t):
    a = np.asarray(a, np.float32)
    b = np.asarray(b, np.float32)
    t = np.asarray(t, np.float32)
    if t.ndim == 2:
        t = t[..., None]
    return a * (1.0 - t) + b * t


def to8(a):
    return np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)


def height_to_normal_f32(h, strength):
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9
    return np.stack([nx / norm, ny / norm, nz / norm], axis=-1)


def blend_normals_rnm(n1, n2, weight2=1.0):
    nx = n1[..., 0] + n2[..., 0] * weight2
    ny = n1[..., 1] + n2[..., 1] * weight2
    nz = np.maximum(0.15, n1[..., 2] * n2[..., 2])
    inv = 1.0 / (np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9)
    return np.stack([nx * inv, ny * inv, nz * inv], axis=-1)


def save_rgb(arr_u8, path, quality=92):
    img = Image.fromarray(arr_u8, mode="RGB")
    if path.lower().endswith(".jpg") or path.lower().endswith(".jpeg"):
        img.save(path, format="JPEG", quality=quality, subsampling=0)
    else:
        img.save(path, optimize=True)


def save_gray(arr_f32, path):
    arr = np.squeeze(np.clip(arr_f32, 0.0, 1.0))
    Image.fromarray(to8(arr), mode="L").save(path, optimize=True)


def fetch_polyhaven_maps(slug, maps=("Diffuse", "nor_gl", "arm"), res="2k"):
    os.makedirs(CACHE_DIR, exist_ok=True)
    paths = {}
    missing = []
    for m in maps:
        p = os.path.join(CACHE_DIR, f"{slug}_{m}_{res}.jpg")
        paths[m] = p
        if not os.path.isfile(p) or os.path.getsize(p) < 4096:
            missing.append(m)
    if not missing:
        return paths
    try:
        req = urllib.request.Request(
            f"https://api.polyhaven.com/files/{slug}",
            headers={"User-Agent": "wormhole-xtrem-frontier-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-frontier-builder"})
            with urllib.request.urlopen(dreq, timeout=30) as r:
                data = r.read()
            with open(paths[m], "wb") as f:
                f.write(data)
        return paths
    except Exception as exc:
        print(f"    warning: Poly Haven fetch failed for {slug}: {exc}")
        return None


def load_img_f32(path, size):
    img = Image.open(path).convert("RGB")
    if img.size != (size, size):
        img = img.resize((size, size), Image.Resampling.LANCZOS)
    return np.asarray(img, dtype=np.float32) / 255.0


def luma_norm(diff):
    luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
    lo, hi = np.percentile(luma, 4), np.percentile(luma, 96)
    return np.clip((luma - lo) / (hi - lo + 1e-5), 0.0, 1.0)


def generate_frontier_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures tuned for Concept 2 Frontier Composite."""
    n = 1024
    micro = fnoise(n, 0.55, 1201, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 1202)
    grit = fnoise(n, 0.35, 1221, kmax=n * 0.45)
    streak = fnoise(n, 1.10, 1225, ax=3.2, ay=0.35)

    # 1. Weathered off-white / warm-grey composite hull plating (concrete_floor_painted)
    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.50, 1.0)
        # Warm colonial off-white / stone-grey composite with subtle vertical rain-streak weathering
        t_c = sstep(ln * 0.60 + 0.25 * (0.5 + 0.24 * subtle) + 0.15 * (0.5 + 0.22 * streak), 0.08, 0.92)
        col = mix((0.63, 0.63, 0.59), (0.84, 0.83, 0.79), t_c)
        col *= (0.84 + 0.16 * ao)[..., None] * (1.0 + 0.025 * micro)[..., None]
        rough = np.clip(0.38 + 0.24 * arm[..., 1] + 0.06 * (1.0 - ao), 0.32, 0.66)
        nrm_u8 = to8(blend_normals_rnm(
            nrm * np.array([0.46, 0.46, 1.0], dtype=np.float32),
            height_to_normal_f32(0.07 * micro + 0.04 * streak, 1.1), 0.40) * 0.5 + 0.5)
    else:
        col = mix((0.64, 0.64, 0.60), (0.83, 0.82, 0.78), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.46 + 0.08 * np.tanh(-subtle), 0.34, 0.62)
        nrm_u8 = to8(height_to_normal_f32(0.08 * micro, 1.1) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "ceramic_normal.jpg"))

    # 2. Heavy dark-slate structural steel, satin gunmetal trim, brushed copper coils, & burnt-orange hazard paint
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 1211, ax=0.18, ay=3.6)
    brush_n = height_to_normal_f32(brush * 0.10, 1.5)
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.45, 1.0)
        # Dark slate structural steel ribs & trusses
        sd_col = mix((0.12, 0.135, 0.155), (0.26, 0.285, 0.315), ln) * (0.82 + 0.18 * ao)[..., None]
        sd_rough = np.clip(0.30 + 0.28 * arm[..., 1], 0.24, 0.58)
        # Satin weathered gunmetal / chrome-steel hydraulic rods & hardware
        sm_col = mix((0.36, 0.39, 0.425), (0.58, 0.615, 0.655), ln)
        sm_rough = np.clip(0.22 + 0.20 * arm[..., 1], 0.18, 0.46)
        # Rich brushed copper / bronze coils for beacon & conduits
        cu_col = mix((0.34, 0.19, 0.105), (0.72, 0.43, 0.23), ln)
        cu_rough = np.clip(0.20 + 0.22 * arm[..., 1], 0.16, 0.44)
        # Weathered burnt-orange / industrial amber hazard trim paint
        hz_col = mix((0.58, 0.26, 0.08), (0.82, 0.42, 0.13), sstep(ln * 0.7 + 0.3 * (0.5 + 0.25 * subtle), 0.1, 0.9))
        hz_col *= (0.85 + 0.15 * ao)[..., None]
        hz_rough = np.clip(0.42 + 0.24 * arm[..., 1], 0.36, 0.68)
        nrm_u8 = to8(blend_normals_rnm(
            nrm * np.array([0.76, 0.76, 1.0], dtype=np.float32), brush_n, 0.40) * 0.5 + 0.5)
    else:
        t = sstep(brush, -1.0, 1.0)
        sd_col = mix((0.13, 0.145, 0.165), (0.25, 0.275, 0.305), t)
        sd_rough = np.clip(0.36 + 0.08 * np.tanh(brush), 0.26, 0.54)
        sm_col = mix((0.38, 0.41, 0.44), (0.58, 0.61, 0.65), t)
        sm_rough = np.clip(0.26 + 0.07 * np.tanh(brush), 0.18, 0.42)
        cu_col = mix((0.36, 0.20, 0.11), (0.70, 0.42, 0.22), t)
        cu_rough = np.clip(0.24 + 0.08 * np.tanh(brush), 0.18, 0.42)
        hz_col = mix((0.60, 0.28, 0.09), (0.80, 0.40, 0.12), t)
        hz_rough = np.clip(0.48 + 0.08 * np.tanh(brush), 0.38, 0.64)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
    for prefix, c, r in (
        ("steel_dark", sd_col, sd_rough),
        ("steel_mid", sm_col, sm_rough),
        ("copper", cu_col, cu_rough),
        ("hazard", hz_col, hz_rough),
    ):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.jpg"))

    # 3. Weathered colonial concrete terrace & landing pad apron (concrete_floor_02)
    ph_con = fetch_polyhaven_maps("concrete_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_con is not None:
        diff = load_img_f32(ph_con["Diffuse"], n)
        arm = load_img_f32(ph_con["arm"], n)
        nrm = load_img_f32(ph_con["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.42, 1.0)
        con_col = mix((0.36, 0.37, 0.36), (0.57, 0.58, 0.56), sstep(ln, 0.08, 0.92))
        con_col *= (0.78 + 0.22 * ao)[..., None] * (0.97 + 0.03 * np.tanh(grit))[..., None]
        con_rough = np.clip(0.58 + 0.26 * arm[..., 1] + 0.08 * (1.0 - ao), 0.50, 0.92)
        con_nrm = to8(blend_normals_rnm(
            nrm * np.array([0.82, 0.82, 1.0], dtype=np.float32),
            height_to_normal_f32(0.09 * grit, 1.4), 0.32) * 0.5 + 0.5)
    else:
        con_col = mix((0.37, 0.38, 0.37), (0.56, 0.57, 0.55), sstep(subtle, -1.1, 1.1))
        con_rough = np.clip(0.68 + 0.12 * np.tanh(-subtle), 0.50, 0.90)
        con_nrm = to8(height_to_normal_f32(0.18 * subtle + 0.10 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(con_col, 0.0, 1.0)), os.path.join(tex_dir, "concrete_albedo.jpg"))
    save_gray(con_rough, os.path.join(tex_dir, "concrete_rough.png"))
    save_rgb(con_nrm, os.path.join(tex_dir, "concrete_normal.jpg"))

    # 4. Dark composite blast-pad tarmac / dark substructure rock-concrete (slate_floor_02)
    ph_asp = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_asp is not None:
        diff = load_img_f32(ph_asp["Diffuse"], n)
        arm = load_img_f32(ph_asp["arm"], n)
        nrm = load_img_f32(ph_asp["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        asp_col = mix((0.14, 0.155, 0.17), (0.28, 0.295, 0.315), sstep(ln, 0.08, 0.92))
        asp_col *= (0.76 + 0.24 * ao)[..., None] * (0.96 + 0.04 * np.tanh(grit))[..., None]
        asp_rough = np.clip(0.54 + 0.30 * arm[..., 1] + 0.08 * (1.0 - ao), 0.48, 0.92)
        asp_nrm = to8(blend_normals_rnm(
            nrm * np.array([0.75, 0.75, 1.0], dtype=np.float32),
            height_to_normal_f32(0.10 * grit, 1.5), 0.35) * 0.5 + 0.5)
    else:
        asp_col = mix((0.15, 0.165, 0.18), (0.27, 0.285, 0.305), sstep(grit, -1.2, 1.2))
        asp_rough = np.clip(0.68 + 0.10 * np.tanh(-grit), 0.50, 0.88)
        asp_nrm = to8(height_to_normal_f32(0.16 * grit, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(asp_col, 0.0, 1.0)), os.path.join(tex_dir, "asphalt_albedo.jpg"))
    save_gray(asp_rough, os.path.join(tex_dir, "asphalt_rough.png"))
    save_rgb(asp_nrm, os.path.join(tex_dir, "asphalt_normal.jpg"))

    # 5. Deep dark basalt plinth / interior shadow bulkhead (dark_rock)
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is not None:
        diff = load_img_f32(ph_bas["Diffuse"], n)
        arm = load_img_f32(ph_bas["arm"], n)
        nrm = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        bas_col = mix((0.10, 0.11, 0.12), (0.21, 0.22, 0.235), sstep(ln, 0.08, 0.92))
        bas_col *= (0.76 + 0.24 * ao)[..., None]
        bas_rough = np.clip(0.56 + 0.28 * arm[..., 1] + 0.08 * (1.0 - ao), 0.48, 0.92)
        bas_nrm = to8(blend_normals_rnm(
            nrm * np.array([0.75, 0.75, 1.0], dtype=np.float32),
            height_to_normal_f32(0.08 * grit, 1.4), 0.35) * 0.5 + 0.5)
    else:
        bas_col = mix((0.10, 0.11, 0.12), (0.20, 0.21, 0.225), sstep(subtle, -1.2, 1.2))
        bas_rough = np.clip(0.70 + 0.10 * np.tanh(-grit), 0.50, 0.88)
        bas_nrm = to8(height_to_normal_f32(0.14 * subtle + 0.10 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(bas_col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(bas_rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(bas_nrm, os.path.join(tex_dir, "basalt_normal.jpg"))

    # 6. Photovoltaic / thermal radiator solar cell grid (512x512)
    sn = 512
    yy, xx = np.mgrid[0:sn, 0:sn].astype(np.float32) / sn
    cell_x = np.abs(np.mod(xx * 6.0, 1.0) - 0.5)
    cell_y = np.abs(np.mod(yy * 12.0, 1.0) - 0.5)
    bus = np.maximum(sstep(cell_x, 0.46, 0.49), sstep(cell_y, 0.44, 0.48))
    fine = sstep(np.abs(np.mod(xx * 36.0, 1.0) - 0.5), 0.45, 0.49) * 0.35
    grid = np.clip(bus + fine, 0.0, 1.0)
    sol_col = mix((0.05, 0.10, 0.18), (0.58, 0.64, 0.70), grid)
    sol_rough = mix(0.16, 0.38, grid)
    sol_nrm = to8(height_to_normal_f32(-0.20 * bus, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(sol_col, 0.0, 1.0)), os.path.join(tex_dir, "solar_albedo.jpg"))
    save_gray(sol_rough, os.path.join(tex_dir, "solar_rough.png"))
    save_rgb(sol_nrm, os.path.join(tex_dir, "solar_normal.jpg"))

    # 7. Organic furrowed tree bark (rock_face_03 + directional bark fissures)
    ph_rk = fetch_polyhaven_maps("rock_face_03", ("Diffuse", "nor_gl", "arm"), "2k")
    furrow = fnoise(sn, 1.15, 1231, ax=3.8, ay=0.32)
    bark_micro = fnoise(sn, 0.55, 1232, ax=1.5, ay=0.8)
    if ph_rk is not None:
        rk_d = load_img_f32(ph_rk["Diffuse"], sn)
        rk_n = load_img_f32(ph_rk["nor_gl"], sn) * 2.0 - 1.0
        ln = luma_norm(rk_d)
        t_b = sstep(0.55 * ln + 0.45 * (0.5 + 0.28 * furrow), 0.12, 0.88)
        bark_col = mix((0.12, 0.09, 0.068), (0.31, 0.24, 0.175), t_b)
        bark_nrm = to8(blend_normals_rnm(
            rk_n * np.array([0.65, 0.65, 1.0], dtype=np.float32),
            height_to_normal_f32(0.24 * furrow + 0.08 * bark_micro, 2.4), 0.75) * 0.5 + 0.5)
    else:
        t_b = sstep(furrow, -1.2, 1.2)
        bark_col = mix((0.12, 0.09, 0.068), (0.30, 0.23, 0.17), t_b)
        bark_nrm = to8(height_to_normal_f32(0.28 * furrow + 0.10 * bark_micro, 2.6) * 0.5 + 0.5)
    bark_rough = np.clip(0.80 + 0.12 * np.tanh(-furrow), 0.68, 0.96)
    save_rgb(to8(np.clip(bark_col, 0.0, 1.0)), os.path.join(tex_dir, "bark_albedo.jpg"))
    save_gray(bark_rough, os.path.join(tex_dir, "bark_rough.png"))
    save_rgb(bark_nrm, os.path.join(tex_dir, "bark_normal.jpg"))

    # 8. Dark colonial garden mulch / soil bed
    soil_n = fnoise(sn, 0.42, 1241, kmax=sn * 0.42)
    soil_m = fnoise(sn, 1.25, 1242)
    soil_col = mix((0.085, 0.065, 0.048), (0.19, 0.145, 0.105), sstep(0.55 * soil_n + 0.45 * soil_m, -1.2, 1.2))
    soil_rough = np.clip(0.88 + 0.08 * np.tanh(-soil_n), 0.78, 0.97)
    soil_nrm = to8(height_to_normal_f32(0.22 * soil_n + 0.14 * soil_m, 2.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(soil_col, 0.0, 1.0)), os.path.join(tex_dir, "soil_albedo.jpg"))
    save_gray(soil_rough, os.path.join(tex_dir, "soil_rough.png"))
    save_rgb(soil_nrm, os.path.join(tex_dir, "soil_normal.jpg"))

    # 9. Hardy colonial botanical veined foliage texture (olive/sage/pine-green)
    lf_m = fnoise(sn, 1.30, 1251)
    lf_f = fnoise(sn, 0.55, 1252, ax=2.2, ay=0.8)
    vein = np.exp(-((xx - 0.5) * 18.0) ** 2) * 0.35
    lf_col = mix((0.11, 0.22, 0.085), (0.27, 0.41, 0.16), sstep(0.65 * lf_m + 0.35 * lf_f + vein, -1.0, 1.15))
    lf_rough = np.clip(0.58 + 0.14 * np.tanh(-lf_f), 0.44, 0.78)
    lf_nrm = to8(height_to_normal_f32(0.14 * lf_f + 0.10 * vein, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(lf_col, 0.0, 1.0)), os.path.join(tex_dir, "foliage_albedo.jpg"))
    save_gray(lf_rough, os.path.join(tex_dir, "foliage_rough.png"))
    save_rgb(lf_nrm, os.path.join(tex_dir, "foliage_normal.jpg"))

    print("  generated Frontier Composite CC0 photographic + botanical PBR texture set")


# =============================================================================
# 2. BLENDER MATERIALS (matching src/render/build_renderer.cpp heroRoleFromName)
# =============================================================================
def load_packed_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=False)
    img.colorspace_settings.name = colorspace
    img.pack()
    return img


def make_pbr_mat(name, tex_dir, prefix, metallic=0.05, normal_strength=0.85, ext="jpg"):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")

    t_c = nt.nodes.new("ShaderNodeTexImage")
    t_c.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_albedo.{ext}"), "sRGB")
    nt.links.new(t_c.outputs["Color"], bsdf.inputs["Base Color"])

    t_r = nt.nodes.new("ShaderNodeTexImage")
    t_r.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_rough.png"), "Non-Color")
    nt.links.new(t_r.outputs["Color"], bsdf.inputs["Roughness"])

    t_n = nt.nodes.new("ShaderNodeTexImage")
    t_n.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_normal.{ext}"), "Non-Color")
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nmap.inputs["Strength"].default_value = normal_strength
    nt.links.new(t_n.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

    bsdf.inputs["Metallic"].default_value = metallic
    return mat


def make_simple_mat(name, base_color, metallic, roughness, emission=None, emission_strength=0.0):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*base_color, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if emission is not None:
        bsdf.inputs["Emission Color"].default_value = (*emission, 1.0)
        bsdf.inputs["Emission Strength"].default_value = emission_strength
    return mat


def create_materials(tex_dir):
    return {
        "ceramic": make_pbr_mat("outpost_ceramic", tex_dir, "ceramic", metallic=0.06, normal_strength=0.68),
        "steel_dark": make_pbr_mat("outpost_steel_dark", tex_dir, "steel_dark", metallic=0.84, normal_strength=0.85),
        "steel_mid": make_pbr_mat("outpost_steel_mid", tex_dir, "steel_mid", metallic=0.86, normal_strength=0.65),
        "copper": make_pbr_mat("outpost_copper", tex_dir, "copper", metallic=0.90, normal_strength=0.72),
        "hazard": make_pbr_mat("outpost_hazard_orange", tex_dir, "hazard", metallic=0.08, normal_strength=0.60),
        "concrete": make_pbr_mat("outpost_concrete", tex_dir, "concrete", metallic=0.03, normal_strength=0.86),
        "asphalt": make_pbr_mat("outpost_asphalt", tex_dir, "asphalt", metallic=0.04, normal_strength=0.88),
        "basalt": make_pbr_mat("outpost_basalt", tex_dir, "basalt", metallic=0.04, normal_strength=0.90),
        "solar": make_pbr_mat("outpost_solar", tex_dir, "solar", metallic=0.55, normal_strength=0.55),
        "bark": make_pbr_mat("outpost_bark", tex_dir, "bark", metallic=0.0, normal_strength=0.95),
        "soil": make_pbr_mat("outpost_soil", tex_dir, "soil", metallic=0.0, normal_strength=0.90),
        "foliage": make_pbr_mat("outpost_foliage", tex_dir, "foliage", metallic=0.0, normal_strength=0.60),
        "glass": make_simple_mat("outpost_glass", (0.12, 0.26, 0.36), metallic=0.14, roughness=0.06),
        "holo": make_simple_mat("outpost_holo", (0.14, 0.74, 0.90), metallic=0.05, roughness=0.10,
                                emission=(0.24, 0.86, 0.98), emission_strength=1.15),
        "crystal": make_simple_mat("outpost_crystal", (0.14, 0.74, 0.94), metallic=0.10, roughness=0.08,
                                   emission=(0.24, 0.84, 0.98), emission_strength=1.30),
        "cyan": make_simple_mat("outpost_cyan", (0.18, 0.80, 0.96), metallic=0.15, roughness=0.14,
                                emission=(0.26, 0.86, 1.00), emission_strength=1.30),
        "amber": make_simple_mat("outpost_amber", (0.94, 0.62, 0.18), metallic=0.15, roughness=0.18,
                                 emission=(0.98, 0.66, 0.20), emission_strength=1.22),
        "paint_white": make_simple_mat("outpost_paint_white", (0.85, 0.86, 0.84), metallic=0.02, roughness=0.62),
        "paint_amber": make_simple_mat("outpost_paint_amber", (0.86, 0.62, 0.16), metallic=0.02, roughness=0.58),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & HARD-SURFACE BMESH PRIMITIVES
# =============================================================================
# Site / parcel coordinates: +X east, +Y up, +Z north.
# glTF export_yup=True maps Blender (bx, by, bz) -> glTF (bx, bz, -by).
def S(x, y, z):
    return Vector((x, -z, y))


def build_chamfer_box(center_site, axis_x, axis_y, axis_z, half_extents, bevel_offset=0.02, segments=2):
    bm = bmesh.new()
    hx, hy, hz = half_extents
    ax = Vector(axis_x).normalized()
    ay = Vector(axis_y).normalized()
    az = Vector(axis_z).normalized()
    c = Vector(center_site)
    corners = []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                p = c + ax * (sx * hx) + ay * (sy * hy) + az * (sz * hz)
                corners.append(bm.verts.new(S(p.x, p.y, p.z)))
    for fi in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
        bm.faces.new([corners[k] for k in fi])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel_offset, offset_type="OFFSET",
                        segments=segments, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_box(cx, cy, cz, hx, hy, hz, bevel=0.02, segs=2):
    return build_chamfer_box((cx, cy, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1), (hx, hy, hz), bevel, segs)


def build_beam(p0, p1, half_w, half_d, bevel=0.014, segs=2):
    """Rectangular structural steel girder between p0 and p1."""
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    length = d.length
    if length < 1e-5:
        return bmesh.new()
    ay = d.normalized()
    ref = Vector((0, 1, 0)) if abs(ay.y) < 0.92 else Vector((1, 0, 0))
    ax = ref.cross(ay).normalized()
    az = ay.cross(ax).normalized()
    return build_chamfer_box((v0 + v1) * 0.5, ax, ay, az, (half_w, length * 0.5, half_d), bevel, segs)


def build_bolt_row(bm_list, p0, p1, count, radius=0.022, height=0.018, normal=(0, 1, 0)):
    """Add a row of hexagonal bolt heads along segment p0 -> p1."""
    v0, v1 = Vector(p0), Vector(p1)
    n = Vector(normal).normalized()
    ref = Vector((0, 1, 0)) if abs(n.y) < 0.9 else Vector((1, 0, 0))
    tx = ref.cross(n).normalized()
    tz = n.cross(tx).normalized()
    for i in range(count):
        t = (i + 0.5) / count if count > 1 else 0.5
        c = v0.lerp(v1, t)
        bm = bmesh.new()
        r0, r1 = [], []
        for k in range(6):
            a = k * math.pi / 3.0
            off = tx * (math.cos(a) * radius) + tz * (math.sin(a) * radius)
            p_lo = c + off - n * (height * 0.3)
            p_hi = c + off + n * (height * 0.7)
            r0.append(bm.verts.new(S(p_lo.x, p_lo.y, p_lo.z)))
            r1.append(bm.verts.new(S(p_hi.x, p_hi.y, p_hi.z)))
        bm.faces.new(list(reversed(r0)))
        bm.faces.new(r1)
        for k in range(6):
            j = (k + 1) % 6
            bm.faces.new([r0[k], r0[j], r1[j], r1[k]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm_list.append(bm)


def build_frustum(cx, y0, y1, cz, r0, r1, sides=16, phase=0.0, bevel=0.02, bevel_segs=2):
    bm = bmesh.new()
    v0, v1 = [], []
    for i in range(sides):
        a = phase + 2.0 * math.pi * i / sides
        ca, sa = math.cos(a), math.sin(a)
        v0.append(bm.verts.new(S(cx + ca * r0, y0, cz + sa * r0)))
        v1.append(bm.verts.new(S(cx + ca * r1, y1, cz + sa * r1)))
    bm.faces.new(list(reversed(v0)))
    bm.faces.new(v1)
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([v0[i], v0[j], v1[j], v1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.72]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_chamfer_rect_prism(cx, y0, y1, cz, hx0, hz0, hx1, hz1, cut0, cut1, bevel=0.02, bevel_segs=2):
    def oct_pts(hx, hz, cut):
        c = min(cut, hx * 0.65, hz * 0.65)
        return [
            (hx - c, hz), (hx, hz - c), (hx, -hz + c), (hx - c, -hz),
            (-hx + c, -hz), (-hx, -hz + c), (-hx, hz - c), (-hx + c, hz),
        ]
    bm = bmesh.new()
    p0 = oct_pts(hx0, hz0, cut0)
    p1 = oct_pts(hx1, hz1, cut1)
    v0 = [bm.verts.new(S(cx + x, y0, cz + z)) for (x, z) in p0]
    v1 = [bm.verts.new(S(cx + x, y1, cz + z)) for (x, z) in p1]
    bm.faces.new(list(reversed(v0)))
    bm.faces.new(v1)
    n = len(p0)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new([v0[i], v0[j], v1[j], v1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, offset_type="OFFSET",
                        segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_ring_tube(cx, cy, cz, r_in, r_out, half_h, sides=32, phase=0.0, bevel=0.012, bevel_segs=2):
    bm = bmesh.new()
    in0, in1, out0, out1 = [], [], [], []
    for i in range(sides):
        a = phase + 2.0 * math.pi * i / sides
        ca, sa = math.cos(a), math.sin(a)
        in0.append(bm.verts.new(S(cx + ca * r_in, cy - half_h, cz + sa * r_in)))
        in1.append(bm.verts.new(S(cx + ca * r_in, cy + half_h, cz + sa * r_in)))
        out0.append(bm.verts.new(S(cx + ca * r_out, cy - half_h, cz + sa * r_out)))
        out1.append(bm.verts.new(S(cx + ca * r_out, cy + half_h, cz + sa * r_out)))
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([out0[i], out0[j], out1[j], out1[i]])
        bm.faces.new([in0[j], in0[i], in1[i], in1[j]])
        bm.faces.new([out1[i], out1[j], in1[j], in1[i]])
        bm.faces.new([in0[i], in0[j], out0[j], out0[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 abs(e.link_faces[0].normal.dot(e.link_faces[1].normal)) < 0.35]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_chamfer_ring(cx, cy, cz, hx_in, hz_in, cut_in, hx_out, hz_out, cut_out, half_h, bevel=0.015, bevel_segs=2):
    """Hollow chamfered octagonal rectangular ring (for planters, decks, grates)."""
    def oct_pts(hx, hz, cut):
        c = min(cut, hx * 0.65, hz * 0.65)
        return [
            (hx - c, hz), (hx, hz - c), (hx, -hz + c), (hx - c, -hz),
            (-hx + c, -hz), (-hx, -hz + c), (-hx, hz - c), (-hx + c, hz),
        ]
    bm = bmesh.new()
    pin = oct_pts(hx_in, hz_in, cut_in)
    pout = oct_pts(hx_out, hz_out, cut_out)
    in0 = [bm.verts.new(S(cx + x, cy - half_h, cz + z)) for (x, z) in pin]
    in1 = [bm.verts.new(S(cx + x, cy + half_h, cz + z)) for (x, z) in pin]
    out0 = [bm.verts.new(S(cx + x, cy - half_h, cz + z)) for (x, z) in pout]
    out1 = [bm.verts.new(S(cx + x, cy + half_h, cz + z)) for (x, z) in pout]
    for i in range(8):
        j = (i + 1) % 8
        bm.faces.new([out0[i], out0[j], out1[j], out1[i]])
        bm.faces.new([in0[j], in0[i], in1[i], in1[j]])
        bm.faces.new([out1[i], out1[j], in1[j], in1[i]])
        bm.faces.new([in0[i], in0[j], out0[j], out0[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, offset_type="OFFSET",
                        segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_strut(p0, p1, radius, sides=12):
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    if d.length < 1e-5:
        return bmesh.new()
    ax = d.normalized()
    ref = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
    u = ax.cross(ref).normalized()
    v = ax.cross(u).normalized()
    bm = bmesh.new()
    r0, r1 = [], []
    for i in range(sides):
        a = 2.0 * math.pi * i / sides
        off = u * (math.cos(a) * radius) + v * (math.sin(a) * radius)
        q0, q1 = v0 + off, v1 + off
        r0.append(bm.verts.new(S(q0.x, q0.y, q0.z)))
        r1.append(bm.verts.new(S(q1.x, q1.y, q1.z)))
    bm.faces.new(list(reversed(r0)))
    bm.faces.new(r1)
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([r0[i], r0[j], r1[j], r1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_tapered_tube(pts, radii, sides=10, cap_end=True):
    """Build a multi-segment organic tapered branch/conduit tube along site-coord points."""
    bm = bmesh.new()
    rings = []
    n = len(pts)
    prev_u = None
    for idx, (pt, rad) in enumerate(zip(pts, radii)):
        p = Vector(pt)
        if idx == 0:
            t = (Vector(pts[1]) - p).normalized()
        elif idx == n - 1:
            t = (p - Vector(pts[idx - 1])).normalized()
        else:
            t = (Vector(pts[idx + 1]) - Vector(pts[idx - 1])).normalized()
        if prev_u is None:
            ref = Vector((1, 0, 0)) if abs(t.x) < 0.85 else Vector((0, 0, 1))
            u = t.cross(ref).normalized()
        else:
            u = (prev_u - t * prev_u.dot(t))
            if u.length < 1e-5:
                ref = Vector((1, 0, 0)) if abs(t.x) < 0.85 else Vector((0, 0, 1))
                u = t.cross(ref).normalized()
            else:
                u.normalize()
        v = t.cross(u).normalized()
        prev_u = u
        ring = []
        for s in range(sides):
            a = 2.0 * math.pi * s / sides
            q = p + (u * math.cos(a) + v * math.sin(a)) * rad
            ring.append(bm.verts.new(S(q.x, q.y, q.z)))
        rings.append(ring)
    bm.faces.new(list(reversed(rings[0])))
    for k in range(n - 1):
        for s in range(sides):
            ns = (s + 1) % sides
            bm.faces.new([rings[k][s], rings[k][ns], rings[k + 1][ns], rings[k + 1][s]])
    if cap_end:
        bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_dish(center_site, aim_dir, radius, depth, rings=6, segs=24):
    """Parabolic radar dish oriented along aim_dir."""
    bm = bmesh.new()
    c = Vector(center_site)
    ax = Vector(aim_dir).normalized()
    ref = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
    u = ax.cross(ref).normalized()
    v = ax.cross(u).normalized()
    thick = 0.045
    front_rings, back_rings = [], []
    v_cf = bm.verts.new(S(c.x, c.y, c.z))
    cb = c - ax * thick
    v_cb = bm.verts.new(S(cb.x, cb.y, cb.z))
    for ri in range(1, rings + 1):
        t = ri / rings
        rr = radius * t
        dd = depth * t * t
        rf, rb = [], []
        for si in range(segs):
            a = 2.0 * math.pi * si / segs
            rad_v = u * (math.cos(a) * rr) + v * (math.sin(a) * rr)
            pf = c + rad_v + ax * dd
            pb = pf - ax * thick
            rf.append(bm.verts.new(S(pf.x, pf.y, pf.z)))
            rb.append(bm.verts.new(S(pb.x, pb.y, pb.z)))
        front_rings.append(rf)
        back_rings.append(rb)
    for si in range(segs):
        ns = (si + 1) % segs
        bm.faces.new([v_cf, front_rings[0][si], front_rings[0][ns]])
        bm.faces.new([v_cb, back_rings[0][ns], back_rings[0][si]])
    for ri in range(rings - 1):
        for si in range(segs):
            ns = (si + 1) % segs
            bm.faces.new([front_rings[ri][si], front_rings[ri + 1][si], front_rings[ri + 1][ns], front_rings[ri][ns]])
            bm.faces.new([back_rings[ri][ns], back_rings[ri + 1][ns], back_rings[ri + 1][si], back_rings[ri][si]])
    for si in range(segs):
        ns = (si + 1) % segs
        bm.faces.new([front_rings[-1][si], back_rings[-1][si], back_rings[-1][ns], front_rings[-1][ns]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_torus_coil(cx, cy, cz, major_r, minor_r, maj_segs=28, min_segs=10):
    """Smooth toroidal copper heatsink/induction coil ring."""
    bm = bmesh.new()
    rings = []
    for i in range(maj_segs):
        a = 2.0 * math.pi * i / maj_segs
        ca, sa = math.cos(a), math.sin(a)
        ring = []
        for j in range(min_segs):
            b = 2.0 * math.pi * j / min_segs
            cb, sb = math.cos(b), math.sin(b)
            rr = major_r + minor_r * cb
            yy = cy + minor_r * sb
            ring.append(bm.verts.new(S(cx + ca * rr, yy, cz + sa * rr)))
        rings.append(ring)
    for i in range(maj_segs):
        ni = (i + 1) % maj_segs
        for j in range(min_segs):
            nj = (j + 1) % min_segs
            bm.faces.new([rings[i][j], rings[ni][j], rings[ni][nj], rings[i][nj]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_truss_bay(steel_dark, steel_mid, p00, p10, p01, p11, strut_r=0.055, brace_r=0.042):
    """Add an X-braced industrial steel truss panel between 4 corner points."""
    steel_dark.append(build_beam(p00, p11, brace_r, brace_r, bevel=0.008, segs=1))
    steel_dark.append(build_beam(p10, p01, brace_r, brace_r, bevel=0.008, segs=1))
    mid = (Vector(p00) + Vector(p10) + Vector(p01) + Vector(p11)) * 0.25
    steel_mid.append(build_box(mid.x, mid.y, mid.z, brace_r * 1.9, brace_r * 1.9, brace_r * 1.9, bevel=0.01, segs=1))


def merge_bmeshes(bm_list):
    out = bmesh.new()
    for src in bm_list:
        vmap = {}
        for v in src.verts:
            vmap[v.index] = out.verts.new(v.co)
        for f in src.faces:
            try:
                out.faces.new([vmap[v.index] for v in f.verts])
            except ValueError:
                pass
        src.free()
    return out


def finalize_mesh_obj(name, bm, mat, tile_m=2.4, block_tone=0.5, base_ao=1.0,
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=36.0,
                      planar_uv_xy=None, canopy_ao_center=None):
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    if smooth_angle_deg > 0.0:
        cos_thresh = math.cos(math.radians(smooth_angle_deg))
        sharp_edges = [
            e for e in bm.edges
            if len(e.link_faces) == 2 and e.link_faces[0].normal.dot(e.link_faces[1].normal) < cos_thresh
        ]
        if sharp_edges:
            bmesh.ops.split_edges(bm, edges=sharp_edges)
        bm.normal_update()

    uv_layer = bm.loops.layers.uv.verify()
    col_layer = bm.loops.layers.color.verify()

    vert_wear = {}
    vert_cav = {}
    for v in bm.verts:
        faces = v.link_faces
        if not faces:
            vert_wear[v.index] = 0.0
            vert_cav[v.index] = 1.0
            continue
        avg_n = Vector((0.0, 0.0, 0.0))
        for f in faces:
            avg_n += f.normal
        if avg_n.length > 1e-6:
            avg_n.normalize()
        nbr_sum = Vector((0.0, 0.0, 0.0))
        nbr_cnt = 0
        min_dot = 1.0
        for e in v.link_edges:
            nbr_sum += e.other_vert(v).co
            nbr_cnt += 1
            if len(e.link_faces) == 2:
                d = max(-1.0, min(1.0, e.link_faces[0].normal.dot(e.link_faces[1].normal)))
                if d < min_dot:
                    min_dot = d
        curv = (v.co - nbr_sum / nbr_cnt).dot(avg_n) if nbr_cnt > 0 else 0.0
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.40)) if curv > 0.0003 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 22.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.68) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.45, -curv * 18.0))

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            p = loop.vert.co  # Blender coords: x=site.x, y=-site.z, z=site.y
            if planar_uv_xy is not None:
                x0, x1, y0, y1 = planar_uv_xy
                u = (p.x - x0) / max(x1 - x0, 1e-4)
                v_coord = (p.z - y0) / max(y1 - y0, 1e-4)
            else:
                if ax >= ay and ax >= az:
                    u, v_coord = p.y / tile_m, p.z / tile_m
                elif ay >= ax and ay >= az:
                    u, v_coord = p.x / tile_m, p.z / tile_m
                else:
                    u, v_coord = p.x / tile_m, p.y / tile_m
            loop[uv_layer].uv = (u, v_coord)
            wear = vert_wear.get(loop.vert.index, 0.0)
            ao = base_ao * vert_cav.get(loop.vert.index, 1.0)
            tone = block_tone
            if canopy_ao_center is not None:
                cx_s, cy_s, cz_s, r_can = canopy_ao_center
                d_can = Vector((p.x - cx_s, p.y + cz_s, p.z - cy_s))
                radial = min(1.0, d_can.length / max(r_can, 0.1))
                top_f = max(0.0, min(1.0, (p.z - (cy_s - r_can * 0.7)) / (r_can * 1.5)))
                ao = 0.42 + 0.58 * (0.55 * radial + 0.45 * top_f)
                tone = 0.30 + 0.55 * top_f + 0.15 * math.sin(p.x * 3.7 + p.y * 4.1)
                wear = top_f * 0.6
            else:
                if contact_y is not None:
                    dy = p.z - contact_y
                    if dy < 0.55:
                        ao *= 0.62 + 0.38 * max(0.0, min(1.0, dy / 0.55))
                if n.z < -0.5:
                    ao *= 0.72
            loop[col_layer] = (wear, max(0.26, min(1.0, ao)), max(0.05, min(0.95, tone)), 1.0)

    bmesh.ops.triangulate(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(mat)
    use_smooth = smooth_angle_deg > 0.0
    for poly in mesh.polygons:
        poly.use_smooth = use_smooth
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def emit_groups(groups, mats, prefix="frontier"):
    objs = []
    for key, spec in groups.items():
        bms, tile_m, tone, ao, contact_y, wear, smooth_deg = spec[:7]
        extra = spec[7] if len(spec) > 7 else {}
        if not bms:
            continue
        objs.append(finalize_mesh_obj(
            f"{prefix}_{key}", merge_bmeshes(bms), mats[key],
            tile_m=tile_m, block_tone=tone, base_ao=ao,
            contact_y=contact_y, edge_wear_boost=wear, smooth_angle_deg=smooth_deg,
            **extra,
        ))
    return objs


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def export_glb(out_path):
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    bpy.ops.export_scene.gltf(
        filepath=out_path,
        export_format="GLB",
        export_yup=True,
        export_apply=True,
        export_texcoords=True,
        export_normals=True,
        export_tangents=True,
        export_attributes=True,
        export_materials="EXPORT",
        export_image_format="AUTO",
    )
    sz_mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
    tris = sum(len(o.data.polygons) for o in bpy.data.objects if o.type == "MESH")
    print(f"  exported {os.path.basename(out_path):34s} ({tris:6,d} tris, {sz_mb:.2f} MB)")
    return tris


# =============================================================================
# 4. STRUCTURAL MODULES (ids 0..5) — Colonial Modular Concrete & Steel Trusses
# =============================================================================
def build_foundation_slab(mats):
    """id 0 FoundationSlab: 8 x 8 m bolted concrete terrace deck on dark-steel X-truss substructure."""
    basalt, concrete, steel_dark, steel_mid, copper, hazard, amber = [], [], [], [], [], [], []

    # Recessed dark-basalt grounding core (y=-1.5..0.16) so terrain never pokes through
    basalt.append(build_chamfer_rect_prism(0, -1.5, 0.16, 0, 3.68, 3.68, 3.65, 3.65, 0.24, 0.22, bevel=0.03))

    # Heavy under-deck steel girder substructure around all 4 sides (y=-1.45..0.24)
    col_offs = (-3.82, -1.28, 1.28, 3.82)
    for side in (-1, 1):
        # Upper & lower perimeter steel I-beam rails
        steel_dark.append(build_box(0, 0.24, side * 3.86, 3.96, 0.12, 0.12, bevel=0.018))
        steel_dark.append(build_box(side * 3.86, 0.24, 0, 0.12, 0.12, 3.96, bevel=0.018))
        steel_dark.append(build_box(0, -1.32, side * 3.84, 3.92, 0.10, 0.10, bevel=0.016))
        steel_dark.append(build_box(side * 3.84, -1.32, 0, 0.10, 0.10, 3.92, bevel=0.016))
        # Vertical H-beam columns & diagonal X-braces
        for i, off in enumerate(col_offs):
            steel_dark.append(build_box(off, -0.54, side * 3.86, 0.11, 0.82, 0.11, bevel=0.014))
            steel_dark.append(build_box(side * 3.86, -0.54, off, 0.11, 0.82, 0.11, bevel=0.014))
            steel_mid.append(build_box(off, 0.24, side * 3.97, 0.14, 0.10, 0.025, bevel=0.008, segs=1))
            steel_mid.append(build_box(side * 3.97, 0.24, off, 0.025, 0.10, 0.14, bevel=0.008, segs=1))
            if i < len(col_offs) - 1:
                o0, o1 = col_offs[i], col_offs[i + 1]
                build_truss_bay(steel_dark, steel_mid,
                                (o0, -1.24, side * 3.84), (o1, -1.24, side * 3.84),
                                (o0, 0.14, side * 3.84), (o1, 0.14, side * 3.84), brace_r=0.045)
                build_truss_bay(steel_dark, steel_mid,
                                (side * 3.84, -1.24, o0), (side * 3.84, -1.24, o1),
                                (side * 3.84, 0.14, o0), (side * 3.84, 0.14, o1), brace_r=0.045)

    # Interlocking 4x4 beveled colonial concrete terrace deck slabs (top flush at y=0.50)
    tile_w = 1.92
    for ix in range(4):
        for iz in range(4):
            tx = -2.94 + ix * 1.96
            tz = -2.94 + iz * 1.96
            concrete.append(build_box(tx, 0.36, tz, tile_w * 0.49, 0.14, tile_w * 0.49, bevel=0.022, segs=2))

    # Bolted perimeter steel deck fascia & corner anchor plates
    for s in (-1, 1):
        steel_dark.append(build_box(0, 0.38, s * 3.94, 3.98, 0.11, 0.06, bevel=0.015))
        steel_dark.append(build_box(s * 3.94, 0.38, 0, 0.06, 0.11, 3.98, bevel=0.015))
        build_bolt_row(copper, (-3.4, 0.38, s * 4.00), (3.4, 0.38, s * 4.00), 8, 0.020, 0.014, (0, 0, s))
        build_bolt_row(copper, (s * 4.00, 0.38, -3.4), (s * 4.00, 0.38, 3.4), 8, 0.020, 0.014, (s, 0, 0))
    for sx in (-1, 1):
        for sz in (-1, 1):
            steel_mid.append(build_box(sx * 3.68, 0.485, sz * 3.68, 0.25, 0.02, 0.25, bevel=0.01))
            build_bolt_row(copper, (sx * 3.55, 0.505, sz * 3.55), (sx * 3.81, 0.505, sz * 3.81), 2, 0.022, 0.014)

    # Subtle hazard edge marker & amber guide strip on +Z edge
    hazard.append(build_box(0, 0.38, 4.00, 1.85, 0.045, 0.02, bevel=0.008, segs=1))
    amber.append(build_box(0, 0.38, 4.02, 1.45, 0.018, 0.01, bevel=0.004, segs=1))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, -1.5, 0.95, 34.0),
        "concrete": (concrete, 2.4, 0.54, 0.95, 0.22, 0.85, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, -1.4, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_foundation")


def build_wall_solid(mats):
    """id 1 WallSolid: 8 x 0.5 x 4 m reinforced colonial composite armor wall with steel exo-ribs."""
    ceramic, steel_dark, steel_mid, copper, hazard = [], [], [], [], []

    # Heavy dark-steel armored dado base (y=0..0.52)
    steel_dark.append(build_box(0, 0.26, 0, 4.0, 0.26, 0.29, bevel=0.024, segs=2))
    # Recessed horizontal reveal seam
    steel_mid.append(build_box(0, 0.54, 0, 3.98, 0.04, 0.23, bevel=0.01))

    # 3 bays x 2 tiers of beveled weathered off-white composite hull armor panels
    for bx in (-2.64, 0.0, 2.64):
        ceramic.append(build_box(bx, 1.36, 0, 1.22, 0.78, 0.24, bevel=0.024, segs=2))
        ceramic.append(build_box(bx, 2.98, 0, 1.22, 0.76, 0.24, bevel=0.024, segs=2))
        # Mid-height steel belt & burnt-orange hazard trim stripe
        steel_dark.append(build_box(bx, 2.18, 0, 1.20, 0.06, 0.265, bevel=0.012))
        for side in (-1, 1):
            hazard.append(build_box(bx, 2.18, side * 0.268, 0.92, 0.032, 0.012, bevel=0.005, segs=1))
            # Armored ventilation louver slats on lower bay
            for ly in (0.86, 0.98, 1.10, 1.22):
                steel_dark.append(build_box(bx, ly, side * 0.248, 0.46, 0.024, 0.024, bevel=0.006, segs=1))
            # Recessed inspection hatch frame on upper bay
            steel_mid.append(build_box(bx, 3.00, side * 0.245, 0.36, 0.24, 0.015, bevel=0.008, segs=1))

    # 4 heavy dark-steel vertical exo-ribs with gusset brackets & hex bolt rows
    for rx in (-3.90, -1.32, 1.32, 3.90):
        steel_dark.append(build_box(rx, 2.04, 0, 0.12, 1.88, 0.31, bevel=0.022, segs=2))
        for gy in (0.64, 2.18, 3.66):
            steel_mid.append(build_box(rx, gy, 0, 0.17, 0.12, 0.33, bevel=0.014))
        for side in (-1, 1):
            build_bolt_row(copper, (rx, 0.80, side * 0.315), (rx, 3.52, side * 0.315), 6, 0.022, 0.016, (0, 0, side))

    # Heavy top steel coping beam (y=3.76..4.00)
    steel_dark.append(build_box(0, 3.88, 0, 4.0, 0.12, 0.30, bevel=0.022, segs=2))

    emit_groups({
        "ceramic": (ceramic, 2.4, 0.54, 0.96, 0.52, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
    }, mats, "frontier_wall")


def build_wall_window(mats):
    """id 2 WallWindow: 8 x 0.5 x 4 m armored frontier wall with deep-recessed viewport bay."""
    ceramic, steel_dark, steel_mid, copper, hazard, glass = [], [], [], [], [], []

    # Heavy dark-steel sill dado base (y=0..0.92)
    steel_dark.append(build_box(0, 0.46, 0, 4.0, 0.46, 0.29, bevel=0.024, segs=2))
    for side in (-1, 1):
        hazard.append(build_box(0, 0.82, side * 0.292, 2.10, 0.032, 0.012, bevel=0.005, segs=1))

    # Flanking off-white composite armor piers & vertical steel exo-ribs
    for sx in (-1, 1):
        ceramic.append(build_box(sx * 3.10, 2.44, 0, 0.86, 1.48, 0.245, bevel=0.022, segs=2))
        steel_dark.append(build_box(sx * 3.90, 2.02, 0, 0.11, 1.90, 0.31, bevel=0.02, segs=2))
        steel_dark.append(build_box(sx * 2.22, 2.07, 0, 0.11, 1.24, 0.32, bevel=0.02, segs=2))
        for side in (-1, 1):
            build_bolt_row(copper, (sx * 2.22, 1.08, side * 0.32), (sx * 2.22, 3.06, side * 0.32), 5, 0.022, 0.015, (0, 0, side))
            hazard.append(build_box(sx * 3.10, 2.18, side * 0.252, 0.68, 0.032, 0.012, bevel=0.005, segs=1))

    # Upper lintel composite panel & steel drip cornice
    ceramic.append(build_box(0, 3.55, 0, 2.22, 0.28, 0.25, bevel=0.02, segs=2))
    steel_dark.append(build_box(0, 3.88, 0, 4.0, 0.12, 0.32, bevel=0.022, segs=2))

    # Deep chamfered armored window surround + angled corner gussets + mullions
    steel_dark.append(build_box(0, 0.94, 0, 2.26, 0.07, 0.33, bevel=0.016))
    steel_dark.append(build_box(0, 3.22, 0, 2.26, 0.07, 0.33, bevel=0.016))
    for sx in (-1, 1):
        for sy, cy in ((-1, 1.12), (1, 3.04)):
            steel_mid.append(build_beam((sx * 2.14, cy - sy * 0.14, 0), (sx * 1.88, cy + sy * 0.14, 0), 0.05, 0.15, bevel=0.01, segs=1))
    for mx in (-0.98, 0.0, 0.98):
        steel_mid.append(build_box(mx, 2.08, 0, 0.055, 1.10, 0.16, bevel=0.012))
    steel_mid.append(build_box(0, 2.58, 0, 2.14, 0.04, 0.12, bevel=0.01))

    # Recessed dark armored glass pane
    glass.append(build_box(0, 2.08, 0, 2.12, 1.08, 0.04, bevel=0.0, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.4, 0.54, 0.96, 0.92, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_wall_window")


def build_pillar(mats):
    """id 3 Pillar: 1 x 1 x 4 m heavy bolted colonial steel girder & armored composite column."""
    ceramic, steel_dark, steel_mid, copper, hazard = [], [], [], [], []

    # Heavy bolted octagonal steel anchor pedestal (y=0..0.46)
    steel_dark.append(build_frustum(0, 0.0, 0.24, 0, 0.64, 0.60, sides=8, phase=math.pi / 8.0, bevel=0.022))
    steel_dark.append(build_frustum(0, 0.24, 0.46, 0, 0.56, 0.48, sides=8, phase=math.pi / 8.0, bevel=0.02))
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        steel_mid.append(build_chamfer_box((ca * 0.46, 0.46, sa * 0.46), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                           (0.15, 0.24, 0.06), 0.012, 2))
        build_bolt_row(copper, (ca * 0.56, 0.24, sa * 0.56), (ca * 0.56, 0.25, sa * 0.56), 1, 0.028, 0.02, (0, 1, 0))

    # Central structural steel core + 4 composite cladding panels + 4 corner steel flanges
    steel_dark.append(build_frustum(0, 0.46, 3.56, 0, 0.36, 0.35, sides=8, phase=math.pi / 8.0, bevel=0.015))
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        ceramic.append(build_chamfer_box((ca * 0.38, 2.00, sa * 0.38), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                         (0.06, 1.42, 0.20), 0.014, 2))
        # Corner flange rib
        ad = a + math.pi * 0.25
        cd, sd = math.cos(ad), math.sin(ad)
        steel_dark.append(build_chamfer_box((cd * 0.43, 2.00, sd * 0.43), (cd, 0, sd), (0, 1, 0), (-sd, 0, cd),
                                            (0.075, 1.50, 0.065), 0.012, 2))
        build_bolt_row(copper, (cd * 0.50, 0.72, sd * 0.50), (cd * 0.50, 3.30, sd * 0.50), 5, 0.018, 0.012, (cd, 0, sd))

    # 3 bolted clamp collars + burnt-orange hazard band near top
    for cy in (1.15, 2.00, 2.85):
        steel_mid.append(build_ring_tube(0, cy, 0, 0.39, 0.49, 0.055, sides=16, bevel=0.01))
    hazard.append(build_ring_tube(0, 3.34, 0, 0.39, 0.46, 0.045, sides=8, phase=math.pi / 8.0, bevel=0.008))

    # Copper utility conduit running up +X flank
    copper.append(build_strut((0.46, 0.35, 0.14), (0.46, 3.65, 0.14), 0.032, 10))
    copper.append(build_strut((0.46, 0.35, -0.14), (0.46, 3.65, -0.14), 0.032, 10))

    # Flared load-bearing bolted steel capital (y=3.56..4.00)
    steel_dark.append(build_frustum(0, 3.56, 3.84, 0, 0.46, 0.58, sides=8, phase=math.pi / 8.0, bevel=0.018))
    steel_mid.append(build_chamfer_rect_prism(0, 3.84, 4.00, 0, 0.58, 0.58, 0.58, 0.58, 0.14, 0.14, bevel=0.016))

    emit_groups({
        "ceramic": (ceramic, 2.0, 0.54, 0.96, 0.46, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
    }, mats, "frontier_pillar")


def build_roof_deck(mats):
    """id 4 RoofDeck: 8 x 8 x 0.4 m heavy industrial bolted roof deck with steel trusses & solar insets."""
    concrete, ceramic, steel_dark, steel_mid, copper, solar = [], [], [], [], [], []

    # Heavy dark-steel perimeter fascia frame (y=0..0.38)
    for s in (-1, 1):
        steel_dark.append(build_box(0, 0.19, s * 3.86, 4.0, 0.19, 0.14, bevel=0.022, segs=2))
        steel_dark.append(build_box(s * 3.86, 0.19, 0, 0.14, 0.19, 3.74, bevel=0.022, segs=2))
        build_bolt_row(copper, (-3.4, 0.19, s * 4.00), (3.4, 0.19, s * 4.00), 8, 0.02, 0.014, (0, 0, s))
    # Underside steel girder cross-beams
    for off in (-2.0, 0.0, 2.0):
        steel_dark.append(build_box(off, 0.12, 0, 0.14, 0.12, 3.74, bevel=0.014))
        steel_dark.append(build_box(0, 0.12, off, 3.74, 0.12, 0.14, bevel=0.014))

    # 4 interlocking concrete/composite roof deck panels (flush top at y=0.40) + recessed solar cells
    for ix in (-1, 1):
        for iz in (-1, 1):
            concrete.append(build_box(ix * 1.86, 0.30, iz * 1.86, 1.80, 0.10, 1.80, bevel=0.018))
            ceramic.append(build_box(ix * 1.86, 0.37, iz * 1.86, 1.56, 0.03, 1.56, bevel=0.012, segs=1))
            solar.append(build_box(ix * 1.86, 0.396, iz * 1.86, 1.30, 0.012, 1.30, bevel=0.006, segs=1))

    # Corner lifting lugs & bolted steel anchor plates
    for sx in (-1, 1):
        for sz in (-1, 1):
            steel_mid.append(build_box(sx * 3.72, 0.385, sz * 3.72, 0.25, 0.025, 0.25, bevel=0.01))
            build_bolt_row(copper, (sx * 3.60, 0.41, sz * 3.60), (sx * 3.84, 0.41, sz * 3.84), 2, 0.022, 0.014)

    emit_groups({
        "concrete": (concrete, 2.2, 0.52, 0.95, None, 0.85, 34.0),
        "ceramic": (ceramic, 2.2, 0.56, 0.96, None, 0.85, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "solar": (solar, 1.4, 0.50, 0.96, None, 0.4, 24.0),
    }, mats, "frontier_roof")


def build_ramp(mats):
    """id 5 Ramp: 4 x 8 x 4 m heavy industrial grated steel terrace stairs with bolted stringers."""
    asphalt, steel_dark, steel_mid, copper, hazard = [], [], [], [], []

    n_steps = 16
    dz = 8.0 / n_steps
    dy = 4.0 / n_steps
    for i in range(n_steps):
        z_c = -4.0 + (i + 0.5) * dz
        top_y = (i + 1) * dy
        # Heavy dark-steel open-riser industrial tread frame + anti-slip grated tread
        steel_dark.append(build_box(0, top_y - 0.06, z_c, 1.82, 0.05, dz * 0.48, bevel=0.012, segs=2))
        asphalt.append(build_box(0, top_y - 0.018, z_c, 1.76, 0.02, dz * 0.42, bevel=0.008, segs=1))
        # Subtle ribbed grate bars across each tread
        for gx in (-1.2, -0.6, 0.0, 0.6, 1.2):
            steel_mid.append(build_box(gx, top_y - 0.005, z_c, 0.025, 0.01, dz * 0.42, bevel=0.004, segs=1))
        # Front nosing accent strip (burnt-orange hazard on bottom & top steps, steel on middle)
        if i in (0, n_steps - 1):
            hazard.append(build_box(0, top_y - 0.010, z_c - dz * 0.46, 1.76, 0.018, 0.028, bevel=0.005, segs=1))
        else:
            steel_mid.append(build_box(0, top_y - 0.010, z_c - dz * 0.46, 1.76, 0.016, 0.025, bevel=0.005, segs=1))

    # Under-stair structural steel support columns & diagonal bracing (matching terrace truss look)
    for sx in (-1, 1):
        for kz, ky in ((-1.2, 1.3), (1.4, 2.6), (3.7, 3.85)):
            steel_dark.append(build_box(sx * 1.78, ky * 0.5, kz, 0.10, ky * 0.5, 0.10, bevel=0.014))
        steel_dark.append(build_beam((sx * 1.78, 0.1, -1.2), (sx * 1.78, 2.5, 1.4), 0.045, 0.045, bevel=0.008, segs=1))
        steel_dark.append(build_beam((sx * 1.78, 1.2, -1.2), (sx * 1.78, 0.1, 1.4), 0.045, 0.045, bevel=0.008, segs=1))
        steel_dark.append(build_beam((sx * 1.78, 0.1, 1.4), (sx * 1.78, 3.7, 3.7), 0.045, 0.045, bevel=0.008, segs=1))
        steel_dark.append(build_beam((sx * 1.78, 2.5, 1.4), (sx * 1.78, 0.1, 3.7), 0.045, 0.045, bevel=0.008, segs=1))
    # Cross-tie beams under ramp
    for kz, ky in ((1.4, 1.4), (3.7, 2.0)):
        steel_dark.append(build_box(0, ky, kz, 1.76, 0.07, 0.07, bevel=0.01, segs=1))

    # Inclined heavy dark-steel C-channel side stringers + bolted industrial handrails
    slope_dir = Vector((0, 4.0, 8.0)).normalized()
    slope_up = Vector((0, 8.0, -4.0)).normalized()
    slope_len = math.hypot(4.0, 8.0)
    for sx in (-1, 1):
        steel_dark.append(build_chamfer_box((sx * 1.90, 2.02, 0.0), (1, 0, 0), slope_up, slope_dir,
                                            (0.11, 0.26, slope_len * 0.50), 0.018, 2))
        for k in range(5):
            t = k / 4.0
            pz = -3.75 + t * 7.5
            py = t * 3.75 + 0.22
            steel_dark.append(build_strut((sx * 1.90, py, pz), (sx * 1.90, py + 0.96, pz), 0.038, 10))
            steel_mid.append(build_box(sx * 1.90, py + 0.06, pz, 0.065, 0.065, 0.065, bevel=0.01, segs=1))
            build_bolt_row(copper, (sx * 1.97, py + 0.06, pz), (sx * 1.97, py + 0.06, pz), 1, 0.02, 0.014, (sx, 0, 0))
        steel_mid.append(build_strut((sx * 1.90, 1.18, -3.75), (sx * 1.90, 4.93, 3.75), 0.032, 12))
        steel_mid.append(build_strut((sx * 1.90, 0.72, -3.75), (sx * 1.90, 4.47, 3.75), 0.022, 10))

    emit_groups({
        "asphalt": (asphalt, 2.0, 0.48, 0.94, None, 0.85, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
    }, mats, "frontier_ramp")


# =============================================================================
# 5. HERO MODEL 1: HABITAT POD (id 6, 10 x 10 x 4.5 m, stackable)
# =============================================================================
def build_habitat_pod(mats):
    """id 6 HabitatPod: Chamfered trapezoidal pressurized colonial habitat with
    sloped upper shoulders, heavy dark-steel exo-ribs & bolted collars, 8 angled
    hydraulic stabilizer legs, protruding armored airlock hatches with metal steps,
    deep-set upper & lower multi-pane trapezoidal viewports, tilted roof solar/radiator
    wing panels, exterior coolant pipes, supply crates, and burnt-orange hazard trim."""
    basalt, ceramic, steel_dark, steel_mid, copper, hazard, solar, glass, cyan, amber = (
        [], [], [], [], [], [], [], [], [], []
    )

    # 1. Heavy dark-basalt & steel foundation skirt (y=-1.0..0.48)
    basalt.append(build_chamfer_rect_prism(0, -1.0, 0.30, 0, 4.86, 4.86, 4.74, 4.74, 0.92, 0.88, bevel=0.035, bevel_segs=2))
    steel_dark.append(build_chamfer_rect_prism(0, 0.30, 0.50, 0, 4.78, 4.78, 4.72, 4.72, 0.88, 0.86, bevel=0.024, bevel_segs=2))

    # 2. 8 heavy angled hydraulic stabilizer legs (4 corners + 4 flank anchors, matching concept art!)
    leg_anchors = [
        # 4 corner diagonal stabilizer legs
        (4.85, 4.85, 4.22, 4.22, 1.55),
        (-4.85, 4.85, -4.22, 4.22, 1.55),
        (4.85, -4.85, 4.22, -4.22, 1.55),
        (-4.85, -4.85, -4.22, -4.22, 1.55),
        # 4 flank hydraulic legs along +/-X sides
        (5.05, 2.85, 4.46, 2.85, 1.48),
        (5.05, -2.85, 4.46, -2.85, 1.48),
        (-5.05, 2.85, -4.46, 2.85, 1.48),
        (-5.05, -2.85, -4.46, -2.85, 1.48),
    ]
    for fx, fz, tx, tz, ty in leg_anchors:
        # Heavy bolted ground footpad
        steel_dark.append(build_chamfer_rect_prism(fx, -0.95, 0.14, fz, 0.36, 0.36, 0.28, 0.28, 0.08, 0.06, bevel=0.016))
        steel_mid.append(build_box(fx, 0.18, fz, 0.22, 0.05, 0.22, bevel=0.01, segs=1))
        # Outer dark-steel hydraulic cylinder (upper 60%) + gleaming steel piston rod (lower)
        p_foot = Vector((fx, 0.16, fz))
        p_top = Vector((tx, ty, tz))
        p_mid = p_foot.lerp(p_top, 0.42)
        steel_mid.append(build_strut(p_foot, p_top, 0.085, 12))
        steel_dark.append(build_strut(p_mid, p_top, 0.145, 14))
        copper.append(build_strut(p_foot.lerp(p_top, 0.38), p_foot.lerp(p_top, 0.46), 0.165, 14))
        # Upper shoulder clevis housing bolted to hull
        steel_dark.append(build_box(tx, ty, tz, 0.22, 0.22, 0.22, bevel=0.018))
        copper.append(build_box(tx, ty + 0.16, tz, 0.12, 0.05, 0.12, bevel=0.008, segs=1))

    # 3. Inner dark pressurized structural core (deep interior depth behind upper & lower viewports!)
    basalt.append(build_chamfer_rect_prism(0, 0.50, 2.55, 0, 4.02, 4.02, 4.02, 4.02, 0.72, 0.72, bevel=0.02))
    basalt.append(build_chamfer_rect_prism(0, 2.55, 4.18, 0, 4.02, 4.02, 3.20, 3.20, 0.72, 0.58, bevel=0.02))
    # Interior floor / deck shelves & interior console silhouettes visible through viewports
    for iy, hw in ((1.15, 4.24), (2.42, 4.24), (3.45, 3.62)):
        steel_dark.append(build_chamfer_rect_prism(0, iy - 0.05, iy + 0.05, 0, hw, hw, hw, hw, 0.72, 0.72, bevel=0.01, bevel_segs=1))

    # 4. Trapezoidal chamfered off-white composite hull shell (lower vertical y=0.50..2.58, upper sloped y=2.58..4.34)
    # 4 heavy corner composite armor piers (vertical lower + inward-sloped upper trapezoidal shoulder)
    for sx in (-1, 1):
        for sz in (-1, 1):
            ceramic.append(build_chamfer_rect_prism(sx * 3.92, 0.50, 2.58, sz * 3.92, 0.76, 0.76, 0.76, 0.76, 0.28, 0.28, bevel=0.022))
            ceramic.append(build_chamfer_rect_prism(sx * 3.55, 2.58, 4.30, sz * 3.55, 1.05, 1.05, 0.64, 0.64, 0.34, 0.22, bevel=0.022))

    # Lower dado & beltline composite armor panels on all 4 facades
    for s in (-1, 1):
        # +/-X long viewport facades: lower sill plate, mid-belt separator, upper cornice
        for bz in (-2.15, 0.0, 2.15):
            ceramic.append(build_box(s * 4.50, 0.84, bz, 0.16, 0.32, 0.98, bevel=0.022))
            ceramic.append(build_box(s * 4.50, 2.56, bz, 0.17, 0.16, 0.98, bevel=0.020))
            # Burnt-orange hazard trim stripe along the mid-beltline & sill
            hazard.append(build_box(s * 4.67, 2.56, bz, 0.018, 0.042, 0.82, bevel=0.005, segs=1))
            hazard.append(build_box(s * 4.66, 0.96, bz, 0.018, 0.032, 0.76, bevel=0.005, segs=1))
        # Sloped upper hull shoulder armor cheeks flanking upper viewports on +/-X
        for bz in (-2.95, 2.95):
            p0 = Vector((s * 4.46, 2.66, bz))
            p1 = Vector((s * 3.64, 4.24, bz))
            dir_up = (p1 - p0).normalized()
            dir_out = Vector((s * dir_up.y, -s * dir_up.x, 0.0)).normalized()
            ceramic.append(build_chamfer_box((p0 + p1) * 0.5, dir_out, dir_up, (0, 0, 1),
                                             (0.16, (p1 - p0).length * 0.50, 0.42), 0.020, 2))
        # +/-Z airlock end facades: flanking composite wall panels (lower + sloped upper)
        for bx in (-2.55, 2.55):
            ceramic.append(build_box(bx, 1.54, s * 4.48, 0.98, 1.02, 0.16, bevel=0.022))
            p0 = Vector((bx, 2.58, s * 4.46))
            p1 = Vector((bx * 0.88, 4.28, s * 3.64))
            dir_up = (p1 - p0).normalized()
            dir_out = Vector((0, -s * dir_up.z, s * dir_up.y)).normalized()
            ceramic.append(build_chamfer_box((p0 + p1) * 0.5, (1, 0, 0), dir_up, dir_out,
                                             (0.92, (p1 - p0).length * 0.50, 0.16), 0.020, 2))
            # Armored louver vents on upper sloped end panels
            for ly in (3.15, 3.38, 3.61):
                t = (ly - 2.58) / 1.70
                lz = s * (4.46 - t * 0.82)
                steel_dark.append(build_box(bx, ly, lz + s * 0.12, 0.52, 0.06, 0.08, bevel=0.01, segs=1))
        # Upper sloped center header above airlock
        p0 = Vector((0.0, 2.74, s * 4.46))
        p1 = Vector((0.0, 4.28, s * 3.64))
        dir_up = (p1 - p0).normalized()
        dir_out = Vector((0, -s * dir_up.z, s * dir_up.y)).normalized()
        ceramic.append(build_chamfer_box((p0 + p1) * 0.5, (1, 0, 0), dir_up, dir_out,
                                         (1.42, (p1 - p0).length * 0.50, 0.17), 0.022, 2))

    # 5. Heavy circumferential dark-steel exo-ribs & bolted collars wrapping up sides, over sloped shoulder, & across roof!
    for rz in (-3.25, -1.15, 1.15, 3.25):
        for sx in (-1, 1):
            # Lower vertical steel exo-rib
            steel_dark.append(build_box(sx * 4.68, 1.54, rz, 0.13, 1.08, 0.13, bevel=0.018, segs=2))
            build_bolt_row(copper, (sx * 4.82, 0.72, rz), (sx * 4.82, 2.38, rz), 5, 0.022, 0.015, (sx, 0, 0))
            # Sloped shoulder steel exo-rib
            p_lo = Vector((sx * 4.68, 2.58, rz))
            p_hi = Vector((sx * 3.82, 4.34, rz))
            steel_dark.append(build_beam(p_lo, p_hi, 0.13, 0.13, bevel=0.018, segs=2))
            # Shoulder knee gusset collar
            steel_mid.append(build_box(sx * 4.66, 2.58, rz, 0.16, 0.14, 0.16, bevel=0.014))
            steel_mid.append(build_box(sx * 3.82, 4.34, rz, 0.16, 0.12, 0.16, bevel=0.014))
        # Roof spanning exo-rib connecting left & right sloped ribs
        steel_dark.append(build_box(0.0, 4.38, rz, 3.82, 0.10, 0.13, bevel=0.016))
        build_bolt_row(copper, (-3.4, 4.49, rz), (3.4, 4.49, rz), 8, 0.020, 0.014, (0, 1, 0))

    # Longitudinal upper/lower steel belt beams on +/-Z faces
    for s in (-1, 1):
        for rx in (-3.55, -1.52, 1.52, 3.55):
            steel_dark.append(build_box(rx, 1.54, s * 4.66, 0.11, 1.08, 0.12, bevel=0.016))
            p_lo = Vector((rx, 2.58, s * 4.66))
            p_hi = Vector((rx * 0.90, 4.32, s * 3.80))
            steel_dark.append(build_beam(p_lo, p_hi, 0.11, 0.11, bevel=0.014, segs=2))
            build_bolt_row(copper, (rx, 0.76, s * 4.79), (rx, 2.34, s * 4.79), 5, 0.020, 0.014, (0, 0, s))

    # 6. Protruding armored airlock hatches on front (-Z) and rear (+Z) with metal entry steps!
    for s in (-1, 1):
        # Heavy protruding chamfered steel airlock vestibule frame
        steel_dark.append(build_box(0.0, 1.66, s * 4.76, 1.32, 1.18, 0.34, bevel=0.028, segs=2))
        steel_mid.append(build_box(0.0, 1.66, s * 5.06, 1.12, 1.04, 0.08, bevel=0.020, segs=2))
        # Recessed armored airlock door leaf with vertical viewport & locking wheel/bar
        ceramic.append(build_box(0.0, 1.64, s * 5.10, 0.86, 0.94, 0.06, bevel=0.018))
        steel_dark.append(build_box(0.0, 1.98, s * 5.15, 0.34, 0.32, 0.04, bevel=0.012))
        glass.append(build_box(0.0, 1.98, s * 5.17, 0.26, 0.24, 0.02, bevel=0.0, segs=1))
        # Heavy steel door hinges + grab handle + keypad + status LEDs
        for hy in (1.02, 1.64, 2.26):
            steel_dark.append(build_box(-0.92, hy, s * 5.12, 0.09, 0.08, 0.07, bevel=0.01, segs=1))
        copper.append(build_box(0.68, 1.56, s * 5.18, 0.05, 0.24, 0.04, bevel=0.008))
        steel_dark.append(build_box(1.16, 1.66, s * 5.10, 0.11, 0.18, 0.06, bevel=0.01))
        cyan.append(build_box(1.16, 1.76, s * 5.16, 0.055, 0.025, 0.012, bevel=0.004, segs=1))
        amber.append(build_box(1.16, 1.68, s * 5.16, 0.03, 0.02, 0.012, bevel=0.004, segs=1))
        hazard.append(build_box(0.0, 2.76, s * 5.06, 0.98, 0.045, 0.03, bevel=0.008, segs=1))
        # Protruding industrial metal entry steps (4 steps leading up to airlock sill!)
        for st in range(4):
            sy = 0.06 + st * 0.14
            sz_st = s * (5.72 - st * 0.22)
            steel_dark.append(build_box(0.0, sy, sz_st, 1.04, 0.045, 0.11, bevel=0.01, segs=1))
            steel_mid.append(build_box(0.0, sy + 0.042, sz_st, 0.96, 0.012, 0.08, bevel=0.004, segs=1))
        for sx in (-1, 1):
            steel_dark.append(build_beam((sx * 1.06, 0.0, s * 5.82), (sx * 1.06, 0.56, s * 5.02), 0.055, 0.09, bevel=0.01, segs=1))

    # 7. Deep-set multi-pane trapezoidal viewports (LOWER & UPPER rows on +/-X walls!)
    for s in (-1, 1):
        # Lower horizontal panoramic recessed viewport (y=1.16..2.38, z in [-3.05, 3.05])
        steel_dark.append(build_box(s * 4.46, 1.18, 0.0, 0.24, 0.075, 3.10, bevel=0.016))
        steel_dark.append(build_box(s * 4.46, 2.38, 0.0, 0.24, 0.075, 3.10, bevel=0.016))
        for mz in (-3.04, -1.04, 1.04, 3.04):
            steel_mid.append(build_box(s * 4.44, 1.78, mz, 0.18, 0.58, 0.075, bevel=0.012))
        # Diagonal trapezoidal mullions inside lower viewport (iconic Frontier look!)
        for z_a, z_b in ((-2.75, -2.35), (2.75, 2.35)):
            steel_mid.append(build_beam((s * 4.44, 1.22, z_a), (s * 4.44, 2.34, z_b), 0.05, 0.06, bevel=0.01, segs=1))
        glass.append(build_box(s * 4.28, 1.78, 0.0, 0.035, 0.56, 3.00, bevel=0.0, segs=1))

        # Upper sloped trapezoidal clerestory viewports (y=2.76..3.94, following angled hull shoulder!)
        p_lo_g = Vector((s * 4.30, 2.78, 0.0))
        p_hi_g = Vector((s * 3.74, 3.92, 0.0))
        up_g = (p_hi_g - p_lo_g).normalized()
        out_g = Vector((s * up_g.y, -s * up_g.x, 0.0)).normalized()
        len_g = (p_hi_g - p_lo_g).length
        mid_g = (p_lo_g + p_hi_g) * 0.5
        glass.append(build_chamfer_box(mid_g - out_g * 0.06, out_g, up_g, (0, 0, 1),
                                       (0.03, len_g * 0.48, 2.65), 0.0, 1))
        # Upper & lower frame bars for sloped viewport
        steel_dark.append(build_chamfer_box(p_lo_g, out_g, up_g, (0, 0, 1), (0.16, 0.07, 2.76), 0.014, 2))
        steel_dark.append(build_chamfer_box(p_hi_g, out_g, up_g, (0, 0, 1), (0.16, 0.07, 2.76), 0.014, 2))
        for mz in (-2.70, -0.92, 0.92, 2.70):
            steel_mid.append(build_chamfer_box(mid_g + Vector((0, 0, mz)), out_g, up_g, (0, 0, 1),
                                               (0.14, len_g * 0.50, 0.07), 0.012, 2))

    # 8. Exterior coolant manifold pipes & bolted colonial storage crates along lower flanks
    for s in (-1, 1):
        for py in (0.64, 0.80):
            copper.append(build_strut((s * 4.72, py, -3.55), (s * 4.72, py, 3.55), 0.052, 10))
        for pz in (-2.4, -0.8, 0.8, 2.4):
            steel_dark.append(build_box(s * 4.72, 0.72, pz, 0.08, 0.16, 0.07, bevel=0.01, segs=1))
        # Bolted exterior equipment storage crates on +X flank
        for cz_c in (-1.75, -0.95):
            steel_dark.append(build_box(s * 4.88, 0.34, cz_c, 0.32, 0.28, 0.34, bevel=0.02))
            steel_mid.append(build_box(s * 4.88, 0.62, cz_c, 0.34, 0.04, 0.36, bevel=0.01, segs=1))
            hazard.append(build_box(s * 5.20, 0.38, cz_c, 0.015, 0.04, 0.24, bevel=0.004, segs=1))

    # 9. Flat interlocking upper utility deck (flush at y=4.50 for stacking) + tilted roof solar/radiator wing panels!
    steel_dark.append(build_chamfer_rect_prism(0, 4.24, 4.44, 0, 3.86, 3.86, 3.80, 3.80, 0.66, 0.64, bevel=0.022))
    ceramic.append(build_chamfer_rect_prism(0, 4.44, 4.50, 0, 3.66, 3.66, 3.64, 3.64, 0.60, 0.58, bevel=0.014))

    # Bank of 5 tilted roof solar / thermal radiator wing panels (iconic concept art detail!)
    tilt_rad = math.radians(38.0)
    p_norm = Vector((math.sin(tilt_rad), math.cos(tilt_rad), 0.0))
    p_up = Vector((-math.cos(tilt_rad), math.sin(tilt_rad), 0.0))
    # Support rack rails
    steel_dark.append(build_box(0.55, 4.58, 0.0, 0.95, 0.06, 2.65, bevel=0.012))
    for pz in (-2.20, -1.10, 0.0, 1.10, 2.20):
        # Strut mount + tilted ribbed radiator/solar panel
        steel_dark.append(build_strut((0.15, 4.56, pz), (0.35, 5.18, pz), 0.045, 8))
        steel_dark.append(build_strut((1.05, 4.56, pz), (0.72, 4.88, pz), 0.04, 8))
        steel_dark.append(build_chamfer_box((0.55, 5.06, pz), p_up, p_norm, (0, 0, 1),
                                            (0.76, 0.04, 0.46), 0.012, 2))
        solar.append(build_chamfer_box(Vector((0.55, 5.06, pz)) + p_norm * 0.036, p_up, p_norm, (0, 0, 1),
                                       (0.68, 0.014, 0.40), 0.005, 1))

    # Rooftop life-support HVAC scrubber pod & twin comms whip antennas
    steel_dark.append(build_box(-1.65, 4.82, -1.45, 0.85, 0.34, 1.05, bevel=0.022))
    ceramic.append(build_box(-1.65, 5.16, -1.45, 0.72, 0.06, 0.92, bevel=0.014))
    for ly in (4.66, 4.78, 4.90, 5.02):
        steel_mid.append(build_box(-2.51, ly, -1.45, 0.03, 0.025, 0.78, bevel=0.005, segs=1))
    # Twin comms mast whips
    steel_dark.append(build_frustum(-2.15, 4.50, 4.86, 2.15, 0.20, 0.14, sides=10, bevel=0.012))
    steel_mid.append(build_strut((-2.15, 4.86, 2.15), (-2.15, 6.25, 2.15), 0.026, 8))
    steel_mid.append(build_strut((-1.75, 4.50, 2.35), (-1.75, 5.75, 2.35), 0.020, 8))
    amber.append(build_frustum(-2.15, 6.25, 6.35, 2.15, 0.04, 0.02, sides=8, bevel=0.004))

    emit_groups({
        "basalt": (basalt, 2.4, 0.42, 0.88, -1.0, 0.95, 34.0),
        "ceramic": (ceramic, 2.6, 0.54, 0.96, 0.48, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, None, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "solar": (solar, 1.4, 0.50, 0.96, None, 0.4, 24.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_habitat")


# =============================================================================
# 6. HERO MODEL 2: WATCHTOWER (id 7, 6 x 6 x 21.8 m)
# =============================================================================
def build_watchtower(mats):
    """id 7 WatchTower: Rugged armored steel X-lattice colonial sensor tower with
    heavy 4-column steel girder truss frame, diagonal cross-bracing, exterior catwalk
    balcony & industrial safety railings, faceted outward-sloped armored polygonal
    control cabin with recessed anti-glare windows, large parabolic dish antenna,
    and vertical lattice comms mast."""
    concrete, ceramic, steel_dark, steel_mid, copper, hazard, glass, cyan, amber = (
        [], [], [], [], [], [], [], [], []
    )

    # 1. Heavy concrete & dark-steel bolted anchor foundation plinth (y=-1.5..0.95)
    concrete.append(build_chamfer_rect_prism(0, -1.5, 0.65, 0, 3.18, 3.18, 3.04, 3.04, 0.55, 0.50, bevel=0.04))
    steel_dark.append(build_chamfer_rect_prism(0, 0.65, 0.96, 0, 2.86, 2.86, 2.74, 2.74, 0.44, 0.42, bevel=0.025))
    # Ground-level power/comms junction cabinet & supply box at base
    steel_dark.append(build_box(2.25, 1.56, 1.45, 0.58, 0.62, 0.48, bevel=0.02))
    ceramic.append(build_box(2.25, 1.62, 1.94, 0.42, 0.44, 0.04, bevel=0.01))
    hazard.append(build_box(2.25, 2.04, 1.95, 0.40, 0.04, 0.02, bevel=0.005, segs=1))

    # 2. Heavy 4-column steel H-girder X-lattice truss tower (y=0.95..14.05)
    # Slightly tapered from half-width 2.15 at base to 1.72 at top
    tier_ys = [0.95, 4.25, 7.55, 10.80, 14.05]
    tier_hs = [2.15, 2.02, 1.90, 1.80, 1.72]

    # 4 corner heavy H-columns + base gusset anchor plates
    for sx in (-1, 1):
        for sz in (-1, 1):
            # Heavy corner footplate + anchor bolts
            steel_dark.append(build_box(sx * 2.15, 1.06, sz * 2.15, 0.42, 0.14, 0.42, bevel=0.018))
            build_bolt_row(copper, (sx * 1.88, 1.21, sz * 2.40), (sx * 2.40, 1.21, sz * 2.40), 2, 0.028, 0.02, (0, 1, 0))
            # Continuous tapered corner girder column
            p_bot = Vector((sx * tier_hs[0], tier_ys[0], sz * tier_hs[0]))
            p_top = Vector((sx * tier_hs[-1], tier_ys[-1], sz * tier_hs[-1]))
            steel_dark.append(build_beam(p_bot, p_top, 0.17, 0.17, bevel=0.02, segs=2))
            # Outer stiffening flange strips & bolt rows along column
            steel_mid.append(build_beam(p_bot + Vector((sx * 0.14, 0, 0)), p_top + Vector((sx * 0.14, 0, 0)), 0.045, 0.14, bevel=0.008, segs=1))
            steel_mid.append(build_beam(p_bot + Vector((0, 0, sz * 0.14)), p_top + Vector((0, 0, sz * 0.14)), 0.14, 0.045, bevel=0.008, segs=1))
            build_bolt_row(copper, p_bot + Vector((sx * 0.19, 0.6, 0)), p_top + Vector((sx * 0.19, -0.4, 0)), 14, 0.022, 0.015, (sx, 0, 0))
            build_bolt_row(copper, p_bot + Vector((0, 0.6, sz * 0.19)), p_top + Vector((0, -0.4, sz * 0.19)), 14, 0.022, 0.015, (0, 0, sz))

    # 4 tiers of horizontal girder beams + heavy diagonal X-cross-bracing on all 4 faces!
    for ti in range(len(tier_ys) - 1):
        y0, y1 = tier_ys[ti], tier_ys[ti + 1]
        h0, h1 = tier_hs[ti], tier_hs[ti + 1]
        # Horizontal tie girders at tier top y1
        for s in (-1, 1):
            steel_dark.append(build_beam((-h1, y1, s * h1), (h1, y1, s * h1), 0.11, 0.11, bevel=0.014, segs=2))
            steel_dark.append(build_beam((s * h1, y1, -h1), (s * h1, y1, h1), 0.11, 0.11, bevel=0.014, segs=2))
            # Diagonal X-bracing on +/-Z and +/-X faces
            build_truss_bay(steel_dark, steel_mid,
                            (-h0, y0, s * h0), (h0, y0, s * h0),
                            (-h1, y1, s * h1), (h1, y1, s * h1), brace_r=0.068)
            build_truss_bay(steel_dark, steel_mid,
                            (s * h0, y0, -h0), (s * h0, y0, h0),
                            (s * h1, y1, -h1), (s * h1, y1, h1), brace_r=0.068)
        # Bolted corner gusset node collars at y1
        for sx in (-1, 1):
            for sz in (-1, 1):
                steel_mid.append(build_box(sx * h1, y1, sz * h1, 0.24, 0.18, 0.24, bevel=0.014))
                build_bolt_row(copper, (sx * (h1 + 0.24), y1 - 0.08, sz * h1),
                               (sx * (h1 + 0.24), y1 + 0.08, sz * h1), 2, 0.022, 0.014, (sx, 0, 0))

    # Central armored vertical elevator/conduit spine + copper power cables + internal service ladder
    steel_dark.append(build_chamfer_rect_prism(0, 0.95, 14.05, 0, 0.68, 0.68, 0.62, 0.62, 0.14, 0.14, bevel=0.02))
    for sx in (-1, 1):
        copper.append(build_strut((sx * 0.72, 1.0, 0.22), (sx * 0.66, 14.0, 0.22), 0.048, 10))
        copper.append(build_strut((sx * 0.72, 1.0, -0.22), (sx * 0.66, 14.0, -0.22), 0.048, 10))
    # Maintenance ladder on +Z side of central core
    for lx in (-0.24, 0.24):
        steel_mid.append(build_strut((lx, 1.15, 0.80), (lx, 14.05, 0.74), 0.026, 8))
    for i in range(36):
        t = i / 35.0
        ry = 1.35 + t * 12.5
        rz = 0.80 - t * 0.06
        steel_mid.append(build_strut((-0.24, ry, rz), (0.24, ry, rz), 0.016, 6))
        if i % 6 == 0 and ry > 3.0:
            steel_dark.append(build_ring_tube(0.0, ry, rz + 0.26, 0.28, 0.32, 0.02, sides=12, bevel=0.004, bevel_segs=1))

    # 3. Cantilevered exterior catwalk balcony with industrial safety railings (y=13.95..15.35)
    # 8 heavy angled steel knee-braces supporting the cantilevered catwalk
    for sx in (-1, 1):
        for sz in (-1, 1):
            steel_dark.append(build_beam((sx * 1.72, 12.25, sz * 1.72), (sx * 3.15, 14.05, sz * 3.15), 0.095, 0.095, bevel=0.014, segs=2))
            steel_dark.append(build_beam((sx * 1.72, 12.55, 0.0), (sx * 3.25, 14.05, 0.0), 0.085, 0.085, bevel=0.012, segs=1))
            steel_dark.append(build_beam((0.0, 12.55, sz * 1.72), (0.0, 14.05, sz * 3.25), 0.085, 0.085, bevel=0.012, segs=1))

    # Main square-chamfered catwalk deck platform (half-extent 3.35 m)
    steel_dark.append(build_chamfer_rect_prism(0, 13.95, 14.32, 0, 3.38, 3.38, 3.42, 3.42, 0.56, 0.56, bevel=0.022))
    steel_mid.append(build_chamfer_rect_prism(0, 14.32, 14.42, 0, 3.34, 3.34, 3.34, 3.34, 0.54, 0.54, bevel=0.012))

    # Industrial catwalk perimeter safety railings (posts + top rail + mid rail + toe kickplate)
    cat_pts = [
        (2.82, 3.32), (3.32, 2.82), (3.32, -2.82), (2.82, -3.32),
        (-2.82, -3.32), (-3.32, -2.82), (-3.32, 2.82), (-2.82, 3.32),
    ]
    for i in range(len(cat_pts)):
        x0, z0 = cat_pts[i]
        x1, z1 = cat_pts[(i + 1) % len(cat_pts)]
        # Top & mid rails
        steel_mid.append(build_strut((x0, 15.42, z0), (x1, 15.42, z1), 0.032, 8))
        steel_mid.append(build_strut((x0, 14.94, z0), (x1, 14.94, z1), 0.024, 8))
        steel_dark.append(build_beam((x0, 14.48, z0), (x1, 14.48, z1), 0.025, 0.06, bevel=0.005, segs=1))
        # Stanchion posts along each segment
        seg_len = math.hypot(x1 - x0, z1 - z0)
        n_posts = max(2, int(round(seg_len / 1.15)))
        for p_i in range(n_posts):
            t = p_i / n_posts
            px = x0 + (x1 - x0) * t
            pz = z0 + (z1 - z0) * t
            steel_dark.append(build_strut((px, 14.40, pz), (px, 15.44, pz), 0.030, 8))
            steel_mid.append(build_box(px, 14.44, pz, 0.06, 0.04, 0.06, bevel=0.008, segs=1))
            build_bolt_row(copper, (px, 14.49, pz), (px, 14.49, pz), 1, 0.018, 0.014, (0, 1, 0))

    # 4. Faceted outward-sloped armored polygonal control cabin (y=14.42..18.20, iconic concept art silhouette!)
    # Lower armored composite apron wall (octagonal, slightly outward-flared)
    ceramic.append(build_frustum(0, 14.42, 15.32, 0, 2.38, 2.66, sides=8, phase=math.pi / 8.0, bevel=0.025))
    steel_dark.append(build_ring_tube(0, 15.32, 0, 2.48, 2.74, 0.08, sides=8, phase=math.pi / 8.0, bevel=0.014))
    # Subtle burnt-orange hazard trim accents on cabin lower apron
    hazard.append(build_ring_tube(0, 15.14, 0, 2.58, 2.66, 0.035, sides=8, phase=math.pi / 8.0, bevel=0.006, bevel_segs=1))

    # Interior control cabin core & operator console ring visible behind anti-glare glass
    steel_dark.append(build_frustum(0, 14.50, 17.05, 0, 1.05, 1.00, sides=8, phase=math.pi / 8.0, bevel=0.02))
    steel_mid.append(build_ring_tube(0, 15.52, 0, 1.78, 2.18, 0.24, sides=8, phase=math.pi / 8.0, bevel=0.015))
    amber.append(build_ring_tube(0, 15.78, 0, 1.84, 2.08, 0.022, sides=8, phase=math.pi / 8.0, bevel=0.004, bevel_segs=1))

    # Outward-sloped panoramic anti-glare octagonal control cabin windows (y=15.32..17.05, flaring outward!)
    glass.append(build_frustum(0, 15.32, 17.05, 0, 2.54, 2.94, sides=8, phase=math.pi / 8.0, bevel=0.0, bevel_segs=1))
    # 8 heavy outward-sloped corner steel mullions + 8 mid-pane vertical mullions + rivet bolts
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_beam((ca * 2.66, 15.30, sa * 2.66), (ca * 3.06, 17.08, sa * 3.06), 0.11, 0.11, bevel=0.016, segs=2))
        build_bolt_row(copper, (ca * 2.78, 15.45, sa * 2.78), (ca * 3.16, 16.92, sa * 3.16), 5, 0.020, 0.014, (ca, 0, sa))
        am = a + math.pi / 8.0
        cm, sm = math.cos(am), math.sin(am)
        steel_mid.append(build_beam((cm * 2.40, 15.30, sm * 2.40), (cm * 2.78, 17.08, sm * 2.78), 0.055, 0.065, bevel=0.01, segs=1))

    # Overhanging chamfered armored composite & dark-steel cabin roof cap (y=17.05..18.30)
    steel_dark.append(build_frustum(0, 17.05, 17.38, 0, 3.16, 3.10, sides=8, phase=math.pi / 8.0, bevel=0.025))
    ceramic.append(build_frustum(0, 17.38, 18.08, 0, 2.98, 2.22, sides=8, phase=math.pi / 8.0, bevel=0.026))
    steel_dark.append(build_frustum(0, 18.08, 18.32, 0, 2.08, 1.85, sides=8, phase=math.pi / 8.0, bevel=0.020))
    # 8 radial steel roof ribs over sloped cabin roof
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_beam((ca * 3.02, 17.36, sa * 3.02), (ca * 2.15, 18.14, sa * 2.15), 0.08, 0.08, bevel=0.012, segs=1))

    # 5. Roof sensor suite: LARGE tilted parabolic dish antenna + vertical lattice comms mast (y=18.32..21.80)
    # Articulated parabolic radar dish pedestal & dish on (-X, +Z) quadrant
    steel_dark.append(build_frustum(-0.85, 18.28, 19.22, 0.35, 0.32, 0.22, sides=10, bevel=0.014))
    steel_mid.append(build_box(-0.85, 19.38, 0.35, 0.26, 0.16, 0.22, bevel=0.012))
    dish_center = Vector((-0.85, 19.86, 0.35))
    dish_aim = Vector((-0.62, 0.54, -0.56)).normalized()
    ceramic.append(build_dish(dish_center, dish_aim, 1.24, 0.38, rings=7, segs=28))
    # Dish rear reinforcement ring + tripod feed horn
    steel_dark.append(build_ring_tube(-0.85, 19.62, 0.35, 0.38, 0.48, 0.06, sides=16, bevel=0.01))
    feed_tip = dish_center + dish_aim * 0.92
    copper.append(build_frustum(feed_tip.x, feed_tip.y - 0.08, feed_tip.y + 0.08, feed_tip.z, 0.09, 0.06, sides=10, bevel=0.008))
    ref = Vector((0, 1, 0)) if abs(dish_aim.y) < 0.9 else Vector((1, 0, 0))
    du = dish_aim.cross(ref).normalized()
    dv = dish_aim.cross(du).normalized()
    for k in range(3):
        a = k * (2.0 * math.pi / 3.0)
        rim_p = dish_center + (du * math.cos(a) + dv * math.sin(a)) * 0.98 + dish_aim * 0.26
        steel_mid.append(build_strut(rim_p, feed_tip, 0.026, 8))

    # Tall vertical steel lattice comms mast on (+X, -Z) quadrant (y=18.28..21.75)
    mx, mz = 0.78, -0.35
    mast_tiers = [18.30, 19.35, 20.40, 21.35]
    mast_r = [0.34, 0.28, 0.22, 0.16]
    for k in range(3):
        a = k * (2.0 * math.pi / 3.0)
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_strut((mx + ca * mast_r[0], mast_tiers[0], mz + sa * mast_r[0]),
                                      (mx + ca * mast_r[-1], mast_tiers[-1], mz + sa * mast_r[-1]), 0.036, 8))
    for ti in range(len(mast_tiers) - 1):
        y0, y1 = mast_tiers[ti], mast_tiers[ti + 1]
        r0, r1 = mast_r[ti], mast_r[ti + 1]
        for k in range(3):
            a0 = k * (2.0 * math.pi / 3.0)
            a1 = (k + 1) * (2.0 * math.pi / 3.0)
            p00 = (mx + math.cos(a0) * r0, y0, mz + math.sin(a0) * r0)
            p10 = (mx + math.cos(a1) * r0, y0, mz + math.sin(a1) * r0)
            p01 = (mx + math.cos(a0) * r1, y1, mz + math.sin(a0) * r1)
            p11 = (mx + math.cos(a1) * r1, y1, mz + math.sin(a1) * r1)
            steel_mid.append(build_strut(p01, p11, 0.020, 6))
            steel_mid.append(build_strut(p00, p11, 0.018, 6))
            steel_mid.append(build_strut(p10, p01, 0.018, 6))
    # Top spire + dipole crossbars + secondary mini-dish + aviation strobe tips
    steel_mid.append(build_strut((mx, 21.35, mz), (mx, 21.65, mz), 0.028, 8))
    steel_mid.append(build_strut((mx - 0.55, 20.85, mz), (mx + 0.55, 20.85, mz), 0.018, 6))
    steel_mid.append(build_strut((mx, 20.55, mz - 0.45), (mx, 20.55, mz + 0.45), 0.018, 6))
    # Secondary small parabolic dish
    steel_dark.append(build_frustum(1.18, 18.28, 18.88, 0.65, 0.14, 0.10, sides=8, bevel=0.008))
    steel_mid.append(build_dish((1.18, 19.08, 0.65), (0.68, 0.36, 0.64), 0.46, 0.14, rings=4, segs=18))
    # Crisp aviation strobe tips
    cyan.append(build_frustum(mx, 21.65, 21.82, mz, 0.065, 0.025, sides=10, bevel=0.005))
    amber.append(build_frustum(mx + 0.55, 20.85, 20.96, mz, 0.035, 0.02, sides=8, bevel=0.004))

    emit_groups({
        "concrete": (concrete, 2.4, 0.52, 0.94, -1.5, 0.85, 34.0),
        "ceramic": (ceramic, 2.6, 0.54, 0.96, 14.4, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.65, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 28.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_watchtower")


# =============================================================================
# 7. HERO MODEL 3: LANDING PAD (id 8, 32 x 32 x 1 m, flush top at y=1.0)
# =============================================================================
def build_landingpad(mats):
    """id 8 LandingPad: Heavy reinforced concrete & recessed industrial steel-grate
    octagonal H-pad (flush top at y=1.0), weathered yellow-amber painted octagonal
    markings, raised perimeter industrial worklight bollards (outpost_amber),
    heavy steel girder substructure skirting with X-trusses, and front access ladder."""
    basalt, concrete, asphalt, steel_dark, steel_mid, copper, paint_white, paint_amber, amber = (
        [], [], [], [], [], [], [], [], []
    )

    # 1. Recessed dark-basalt grounding core (y=-2.0..0.68) inside the octagonal steel truss skirt
    basalt.append(build_chamfer_rect_prism(0, -2.0, 0.68, 0, 14.65, 14.65, 14.55, 14.55, 4.10, 4.05, bevel=0.05))

    # 2. Heavy dark-steel girder substructure skirting with vertical columns & X-truss bracing around all 8 octagonal faces!
    def oct_corners(hx, hz, cut):
        return [
            (hx - cut, hz), (hx, hz - cut), (hx, -hz + cut), (hx - cut, -hz),
            (-hx + cut, -hz), (-hx, -hz + cut), (-hx, hz - cut), (-hx + cut, hz),
        ]

    skirt_pts = oct_corners(15.65, 15.65, 4.55)
    for i in range(8):
        x0, z0 = skirt_pts[i]
        x1, z1 = skirt_pts[(i + 1) % 8]
        # Top & bottom perimeter I-beam girders along each octagonal side
        steel_dark.append(build_beam((x0, 0.64, z0), (x1, 0.64, z1), 0.16, 0.20, bevel=0.018, segs=2))
        steel_dark.append(build_beam((x0, -1.78, z0), (x1, -1.78, z1), 0.14, 0.16, bevel=0.016, segs=1))
        # Divide each face into 3 truss bays with vertical steel columns & X-bracing
        n_bays = 3 if i % 2 == 0 else 2
        for bi in range(n_bays + 1):
            t = bi / n_bays
            px = x0 + (x1 - x0) * t
            pz = z0 + (z1 - z0) * t
            steel_dark.append(build_box(px, -0.58, pz, 0.18, 1.32, 0.18, bevel=0.018))
            steel_mid.append(build_box(px, 0.66, pz, 0.22, 0.12, 0.22, bevel=0.012, segs=1))
            if bi < n_bays:
                t_next = (bi + 1) / n_bays
                nx = x0 + (x1 - x0) * t_next
                nz = z0 + (z1 - z0) * t_next
                build_truss_bay(steel_dark, steel_mid,
                                (px, -1.72, pz), (nx, -1.72, nz),
                                (px, 0.56, pz), (nx, 0.56, nz), brace_r=0.068)

    # 3. Heavy reinforced octagonal concrete deck rim (y=0.68..1.00, top flush at y=1.00!)
    concrete.append(build_chamfer_rect_prism(0, 0.68, 1.00, 0, 15.80, 15.80, 15.72, 15.72, 4.60, 4.58, bevel=0.032))
    # Outer perimeter bolted steel edge curb
    steel_dark.append(build_chamfer_ring(0, 0.88, 0, 15.32, 15.32, 4.46, 15.84, 15.84, 4.62, 0.12, bevel=0.018))

    # 4. Recessed industrial steel-grate octagonal blast channel (between r~9.6..12.2 m)
    # Dark recessed floor under grating
    basalt.append(build_chamfer_ring(0, 0.90, 0, 9.45, 9.45, 2.75, 12.65, 12.65, 3.68, 0.08, bevel=0.01, bevel_segs=1))
    # Heavy steel-grate frame dividers (8 octagonal sectors filled with industrial grate bars!)
    steel_dark.append(build_chamfer_ring(0, 0.985, 0, 12.35, 12.35, 3.60, 12.70, 12.70, 3.70, 0.022, bevel=0.006, bevel_segs=1))
    steel_dark.append(build_chamfer_ring(0, 0.985, 0, 9.40, 9.40, 2.74, 9.75, 9.75, 2.84, 0.022, bevel=0.006, bevel_segs=1))

    # Populate industrial steel grating bars along all 8 octagonal sides (flush at y=0.995)
    in_oct = oct_corners(9.72, 9.72, 2.84)
    out_oct = oct_corners(12.38, 12.38, 3.61)
    for i in range(8):
        p_in0 = Vector((in_oct[i][0], 0.992, in_oct[i][1]))
        p_in1 = Vector((in_oct[(i + 1) % 8][0], 0.992, in_oct[(i + 1) % 8][1]))
        p_out0 = Vector((out_oct[i][0], 0.992, out_oct[i][1]))
        p_out1 = Vector((out_oct[(i + 1) % 8][0], 0.992, out_oct[(i + 1) % 8][1]))
        # 3 circumferential grate support bars + 10 radial grate crossbars per octagonal sector
        for frac in (0.25, 0.50, 0.75):
            a0 = p_in0.lerp(p_out0, frac)
            a1 = p_in1.lerp(p_out1, frac)
            steel_dark.append(build_beam(a0, a1, 0.055, 0.014, bevel=0.004, segs=1))
        n_bars = 9 if i % 2 == 0 else 6
        for bi in range(1, n_bars):
            t = bi / n_bars
            b0 = p_in0.lerp(p_in1, t)
            b1 = p_out0.lerp(p_out1, t)
            steel_mid.append(build_beam(b0, b1, 0.045, 0.015, bevel=0.004, segs=1))

    # 5. Central weathered dark blast-pad tarmac octagon (flush top at y=1.00)
    asphalt.append(build_chamfer_rect_prism(0, 0.88, 1.00, 0, 9.48, 9.48, 9.46, 9.46, 2.76, 2.75, bevel=0.018))

    # 6. Weathered yellow-amber painted octagonal border markings + crisp white central H!
    paint_amber.append(build_chamfer_ring(0, 1.006, 0, 8.25, 8.25, 2.40, 8.85, 8.85, 2.58, 0.007, bevel=0.002, bevel_segs=1))
    paint_amber.append(build_chamfer_ring(0, 1.006, 0, 12.90, 12.90, 3.76, 13.22, 13.22, 3.85, 0.007, bevel=0.002, bevel_segs=1))
    # Crisp central H landing symbol
    paint_white.append(build_box(-2.40, 1.006, 0.0, 0.54, 0.007, 4.05, bevel=0.002, segs=1))
    paint_white.append(build_box(2.40, 1.006, 0.0, 0.54, 0.007, 4.05, bevel=0.002, segs=1))
    paint_white.append(build_box(0.0, 1.006, 0.0, 2.40, 0.007, 0.54, bevel=0.002, segs=1))
    # Cardinal approach chevrons
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        for wing in (-1, 1):
            px = ca * 13.85 - sa * (wing * 0.55)
            pz = sa * 13.85 + ca * (wing * 0.55)
            wa = a + wing * 0.55
            paint_amber.append(build_chamfer_box((px, 1.006, pz), (math.cos(wa), 0, math.sin(wa)),
                                                 (0, 1, 0), (-math.sin(wa), 0, math.cos(wa)),
                                                 (0.18, 0.007, 0.65), 0.002, 1))

    # 7. 12 raised perimeter industrial worklight bollards (rugged dark steel + glowing amber lens, matching concept art!)
    bollard_oct = oct_corners(14.85, 14.85, 4.32)
    bollard_positions = []
    for i in range(8):
        p0 = Vector((bollard_oct[i][0], 1.00, bollard_oct[i][1]))
        p1 = Vector((bollard_oct[(i + 1) % 8][0], 1.00, bollard_oct[(i + 1) % 8][1]))
        bollard_positions.append(p0)
        if i % 2 == 0:  # Midpoint bollard on the 4 long cardinal edges -> 12 bollards total
            bollard_positions.append((p0 + p1) * 0.5)
    for bp in bollard_positions:
        # Heavy bolted base flange + rectangular armored post + hooded cap + warm amber worklight emitter
        steel_dark.append(build_box(bp.x, 1.04, bp.z, 0.34, 0.06, 0.34, bevel=0.012))
        steel_dark.append(build_box(bp.x, 1.44, bp.z, 0.22, 0.36, 0.22, bevel=0.018))
        steel_mid.append(build_box(bp.x, 1.84, bp.z, 0.26, 0.05, 0.26, bevel=0.012))
        amber.append(build_box(bp.x, 1.66, bp.z, 0.235, 0.11, 0.235, bevel=0.006, segs=1))
        build_bolt_row(copper, (bp.x - 0.26, 1.11, bp.z - 0.26), (bp.x + 0.26, 1.11, bp.z + 0.26), 2, 0.024, 0.016)

    # 8. Perimeter bolted tie-down cleats (8 around concrete apron)
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        rx, rz = ca * 13.75, sa * 13.75
        steel_dark.append(build_chamfer_box((rx, 1.02, rz), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                            (0.32, 0.04, 0.24), 0.01, 2))
        copper.append(build_ring_tube(rx, 1.07, rz, 0.08, 0.14, 0.025, sides=10, bevel=0.005, bevel_segs=1))

    # 9. Front steel access ladder descending the octagonal steel substructure skirt on +Z face
    for lx in (-0.34, 0.34):
        steel_dark.append(build_strut((lx, -1.85, 15.86), (lx, 1.12, 15.86), 0.036, 8))
    for ri in range(9):
        ry = -1.62 + ri * 0.32
        steel_mid.append(build_strut((-0.34, ry, 15.86), (0.34, ry, 15.86), 0.022, 8))

    emit_groups({
        "basalt": (basalt, 3.2, 0.42, 0.88, -2.0, 0.90, 34.0),
        "concrete": (concrete, 3.0, 0.54, 0.95, 0.68, 0.85, 34.0),
        "asphalt": (asphalt, 2.8, 0.48, 0.94, 0.88, 0.80, 34.0),
        "steel_dark": (steel_dark, 2.0, 0.46, 0.92, -1.8, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "paint_white": (paint_white, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "paint_amber": (paint_amber, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_landingpad")


# =============================================================================
# 8. HERO MODEL 4: BEACON PYLON (id 9, 2 x 2 x 12.2 m)
# =============================================================================
def build_beacon_pylon(mats):
    """id 9 BeaconPylon: Heavy industrial-sci-fi copper-coil subspace relay mast —
    triple-legged hydraulic tripod anchor base with heavy ground pads & braided cables,
    tall central stacked copper/bronze heatsink coil column caged by vertical steel struts,
    and a sleek glowing cyan-blue plasma emitter ring crown with needle antenna!"""
    ceramic, steel_dark, steel_mid, copper, hazard, crystal, cyan, amber = (
        [], [], [], [], [], [], [], []
    )

    # 1. Heavy grounding sub-base plinth (y=-1.0..0.28) + central reactor anchor pedestal
    steel_dark.append(build_frustum(0, -1.0, 0.24, 0, 1.48, 1.42, sides=12, bevel=0.03))
    steel_dark.append(build_frustum(0, 0.24, 0.62, 0, 1.12, 0.92, sides=12, bevel=0.022))
    steel_mid.append(build_ring_tube(0, 0.64, 0, 0.72, 1.02, 0.08, sides=18, bevel=0.012))

    # 2. TRIPLE-LEGGED HYDRAULIC TRIPOD ANCHOR BASE (120 deg apart, y=0.0..4.15, iconic concept art silhouette!)
    for k in range(3):
        a = k * (2.0 * math.pi / 3.0) + math.pi / 6.0
        ca, sa = math.cos(a), math.sin(a)
        tx, tz = -sa, ca
        # Heavy bolted polygonal ground footpad
        fx, fz = ca * 1.42, sa * 1.42
        steel_dark.append(build_chamfer_box((fx, 0.24, fz), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.42, 0.22, 0.36), 0.022, 2))
        steel_mid.append(build_chamfer_box((fx + ca * 0.14, 0.44, fz + sa * 0.14), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                           (0.24, 0.08, 0.26), 0.012, 2))
        build_bolt_row(copper, (fx + ca * 0.32 - tx * 0.22, 0.46, fz + sa * 0.32 - tz * 0.22),
                       (fx + ca * 0.32 + tx * 0.22, 0.46, fz + sa * 0.32 + tz * 0.22), 3, 0.026, 0.02, (0, 1, 0))

        # Splayed heavy hydraulic tripod leg (lower piston rod + upper armored cylinder + clevis collar)
        p_foot = Vector((fx, 0.42, fz))
        p_shoulder = Vector((ca * 0.68, 3.65, sa * 0.68))
        p_mid = p_foot.lerp(p_shoulder, 0.46)
        steel_mid.append(build_strut(p_foot, p_shoulder, 0.11, 14))
        steel_dark.append(build_strut(p_mid, p_shoulder, 0.19, 16))
        # Copper actuator sleeve & collar rings along leg
        copper.append(build_strut(p_foot.lerp(p_shoulder, 0.42), p_foot.lerp(p_shoulder, 0.52), 0.21, 16))
        steel_mid.append(build_strut(p_foot.lerp(p_shoulder, 0.78), p_foot.lerp(p_shoulder, 0.86), 0.22, 14))
        # Secondary diagonal stabilizer damper strut linking footpad to central pedestal
        steel_dark.append(build_strut((ca * 1.10, 0.46, sa * 1.10), (ca * 0.62, 1.95, sa * 0.62), 0.075, 10))
        # Upper shoulder clevis mounting lug on central mast collar
        steel_dark.append(build_chamfer_box((ca * 0.74, 3.68, sa * 0.74), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.26, 0.36, 0.22), 0.02, 2))

        # Thick braided copper power cable looping down from upper collar along the tripod leg to base junction!
        a_cab = a + 0.38
        cc, sc = math.cos(a_cab), math.sin(a_cab)
        cab_pts = [
            (cc * 0.56, 3.35, sc * 0.56),
            (cc * 0.74, 2.55, sc * 0.74),
            (cc * 0.88, 1.55, sc * 0.88),
            (cc * 1.18, 0.62, sc * 1.18),
            (cc * 1.32, 0.28, sc * 1.32),
        ]
        copper.append(build_tapered_tube(cab_pts, [0.055, 0.058, 0.060, 0.058, 0.055], sides=10))
        # Secondary parallel conduit cable
        a_cab2 = a - 0.38
        cc2, sc2 = math.cos(a_cab2), math.sin(a_cab2)
        cab_pts2 = [
            (cc2 * 0.56, 3.35, sc2 * 0.56),
            (cc2 * 0.72, 2.45, sc2 * 0.72),
            (cc2 * 0.84, 1.45, sc2 * 0.84),
            (cc2 * 1.10, 0.55, sc2 * 1.10),
        ]
        steel_dark.append(build_tapered_tube(cab_pts2, [0.042, 0.044, 0.044, 0.042], sides=8))

    # Central heavy steel lower housing & tripod junction collar (y=0.60..3.95)
    steel_dark.append(build_frustum(0, 0.60, 3.45, 0, 0.64, 0.58, sides=12, bevel=0.02))
    ceramic.append(build_frustum(0, 3.45, 4.02, 0, 0.82, 0.78, sides=12, bevel=0.022))
    steel_dark.append(build_ring_tube(0, 3.98, 0, 0.56, 0.88, 0.10, sides=18, bevel=0.014))
    hazard.append(build_ring_tube(0, 3.74, 0, 0.76, 0.84, 0.05, sides=12, bevel=0.008, bevel_segs=1))

    # 3. TALL CENTRAL STACKED COPPER/BRONZE HEATSINK COIL COLUMN (y=4.05..9.25) caged by 4 vertical steel struts!
    # Central dark-steel waveguide core
    steel_dark.append(build_frustum(0, 4.00, 9.35, 0, 0.34, 0.32, sides=16, bevel=0.01))

    # 24 tightly stacked brushed copper toroidal heatsink / induction coils!
    n_coils = 24
    for i in range(n_coils):
        t = i / (n_coils - 1)
        cy = 4.22 + t * 4.88
        maj_r = 0.56 - 0.04 * math.sin(t * math.pi)
        copper.append(build_torus_coil(0.0, cy, 0.0, maj_r, 0.064, maj_segs=24, min_segs=10))

    # 4 heavy vertical dark-steel structural cage struts + intermediate bolted clamp collars
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_beam((ca * 0.76, 3.95, sa * 0.76), (ca * 0.72, 9.40, sa * 0.72), 0.075, 0.075, bevel=0.012, segs=2))
        steel_mid.append(build_strut((ca * 0.84, 4.10, sa * 0.84), (ca * 0.80, 9.28, sa * 0.80), 0.024, 8))
        build_bolt_row(copper, (ca * 0.84, 4.35, sa * 0.84), (ca * 0.80, 9.05, sa * 0.80), 8, 0.018, 0.012, (ca, 0, sa))

    for cy_ring in (5.35, 6.70, 8.05):
        steel_dark.append(build_ring_tube(0, cy_ring, 0, 0.66, 0.82, 0.075, sides=16, bevel=0.012))

    # 4. SLEEK GLOWING CYAN-BLUE PLASMA EMITTER RING CROWN + NEEDLE ANTENNA (y=9.30..12.20)!
    # Lower armored emitter collar shroud
    steel_dark.append(build_frustum(0, 9.28, 9.72, 0, 0.76, 0.94, sides=16, bevel=0.02))
    ceramic.append(build_ring_tube(0, 9.76, 0, 0.64, 0.98, 0.08, sides=16, bevel=0.014))

    # Glowing cyan-blue plasma emitter ring (outpost_crystal faceted plasma torus + outpost_cyan bright core!)
    crystal.append(build_ring_tube(0, 10.12, 0, 0.52, 0.96, 0.22, sides=24, bevel=0.025, bevel_segs=2))
    cyan.append(build_ring_tube(0, 10.12, 0, 0.42, 0.88, 0.10, sides=24, bevel=0.01, bevel_segs=1))
    cyan.append(build_frustum(0, 9.86, 10.38, 0, 0.36, 0.36, sides=16, bevel=0.01))

    # 6 radial dark-steel containment fins clamping the glowing plasma ring
    for k in range(6):
        a = k * (math.pi / 3.0)
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_chamfer_box((ca * 0.94, 10.12, sa * 0.94), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                            (0.11, 0.32, 0.06), 0.012, 2))
        steel_mid.append(build_strut((ca * 0.98, 9.78, sa * 0.98), (ca * 0.92, 10.52, sa * 0.92), 0.022, 8))

    # Upper armored emitter cap shroud
    ceramic.append(build_frustum(0, 10.38, 10.68, 0, 0.96, 0.72, sides=16, bevel=0.02))
    steel_dark.append(build_frustum(0, 10.68, 10.95, 0, 0.64, 0.38, sides=12, bevel=0.016))

    # Tapered needle antenna spire + 3 copper harmonic resonator rings + glowing cyan tip
    steel_mid.append(build_frustum(0, 10.95, 11.98, 0, 0.14, 0.032, sides=12, bevel=0.006))
    for cy_h, r_h in ((11.18, 0.28), (11.44, 0.22), (11.68, 0.16)):
        copper.append(build_ring_tube(0, cy_h, 0, r_h * 0.55, r_h, 0.022, sides=14, bevel=0.005, bevel_segs=1))
    # 3 vertical mini-whip sensor needles around upper shroud
    for k in range(3):
        a = k * (2.0 * math.pi / 3.0)
        ca, sa = math.cos(a), math.sin(a)
        steel_mid.append(build_strut((ca * 0.62, 10.62, sa * 0.62), (ca * 0.62, 11.42, sa * 0.62), 0.018, 6))
    cyan.append(build_frustum(0, 11.98, 12.22, 0, 0.055, 0.015, sides=10, bevel=0.004))
    amber.append(build_box(0.0, 2.20, -0.68, 0.08, 0.03, 0.02, bevel=0.004, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.0, 0.54, 0.96, None, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, -1.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.2, 0.52, 0.94, None, 1.0, 38.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "crystal": (crystal, 1.0, 0.5, 1.0, None, 0.0, 34.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "frontier_beacon")


# =============================================================================
# 9. UTILITY: FIELD HOLOGRAPHIC CONSOLE (id 10, SignBoard, 6 x 0.5 x 3 m)
# =============================================================================
def build_signboard(mats):
    """id 10 SignBoard: Rugged industrial angled steel field console with sloped control
    surface, armored composite side cheeks, emitter projector rail, and crisp floating
    translucent cyan holographic display pane (outpost_holo)."""
    ceramic, steel_dark, steel_mid, copper, hazard, amber, cyan, holo = (
        [], [], [], [], [], [], [], []
    )

    # 1. Heavy bolted dark-steel pedestal base & anchor footplates (y=0..0.96)
    steel_dark.append(build_chamfer_rect_prism(0, 0.0, 0.16, 0, 2.48, 0.48, 2.40, 0.44, 0.16, 0.14, bevel=0.02))
    for sx in (-1, 1):
        steel_dark.append(build_box(sx * 1.92, 0.56, 0.04, 0.32, 0.42, 0.34, bevel=0.02))
        ceramic.append(build_box(sx * 2.24, 0.62, 0.04, 0.06, 0.34, 0.28, bevel=0.014))
        build_bolt_row(copper, (sx * 1.92, 0.17, -0.36), (sx * 1.92, 0.17, 0.36), 3, 0.024, 0.016)
        # Diagonal reinforcement struts under console desk
        steel_mid.append(build_beam((sx * 1.68, 0.16, -0.30), (sx * 1.68, 0.92, -0.10), 0.05, 0.05, bevel=0.008, segs=1))
    # Central recessed equipment cabinet with copper data conduit
    steel_dark.append(build_box(0.0, 0.54, 0.06, 1.56, 0.38, 0.28, bevel=0.018))
    for lx in (-0.95, 0.0, 0.95):
        steel_mid.append(build_box(lx, 0.54, -0.22, 0.36, 0.24, 0.025, bevel=0.008, segs=1))
    copper.append(build_strut((-1.60, 0.24, 0.32), (1.60, 0.24, 0.32), 0.036, 10))
    hazard.append(build_box(0.0, 0.16, -0.45, 2.15, 0.035, 0.02, bevel=0.005, segs=1))

    # 2. Rugged angled steel field console desk & sloped ergonomic control surface (y=0.92..1.38)
    slope_rad = math.radians(28.0)
    up_s = Vector((0.0, math.cos(slope_rad), -math.sin(slope_rad)))
    fwd_s = Vector((0.0, math.sin(slope_rad), math.cos(slope_rad)))
    steel_dark.append(build_chamfer_box((0.0, 1.08, 0.0), (1, 0, 0), up_s, fwd_s, (2.36, 0.14, 0.42), 0.022, 2))
    # Backlit angled control touchscreens + physical rotary dials/switches along console deck
    for cx_p in (-1.35, 0.0, 1.35):
        steel_mid.append(build_chamfer_box((cx_p, 1.18, -0.04), (1, 0, 0), up_s, fwd_s, (0.56, 0.03, 0.24), 0.01, 1))
        cyan.append(build_chamfer_box((cx_p, 1.205, -0.055), (1, 0, 0), up_s, fwd_s, (0.48, 0.012, 0.16), 0.004, 1))
        for b_i in range(-3, 4):
            steel_dark.append(build_chamfer_box((cx_p + b_i * 0.12, 1.135, -0.24), (1, 0, 0), up_s, fwd_s, (0.035, 0.018, 0.035), 0.005, 1))
    for kx in (-0.68, 0.68):
        amber.append(build_chamfer_box((kx, 1.19, -0.08), (1, 0, 0), up_s, fwd_s, (0.04, 0.02, 0.04), 0.004, 1))
        copper.append(build_frustum(kx, 1.13, 1.19, -0.22, 0.045, 0.038, sides=10, bevel=0.005))
    # Armored corner bumper guards on console desk & base anchor bolt rows
    for sx in (-1, 1):
        steel_mid.append(build_chamfer_box((sx * 2.38, 1.08, 0.0), (1, 0, 0), up_s, fwd_s, (0.06, 0.16, 0.44), 0.014, 2))
        build_bolt_row(copper, (-2.15, 0.17, sx * 0.40), (2.15, 0.17, sx * 0.40), 8, 0.020, 0.014)

    # 3. Armored projector emitter rail & sleek floating corner holo-frame brackets (y=1.22..2.94)
    steel_dark.append(build_box(0.0, 1.28, 0.18, 2.38, 0.075, 0.14, bevel=0.016))
    for px in (-1.85, -0.92, 0.0, 0.92, 1.85):
        steel_mid.append(build_frustum(px, 1.34, 1.42, 0.10, 0.09, 0.06, sides=10, bevel=0.006))
        cyan.append(build_frustum(px, 1.41, 1.44, 0.10, 0.05, 0.04, sides=10, bevel=0.003))
    # Flanking side emitter stanchions cradling the floating holo pane
    for sx in (-1, 1):
        steel_dark.append(build_box(sx * 2.38, 2.12, 0.02, 0.09, 0.84, 0.10, bevel=0.016))
        steel_mid.append(build_box(sx * 2.30, 1.46, 0.02, 0.14, 0.07, 0.11, bevel=0.01))
        steel_mid.append(build_box(sx * 2.30, 2.86, 0.02, 0.14, 0.07, 0.11, bevel=0.01))
        build_bolt_row(copper, (sx * 2.48, 1.56, 0.02), (sx * 2.48, 2.68, 0.02), 4, 0.018, 0.012, (sx, 0, 0))
    # Sleek top emitter bar
    steel_dark.append(build_box(0.0, 2.94, 0.02, 2.46, 0.055, 0.09, bevel=0.012))

    # 4. Crisp floating translucent cyan holographic display pane (single planar quad, zero double-alpha!)
    bm_holo = bmesh.new()
    v0 = bm_holo.verts.new(S(-2.26, 1.44, 0.02))
    v1 = bm_holo.verts.new(S(2.26, 1.44, 0.02))
    v2 = bm_holo.verts.new(S(2.26, 2.88, 0.02))
    v3 = bm_holo.verts.new(S(-2.26, 2.88, 0.02))
    bm_holo.faces.new([v0, v1, v2, v3])
    bmesh.ops.recalc_face_normals(bm_holo, faces=bm_holo.faces)
    holo.append(bm_holo)

    emit_groups({
        "ceramic": (ceramic, 2.0, 0.54, 0.96, 0.0, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, 0.0, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "holo": (holo, 1.0, 0.5, 1.0, None, 0.0, 0.0, {"planar_uv_xy": (-2.26, 2.26, 1.44, 2.88)}),
    }, mats, "frontier_signboard")


# =============================================================================
# 10. DECOR: BOLTED COMPOSITE PLANTER + HARDY COLONIAL TREE (id 11, 6x6x5.6 m)
# =============================================================================
def build_leaf_cluster(bm_list, center, radius, count, rng):
    """Add a dense cluster of sculpted curved lanceolate botanical leaf blades (ZERO spheres!)."""
    c = Vector(center)
    for _ in range(count):
        u_ang = rng.uniform(0.0, 2.0 * math.pi)
        v_rad = radius * (rng.uniform(0.14, 1.0) ** 0.55)
        h_off = rng.uniform(-radius * 0.42, radius * 0.52)
        p = c + Vector((math.cos(u_ang) * v_rad, h_off, math.sin(u_ang) * v_rad))

        out_dir = (p - c)
        if out_dir.length < 1e-4:
            out_dir = Vector((math.cos(u_ang), 0.3, math.sin(u_ang)))
        out_dir.normalize()
        fwd = (out_dir + Vector((rng.uniform(-0.38, 0.38), rng.uniform(-0.22, 0.45), rng.uniform(-0.38, 0.38)))).normalized()
        ref = Vector((0, 1, 0)) if abs(fwd.y) < 0.85 else Vector((1, 0, 0))
        side = fwd.cross(ref).normalized()
        up = side.cross(fwd).normalized()

        L = rng.uniform(0.28, 0.46)
        W = L * rng.uniform(0.32, 0.48)
        arch = L * 0.14

        p0 = p
        p1 = p + fwd * (L * 0.35) + side * (W * 0.5) + up * (arch * 0.6)
        p2 = p + fwd * (L * 0.35) - side * (W * 0.5) + up * (arch * 0.6)
        p3 = p + fwd * (L * 0.72) + side * (W * 0.34) + up * (arch * 0.25)
        p4 = p + fwd * (L * 0.72) - side * (W * 0.34) + up * (arch * 0.25)
        p5 = p + fwd * L - up * (arch * 0.35)

        bm = bmesh.new()
        vs = [bm.verts.new(S(q.x, q.y, q.z)) for q in (p0, p1, p2, p3, p4, p5)]
        bm.faces.new([vs[0], vs[1], vs[2]])
        bm.faces.new([vs[1], vs[3], vs[4], vs[2]])
        bm.faces.new([vs[3], vs[5], vs[4]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm_list.append(bm)


def build_park_planter(mats):
    """id 11 ParkPlanter: Heavy bolted chamfered off-white composite octagonal planter
    with steel corner brackets, dark soil bed, and realistic sculpted multi-branch
    hardy colonial tree with dense layered foliage (outpost_foliage)."""
    ceramic, steel_dark, steel_mid, copper, hazard, soil, bark, foliage = (
        [], [], [], [], [], [], [], []
    )

    # 1. Heavy bolted chamfered off-white composite octagonal planter (y=-0.5..0.94, matching concept art!)
    # Dark-steel foundation base ring
    steel_dark.append(build_frustum(0, -0.50, 0.20, 0, 3.06, 3.02, sides=8, phase=math.pi / 8.0, bevel=0.03))
    # Main chamfered off-white composite octagonal planter walls (slightly inward-beveled top collar!)
    ceramic.append(build_ring_tube(0, 0.52, 0, 2.38, 2.98, 0.34, sides=8, phase=math.pi / 8.0, bevel=0.032))
    ceramic.append(build_ring_tube(0, 0.88, 0, 2.28, 2.86, 0.08, sides=8, phase=math.pi / 8.0, bevel=0.025))
    # Inner dark-steel soil liner rim
    steel_dark.append(build_ring_tube(0, 0.86, 0, 2.22, 2.36, 0.09, sides=8, phase=math.pi / 8.0, bevel=0.012))

    # 8 heavy dark-steel corner clamp brackets with hex bolts & subtle burnt-orange trim tabs
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        steel_dark.append(build_chamfer_box((ca * 2.96, 0.54, sa * 2.96), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                            (0.08, 0.36, 0.16), 0.016, 2))
        steel_mid.append(build_chamfer_box((ca * 2.86, 0.90, sa * 2.86), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                           (0.14, 0.05, 0.14), 0.01, 1))
        build_bolt_row(copper, (ca * 3.05, 0.36, sa * 3.05), (ca * 3.05, 0.72, sa * 3.05), 3, 0.022, 0.016, (ca, 0, sa))
        if k % 2 == 0:
            am = a + math.pi / 8.0
            cm, sm = math.cos(am), math.sin(am)
            hazard.append(build_chamfer_box((cm * 2.74, 0.74, sm * 2.74), (cm, 0, sm), (0, 1, 0), (-sm, 0, cm),
                                            (0.02, 0.032, 0.42), 0.005, 1))

    # 2. Dark organic soil/mulch mound bed (y=0.45..0.92) + weathered border stones
    soil.append(build_frustum(0, 0.45, 0.80, 0, 2.34, 2.28, sides=16, bevel=0.02))
    soil.append(build_frustum(0, 0.78, 0.96, 0, 1.95, 0.78, sides=16, bevel=0.04))
    rng = random.Random(2026)
    for _ in range(12):
        ra = rng.uniform(0.0, 2.0 * math.pi)
        rr = rng.uniform(0.82, 1.98)
        sx = rng.uniform(0.14, 0.26)
        sy = rng.uniform(0.07, 0.14)
        sz = rng.uniform(0.12, 0.22)
        steel_dark.append(build_chamfer_box((math.cos(ra) * rr, 0.84, math.sin(ra) * rr),
                                            (math.cos(ra), 0, math.sin(ra)), (0, 1, 0), (-math.sin(ra), 0, math.cos(ra)),
                                            (sx, sy, sz), 0.045, 2))

    # 3. Sculpted multi-branch hardy colonial tree (gnarled roots, curved trunk, 6 primary limbs, 18 sub-branches)
    trunk_pts = [
        (0.00, 0.76, 0.00),
        (0.06, 1.20, -0.04),
        (0.10, 1.72, 0.04),
        (0.02, 2.24, 0.08),
        (-0.04, 2.76, 0.02),
    ]
    bark.append(build_tapered_tube(trunk_pts, [0.36, 0.27, 0.22, 0.19, 0.15], sides=12, cap_end=True))

    # 5 flared root buttresses gripping the soil mound
    for k in range(5):
        a = k * (2.0 * math.pi / 5.0) + 0.25
        ca, sa = math.cos(a), math.sin(a)
        r_pts = [
            (ca * 0.18, 1.18, sa * 0.18),
            (ca * 0.46, 0.92, sa * 0.46),
            (ca * 0.84, 0.76, sa * 0.84),
        ]
        bark.append(build_tapered_tube(r_pts, [0.13, 0.09, 0.042], sides=8))

    # Central leader branch continuing upward into crown
    leader_pts = [
        (-0.04, 2.68, 0.02),
        (-0.10, 3.45, -0.06),
        (0.04, 4.25, 0.05),
        (0.08, 4.98, 0.02),
    ]
    bark.append(build_tapered_tube(leader_pts, [0.14, 0.10, 0.065, 0.032], sides=10))
    build_leaf_cluster(foliage, (0.06, 5.14, 0.02), 1.04, 72, rng)
    build_leaf_cluster(foliage, (-0.26, 4.46, -0.18), 0.90, 56, rng)
    build_leaf_cluster(foliage, (0.30, 4.56, 0.22), 0.86, 52, rng)

    # 6 spreading primary limbs + 3 secondary sub-branches each + airy layered botanical leaf clusters
    limb_specs = [
        (0.12, 2.38, 0.46, 1.88),
        (1.18, 2.58, 0.56, 1.95),
        (2.22, 2.48, 0.50, 1.82),
        (3.26, 2.66, 0.60, 1.92),
        (4.32, 2.52, 0.52, 1.78),
        (5.36, 2.60, 0.54, 1.84),
    ]
    for az, y_start, elev, length_m in limb_specs:
        ca, sa = math.cos(az), math.sin(az)
        ce, se = math.cos(elev), math.sin(elev)
        p0 = Vector((0.0, y_start, 0.0))
        p1 = p0 + Vector((ca * ce, se, sa * ce)) * (length_m * 0.48) + Vector((0, 0.12, 0))
        p2 = p0 + Vector((ca * ce, se, sa * ce)) * length_m + Vector((rng.uniform(-0.12, 0.12), 0.06, rng.uniform(-0.12, 0.12)))
        bark.append(build_tapered_tube([p0, p1, p2], [0.12, 0.078, 0.038], sides=8))
        build_leaf_cluster(foliage, p2 + Vector((0, 0.18, 0)), 0.94, 62, rng)

        for sub_i, (s_frac, d_az, d_el, s_len) in enumerate(((0.44, 0.58, 0.35, 0.95), (0.68, -0.56, 0.42, 0.88), (0.82, 0.18, 0.66, 0.78))):
            base = p0.lerp(p2, s_frac)
            saz = az + d_az
            sel = elev + d_el
            tip = base + Vector((math.cos(saz) * math.cos(sel), math.sin(sel), math.sin(saz) * math.cos(sel))) * s_len
            mid = base.lerp(tip, 0.52) + Vector((0, 0.08, 0))
            bark.append(build_tapered_tube([base, mid, tip], [0.056, 0.036, 0.018], sides=6))
            build_leaf_cluster(foliage, tip + Vector((0, 0.12, 0)), 0.78 + 0.06 * sub_i, 48, rng)

    emit_groups({
        "ceramic": (ceramic, 2.2, 0.54, 0.96, 0.20, 0.90, 34.0),
        "steel_dark": (steel_dark, 1.8, 0.46, 0.92, -0.5, 1.15, 34.0),
        "steel_mid": (steel_mid, 1.6, 0.56, 0.96, None, 1.05, 34.0),
        "copper": (copper, 1.4, 0.52, 0.94, None, 1.0, 32.0),
        "hazard": (hazard, 1.6, 0.52, 0.94, None, 0.9, 32.0),
        "soil": (soil, 1.8, 0.46, 0.88, None, 0.4, 34.0),
        "bark": (bark, 1.2, 0.48, 0.90, 0.75, 0.6, 42.0),
        "foliage": (foliage, 0.55, 0.52, 0.95, None, 0.0, 0.0, {"canopy_ao_center": (0.0, 4.15, 0.0, 2.45)}),
    }, mats, "frontier_planter")


# =============================================================================
# 11. MAIN ENTRY POINT
# =============================================================================
def main():
    argv = sys.argv
    if "--" in argv:
        extra = argv[argv.index("--") + 1:]
    else:
        extra = []
    if extra:
        out_dir = os.path.abspath(extra[0])
    else:
        default_main = "/home/kolymine/claude-projects/wormhole-xtrem/assets/models"
        if os.path.isdir(default_main):
            out_dir = default_main
        else:
            repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
            out_dir = os.path.join(repo_root, "assets", "models")

    os.makedirs(out_dir, exist_ok=True)
    print(f"Building all 12 AAA Frontier Composite outpost prefabs -> {out_dir}")

    with tempfile.TemporaryDirectory(prefix="outpost_frontier_tex_") as tex_dir:
        generate_frontier_textures(tex_dir)

        targets = [
            ("outpost_frontier_foundation.glb", build_foundation_slab),
            ("outpost_frontier_wall.glb", build_wall_solid),
            ("outpost_frontier_wall_window.glb", build_wall_window),
            ("outpost_frontier_pillar.glb", build_pillar),
            ("outpost_frontier_roof.glb", build_roof_deck),
            ("outpost_frontier_ramp.glb", build_ramp),
            ("outpost_frontier_habitat.glb", build_habitat_pod),
            ("outpost_frontier_watchtower.glb", build_watchtower),
            ("outpost_frontier_landingpad.glb", build_landingpad),
            ("outpost_frontier_beacon.glb", build_beacon_pylon),
            ("outpost_frontier_signboard.glb", build_signboard),
            ("outpost_frontier_planter.glb", build_park_planter),
        ]

        total_tris = 0
        for fname, builder_fn in targets:
            reset_scene()
            mats = create_materials(tex_dir)
            builder_fn(mats)
            total_tris += export_glb(os.path.join(out_dir, fname))

    print(f"Done: exported 12 AAA Frontier Composite outpost GLB prefabs ({total_tris:,} total tris).")


if __name__ == "__main__":
    main()
