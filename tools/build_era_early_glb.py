"""Build AAA Blender PBR GLB Building Packs for Prehistoric & Medieval Settlements.

Generates all 12 hero era-building .glb assets matching assets/models/era-buildings/
prehistoric/prehistoric.wxprefab and medieval/medieval.wxprefab footprints, pivots (y=0
ground base with -0.25 m foundation skirt), and AAA PBR + COLOR_0 curvature/AO standards.

Prehistoric Pack (~15k-30k tris each):
  1. prehistoric_roundhouse_cluster.glb  (3 sculpted thatched roundhouses + hearth courtyard)
  2. prehistoric_longhouse.glb           (monumental timber-framed longhouse + carved totems)
  3. prehistoric_enclosure.glb           (palisade ring-enclosure + roundhouse + lean-to + firepit)
  4. prehistoric_palisade_gate.glb       (fortified twin-tower timber gatehouse + X-braced ramparts)
  5. prehistoric_stilt_house.glb         (elevated lashed-piling wetland stilt pavilions + ramp)
  6. prehistoric_stone_circle.glb        (weathered megalithic trilithon henge + spiral carvings)

Medieval Pack (~18k-35k tris each):
  1. medieval_townhouses.glb             (3 stepped jettied half-timbered Tudor townhouses)
  2. medieval_merchant_house.glb         (4-story patrician merchant house + hoist gable + oriel)
  3. medieval_guildhall.glb              (civic stone-arcade guildhall + gothic windows + belfry)
  4. medieval_market_hall.glb            (covered timber-arcade market hall + outdoor awning stalls)
  5. medieval_keep.glb                   (fortified Norman/Gothic stone keep + turrets + barbican)
  6. medieval_church.glb                 (cruciform Gothic parish church + 58 m belltower & spire)

Usage:
  blender --background --python tools/build_era_early_glb.py -- [era_buildings_root]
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
DEFAULT_OUT_ROOT = "/home/kolymine/claude-projects/wormhole-xtrem/assets/models/era-buildings"


# =============================================================================
# 1. COORDINATE SYSTEM & NOISE / TEXTURE UTILITIES
# =============================================================================
def S(x, y, z):
    """Map engine site coords (x=east, y=up, z=north) -> Blender (x, -z, y)."""
    return (float(x), float(-z), float(y))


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


def save_rgb(arr_u8, path, quality=90):
    img = Image.fromarray(arr_u8, mode="RGB")
    if path.lower().endswith((".jpg", ".jpeg")):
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
            headers={"User-Agent": "wormhole-xtrem-era-early-builder"},
        )
        with urllib.request.urlopen(req, timeout=8) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-era-early-builder"})
            with urllib.request.urlopen(dreq, timeout=15) as r:
                data = r.read()
            with open(paths[m], "wb") as f:
                f.write(data)
        return paths
    except Exception:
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


# =============================================================================
# 2. CC0 POLY HAVEN 1K/2K PBR TEXTURE GENERATION
# =============================================================================
def generate_early_era_textures(tex_dir):
    """Synthesize 1K CC0 photographic PBR textures for Prehistoric & Medieval eras."""
    os.makedirs(tex_dir, exist_ok=True)
    n = 1024
    y_grid, x_grid = np.mgrid[0:n, 0:n].astype(np.float32) / n

    micro = fnoise(n, 0.55, 2101, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 2102)
    grain_v = fnoise(n, 1.15, 2103, ax=0.22, ay=3.6)
    grain_h = fnoise(n, 1.15, 2104, ax=3.6, ay=0.22)
    moss_n = fnoise(n, 1.65, 2105)

    # Reuse cached Poly Haven 2K photographic maps
    ph_rock = fetch_polyhaven_maps("rock_face_03")
    ph_dark = fetch_polyhaven_maps("dark_rock")
    ph_slate = fetch_polyhaven_maps("slate_floor_02")
    ph_conc = fetch_polyhaven_maps("concrete_floor_02")
    ph_paint = fetch_polyhaven_maps("concrete_floor_painted")
    ph_metal = fetch_polyhaven_maps("metal_plate_02")
    ph_bark = fetch_polyhaven_maps("bark_brown_02")
    ph_wood = fetch_polyhaven_maps("wood_planks")

    def save_pbr(name, alb, nrm, rough, emit=None):
        save_rgb(to8(np.clip(alb, 0.0, 1.0)), os.path.join(tex_dir, f"{name}_albedo.jpg"), quality=90)
        nrm_u8 = to8(np.clip(nrm * 0.5 + 0.5, 0.0, 1.0))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{name}_normal.jpg"), quality=90)
        save_gray(np.clip(rough, 0.04, 1.0), os.path.join(tex_dir, f"{name}_rough.png"))
        if emit is not None:
            save_rgb(to8(np.clip(emit, 0.0, 1.0)), os.path.join(tex_dir, f"{name}_emit.jpg"), quality=88)

    # 1. Rough timber bark (prehistoric logs, palisades, pilings)
    if ph_bark is not None:
        d = load_img_f32(ph_bark["Diffuse"], n)
        nrm = load_img_f32(ph_bark["nor_gl"], n) * 2.0 - 1.0
        arm = load_img_f32(ph_bark["arm"], n)
        alb = np.clip(d * np.array([0.82, 0.76, 0.68], np.float32), 0.04, 0.72)
        rough = np.clip(arm[..., 1] * 0.9 + 0.12, 0.55, 0.96)
    else:
        furrow = np.sin(x_grid * 2.0 * math.pi * 22.0 + grain_v * 2.6) * 0.5 + 0.5
        h = furrow * 0.65 + grain_v * 0.25 + micro * 0.10
        alb = mix([0.14, 0.09, 0.06], [0.32, 0.22, 0.14], np.clip(h, 0.0, 1.0))
        alb = mix(alb, [0.16, 0.21, 0.11], sstep(moss_n, 0.85, 1.7) * 0.35)
        nrm = height_to_normal_f32(h, 4.8)
        rough = np.clip(0.84 - h * 0.12 + micro * 0.06, 0.62, 0.96)
    save_pbr("wood_bark", alb, nrm, rough)

    # 2. Chamfered aged dark oak (medieval half-timbering, doors, shutters, beams)
    if ph_wood is not None:
        d = load_img_f32(ph_wood["Diffuse"], n)
        nrm = load_img_f32(ph_wood["nor_gl"], n) * 2.0 - 1.0
        arm = load_img_f32(ph_wood["arm"], n)
        alb = np.clip(d * np.array([0.52, 0.44, 0.36], np.float32), 0.04, 0.52)
        rough = np.clip(arm[..., 1] * 0.85 + 0.10, 0.45, 0.88)
    else:
        rings = np.sin((x_grid * 14.0 + grain_v * 0.9) * math.pi) * 0.5 + 0.5
        plank_seam = np.abs(np.mod(x_grid * 6.0, 1.0) - 0.5) * 2.0
        seam_mask = sstep(plank_seam, 0.92, 0.99)
        h = rings * 0.35 + grain_v * 0.45 - seam_mask * 0.55
        alb = mix([0.12, 0.075, 0.045], [0.28, 0.18, 0.10], np.clip(0.5 + grain_v * 0.28 + rings * 0.22, 0.0, 1.0))
        alb *= (1.0 - seam_mask * 0.55)[..., None]
        nrm = height_to_normal_f32(h, 3.2)
        rough = np.clip(0.72 - rings * 0.10 + seam_mask * 0.20, 0.48, 0.92)
    save_pbr("wood_oak", alb, nrm, rough)

    # 3. Layered reed thatch (prehistoric roofs)
    reed_u = fnoise(n, 0.72, 2201, ax=0.14, ay=6.5)
    reed_fine = fnoise(n, 0.45, 2202, ax=0.08, ay=10.0)
    tier_y = np.mod(y_grid * 7.0 + subtle * 0.03, 1.0)
    tier_lip = sstep(tier_y, 0.0, 0.12) * (1.0 - sstep(tier_y, 0.85, 1.0))
    h_thatch = reed_u * 0.42 + reed_fine * 0.30 + tier_y * 0.35
    alb_thatch = mix([0.28, 0.22, 0.12], [0.56, 0.46, 0.26], np.clip(0.5 + reed_u * 0.32 + subtle * 0.14, 0.0, 1.0))
    alb_thatch *= (0.72 + 0.28 * tier_lip)[..., None]
    alb_thatch = mix(alb_thatch, [0.22, 0.26, 0.14], sstep(moss_n, 0.95, 1.8) * 0.30)
    nrm_thatch = height_to_normal_f32(h_thatch, 5.2)
    rough_thatch = np.clip(0.90 - tier_lip * 0.06 + micro * 0.05, 0.76, 0.98)
    save_pbr("thatch", alb_thatch, nrm_thatch, rough_thatch)

    # 4. Wattle-and-daub mud plaster (prehistoric walls)
    if ph_conc is not None:
        d = luma_norm(load_img_f32(ph_conc["Diffuse"], n))
        n_base = load_img_f32(ph_conc["nor_gl"], n) * 2.0 - 1.0
    else:
        d = np.clip(0.5 + subtle * 0.22 + micro * 0.1, 0.0, 1.0)
        n_base = height_to_normal_f32(subtle * 0.6 + micro * 0.4, 2.5)
    straw = sstep(np.abs(grain_h), 1.75, 2.35)
    alb_daub = mix([0.46, 0.37, 0.25], [0.68, 0.57, 0.41], d)
    alb_daub = mix(alb_daub, [0.58, 0.49, 0.30], straw * 0.35)
    nrm_daub = blend_normals_rnm(n_base, height_to_normal_f32(subtle * 0.5 + straw * 0.2, 1.8), 0.55)
    rough_daub = np.clip(0.86 + micro * 0.07, 0.72, 0.97)
    save_pbr("daub", alb_daub, nrm_daub, rough_daub)

    # 5. Medieval lime-wash plaster (warm parchment ivory for half-timbered panels)
    if ph_paint is not None:
        d = luma_norm(load_img_f32(ph_paint["Diffuse"], n))
        n_base = load_img_f32(ph_paint["nor_gl"], n) * 2.0 - 1.0
    else:
        d = np.clip(0.5 + subtle * 0.18 + micro * 0.08, 0.0, 1.0)
        n_base = height_to_normal_f32(subtle * 0.5 + micro * 0.3, 1.8)
    alb_plaster = mix([0.68, 0.62, 0.52], [0.88, 0.83, 0.74], d)
    alb_plaster *= (0.94 + 0.06 * np.clip(subtle * 0.5 + 0.5, 0.0, 1.0))[..., None]
    rough_plaster = np.clip(0.80 + micro * 0.08, 0.66, 0.94)
    save_pbr("plaster", alb_plaster, n_base, rough_plaster)

    # 6. Rough megalithic / fieldstone (prehistoric plinths, stone circles, hearths)
    if ph_rock is not None:
        d = load_img_f32(ph_rock["Diffuse"], n)
        nrm = load_img_f32(ph_rock["nor_gl"], n) * 2.0 - 1.0
        arm = load_img_f32(ph_rock["arm"], n)
        alb = np.clip(d * np.array([0.88, 0.87, 0.84], np.float32), 0.08, 0.78)
        alb = mix(alb, [0.22, 0.29, 0.15], sstep(moss_n, 0.85, 1.65) * 0.38)
        rough = np.clip(arm[..., 1] * 0.85 + 0.14, 0.62, 0.96)
    else:
        h = subtle * 0.65 + micro * 0.35
        alb = mix([0.28, 0.27, 0.25], [0.54, 0.52, 0.48], np.clip(0.5 + h * 0.35, 0.0, 1.0))
        nrm = height_to_normal_f32(h, 4.2)
        rough = np.clip(0.84 + micro * 0.08, 0.68, 0.96)
    save_pbr("stone_rough", alb, nrm, rough)

    # 7. Dressed medieval coursed ashlar masonry (keep, church, guildhall, ground floors)
    courses = 10.0
    row_i = np.floor(y_grid * courses)
    row_f = np.mod(y_grid * courses, 1.0)
    col_shift = np.mod(row_i, 2.0) * 0.5
    col_x = x_grid * 5.0 + col_shift
    col_i = np.floor(col_x)
    col_f = np.mod(col_x, 1.0)
    mortar_h = sstep(np.minimum(row_f, 1.0 - row_f), 0.0, 0.045)
    mortar_v = sstep(np.minimum(col_f, 1.0 - col_f), 0.0, 0.025)
    stone_mask = mortar_h * mortar_v
    block_hash = np.mod(np.sin(row_i * 127.1 + col_i * 311.7) * 43758.5453, 1.0)
    if ph_rock is not None:
        d_rk = luma_norm(load_img_f32(ph_rock["Diffuse"], n))
        n_rk = load_img_f32(ph_rock["nor_gl"], n) * 2.0 - 1.0
    else:
        d_rk = np.clip(0.5 + subtle * 0.25 + micro * 0.12, 0.0, 1.0)
        n_rk = height_to_normal_f32(subtle * 0.5 + micro * 0.5, 2.5)
    stone_col = mix([0.42, 0.39, 0.35], [0.66, 0.62, 0.55], np.clip(d_rk * 0.65 + block_hash * 0.35, 0.0, 1.0))
    alb_ashlar = mix([0.24, 0.22, 0.20], stone_col, stone_mask)
    n_mortar = height_to_normal_f32(stone_mask * 0.85, 5.5)
    nrm_ashlar = blend_normals_rnm(n_rk, n_mortar, 0.85)
    rough_ashlar = np.clip(0.76 + (1.0 - stone_mask) * 0.18 + micro * 0.05, 0.58, 0.96)
    save_pbr("stone_ashlar", alb_ashlar, nrm_ashlar, rough_ashlar)

    # 8. Dressed light limestone quoins & gothic tracery trim
    alb_quoin = np.clip(alb_ashlar * np.array([1.18, 1.16, 1.12], np.float32), 0.15, 0.84)
    save_pbr("stone_quoin", alb_quoin, nrm_ashlar, np.clip(rough_ashlar - 0.05, 0.52, 0.92))

    # 9. Overlapping dark blue-grey medieval slate roof shingles
    sh_rows = 16.0
    sr_i = np.floor(y_grid * sh_rows)
    sr_f = np.mod(y_grid * sh_rows, 1.0)
    sc_x = x_grid * 12.0 + np.mod(sr_i, 2.0) * 0.5
    sc_i = np.floor(sc_x)
    sc_f = np.mod(sc_x, 1.0)
    sh_hash = np.mod(np.sin(sr_i * 91.7 + sc_i * 213.3) * 19583.1, 1.0)
    edge_v = sstep(np.minimum(sc_f, 1.0 - sc_f), 0.0, 0.04)
    step_h = sr_f * edge_v
    if ph_slate is not None:
        d_sl = luma_norm(load_img_f32(ph_slate["Diffuse"], n))
        n_sl = load_img_f32(ph_slate["nor_gl"], n) * 2.0 - 1.0
    else:
        d_sl = np.clip(0.5 + micro * 0.2, 0.0, 1.0)
        n_sl = height_to_normal_f32(micro, 2.0)
    alb_slate = mix([0.14, 0.16, 0.20], [0.27, 0.30, 0.35], np.clip(d_sl * 0.5 + sh_hash * 0.35 + sr_f * 0.15, 0.0, 1.0))
    alb_slate *= (0.76 + 0.24 * edge_v * sstep(sr_f, 0.0, 0.15))[..., None]
    nrm_slate = blend_normals_rnm(n_sl, height_to_normal_f32(step_h, 4.5), 0.85)
    rough_slate = np.clip(0.54 + sh_hash * 0.16 + (1.0 - edge_v) * 0.25, 0.38, 0.88)
    save_pbr("roof_slate", alb_slate, nrm_slate, rough_slate)

    # 10. Weathered medieval terracotta pantiles
    tr_i = np.floor(y_grid * 14.0)
    tr_f = np.mod(y_grid * 14.0, 1.0)
    wave_x = np.sin(x_grid * 2.0 * math.pi * 16.0) * 0.5 + 0.5
    tc_i = np.floor(x_grid * 16.0)
    t_hash = np.mod(np.sin(tr_i * 73.1 + tc_i * 157.9) * 29311.3, 1.0)
    h_tile = wave_x * 0.55 + tr_f * 0.45
    alb_tile = mix([0.42, 0.17, 0.10], [0.68, 0.31, 0.17], np.clip(wave_x * 0.45 + t_hash * 0.35 + subtle * 0.12 + 0.1, 0.0, 1.0))
    alb_tile *= (0.74 + 0.26 * sstep(tr_f, 0.0, 0.18))[..., None]
    nrm_tile = height_to_normal_f32(h_tile, 5.0)
    rough_tile = np.clip(0.68 + t_hash * 0.14 + micro * 0.05, 0.52, 0.90)
    save_pbr("roof_tile", alb_tile, nrm_tile, rough_tile)

    # 11. Forged dark wrought iron
    if ph_metal is not None:
        d_m = luma_norm(load_img_f32(ph_metal["Diffuse"], n))
        n_m = load_img_f32(ph_metal["nor_gl"], n) * 2.0 - 1.0
        arm_m = load_img_f32(ph_metal["arm"], n)
        alb_iron = mix([0.09, 0.09, 0.10], [0.22, 0.21, 0.21], d_m)
        rough_iron = np.clip(arm_m[..., 1] * 0.55 + 0.22, 0.28, 0.68)
    else:
        alb_iron = mix([0.09, 0.09, 0.10], [0.20, 0.19, 0.19], np.clip(0.5 + micro * 0.25, 0.0, 1.0))
        n_m = height_to_normal_f32(micro, 2.0)
        rough_iron = np.clip(0.42 + micro * 0.08, 0.28, 0.62)
    save_pbr("iron_dark", alb_iron, n_m, rough_iron)

    # 12. Leaded diamond-pane medieval window glass with warm lantern glow
    u_d = (x_grid + y_grid) * 8.0
    v_d = (x_grid - y_grid) * 8.0
    du = np.minimum(np.mod(u_d, 1.0), 1.0 - np.mod(u_d, 1.0))
    dv = np.minimum(np.mod(v_d, 1.0), 1.0 - np.mod(v_d, 1.0))
    pane = sstep(np.minimum(du, dv), 0.035, 0.075)
    # Border mullions
    mx = np.minimum(np.mod(x_grid * 2.0, 1.0), 1.0 - np.mod(x_grid * 2.0, 1.0))
    my = np.minimum(np.mod(y_grid * 2.0, 1.0), 1.0 - np.mod(y_grid * 2.0, 1.0))
    pane *= sstep(np.minimum(mx, my), 0.025, 0.055)
    warm_var = np.clip(0.72 + 0.28 * subtle, 0.35, 1.0)
    alb_glass = mix([0.07, 0.07, 0.08], [0.28, 0.23, 0.16], pane)
    emit_glass = mix([0.0, 0.0, 0.0], [1.0, 0.68, 0.26], pane * warm_var) * 0.85
    nrm_glass = height_to_normal_f32(1.0 - pane, 3.0)
    rough_glass = mix(0.55, 0.10, pane)
    save_pbr("glass_leaded", alb_glass, nrm_glass, rough_glass, emit=emit_glass)

    # 13. Prehistoric hearth fire / glowing embers
    rad = np.sqrt((x_grid - 0.5) ** 2 + (y_grid - 0.5) ** 2) * 2.0
    hot = np.clip(1.0 - rad * 0.75 + subtle * 0.22, 0.0, 1.0)
    alb_fire = mix([0.12, 0.06, 0.04], [0.95, 0.45, 0.08], hot)
    emit_fire = mix([0.10, 0.02, 0.0], [1.0, 0.52, 0.12], hot ** 1.3) * 1.4
    nrm_fire = height_to_normal_f32(micro * 0.6 + subtle * 0.4, 3.0)
    save_pbr("hearth_fire", alb_fire, nrm_fire, np.full((n, n), 0.85, np.float32), emit=emit_fire)

    # 14. Compacted mossy earth plinth
    if ph_dark is not None:
        d_e = luma_norm(load_img_f32(ph_dark["Diffuse"], n))
        n_e = load_img_f32(ph_dark["nor_gl"], n) * 2.0 - 1.0
    else:
        d_e = np.clip(0.5 + subtle * 0.25, 0.0, 1.0)
        n_e = height_to_normal_f32(subtle * 0.6 + micro * 0.4, 3.0)
    alb_earth = mix([0.22, 0.18, 0.13], [0.38, 0.32, 0.22], d_e)
    alb_earth = mix(alb_earth, [0.20, 0.28, 0.13], sstep(moss_n, 0.45, 1.35) * 0.48)
    save_pbr("earth_moss", alb_earth, n_e, np.clip(0.90 + micro * 0.06, 0.78, 0.98))

    # 15. Woven striped medieval market awning canvas (crimson & cream)
    stripe = sstep(np.sin(x_grid * 2.0 * math.pi * 6.0), -0.15, 0.15)
    weave = (np.sin(x_grid * 2.0 * math.pi * 120.0) * np.sin(y_grid * 2.0 * math.pi * 120.0)) * 0.5 + 0.5
    alb_cloth = mix([0.62, 0.14, 0.11], [0.84, 0.77, 0.64], stripe) * (0.90 + 0.10 * weave)[..., None]
    nrm_cloth = height_to_normal_f32(weave * 0.35 + subtle * 0.25, 2.0)
    save_pbr("cloth_awning", alb_cloth, nrm_cloth, np.full((n, n), 0.84, np.float32))

    print("  generated 1K CC0 photographic + procedural PBR texture set for early eras")


def make_pbr_material(name, tex_dir, tex_key, metallic=0.0, rough_scale=1.0,
                      coat=0.0, coat_rough=0.1, emit_strength=0.0, base_tint=(1.0, 1.0, 1.0)):
    mat = bpy.data.materials.new(name)
    if not mat.use_nodes:
        mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Metallic"].default_value = metallic
    if "Coat Weight" in bsdf.inputs and coat > 0.0:
        bsdf.inputs["Coat Weight"].default_value = coat
        bsdf.inputs["Coat Roughness"].default_value = coat_rough
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    # Albedo
    alb_path = os.path.join(tex_dir, f"{tex_key}_albedo.jpg")
    tex_alb = nt.nodes.new("ShaderNodeTexImage")
    tex_alb.image = bpy.data.images.load(alb_path, check_existing=True)
    tex_alb.image.colorspace_settings.name = "sRGB"
    if base_tint != (1.0, 1.0, 1.0):
        mix_n = nt.nodes.new("ShaderNodeMix")
        mix_n.data_type = "RGBA"
        mix_n.blend_type = "MULTIPLY"
        mix_n.inputs["Factor"].default_value = 1.0
        mix_n.inputs["B"].default_value = (base_tint[0], base_tint[1], base_tint[2], 1.0)
        nt.links.new(tex_alb.outputs["Color"], mix_n.inputs["A"])
        nt.links.new(mix_n.outputs["Result"], bsdf.inputs["Base Color"])
    else:
        nt.links.new(tex_alb.outputs["Color"], bsdf.inputs["Base Color"])

    # Roughness
    rough_path = os.path.join(tex_dir, f"{tex_key}_rough.png")
    tex_r = nt.nodes.new("ShaderNodeTexImage")
    tex_r.image = bpy.data.images.load(rough_path, check_existing=True)
    tex_r.image.colorspace_settings.name = "Non-Color"
    if abs(rough_scale - 1.0) > 0.01:
        math_n = nt.nodes.new("ShaderNodeMath")
        math_n.operation = "MULTIPLY"
        math_n.use_clamp = True
        math_n.inputs[1].default_value = rough_scale
        nt.links.new(tex_r.outputs["Color"], math_n.inputs[0])
        nt.links.new(math_n.outputs["Value"], bsdf.inputs["Roughness"])
    else:
        nt.links.new(tex_r.outputs["Color"], bsdf.inputs["Roughness"])

    # Normal
    nrm_path = os.path.join(tex_dir, f"{tex_key}_normal.jpg")
    tex_n = nt.nodes.new("ShaderNodeTexImage")
    tex_n.image = bpy.data.images.load(nrm_path, check_existing=True)
    tex_n.image.colorspace_settings.name = "Non-Color"
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nmap.inputs["Strength"].default_value = 0.85
    nt.links.new(tex_n.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

    # Optional Emission
    emit_path = os.path.join(tex_dir, f"{tex_key}_emit.jpg")
    if emit_strength > 0.0 and os.path.isfile(emit_path):
        tex_e = nt.nodes.new("ShaderNodeTexImage")
        tex_e.image = bpy.data.images.load(emit_path, check_existing=True)
        tex_e.image.colorspace_settings.name = "sRGB"
        nt.links.new(tex_e.outputs["Color"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = emit_strength
    return mat


def create_material_library(tex_dir):
    return {
        "wood_bark": make_pbr_material("MatWoodBark", tex_dir, "wood_bark", metallic=0.0),
        "wood_oak": make_pbr_material("MatWoodOak", tex_dir, "wood_oak", metallic=0.0),
        "thatch": make_pbr_material("MatThatch", tex_dir, "thatch", metallic=0.0),
        "daub": make_pbr_material("MatDaub", tex_dir, "daub", metallic=0.0),
        "plaster": make_pbr_material("MatPlaster", tex_dir, "plaster", metallic=0.0),
        "plaster_warm": make_pbr_material("MatPlasterWarm", tex_dir, "plaster", metallic=0.0, base_tint=(0.98, 0.90, 0.78)),
        "stone_rough": make_pbr_material("MatStoneRough", tex_dir, "stone_rough", metallic=0.0),
        "stone_ashlar": make_pbr_material("MatStoneAshlar", tex_dir, "stone_ashlar", metallic=0.0),
        "stone_quoin": make_pbr_material("MatStoneQuoin", tex_dir, "stone_quoin", metallic=0.0),
        "roof_slate": make_pbr_material("MatRoofSlate", tex_dir, "roof_slate", metallic=0.0),
        "roof_tile": make_pbr_material("MatRoofTile", tex_dir, "roof_tile", metallic=0.0),
        "iron_dark": make_pbr_material("MatIronDark", tex_dir, "iron_dark", metallic=0.88),
        "glass_leaded": make_pbr_material("MatGlassLeaded", tex_dir, "glass_leaded", metallic=0.05,
                                          coat=0.85, coat_rough=0.08, emit_strength=1.45),
        "hearth_fire": make_pbr_material("MatHearthFire", tex_dir, "hearth_fire", metallic=0.0, emit_strength=2.2),
        "earth_moss": make_pbr_material("MatEarthMoss", tex_dir, "earth_moss", metallic=0.0),
        "cloth_awning": make_pbr_material("MatClothAwning", tex_dir, "cloth_awning", metallic=0.0),
    }


# =============================================================================
# 3. ARCHITECTURAL BMESH PRIMITIVES & COLOR_0 CURVATURE/AO BAKING
# =============================================================================
def build_chamfer_box(center_site, axis_x, axis_y, axis_z, half_extents, bevel_offset=0.025, segments=1):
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


def build_box(cx, cy, cz, hx, hy, hz, bevel=0.025, segs=1):
    return build_chamfer_box((cx, cy, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1), (hx, hy, hz), bevel, segs)


def build_beam(p0, p1, half_w, half_d, bevel=0.016, segs=1):
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    length = d.length
    if length < 1e-4:
        return bmesh.new()
    ay = d.normalized()
    ref = Vector((0, 1, 0)) if abs(ay.y) < 0.92 else Vector((1, 0, 0))
    ax = ref.cross(ay).normalized()
    az = ay.cross(ax).normalized()
    return build_chamfer_box((v0 + v1) * 0.5, ax, ay, az, (half_w, length * 0.5, half_d), bevel, segs)


def build_log(p0, p1, r0, r1=None, sides=12, pointed=False, wobble=0.015, seed=0):
    """Tapered organic timber log between p0 and p1, with optional sharpened palisade tip."""
    if r1 is None:
        r1 = r0 * 0.88
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    length = d.length
    if length < 1e-4:
        return bmesh.new()
    ay = d.normalized()
    ref = Vector((0, 1, 0)) if abs(ay.y) < 0.92 else Vector((1, 0, 0))
    ax = ref.cross(ay).normalized()
    az = ay.cross(ax).normalized()
    rng = random.Random(seed)
    bm = bmesh.new()
    rings = []
    segs_y = 3 if length > 1.2 else 2
    for j in range(segs_y + 1):
        t = j / segs_y
        c = v0.lerp(v1, t)
        if wobble > 0.0 and 0 < j < segs_y:
            c += ax * rng.uniform(-wobble, wobble) + az * rng.uniform(-wobble, wobble)
        r = r0 + (r1 - r0) * t
        ring = []
        for i in range(sides):
            a = 2.0 * math.pi * i / sides
            rr = r * (1.0 + (rng.uniform(-0.05, 0.05) if wobble > 0.0 else 0.0))
            p = c + ax * (math.cos(a) * rr) + az * (math.sin(a) * rr)
            ring.append(bm.verts.new(S(p.x, p.y, p.z)))
        rings.append(ring)
    bm.faces.new(list(reversed(rings[0])))
    for j in range(segs_y):
        for i in range(sides):
            ni = (i + 1) % sides
            bm.faces.new([rings[j][i], rings[j][ni], rings[j + 1][ni], rings[j + 1][i]])
    if pointed:
        tip = v1 + ay * (r1 * 2.6)
        vt = bm.verts.new(S(tip.x, tip.y, tip.z))
        for i in range(sides):
            ni = (i + 1) % sides
            bm.faces.new([rings[-1][i], rings[-1][ni], vt])
    else:
        bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_stone_ring(stone_bms, cx, y0, cz, radius, count=24, stone_w=0.45, stone_h=0.36, seed=1):
    """Ring of individually sculpted beveled dry-stone foundation cobbles."""
    rng = random.Random(seed)
    for i in range(count):
        a = 2.0 * math.pi * i / count
        ca, sa = math.cos(a), math.sin(a)
        rr = radius + rng.uniform(-0.08, 0.08)
        sx, sz = cx + ca * rr, cz + sa * rr
        sw = stone_w * rng.uniform(0.82, 1.18)
        sh = stone_h * rng.uniform(0.80, 1.20)
        sd = stone_w * rng.uniform(0.75, 1.10)
        stone_bms.append(build_chamfer_box((sx, y0 + sh * 0.45, sz), (-sa, 0, ca), (0, 1, 0), (ca, 0, sa),
                                           (sw * 0.5, sh * 0.5, sd * 0.5), bevel_offset=0.06))


def build_clay_jar(daub_bms, cx, y0, cz, scale=1.0):
    """Sculpted prehistoric terracotta/clay amphora storage jar."""
    bm = bmesh.new()
    prof = [(0.0, 0.20), (0.18, 0.30), (0.48, 0.34), (0.72, 0.22), (0.86, 0.16), (0.98, 0.22)]
    sides = 12
    rings = []
    for yy, rr in prof:
        ring = []
        for i in range(sides):
            a = 2.0 * math.pi * i / sides
            ring.append(bm.verts.new(S(cx + math.cos(a) * rr * scale, y0 + yy * scale, cz + math.sin(a) * rr * scale)))
        rings.append(ring)
    bm.faces.new(list(reversed(rings[0])))
    for j in range(len(rings) - 1):
        for i in range(sides):
            ni = (i + 1) % sides
            bm.faces.new([rings[j][i], rings[j][ni], rings[j + 1][ni], rings[j + 1][i]])
    bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    daub_bms.append(bm)


def build_cylinder(cx, y0, y1, cz, r0, r1, sides=16, phase=0.0, bevel=0.0):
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
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.65]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_conical_thatch_roof(thatch_bms, wood_bms, cx, y_eave, cz, r_eave, h_roof,
                              sides=24, tiers=3, seed=1):
    """Multi-tier overhanging conical thatch roof with reed eaves & lashed rafters."""
    rng = random.Random(seed)
    # 3 stepped reed thatch tiers
    for ti in range(tiers):
        t0 = ti / tiers
        t1 = (ti + 1) / tiers
        r_bot = r_eave * (1.0 - t0 * 0.84) + (0.22 if ti > 0 else 0.0)
        r_top = max(0.32, r_eave * (1.0 - t1 * 0.88))
        y_bot = y_eave + h_roof * (t0 * 0.90) - (0.14 if ti > 0 else 0.0)
        y_top = y_eave + h_roof * (t1 * 0.96 + 0.04)
        thick = 0.24 - ti * 0.03
        bm = bmesh.new()
        out0, out1, in0 = [], [], []
        for i in range(sides):
            a = 2.0 * math.pi * i / sides
            flute = 1.0 + 0.025 * math.sin(a * 8.0 + ti) + rng.uniform(-0.015, 0.015)
            ca, sa = math.cos(a), math.sin(a)
            rb = r_bot * flute
            rt = r_top * (0.98 + 0.02 * math.cos(a * 6.0))
            droop = -0.08 * math.sin(a * 5.0 + seed)
            out0.append(bm.verts.new(S(cx + ca * rb, y_bot + droop, cz + sa * rb)))
            out1.append(bm.verts.new(S(cx + ca * rt, y_top, cz + sa * rt)))
            in0.append(bm.verts.new(S(cx + ca * max(0.2, rb - thick), y_bot + 0.12 + droop, cz + sa * max(0.2, rb - thick))))
        for i in range(sides):
            ni = (i + 1) % sides
            bm.faces.new([out0[i], out0[ni], out1[ni], out1[i]])
            bm.faces.new([in0[i], in0[ni], out0[ni], out0[i]])
        if ti == tiers - 1:
            bm.faces.new(out1)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        thatch_bms.append(bm)

    # Smoke-hole timber collar + protruding lashed rafter tails
    wood_bms.append(build_cylinder(cx, y_eave + h_roof - 0.15, y_eave + h_roof + 0.25, cz, 0.45, 0.36, sides=12))
    n_rafters = max(10, sides // 2)
    for i in range(n_rafters):
        a = 2.0 * math.pi * i / n_rafters
        ca, sa = math.cos(a), math.sin(a)
        p_in = (cx + ca * (r_eave * 0.55), y_eave + h_roof * 0.42, cz + sa * (r_eave * 0.55))
        p_out = (cx + ca * (r_eave + 0.28), y_eave - 0.18, cz + sa * (r_eave + 0.28))
        wood_bms.append(build_log(p_in, p_out, 0.085, 0.065, sides=6))


def build_pitched_roof(roof_bms, trim_bms, cx, y_eave, cz, half_w, half_l, h_ridge,
                       overhang=0.55, ridge_along_z=True, hip_inset=0.0, thick=0.22):
    """Steep pitched gable or hipped roof with overhanging eaves, bargeboards & ridge pole."""
    bm = bmesh.new()
    if ridge_along_z:
        hw = half_w + overhang
        hl = half_l + overhang
        hl_top = max(0.2, hl - hip_inset)
        # Outer 6 vertices: left eave, right eave, ridge
        p_fl = Vector((cx - hw, y_eave, cz + hl))
        p_fr = Vector((cx + hw, y_eave, cz + hl))
        p_bl = Vector((cx - hw, y_eave, cz - hl))
        p_br = Vector((cx + hw, y_eave, cz - hl))
        p_rf = Vector((cx, y_eave + h_ridge, cz + hl_top))
        p_rb = Vector((cx, y_eave + h_ridge, cz - hl_top))
    else:
        hw = half_l + overhang
        hl = half_w + overhang
        hl_top = max(0.2, hl - hip_inset)
        p_fl = Vector((cx + hl, y_eave, cz - hw))
        p_fr = Vector((cx + hl, y_eave, cz + hw))
        p_bl = Vector((cx - hl, y_eave, cz - hw))
        p_br = Vector((cx - hl, y_eave, cz + hw))
        p_rf = Vector((cx + hl_top, y_eave + h_ridge, cz))
        p_rb = Vector((cx - hl_top, y_eave + h_ridge, cz))

    # Extrude roof shell vertically by thick for solid underside
    dy = Vector((0, thick, 0))
    pts_bot = [p_fl, p_fr, p_br, p_bl, p_rf, p_rb]
    pts_top = [p + dy for p in pts_bot]
    vb = [bm.verts.new(S(p.x, p.y, p.z)) for p in pts_bot]
    vt = [bm.verts.new(S(p.x, p.y, p.z)) for p in pts_top]
    # Top slopes
    bm.faces.new([vt[0], vt[4], vt[5], vt[3]])  # left slope
    bm.faces.new([vt[1], vt[2], vt[5], vt[4]])  # right slope
    bm.faces.new([vt[0], vt[1], vt[4]])         # front gable/hip
    bm.faces.new([vt[2], vt[3], vt[5]])         # back gable/hip
    # Underside
    bm.faces.new([vb[3], vb[5], vb[4], vb[0]])
    bm.faces.new([vb[4], vb[5], vb[2], vb[1]])
    bm.faces.new([vb[4], vb[1], vb[0]])
    bm.faces.new([vb[5], vb[3], vb[2]])
    # Eave fascia edges
    for a, b in ((0, 1), (1, 2), (2, 3), (3, 0)):
        bm.faces.new([vb[a], vb[b], vt[b], vt[a]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    roof_bms.append(bm)

    # Ridge cap beam & front/back bargeboards
    if trim_bms is not None:
        trim_bms.append(build_beam(p_rf + dy, p_rb + dy, 0.12, 0.14, bevel=0.02))
        if hip_inset < 0.05:
            trim_bms.append(build_beam(p_fl + dy * 0.5, p_rf + dy * 0.9, 0.08, 0.16, bevel=0.015))
            trim_bms.append(build_beam(p_fr + dy * 0.5, p_rf + dy * 0.9, 0.08, 0.16, bevel=0.015))
            trim_bms.append(build_beam(p_bl + dy * 0.5, p_rb + dy * 0.9, 0.08, 0.16, bevel=0.015))
            trim_bms.append(build_beam(p_br + dy * 0.5, p_rb + dy * 0.9, 0.08, 0.16, bevel=0.015))


def build_sarsen_monolith(stone_bms, cx, y0, cz, w, h, d, yaw=0.0, seed=1, spiral_carving=True):
    """Sculpted weathered megalithic sarsen standing stone with optional relief spiral."""
    rng = random.Random(seed)
    bm = bmesh.new()
    ca, sa = math.cos(yaw), math.sin(yaw)

    def rot(lx, ly, lz):
        return (cx + lx * ca - lz * sa, y0 + ly, cz + lx * sa + lz * ca)

    rings = []
    ny = 6
    nseg = 12
    for j in range(ny + 1):
        ty = j / ny
        yy = ty * h
        taper = 1.0 - 0.14 * (ty ** 1.5)
        ring = []
        for i in range(nseg):
            ang = 2.0 * math.pi * i / nseg
            # Rounded rectangular stone cross-section
            px = math.copysign(abs(math.cos(ang)) ** 0.65, math.cos(ang)) * (w * 0.5) * taper
            pz = math.copysign(abs(math.sin(ang)) ** 0.65, math.sin(ang)) * (d * 0.5) * taper
            disp = 1.0 + rng.uniform(-0.07, 0.07) * (0.4 + 0.6 * math.sin(ty * math.pi))
            wx, wy, wz = rot(px * disp, yy, pz * disp)
            ring.append(bm.verts.new(S(wx, wy, wz)))
        rings.append(ring)
    bm.faces.new(list(reversed(rings[0])))
    for j in range(ny):
        for i in range(nseg):
            ni = (i + 1) % nseg
            bm.faces.new([rings[j][i], rings[j][ni], rings[j + 1][ni], rings[j + 1][i]])
    bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    stone_bms.append(bm)

    # Carved relief concentric spiral/ring band on front face
    if spiral_carving and h > 2.2:
        for r_idx, rad in enumerate((0.28, 0.46)):
            segs = 10
            cy_c = h * 0.52
            for k in range(segs):
                a0 = 2.0 * math.pi * k / segs
                a1 = 2.0 * math.pi * (k + 1) / segs
                p0 = rot(math.cos(a0) * rad, cy_c + math.sin(a0) * rad, d * 0.46)
                p1 = rot(math.cos(a1) * rad, cy_c + math.sin(a1) * rad, d * 0.46)
                stone_bms.append(build_beam(p0, p1, 0.045, 0.045, bevel=0.01))


def build_totem_pole(wood_bms, cx, y0, cz, height=3.8, radius=0.22, seed=1):
    """Carved wooden tribal totem pole with geometric collars & winged crest."""
    wood_bms.append(build_log((cx, y0, cz), (cx, y0 + height, cz), radius, radius * 0.78, sides=10, wobble=0.02, seed=seed))
    for frac in (0.32, 0.58, 0.80):
        yy = y0 + height * frac
        wood_bms.append(build_cylinder(cx, yy - 0.14, yy + 0.14, cz, radius * 1.24, radius * 1.18, sides=8, bevel=0.02))
    # Crossed carved antler / wing finial at top
    top_y = y0 + height * 0.90
    wood_bms.append(build_beam((cx - 0.58, top_y + 0.25, cz), (cx + 0.58, top_y + 0.25, cz), 0.06, 0.09, bevel=0.015))
    wood_bms.append(build_beam((cx - 0.52, top_y + 0.22, cz), (cx - 0.78, top_y + 0.56, cz), 0.05, 0.07, bevel=0.01))
    wood_bms.append(build_beam((cx + 0.52, top_y + 0.22, cz), (cx + 0.78, top_y + 0.56, cz), 0.05, 0.07, bevel=0.01))


def build_hearth_fire(stone_bms, wood_bms, fire_bms, cx, y0, cz, radius=0.95, seed=1):
    """Ring of hearth boulders, crossed firewood logs, and glowing ember core."""
    rng = random.Random(seed)
    n_stones = 10
    for i in range(n_stones):
        a = 2.0 * math.pi * i / n_stones
        sx = cx + math.cos(a) * radius
        sz = cz + math.sin(a) * radius
        stone_bms.append(build_box(sx, y0 + 0.14, sz, 0.22 + rng.uniform(-0.04, 0.04),
                                   0.18 + rng.uniform(-0.03, 0.04), 0.20, bevel=0.06))
    for k in range(4):
        a = k * math.pi * 0.5 + 0.3
        ca, sa = math.cos(a), math.sin(a)
        wood_bms.append(build_log((cx - ca * radius * 0.65, y0 + 0.10, cz - sa * radius * 0.65),
                                  (cx + ca * radius * 0.35, y0 + 0.36, cz + sa * radius * 0.35), 0.07, 0.05, sides=6))
    fire_bms.append(build_cylinder(cx, y0 + 0.04, y0 + 0.32, cz, radius * 0.62, radius * 0.26, sides=10, bevel=0.04))


def build_medieval_window(trim_bms, glass_bms, stone_bms, cx, cy, cz, w, h, normal_axis,
                          pointed=False, shutters=False):
    """Recessed leaded-glass mullioned window with stone sill, oak frame & optional shutters."""
    # normal_axis: '+z', '-z', '+x', '-x'
    nx, nz = (0, 1) if normal_axis == "+z" else (0, -1) if normal_axis == "-z" else (1, 0) if normal_axis == "+x" else (-1, 0)
    tx, tz = (1, 0) if nx == 0 else (0, 1)

    def pt(u, v, d):
        return (cx + tx * u + nx * d, cy + v, cz + tz * u + nz * d)

    hw, hh = w * 0.5, h * 0.5
    # Recessed glowing leaded glass pane
    if nx == 0:
        glass_bms.append(build_box(cx + nx * 0.04, cy, cz + nz * 0.04, hw - 0.06, hh - 0.06, 0.04, bevel=0.0))
    else:
        glass_bms.append(build_box(cx + nx * 0.04, cy, cz + nz * 0.04, 0.04, hh - 0.06, hw - 0.06, bevel=0.0))

    # Stone sill & outer timber/stone jambs
    stone_bms.append(build_beam(pt(-hw - 0.12, -hh - 0.06, 0.14), pt(hw + 0.12, -hh - 0.06, 0.14), 0.10, 0.14, bevel=0.02))
    trim_bms.append(build_beam(pt(-hw, -hh, 0.10), pt(-hw, hh, 0.10), 0.07, 0.08, bevel=0.012))
    trim_bms.append(build_beam(pt(hw, -hh, 0.10), pt(hw, hh, 0.10), 0.07, 0.08, bevel=0.012))
    if pointed:
        # Gothic pointed arch header
        trim_bms.append(build_beam(pt(-hw - 0.04, hh - 0.08, 0.12), pt(0.0, hh + hw * 0.58, 0.12), 0.08, 0.10, bevel=0.015))
        trim_bms.append(build_beam(pt(hw + 0.04, hh - 0.08, 0.12), pt(0.0, hh + hw * 0.58, 0.12), 0.08, 0.10, bevel=0.015))
    else:
        trim_bms.append(build_beam(pt(-hw - 0.06, hh, 0.11), pt(hw + 0.06, hh, 0.11), 0.08, 0.09, bevel=0.015))

    # Center vertical mullion & horizontal transom
    trim_bms.append(build_beam(pt(0.0, -hh, 0.08), pt(0.0, hh + (hw * 0.45 if pointed else 0.0), 0.08), 0.04, 0.05, bevel=0.008))
    trim_bms.append(build_beam(pt(-hw, 0.08, 0.08), pt(hw, 0.08, 0.08), 0.04, 0.05, bevel=0.008))

    # Open wooden shutters flanking window
    if shutters:
        sh_w = hw * 0.85
        for side in (-1, 1):
            sc = pt(side * (hw + sh_w * 0.55), 0.0, 0.14)
            if nx == 0:
                trim_bms.append(build_box(sc[0], sc[1], sc[2], sh_w * 0.5, hh * 0.96, 0.045, bevel=0.01))
            else:
                trim_bms.append(build_box(sc[0], sc[1], sc[2], 0.045, hh * 0.96, sh_w * 0.5, bevel=0.01))


def build_half_timber_story(plaster_bms, oak_bms, glass_bms, stone_bms, cx, y0, cz,
                            hx, h, hz, bays_x=3, bays_z=2, windows_on=("+z", "-z"),
                            shutters=True, x_brace=True):
    """Complete medieval half-timbered story with chamfered oak posts, girts, braces & windows."""
    plaster_bms.append(build_box(cx, y0 + h * 0.5, cz, hx, h * 0.5, hz, bevel=0.02))
    # Corner posts + horizontal sill & plate girts
    for sx in (-1, 1):
        for sz in (-1, 1):
            oak_bms.append(build_beam((cx + sx * hx, y0, cz + sz * hz),
                                      (cx + sx * hx, y0 + h, cz + sz * hz), 0.13, 0.13, bevel=0.02))
    for yy in (y0 + 0.08, y0 + h - 0.08):
        for sz in (-1, 1):
            oak_bms.append(build_beam((cx - hx - 0.05, yy, cz + sz * hz),
                                      (cx + hx + 0.05, yy, cz + sz * hz), 0.11, 0.13, bevel=0.018))
        for sx in (-1, 1):
            oak_bms.append(build_beam((cx + sx * hx, yy, cz - hz - 0.05),
                                      (cx + sx * hx, yy, cz + hz + 0.05), 0.13, 0.11, bevel=0.018))

    # Intermediate vertical studs & diagonal braces on Z faces
    for sz_sign, face_id in ((1, "+z"), (-1, "-z")):
        z_f = cz + sz_sign * (hz + 0.03)
        for bi in range(1, bays_x):
            x_p = cx - hx + (2.0 * hx) * (bi / bays_x)
            oak_bms.append(build_beam((x_p, y0, z_f), (x_p, y0 + h, z_f), 0.09, 0.09, bevel=0.014))
        for bi in range(bays_x):
            x0 = cx - hx + (2.0 * hx) * (bi / bays_x)
            x1 = cx - hx + (2.0 * hx) * ((bi + 1) / bays_x)
            xm = 0.5 * (x0 + x1)
            bay_w = x1 - x0
            if face_id in windows_on and (bays_x <= 2 or bi % 2 == (1 if bays_x == 3 else 0) or bays_x >= 3):
                win_w = min(bay_w * 0.56, 1.55)
                win_h = min(h * 0.52, 1.85)
                build_medieval_window(oak_bms, glass_bms, stone_bms, xm, y0 + h * 0.54, cz + sz_sign * hz,
                                      win_w, win_h, face_id, pointed=False, shutters=shutters)
            elif x_brace:
                oak_bms.append(build_beam((x0 + 0.1, y0 + 0.15, z_f), (x1 - 0.1, y0 + h - 0.15, z_f), 0.07, 0.07, bevel=0.01))
                oak_bms.append(build_beam((x1 - 0.1, y0 + 0.15, z_f), (x0 + 0.1, y0 + h - 0.15, z_f), 0.07, 0.07, bevel=0.01))

    # Intermediate studs & windows on X faces
    for sx_sign, face_id in ((1, "+x"), (-1, "-x")):
        x_f = cx + sx_sign * (hx + 0.03)
        for bi in range(1, bays_z):
            z_p = cz - hz + (2.0 * hz) * (bi / bays_z)
            oak_bms.append(build_beam((x_f, y0, z_p), (x_f, y0 + h, z_p), 0.09, 0.09, bevel=0.014))
        for bi in range(bays_z):
            z0 = cz - hz + (2.0 * hz) * (bi / bays_z)
            z1 = cz - hz + (2.0 * hz) * ((bi + 1) / bays_z)
            zm = 0.5 * (z0 + z1)
            bay_w = z1 - z0
            if face_id in windows_on:
                build_medieval_window(oak_bms, glass_bms, stone_bms, cx + sx_sign * hx, y0 + h * 0.54, zm,
                                      min(bay_w * 0.52, 1.45), min(h * 0.50, 1.75), face_id, shutters=shutters)
            elif x_brace:
                oak_bms.append(build_beam((x_f, y0 + 0.15, z0 + 0.1), (x_f, y0 + h - 0.15, z1 - 0.1), 0.07, 0.07, bevel=0.01))


def build_dormer(roof_bms, plaster_bms, oak_bms, glass_bms, stone_bms, cx, y0, cz,
                 w=1.8, h=2.0, d=2.0, facing="+z"):
    """Projecting gabled medieval roof dormer."""
    plaster_bms.append(build_box(cx, y0 + h * 0.5, cz, w * 0.5, h * 0.5, d * 0.5, bevel=0.02))
    ridge_z = facing in ("+z", "-z")
    build_pitched_roof(roof_bms, oak_bms, cx, y0 + h - 0.05, cz,
                       (w * 0.5 if ridge_z else d * 0.5), (d * 0.5 if ridge_z else w * 0.5),
                       h * 0.62, overhang=0.28, ridge_along_z=ridge_z, thick=0.14)
    off_x = (d * 0.5 if facing == "+x" else -d * 0.5 if facing == "-x" else 0.0)
    off_z = (d * 0.5 if facing == "+z" else -d * 0.5 if facing == "-z" else 0.0)
    build_medieval_window(oak_bms, glass_bms, stone_bms, cx + off_x, y0 + h * 0.48, cz + off_z,
                          w * 0.58, h * 0.58, facing, shutters=False)


def build_chimney(stone_bms, quoin_bms, cx, y0, y1, cz, hw=0.65, hd=0.65):
    """Stepped stone chimney stack with corbeled cap & twin chimney pots."""
    stone_bms.append(build_box(cx, 0.5 * (y0 + y1), cz, hw, 0.5 * (y1 - y0), hd, bevel=0.03))
    quoin_bms.append(build_box(cx, y1 + 0.14, cz, hw + 0.14, 0.16, hd + 0.14, bevel=0.03))
    for sx in (-0.26, 0.26):
        quoin_bms.append(build_cylinder(cx + sx, y1 + 0.28, y1 + 0.88, cz, 0.16, 0.12, sides=10, bevel=0.015))


def build_buttress(stone_bms, quoin_bms, cx, y0, cz, h, w=0.85, depth=1.25, normal_axis="+x"):
    """Three-stage stepped Gothic stone buttress."""
    nx, nz = (1, 0) if normal_axis == "+x" else (-1, 0) if normal_axis == "-x" else (0, 1) if normal_axis == "+z" else (0, -1)
    for st, (yf0, yf1, df) in enumerate(((0.0, 0.42, 1.0), (0.42, 0.76, 0.72), (0.76, 1.0, 0.48))):
        ya, yb = y0 + h * yf0, y0 + h * yf1
        d_cur = depth * df
        bx = cx + nx * (d_cur * 0.5)
        bz = cz + nz * (d_cur * 0.5)
        hx = d_cur * 0.5 if nx != 0 else w * 0.5
        hz = d_cur * 0.5 if nz != 0 else w * 0.5
        stone_bms.append(build_box(bx, 0.5 * (ya + yb), bz, hx, 0.5 * (yb - ya), hz, bevel=0.03))
        quoin_bms.append(build_box(bx, yb + 0.08, bz, hx + 0.06, 0.10, hz + 0.06, bevel=0.025))


def build_quoins(quoin_bms, cx, y0, y1, cz, hx, hz, step=0.85):
    """Alternating carved stone corner quoins up all 4 corners of a stone volume."""
    n_rows = max(2, int((y1 - y0) / step))
    dy = (y1 - y0) / n_rows
    for r in range(n_rows):
        ym = y0 + (r + 0.5) * dy
        long_x = (r % 2 == 0)
        qx = 0.42 if long_x else 0.24
        qz = 0.24 if long_x else 0.42
        for sx in (-1, 1):
            for sz in (-1, 1):
                quoin_bms.append(build_box(cx + sx * (hx - qx * 0.5 + 0.05), ym,
                                           cz + sz * (hz - qz * 0.5 + 0.05),
                                           qx * 0.5, dy * 0.44, qz * 0.5, bevel=0.02))


def build_market_stall(oak_bms, cloth_bms, cx, y0, cz, w=3.2, d=2.0, h=2.6, yaw=0.0):
    """Outdoor medieval timber market stall with striped pitched awning & crates."""
    ca, sa = math.cos(yaw), math.sin(yaw)

    def pt(lx, ly, lz):
        return (cx + lx * ca - lz * sa, y0 + ly, cz + lx * sa + lz * ca)

    hw, hd = w * 0.5, d * 0.5
    # 4 corner posts
    for sx in (-1, 1):
        for sz in (-1, 1):
            hh = h if sz < 0 else h - 0.35
            oak_bms.append(build_beam(pt(sx * hw, 0, sz * hd), pt(sx * hw, hh, sz * hd), 0.07, 0.07, bevel=0.01))
    # Counter table
    oak_bms.append(build_chamfer_box(pt(0, 0.88, 0.1), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                     (hw + 0.1, 0.07, hd * 0.65), bevel_offset=0.015))
    oak_bms.append(build_chamfer_box(pt(0, 0.44, 0.1), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                     (hw - 0.08, 0.40, hd * 0.52), bevel_offset=0.015))
    # Sloped striped cloth awning
    bm = bmesh.new()
    p00 = pt(-hw - 0.28, h + 0.08, -hd - 0.22)
    p10 = pt(hw + 0.28, h + 0.08, -hd - 0.22)
    p01 = pt(-hw - 0.28, h - 0.42, hd + 0.35)
    p11 = pt(hw + 0.28, h - 0.42, hd + 0.35)
    t_off = Vector((0, 0.08, 0))
    vb = [bm.verts.new(S(*p)) for p in (p00, p10, p11, p01)]
    vt = [bm.verts.new(S(*(Vector(p) + t_off))) for p in (p00, p10, p11, p01)]
    bm.faces.new(vt)
    bm.faces.new(list(reversed(vb)))
    for i in range(4):
        ni = (i + 1) % 4
        bm.faces.new([vb[i], vb[ni], vt[ni], vt[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    cloth_bms.append(bm)
    # Wooden crates/barrels beside stall
    oak_bms.append(build_chamfer_box(pt(-hw + 0.45, 1.18, 0.05), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                     (0.28, 0.24, 0.24), bevel_offset=0.015))
    oak_bms.append(build_cylinder(*pt(hw - 0.45, 0.0, hd + 0.35)[:1], y0, y0 + 0.85,
                                  pt(hw - 0.45, 0.0, hd + 0.35)[2], 0.28, 0.25, sides=10, bevel=0.015))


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


def finalize_mesh_obj(name, bm, mat, tile_m=2.8, base_ao=1.0, contact_y=0.0,
                      edge_wear_boost=1.0, smooth_angle_deg=34.0, color_tint=(1.0, 1.0, 1.0)):
    """Bake box-projected UVs + standard linear RGB COLOR_0 (curvature edge-wear & cavity AO)."""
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
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.25)) if curv > 0.0002 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 18.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.8, ridge_wear * 0.6) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.36, -curv * 16.0))

    tr, tg, tb = color_tint
    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            p = loop.vert.co  # Blender coords: x=site.x, y=-site.z, z=site.y
            if ax >= ay and ax >= az:
                u, v_coord = p.y / tile_m, p.z / tile_m
            elif ay >= ax and ay >= az:
                u, v_coord = p.x / tile_m, p.z / tile_m
            else:
                u, v_coord = p.x / tile_m, p.y / tile_m
            loop[uv_layer].uv = (u, v_coord)

            wear = vert_wear.get(loop.vert.index, 0.0)
            ao = base_ao * vert_cav.get(loop.vert.index, 1.0)
            # Ground-contact AO gradient near y = contact_y
            if contact_y is not None:
                dy = p.z - contact_y
                if dy < 1.1:
                    ao *= 0.72 + 0.28 * max(0.0, min(1.0, dy / 1.1))
            # Underside eaves darkening
            if n.z < -0.45:
                ao *= 0.76
            # Bake curvature edge-wear + cavity AO into linear RGB COLOR_0 multiplier
            # (consumed by model_glsl.h as `base = m.base * vColour`)
            lift = 0.90 + 0.14 * wear
            cr = max(0.38, min(1.0, ao * lift * tr))
            cg = max(0.38, min(1.0, ao * (lift - 0.01 * wear) * tg))
            cb = max(0.38, min(1.0, ao * (lift - 0.02 * wear) * tb))
            loop[col_layer] = (cr, cg, cb, 1.0)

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


def emit_groups(groups, mats, prefix):
    objs = []
    for key, spec in groups.items():
        bms, tile_m, ao, contact_y, wear, smooth_deg = spec[:6]
        tint = spec[6] if len(spec) > 6 else (1.0, 1.0, 1.0)
        if not bms:
            continue
        objs.append(finalize_mesh_obj(
            f"{prefix}_{key}", merge_bmeshes(bms), mats[key],
            tile_m=tile_m, base_ao=ao, contact_y=contact_y,
            edge_wear_boost=wear, smooth_angle_deg=smooth_deg, color_tint=tint,
        ))
    return objs


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def export_glb(out_path, root_name=None):
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    # Parent all mesh objects under a single root node named `root_name` so ModelCatalog
    # registers one model matching the .wxprefab part name (e.g. `medieval_townhouses`).
    if root_name is None:
        root_name = os.path.splitext(os.path.basename(out_path))[0]
    mesh_objs = [o for o in bpy.data.objects if o.type == "MESH"]
    if mesh_objs:
        bpy.ops.object.select_all(action="DESELECT")
        for o in mesh_objs:
            o.select_set(True)
        bpy.context.view_layer.objects.active = mesh_objs[0]
        if len(mesh_objs) > 1:
            bpy.ops.object.join()
        root = bpy.context.view_layer.objects.active
        root.name = root_name
        root.data.name = root_name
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
        export_image_format="JPEG",
        export_image_quality=88,
    )
    sz_mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
    tris = sum(len(o.data.polygons) for o in bpy.data.objects if o.type == "MESH")
    print(f"  exported {os.path.basename(out_path):36s} ({tris:6,d} tris, {sz_mb:.2f} MB)")
    return tris


# =============================================================================
# 4. PREHISTORIC SETTLEMENT PACK (6 HERO GLB BUILDINGS)
# =============================================================================
def _add_roundhouse(g, cx, cz, radius, wall_h, roof_h, door_yaw=0.0, seed=1):
    """Complete sculpted Neolithic roundhouse with stone plinth, daub walls, timber posts, porch & thatch."""
    # Stepped dry-stone foundation ring + individually sculpted beveled foundation cobbles
    g["stone_rough"].append(build_cylinder(cx, -0.25, 0.55, cz, radius + 0.45, radius + 0.28, sides=28, bevel=0.05))
    build_stone_ring(g["stone_rough"], cx, 0.14, cz, radius + 0.34, count=max(18, int(radius * 6)), stone_w=0.52, stone_h=0.44, seed=seed)
    # Wattle-and-daub cylindrical wall
    g["daub"].append(build_cylinder(cx, 0.52, 0.52 + wall_h, cz, radius, radius * 0.98, sides=28))
    # Vertical lashed timber wall posts, horizontal ring lashing rails & diagonal eave struts
    n_posts = max(16, int(radius * 4.5))
    for i in range(n_posts):
        a = 2.0 * math.pi * i / n_posts
        a2 = 2.0 * math.pi * ((i + 1) % n_posts) / n_posts
        px, pz = cx + math.cos(a) * (radius + 0.06), cz + math.sin(a) * (radius + 0.06)
        px2, pz2 = cx + math.cos(a2) * (radius + 0.06), cz + math.sin(a2) * (radius + 0.06)
        g["wood_bark"].append(build_log((px, 0.45, pz), (px, 0.52 + wall_h + 0.15, pz), 0.11, 0.095, sides=9, seed=seed + i))
        # Horizontal lashing rails between posts
        for ry in (0.52 + wall_h * 0.45, 0.52 + wall_h * 0.88):
            g["wood_bark"].append(build_log((px, ry, pz), (px2, ry, pz2), 0.055, 0.055, sides=7, seed=seed + i))
        # Diagonal timber roof-eave struts
        px_out, pz_out = cx + math.cos(a) * (radius + 0.82), cz + math.sin(a) * (radius + 0.82)
        g["wood_bark"].append(build_log((px, 0.52 + wall_h * 0.55, pz), (px_out, 0.52 + wall_h - 0.05, pz_out), 0.075, 0.065, sides=7, seed=seed + i))
    # Multi-tier overhanging conical thatch roof (5 tiers, 32 sides)
    build_conical_thatch_roof(g["thatch"], g["wood_bark"], cx, 0.52 + wall_h - 0.15, cz,
                              radius + 1.18, roof_h, sides=32, tiers=5, seed=seed)
    # Gabled timber entrance porch
    ca, sa = math.cos(door_yaw), math.sin(door_yaw)

    def dp(lx, ly, lz):
        return (cx + lx * ca - lz * sa, ly, cz + lx * sa + lz * ca)

    pw = min(1.5, radius * 0.42)
    pd = 1.45
    ph = min(2.35, wall_h + 0.1)
    # Stone threshold
    g["stone_rough"].append(build_chamfer_box(dp(0, 0.25, radius + pd * 0.5), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                              (pw * 0.85, 0.30, pd * 0.65), bevel_offset=0.05))
    # Porch posts & heavy lintel
    for sx in (-1, 1):
        g["wood_bark"].append(build_log(dp(sx * pw * 0.72, 0.4, radius + pd),
                                        dp(sx * pw * 0.72, 0.5 + ph, radius + pd), 0.13, 0.11, sides=8))
        g["wood_bark"].append(build_log(dp(sx * pw * 0.72, 0.4, radius - 0.1),
                                        dp(sx * pw * 0.72, 0.5 + ph, radius - 0.1), 0.13, 0.11, sides=8))
    g["wood_oak"].append(build_beam(dp(-pw * 0.95, 0.5 + ph, radius + pd),
                                    dp(pw * 0.95, 0.5 + ph, radius + pd), 0.14, 0.15, bevel=0.02))
    # Porch pitched thatch roof
    p_c = dp(0, 0.5 + ph - 0.05, radius + pd * 0.45)
    g["thatch"].append(build_chamfer_box(dp(0, 0.5 + ph + 0.38, radius + pd * 0.45),
                                         (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                         (pw * 0.95, 0.42, pd * 0.82), bevel_offset=0.14))
    # Recessed dark timber doorway + warm inner hearth glow
    g["wood_oak"].append(build_chamfer_box(dp(0, 0.5 + ph * 0.46, radius + 0.08),
                                           (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                           (pw * 0.52, ph * 0.46, 0.10), bevel_offset=0.02))
    g["hearth_fire"].append(build_chamfer_box(dp(0, 0.5 + ph * 0.35, radius + 0.16),
                                              (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                              (pw * 0.24, ph * 0.26, 0.04), bevel_offset=0.01))


def build_prehistoric_roundhouse_cluster(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "daub", "wood_bark", "wood_oak", "thatch", "hearth_fire")}
    # Courtyard compacted earth plinth
    g["earth_moss"].append(build_cylinder(0, -0.25, 0.14, 0, 9.6, 9.2, sides=24, bevel=0.06))
    # 3 sculpted roundhouses
    _add_roundhouse(g, -2.2, -2.4, radius=4.3, wall_h=2.5, roof_h=4.6, door_yaw=0.45, seed=11)
    _add_roundhouse(g, 4.4, 1.8, radius=3.1, wall_h=2.1, roof_h=3.6, door_yaw=-1.85, seed=22)
    _add_roundhouse(g, -4.2, 4.2, radius=2.7, wall_h=1.9, roof_h=3.2, door_yaw=-0.95, seed=33)
    # Central courtyard hearth fire + carved totems + drying rack + woodpile
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], 1.0, 0.12, 2.2, radius=1.05, seed=4)
    build_totem_pole(g["wood_bark"], 4.2, 0.10, -4.6, height=4.4, radius=0.22, seed=5)
    build_totem_pole(g["wood_bark"], -6.5, 0.10, -1.2, height=3.6, radius=0.19, seed=6)
    # Timber hide-drying rack
    g["wood_bark"].append(build_log((1.8, 0.1, -5.8), (1.8, 2.6, -5.8), 0.10, 0.08, sides=7))
    g["wood_bark"].append(build_log((4.2, 0.1, -5.2), (4.2, 2.6, -5.2), 0.10, 0.08, sides=7))
    g["wood_bark"].append(build_log((1.5, 2.4, -5.9), (4.5, 2.4, -5.1), 0.08, 0.08, sides=7))
    # Stacked firewood logs & perimeter mossy boulders
    for k in range(5):
        g["wood_bark"].append(build_log((5.2, 0.22 + (k // 3) * 0.22, -2.5 + (k % 3) * 0.26),
                                        (6.8, 0.22 + (k // 3) * 0.22, -2.5 + (k % 3) * 0.26), 0.11, 0.10, sides=6))
    for i in range(12):
        a = 2.0 * math.pi * i / 12.0 + 0.15
        g["stone_rough"].append(build_box(math.cos(a) * 8.6, 0.22, math.sin(a) * 8.6, 0.55, 0.32, 0.45, bevel=0.12))

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.0, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.95, 0.0, 1.0, 28.0),
        "daub": (g["daub"], 2.6, 0.96, 0.5, 0.5, 36.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.1, 0.9, 32.0),
        "wood_oak": (g["wood_oak"], 2.0, 0.95, 0.5, 0.9, 28.0),
        "thatch": (g["thatch"], 2.4, 0.98, 2.2, 0.6, 38.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_rhc")


def build_prehistoric_longhouse(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "daub", "wood_bark", "wood_oak", "thatch", "hearth_fire")}
    # Ground earth yard + stone foundation plinth
    g["earth_moss"].append(build_box(0, -0.05, 0, 11.2, 0.20, 9.4, bevel=0.10))
    g["stone_rough"].append(build_box(0, 0.32, -0.5, 8.6, 0.52, 4.4, bevel=0.08))
    # Main longhouse daub hall + beveled dry-stone foundation boulders along perimeter
    g["daub"].append(build_box(0, 2.15, -0.5, 8.1, 1.55, 3.9, bevel=0.04))
    for bx in np.linspace(-8.4, 8.4, 24):
        for sz in (-1, 1):
            g["stone_rough"].append(build_box(bx, 0.38, -0.5 + sz * 4.25, 0.34, 0.34, 0.32, bevel=0.07))
    for bz in np.linspace(-4.4, 3.4, 12):
        for sx in (-1, 1):
            g["stone_rough"].append(build_box(sx * 8.45, 0.38, bz, 0.32, 0.34, 0.34, bevel=0.07))
    # Exterior leaning timber buttress posts & exposed lashed roof rafters along both flanks
    for ix in np.linspace(-8.0, 8.0, 17):
        for sz in (-1, 1):
            g["wood_bark"].append(build_log((ix, 0.15, -0.5 + sz * 4.55), (ix, 3.65, -0.5 + sz * 3.85), 0.14, 0.11, sides=10, seed=int(ix * 10)))
            g["wood_bark"].append(build_log((ix, 2.6, -0.5 + sz * 4.15), (ix, 3.85, -0.5 + sz * 4.95), 0.085, 0.07, sides=8, seed=int(ix * 10 + 1)))
            # Exposed roof rafter tail under overhanging eaves
            g["wood_bark"].append(build_log((ix, 5.2, -0.5 + sz * 2.2), (ix, 3.25, -0.5 + sz * 5.25), 0.085, 0.07, sides=8, seed=int(ix * 10 + 2)))
    # Horizontal wall-plate & purlin logs
    for sz in (-1, 1):
        for ry, rz in ((1.85, 4.02), (3.55, 4.05), (5.05, 2.95)):
            g["wood_bark"].append(build_log((-8.8, ry, -0.5 + sz * rz), (8.8, ry, -0.5 + sz * rz), 0.14, 0.14, sides=10))
    # Clay storage jars by entrance
    for jx, jz, sc in ((-2.4, 4.4, 1.0), (-2.9, 4.9, 0.78), (2.5, 4.5, 0.92)):
        build_clay_jar(g["daub"], jx, 0.14, jz, scale=sc)

    # Multi-tier pitched & hipped thatch roof (2 overlapping tiers for rich depth)
    build_pitched_roof(g["thatch"], g["wood_bark"], 0, 3.40, -0.5, 4.35, 8.6, 4.55,
                       overhang=0.85, ridge_along_z=False, hip_inset=1.8, thick=0.28)
    build_pitched_roof(g["thatch"], None, 0, 5.15, -0.5, 2.55, 7.6, 2.95,
                       overhang=0.45, ridge_along_z=False, hip_inset=1.4, thick=0.22)
    # Crossed carved antler gable finials at both ridge ends
    for sx in (-1, 1):
        rx = sx * 7.2
        g["wood_bark"].append(build_log((rx - sx * 0.4, 7.4, -0.5 - 0.55), (rx + sx * 0.65, 8.65, -0.5 + 0.65), 0.10, 0.06, sides=7))
        g["wood_bark"].append(build_log((rx - sx * 0.4, 7.4, -0.5 + 0.55), (rx + sx * 0.65, 8.65, -0.5 - 0.65), 0.10, 0.06, sides=7))

    # Grand front timber entrance portico (+Z side)
    g["stone_rough"].append(build_box(0, 0.35, 4.6, 2.4, 0.35, 1.4, bevel=0.06))
    for sx in (-1.55, 1.55):
        g["wood_bark"].append(build_log((sx, 0.3, 5.4), (sx, 3.6, 5.4), 0.18, 0.15, sides=9))
    g["wood_oak"].append(build_beam((-2.1, 3.55, 5.4), (2.1, 3.55, 5.4), 0.18, 0.20, bevel=0.03))
    build_pitched_roof(g["thatch"], g["wood_bark"], 0, 3.45, 4.6, 2.0, 1.5, 1.85,
                       overhang=0.45, ridge_along_z=True, thick=0.20)
    g["wood_oak"].append(build_box(0, 1.95, 3.45, 1.05, 1.25, 0.12, bevel=0.02))
    g["hearth_fire"].append(build_box(0, 1.75, 3.56, 0.42, 0.65, 0.04, bevel=0.01))

    # Flanking carved totems, exterior stone hearth & wattle yard fence
    build_totem_pole(g["wood_bark"], -3.4, 0.12, 6.2, height=4.6, radius=0.24, seed=10)
    build_totem_pole(g["wood_bark"], 3.4, 0.12, 6.2, height=4.6, radius=0.24, seed=11)
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], 6.6, 0.14, 5.8, radius=1.1, seed=12)
    # Wattle fence along front yard flanks
    for side in (-1, 1):
        for px in range(4, 10, 2):
            g["wood_bark"].append(build_log((side * px, 0.0, 7.8), (side * px, 1.45, 7.8), 0.09, 0.08, sides=6))
        for ry in (0.55, 1.10):
            g["wood_bark"].append(build_log((side * 3.8, ry, 7.8), (side * 9.8, ry, 7.8), 0.055, 0.055, sides=6))

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.0, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.95, 0.0, 1.0, 28.0),
        "daub": (g["daub"], 2.6, 0.96, 0.6, 0.5, 34.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.1, 0.9, 32.0),
        "wood_oak": (g["wood_oak"], 2.0, 0.95, 0.5, 0.9, 28.0),
        "thatch": (g["thatch"], 2.4, 0.98, 3.2, 0.6, 38.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_lh")


def build_prehistoric_enclosure(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "daub", "wood_bark", "wood_oak", "thatch", "hearth_fire")}
    g["earth_moss"].append(build_cylinder(0, -0.25, 0.14, 0, 9.6, 9.2, sides=24, bevel=0.06))
    # Ring palisade log perimeter (opening on +Z for gateway)
    n_logs = 46
    rad = 8.6
    for i in range(n_logs):
        a = 2.0 * math.pi * i / n_logs
        # Leave gateway opening around +Z (a ~ pi/2)
        if abs(a - math.pi * 0.5) < 0.24:
            continue
        px, pz = math.cos(a) * rad, math.sin(a) * rad
        lh = 2.75 + 0.35 * math.sin(i * 2.3)
        g["wood_bark"].append(build_log((px, -0.1, pz), (px, lh, pz), 0.22, 0.18, sides=7, pointed=True, wobble=0.03, seed=i))
        if i % 4 == 0:
            # Stone footing & lashed horizontal cross-rail
            g["stone_rough"].append(build_box(px, 0.24, pz, 0.36, 0.28, 0.36, bevel=0.08))
            a2 = 2.0 * math.pi * ((i + 4) % n_logs) / n_logs
            if not (abs(a2 - math.pi * 0.5) < 0.24):
                p2 = (math.cos(a2) * (rad - 0.18), 1.75, math.sin(a2) * (rad - 0.18))
                g["wood_bark"].append(build_log((math.cos(a) * (rad - 0.18), 1.75, math.sin(a) * (rad - 0.18)), p2, 0.09, 0.09, sides=6))

    # Twin-post gateway entrance with carved lintel
    for sx in (-2.0, 2.0):
        g["wood_bark"].append(build_log((sx, -0.1, 8.4), (sx, 4.4, 8.4), 0.28, 0.23, sides=9))
        g["stone_rough"].append(build_box(sx, 0.32, 8.4, 0.52, 0.36, 0.52, bevel=0.08))
    g["wood_oak"].append(build_beam((-2.6, 4.2, 8.4), (2.6, 4.2, 8.4), 0.22, 0.22, bevel=0.03))

    # Interior roundhouse + attached lean-to livestock shelter + courtyard firepit
    _add_roundhouse(g, -2.0, -1.8, radius=3.8, wall_h=2.3, roof_h=4.2, door_yaw=0.55, seed=41)
    # Lean-to thatch shelter on east side
    for px in (3.2, 6.0):
        for pz in (-3.2, 0.8):
            h_p = 2.8 if px > 4.5 else 2.1
            g["wood_bark"].append(build_log((px, 0.1, pz), (px, h_p, pz), 0.12, 0.10, sides=7))
    g["thatch"].append(build_chamfer_box((4.6, 2.65, -1.2), (0.95, 0.31, 0), (-0.31, 0.95, 0), (0, 0, 1),
                                         (2.1, 0.18, 2.6), bevel_offset=0.06))
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], 2.4, 0.12, 3.4, radius=0.95, seed=42)

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.0, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.95, 0.0, 1.0, 28.0),
        "daub": (g["daub"], 2.6, 0.96, 0.5, 0.5, 34.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.1, 0.9, 32.0),
        "wood_oak": (g["wood_oak"], 2.0, 0.95, 0.5, 0.9, 28.0),
        "thatch": (g["thatch"], 2.4, 0.98, 2.2, 0.6, 38.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_enc")


def build_prehistoric_palisade_gate(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "wood_bark", "wood_oak", "thatch", "hearth_fire")}
    # Battered stone & earth rampart plinths flanking central roadway
    g["earth_moss"].append(build_box(0, -0.05, 0, 10.4, 0.20, 6.8, bevel=0.10))
    for sx in (-1, 1):
        g["stone_rough"].append(build_box(sx * 6.4, 0.95, 0, 3.6, 1.15, 3.2, bevel=0.12))
        # Twin 2-story timber watchtowers (12.8 m tall!)
        tx = sx * 5.2
        for px in (-1.9, 1.9):
            for pz in (-1.9, 1.9):
                g["wood_bark"].append(build_log((tx + px, 1.2, pz), (tx + px, 10.4, pz), 0.26, 0.20, sides=8))
        # X-bracing on tower frames
        for y_lev in (2.2, 5.2):
            for sz in (-1.9, 1.9):
                g["wood_bark"].append(build_log((tx - 1.9, y_lev, sz), (tx + 1.9, y_lev + 2.8, sz), 0.11, 0.10, sides=6))
                g["wood_bark"].append(build_log((tx + 1.9, y_lev, sz), (tx - 1.9, y_lev + 2.8, sz), 0.11, 0.10, sides=6))
        # Cantilevered fighting platform & log parapet at y=7.6
        g["wood_oak"].append(build_box(tx, 7.65, 0, 2.55, 0.22, 2.55, bevel=0.03))
        for k in range(-4, 5):
            for sz in (-2.4, 2.4):
                g["wood_bark"].append(build_log((tx + k * 0.56, 7.7, sz), (tx + k * 0.56, 9.1, sz), 0.14, 0.12, sides=6, pointed=True))
            for px in (-2.4, 2.4):
                g["wood_bark"].append(build_log((tx + px, 7.7, k * 0.56), (tx + px, 9.1, k * 0.56), 0.14, 0.12, sides=6, pointed=True))
        # Watchtower pitched thatch canopy roof
        build_pitched_roof(g["thatch"], g["wood_bark"], tx, 10.2, 0, 2.6, 2.6, 2.8,
                           overhang=0.65, ridge_along_z=True, hip_inset=0.8, thick=0.22)
        # Flanking sharpened palisade curtain wings + rampart stone boulders
        for wi in range(8):
            wx = sx * (7.4 + wi * 0.44)
            g["wood_bark"].append(build_log((wx, 1.4, 0.4), (wx, 5.2 + 0.25 * (wi % 2), 0.4), 0.21, 0.17, sides=10, pointed=True, seed=wi))
            g["wood_bark"].append(build_log((wx, 1.4, -0.4), (wx, 4.9 + 0.25 * ((wi + 1) % 2), -0.4), 0.20, 0.16, sides=10, pointed=True, seed=wi + 20))
            g["stone_rough"].append(build_box(wx, 0.48, 2.8, 0.48, 0.42, 0.46, bevel=0.08))
            g["stone_rough"].append(build_box(wx, 0.48, -2.8, 0.48, 0.42, 0.46, bevel=0.08))
        # Horizontal curtain cross-rails
        for ry in (2.6, 4.1):
            g["wood_bark"].append(build_log((sx * 7.2, ry, 0.68), (sx * 10.6, ry, 0.68), 0.10, 0.10, sides=8))
            g["wood_bark"].append(build_log((sx * 7.2, ry, -0.68), (sx * 10.6, ry, -0.68), 0.10, 0.10, sides=8))

    # Central elevated defender bridge & massive timber gate portal
    g["wood_oak"].append(build_box(0, 5.4, 0, 3.4, 0.22, 2.1, bevel=0.03))
    for k in range(-5, 6):
        g["wood_bark"].append(build_log((k * 0.56, 5.4, 1.95), (k * 0.56, 6.85, 1.95), 0.14, 0.12, sides=6, pointed=True))
    g["wood_oak"].append(build_beam((-3.4, 5.1, 1.8), (3.4, 5.1, 1.8), 0.24, 0.24, bevel=0.03))
    # Heavy cross-braced double log gate doors (slightly ajar)
    for sx in (-1, 1):
        g["wood_oak"].append(build_chamfer_box((sx * 1.45, 2.45, 0.55), (0.94, 0, sx * 0.34), (0, 1, 0), (-sx * 0.34, 0, 0.94),
                                               (1.25, 2.35, 0.18), bevel_offset=0.03))
    # Flanking gate totems & glowing braziers
    build_totem_pole(g["wood_bark"], -3.4, 0.15, 3.8, height=5.0, radius=0.24, seed=51)
    build_totem_pole(g["wood_bark"], 3.4, 0.15, 3.8, height=5.0, radius=0.24, seed=52)
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], -3.2, 0.15, 5.2, radius=0.75, seed=53)
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], 3.2, 0.15, 5.2, radius=0.75, seed=54)

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.0, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.95, 0.0, 1.0, 28.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.1, 0.9, 32.0),
        "wood_oak": (g["wood_oak"], 2.0, 0.95, 0.5, 0.9, 28.0),
        "thatch": (g["thatch"], 2.4, 0.98, 10.0, 0.6, 38.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_gate")


def build_prehistoric_stilt_house(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "daub", "wood_bark", "wood_oak", "thatch", "hearth_fire")}
    g["earth_moss"].append(build_box(0, -0.08, 0, 9.2, 0.18, 7.4, bevel=0.10))
    # Elevated timber pilings with cross-bracing & stone footings (deck at y=3.1)
    deck_y = 3.1
    xs = (-6.8, -3.4, 0.0, 3.4, 6.8)
    zs = (-4.2, -1.4, 1.4, 4.2)
    for ix, px in enumerate(xs):
        for iz, pz in enumerate(zs):
            g["wood_bark"].append(build_log((px, -0.2, pz), (px, deck_y + 0.1, pz), 0.22, 0.18, sides=8))
            g["stone_rough"].append(build_cylinder(px, -0.2, 0.45, pz, 0.55, 0.36, sides=8, bevel=0.05))
            if ix < len(xs) - 1 and (iz == 0 or iz == len(zs) - 1):
                g["wood_bark"].append(build_log((px, 0.5, pz), (xs[ix + 1], deck_y - 0.2, pz), 0.10, 0.09, sides=6))
                g["wood_bark"].append(build_log((xs[ix + 1], 0.5, pz), (px, deck_y - 0.2, pz), 0.10, 0.09, sides=6))

    # Split-log timber platform deck planks & lashed perimeter railings
    g["wood_oak"].append(build_box(0, deck_y + 0.16, 0, 7.6, 0.20, 4.9, bevel=0.04))
    for pz in np.linspace(-4.6, 4.6, 18):
        g["wood_bark"].append(build_log((-7.6, deck_y + 0.34, pz), (7.6, deck_y + 0.34, pz), 0.12, 0.11, sides=8))
    for rx in range(-7, 8, 2):
        for sz in (-4.7, 4.7):
            if sz > 0 and abs(rx) < 2:
                continue
            g["wood_bark"].append(build_log((rx, deck_y + 0.2, sz), (rx, deck_y + 1.35, sz), 0.09, 0.08, sides=8))
    for sz in (-4.7, 4.7):
        g["wood_bark"].append(build_log((-7.4, deck_y + 0.78, sz), (-1.8 if sz > 0 else 7.4, deck_y + 0.78, sz), 0.07, 0.07, sides=7))
    g["wood_bark"].append(build_log((-7.4, deck_y + 1.25, -4.7), (7.4, deck_y + 1.25, -4.7), 0.08, 0.08, sides=8))
    g["wood_bark"].append(build_log((-7.4, deck_y + 1.25, 4.7), (-1.8, deck_y + 1.25, 4.7), 0.08, 0.08, sides=8))
    g["wood_bark"].append(build_log((1.8, deck_y + 1.25, 4.7), (7.4, deck_y + 1.25, 4.7), 0.08, 0.08, sides=8))

    # Sloped notched-log access ramp (+Z) with individual log steps & handrails
    g["wood_oak"].append(build_beam((0, 0.15, 7.6), (0, deck_y + 0.15, 4.6), 1.15, 0.14, bevel=0.02))
    for st in range(10):
        t = (st + 0.5) / 10.0
        g["wood_bark"].append(build_log((-1.05, 0.25 + t * deck_y, 7.6 - t * 3.0),
                                        (1.05, 0.25 + t * deck_y, 7.6 - t * 3.0), 0.09, 0.09, sides=8))
    for sx in (-1.1, 1.1):
        g["wood_bark"].append(build_log((sx, 0.1, 7.6), (sx, 1.35, 7.6), 0.09, 0.08, sides=8))
        g["wood_bark"].append(build_log((sx, 1.25, 7.6), (sx, deck_y + 1.25, 4.7), 0.08, 0.08, sides=8))
    for jx, jz, sc in ((-5.4, 3.4, 0.95), (-4.6, 3.8, 0.78), (2.2, 3.5, 0.88)):
        build_clay_jar(g["daub"], jx, deck_y + 0.36, jz, scale=sc)

    # Main elevated stilt pavilion + secondary side hut
    g["daub"].append(build_box(-2.1, deck_y + 1.55, -0.4, 3.8, 1.30, 3.1, bevel=0.04))
    build_pitched_roof(g["thatch"], g["wood_bark"], -2.1, deck_y + 2.75, -0.4, 3.4, 4.2, 3.85,
                       overhang=0.75, ridge_along_z=False, hip_inset=0.6, thick=0.24)
    g["wood_oak"].append(build_box(-2.1, deck_y + 1.4, 2.75, 0.85, 1.05, 0.10, bevel=0.02))
    g["hearth_fire"].append(build_box(-2.1, deck_y + 1.25, 2.84, 0.36, 0.55, 0.04, bevel=0.01))

    g["daub"].append(build_box(4.2, deck_y + 1.35, -0.8, 2.2, 1.10, 2.4, bevel=0.04))
    build_pitched_roof(g["thatch"], g["wood_bark"], 4.2, deck_y + 2.35, -0.8, 2.5, 2.6, 2.95,
                       overhang=0.60, ridge_along_z=True, hip_inset=0.5, thick=0.22)
    build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"], 4.2, deck_y + 0.34, 2.8, radius=0.78, seed=61)

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.0, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.95, 0.0, 1.0, 28.0),
        "daub": (g["daub"], 2.6, 0.96, deck_y, 0.5, 34.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.0, 0.9, 32.0),
        "wood_oak": (g["wood_oak"], 2.0, 0.95, deck_y, 0.9, 28.0),
        "thatch": (g["thatch"], 2.4, 0.98, deck_y + 2.5, 0.6, 38.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_stilt")


def build_prehistoric_stone_circle(mats):
    g = {k: [] for k in ("earth_moss", "stone_rough", "wood_bark", "hearth_fire")}
    # Stepped ritual henge earth & mossy stone plinth
    g["earth_moss"].append(build_cylinder(0, -0.25, 0.28, 0, 12.2, 11.4, sides=32, bevel=0.10))
    g["stone_rough"].append(build_cylinder(0, 0.24, 0.56, 0, 9.2, 8.6, sides=28, bevel=0.08))

    # Outer ring of 12 weathered sarsen monoliths + bridging lintels (trilithons)
    n_outer = 12
    r_out = 9.8
    for i in range(n_outer):
        a = 2.0 * math.pi * i / n_outer
        px, pz = math.cos(a) * r_out, math.sin(a) * r_out
        h_st = 4.2 + 0.55 * math.sin(i * 1.7)
        build_sarsen_monolith(g["stone_rough"], px, 0.15, pz, 1.55, h_st, 0.95, yaw=-a + math.pi * 0.5,
                              seed=100 + i, spiral_carving=(i % 2 == 0))
        # Bridging stone lintel on alternating pairs
        if i % 2 == 0:
            a2 = 2.0 * math.pi * ((i + 1) % n_outer) / n_outer
            am = 0.5 * (a + a2)
            mx, mz = math.cos(am) * r_out, math.sin(am) * r_out
            p1 = (px, h_st + 0.45, pz)
            p2 = (math.cos(a2) * r_out, 4.2 + 0.55 * math.sin((i + 1) * 1.7) + 0.45, math.sin(a2) * r_out)
            g["stone_rough"].append(build_beam(p1, p2, 0.58, 0.46, bevel=0.10))

    # Inner monumental horseshoe of 5 tall trilithon arches (up to 6.9 m)
    r_in = 5.4
    for k in range(5):
        a = -math.pi * 0.72 + k * (math.pi * 1.44 / 4.0)
        h_tr = 5.6 + (1.0 if k == 2 else 0.4 if k in (1, 3) else 0.0)
        for off in (-0.20, 0.20):
            aa = a + off
            build_sarsen_monolith(g["stone_rough"], math.cos(aa) * r_in, 0.45, math.sin(aa) * r_in,
                                  1.35, h_tr, 0.95, yaw=-aa + math.pi * 0.5, seed=200 + k * 2 + (1 if off > 0 else 0),
                                  spiral_carving=True)
        p1 = (math.cos(a - 0.22) * r_in, 0.45 + h_tr + 0.38, math.sin(a - 0.22) * r_in)
        p2 = (math.cos(a + 0.22) * r_in, 0.45 + h_tr + 0.38, math.sin(a + 0.22) * r_in)
        g["stone_rough"].append(build_beam(p1, p2, 0.62, 0.48, bevel=0.10))

    # Central stepped carved altar + 4 ceremonial stone fire bowls
    g["stone_rough"].append(build_box(0, 0.72, 0, 2.2, 0.24, 1.4, bevel=0.06))
    g["stone_rough"].append(build_box(0, 1.24, 0, 1.75, 0.34, 0.95, bevel=0.07))
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        build_hearth_fire(g["stone_rough"], g["wood_bark"], g["hearth_fire"],
                          math.cos(a) * 3.1, 0.54, math.sin(a) * 3.1, radius=0.68, seed=250 + k)

    emit_groups({
        "earth_moss": (g["earth_moss"], 4.2, 0.92, 0.0, 0.4, 30.0),
        "stone_rough": (g["stone_rough"], 2.4, 0.96, 0.2, 1.15, 26.0),
        "wood_bark": (g["wood_bark"], 2.0, 0.95, 0.5, 0.8, 32.0),
        "hearth_fire": (g["hearth_fire"], 1.5, 1.0, None, 0.0, 36.0),
    }, mats, "pre_sc")


# =============================================================================
# 5. MEDIEVAL SETTLEMENT PACK (6 HERO GLB BUILDINGS)
# =============================================================================
def build_medieval_townhouses(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "plaster", "plaster_warm",
                         "wood_oak", "roof_tile", "roof_slate", "glass_leaded", "iron_dark")}
    # Cobblestone ground plinth
    g["stone_ashlar"].append(build_box(0, -0.05, 0, 11.4, 0.20, 9.6, bevel=0.05))

    # Row of 3 distinct stepped jettied Tudor townhouses
    specs = [
        # (cx, hx, hz, h_gnd, h_f1, h_f2, roof_h, roof_mat, plaster_mat)
        (-7.2, 3.6, 7.6, 3.8, 3.5, 3.3, 5.4, "roof_tile", "plaster"),
        (0.1,  3.8, 8.2, 4.1, 3.8, 3.6, 6.2, "roof_slate", "plaster_warm"),
        (7.4,  3.5, 7.4, 3.6, 3.5, 3.2, 5.2, "roof_tile", "plaster"),
    ]
    for idx, (cx, hx, hz, h0, h1, h2, rh, r_key, p_key) in enumerate(specs):
        # Ground floor stone masonry with arched oak door & shopfront canopy
        g["stone_ashlar"].append(build_box(cx, h0 * 0.5, 0, hx, h0 * 0.5, hz, bevel=0.03))
        build_quoins(g["stone_quoin"], cx, 0.1, h0, 0, hx, hz, step=0.75)
        # Front oak doorway + flanking shop window
        g["wood_oak"].append(build_box(cx - hx * 0.35, 1.35, hz + 0.04, 0.72, 1.35, 0.12, bevel=0.02))
        g["stone_quoin"].append(build_beam((cx - hx * 0.35 - 0.85, 2.75, hz + 0.12),
                                           (cx - hx * 0.35 + 0.85, 2.75, hz + 0.12), 0.12, 0.14, bevel=0.02))
        build_medieval_window(g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                              cx + hx * 0.32, 2.05, hz, 1.65, 1.55, "+z", shutters=True)
        # Jettied timber corbel brackets supporting 1st floor overhang
        for bx in np.linspace(cx - hx + 0.5, cx + hx - 0.5, 5):
            g["wood_oak"].append(build_beam((bx, h0 - 0.65, hz), (bx, h0 + 0.05, hz + 0.55), 0.12, 0.14, bevel=0.015))
            g["wood_oak"].append(build_beam((bx, h0 - 0.65, -hz), (bx, h0 + 0.05, -hz - 0.55), 0.12, 0.14, bevel=0.015))

        # 1st & 2nd jettied half-timbered stories
        build_half_timber_story(g[p_key], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                                cx, h0, 0, hx + 0.05, h1, hz + 0.45, bays_x=3, bays_z=3,
                                windows_on=("+z", "-z"), shutters=True)
        build_half_timber_story(g[p_key], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                                cx, h0 + h1, 0, hx + 0.08, h2, hz + 0.78, bays_x=3, bays_z=3,
                                windows_on=("+z", "-z"), shutters=True)

        # Steep pitched roof + gabled dormer + stone chimney
        y_roof = h0 + h1 + h2
        build_pitched_roof(g[r_key], g["wood_oak"], cx, y_roof, 0, hx + 0.15, hz + 0.85, rh,
                           overhang=0.55, ridge_along_z=(idx != 1), thick=0.22)
        if idx == 1:
            build_dormer(g[r_key], g[p_key], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                         cx, y_roof + 1.1, hz - 0.6, w=2.2, h=2.2, d=2.4, facing="+z")
        build_chimney(g["stone_ashlar"], g["stone_quoin"], cx + hx * 0.55, y_roof + 0.5, y_roof + rh + 1.6, -2.5)

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 2.8, 0.95, 0.0, 0.9, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.0, 22.0),
        "plaster": (g["plaster"], 3.0, 0.97, 3.6, 0.4, 28.0),
        "plaster_warm": (g["plaster_warm"], 3.0, 0.97, 3.8, 0.4, 28.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.5, 1.0, 24.0),
        "roof_tile": (g["roof_tile"], 2.4, 0.96, 10.0, 0.7, 28.0),
        "roof_slate": (g["roof_slate"], 2.4, 0.96, 10.0, 0.8, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_th")


def build_medieval_merchant_house(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "plaster", "plaster_warm",
                         "wood_oak", "roof_slate", "glass_leaded", "iron_dark")}
    g["stone_ashlar"].append(build_box(0, -0.05, 0, 10.4, 0.20, 9.2, bevel=0.05))
    # Tall rusticated stone ground & mezzanine floors (y=0..6.4)
    hx, hz = 8.4, 7.6
    g["stone_ashlar"].append(build_box(0, 3.2, 0, hx, 3.2, hz, bevel=0.04))
    build_quoins(g["stone_quoin"], 0, 0.1, 6.4, 0, hx, hz, step=0.80)
    # Twin gothic-arched carriage/shop portals on +Z
    for sx in (-3.6, 3.6):
        g["wood_oak"].append(build_box(sx, 1.9, hz + 0.04, 1.55, 1.9, 0.14, bevel=0.02))
        g["stone_quoin"].append(build_beam((sx - 1.75, 3.7, hz + 0.15), (sx, 4.75, hz + 0.15), 0.18, 0.18, bevel=0.025))
        g["stone_quoin"].append(build_beam((sx + 1.75, 3.7, hz + 0.15), (sx, 4.75, hz + 0.15), 0.18, 0.18, bevel=0.025))
        g["iron_dark"].append(build_beam((sx - 1.3, 1.2, hz + 0.18), (sx + 1.3, 1.2, hz + 0.18), 0.05, 0.04, bevel=0.008))
        g["iron_dark"].append(build_beam((sx - 1.3, 2.5, hz + 0.18), (sx + 1.3, 2.5, hz + 0.18), 0.05, 0.04, bevel=0.008))
    # Mezzanine windows
    for sx in (-5.2, 0.0, 5.2):
        build_medieval_window(g["wood_oak"], g["glass_leaded"], g["stone_quoin"], sx, 5.0, hz, 1.4, 1.5, "+z", pointed=True)

    # 3 jettied half-timbered upper stories (y=6.4..19.2)
    y_cur = 6.4
    for lv, h_lv in enumerate((4.3, 4.3, 4.1)):
        over = 0.45 * (lv + 1)
        build_half_timber_story(g["plaster_warm" if lv % 2 == 0 else "plaster"],
                                g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                                0, y_cur, 0, hx + over * 0.5, h_lv, hz + over,
                                bays_x=5, bays_z=4, windows_on=("+z", "-z", "+x", "-x"), shutters=True)
        y_cur += h_lv

    # Projecting central oriel bay window on 1st-2nd floor (+Z)
    g["wood_oak"].append(build_box(0, 10.8, hz + 1.45, 2.1, 3.8, 0.95, bevel=0.03))
    build_medieval_window(g["wood_oak"], g["glass_leaded"], g["stone_quoin"], 0, 10.8, hz + 2.4, 2.6, 2.8, "+z", pointed=True)
    build_pitched_roof(g["roof_slate"], g["wood_oak"], 0, 14.5, hz + 1.45, 2.2, 1.05, 1.6, overhang=0.25, ridge_along_z=True)

    # Tall steep slate roof (y=19.1..30.5) + projecting attic hoist beam & pulley + twin dormers
    build_pitched_roof(g["roof_slate"], g["wood_oak"], 0, y_cur, 0, hx + 0.75, hz + 1.4, 10.8,
                       overhang=0.65, ridge_along_z=True, thick=0.24)
    # Gable plaster infill & attic loading hatch + hoist beam
    g["plaster"].append(build_box(0, y_cur + 3.2, hz + 1.15, 4.6, 3.2, 0.25, bevel=0.02))
    g["wood_oak"].append(build_beam((0, y_cur + 8.6, hz + 0.8), (0, y_cur + 8.6, hz + 3.6), 0.16, 0.16, bevel=0.02))
    g["iron_dark"].append(build_cylinder(0, y_cur + 8.1, y_cur + 8.45, hz + 3.1, 0.28, 0.28, sides=12))
    for sz in (-3.2, 3.2):
        build_dormer(g["roof_slate"], g["plaster"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                     hx - 0.6, y_cur + 2.2, sz, w=2.2, h=2.4, d=2.6, facing="+x")
        build_dormer(g["roof_slate"], g["plaster"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                     -hx + 0.6, y_cur + 2.2, sz, w=2.2, h=2.4, d=2.6, facing="-x")
    build_chimney(g["stone_ashlar"], g["stone_quoin"], 5.2, y_cur + 3.0, y_cur + 12.2, -3.5, hw=0.8, hd=0.8)

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 2.8, 0.95, 0.0, 0.9, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.0, 22.0),
        "plaster": (g["plaster"], 3.0, 0.97, 6.4, 0.4, 28.0),
        "plaster_warm": (g["plaster_warm"], 3.0, 0.97, 6.4, 0.4, 28.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.5, 1.0, 24.0),
        "roof_slate": (g["roof_slate"], 2.4, 0.96, 18.0, 0.8, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_merch")


def build_medieval_guildhall(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "plaster", "wood_oak", "roof_slate", "glass_leaded", "iron_dark")}
    hx, hz = 12.2, 7.6
    # Wide stone podium + grand front entrance steps
    g["stone_ashlar"].append(build_box(0, 0.55, 0, hx + 0.9, 0.80, hz + 0.9, bevel=0.05))
    for st in range(4):
        g["stone_quoin"].append(build_box(0, 0.15 + st * 0.28, hz + 1.0 + (3 - st) * 0.42, 4.2, 0.16, 0.45, bevel=0.02))

    # Ground-floor Gothic stone arcade & hall (y=1.35..7.6)
    g["stone_ashlar"].append(build_box(0, 4.45, -0.4, hx - 0.6, 3.1, hz - 0.8, bevel=0.04))
    for ix in range(-5, 6):
        px = ix * 2.25
        g["stone_quoin"].append(build_box(px, 4.35, hz + 0.15, 0.42, 3.05, 0.48, bevel=0.03))
        if ix < 5:
            # Pointed gothic arcade arch between piers
            p_m = (px + 1.125, 7.35, hz + 0.15)
            g["stone_quoin"].append(build_beam((px + 0.2, 6.2, hz + 0.15), p_m, 0.22, 0.42, bevel=0.025))
            g["stone_quoin"].append(build_beam((px + 2.05, 6.2, hz + 0.15), p_m, 0.22, 0.42, bevel=0.025))
    # Corner stepped buttresses
    for sx in (-1, 1):
        for sz in (-1, 1):
            build_buttress(g["stone_ashlar"], g["stone_quoin"], sx * (hx - 0.2), 1.3, sz * (hz - 0.6),
                           13.5, w=1.0, depth=1.3, normal_axis="+x" if sx > 0 else "-x")

    # Grand upper banquet hall (y=7.6..15.2) with tall Gothic pointed-arch mullioned windows
    g["stone_ashlar"].append(build_box(0, 11.4, 0, hx, 3.8, hz, bevel=0.04))
    build_quoins(g["stone_quoin"], 0, 7.6, 15.2, 0, hx, hz, step=0.85)
    for ix in range(-4, 5, 2):
        px = ix * 2.4
        build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"],
                              px, 11.4, hz, 2.2, 4.2, "+z", pointed=True)
        build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"],
                              px, 11.4, -hz, 2.2, 4.2, "-z", pointed=True)
    # Decorative oak cornice & half-timbered upper frieze
    build_half_timber_story(g["plaster"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                            0, 15.2, 0, hx + 0.35, 3.2, hz + 0.35, bays_x=7, bays_z=4,
                            windows_on=("+z", "-z"), shutters=False)

    # Steep slate roof (y=18.4..25.8) + twin dormers + central octagonal lantern belfry spire (to 32 m)
    build_pitched_roof(g["roof_slate"], g["wood_oak"], 0, 18.4, 0, hz + 0.4, hx + 0.4, 7.2,
                       overhang=0.65, ridge_along_z=False, hip_inset=2.0, thick=0.25)
    for sx in (-6.2, 0.0, 6.2):
        if abs(sx) > 1.0:
            build_dormer(g["roof_slate"], g["plaster"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                         sx, 19.8, hz - 1.2, w=2.4, h=2.5, d=2.8, facing="+z")
            build_dormer(g["roof_slate"], g["plaster"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                         sx, 19.8, -hz + 1.2, w=2.4, h=2.5, d=2.8, facing="-z")
        g["wood_oak"].append(build_box(sx, 3.6, hz - 0.72, 1.15, 2.25, 0.14, bevel=0.02))
        g["iron_dark"].append(build_beam((sx - 0.9, 2.4, hz - 0.56), (sx + 0.9, 2.4, hz - 0.56), 0.05, 0.04, bevel=0.008))
        g["iron_dark"].append(build_beam((sx - 0.9, 4.2, hz - 0.56), (sx + 0.9, 4.2, hz - 0.56), 0.05, 0.04, bevel=0.008))
    # Octagonal timber-and-slate belfry cupola
    g["wood_oak"].append(build_cylinder(0, 23.5, 27.6, 0, 2.1, 1.95, sides=8, bevel=0.04))
    g["glass_leaded"].append(build_cylinder(0, 24.4, 26.8, 0, 1.98, 1.92, sides=8))
    g["roof_slate"].append(build_cylinder(0, 27.5, 32.2, 0, 2.35, 0.08, sides=8))
    g["iron_dark"].append(build_beam((0, 31.8, 0), (0, 33.4, 0), 0.06, 0.06, bevel=0.01))
    build_chimney(g["stone_ashlar"], g["stone_quoin"], -9.5, 19.5, 27.5, -4.5, hw=0.85, hd=0.85)
    build_chimney(g["stone_ashlar"], g["stone_quoin"], 9.5, 19.5, 27.5, -4.5, hw=0.85, hd=0.85)

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 3.0, 0.95, 0.0, 0.9, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.0, 22.0),
        "plaster": (g["plaster"], 3.0, 0.97, 15.0, 0.4, 28.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.5, 1.0, 24.0),
        "roof_slate": (g["roof_slate"], 2.4, 0.96, 18.0, 0.8, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_guild")


def build_medieval_market_hall(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "plaster_warm", "wood_oak",
                         "roof_tile", "glass_leaded", "cloth_awning", "iron_dark")}
    # Cobblestone market square plinth
    g["stone_ashlar"].append(build_box(0, -0.05, 0, 9.8, 0.20, 13.2, bevel=0.06))
    # Open oak timber arcade on ground floor (y=0.15..5.0)
    hx, hz = 6.2, 10.6
    for sx in (-hx, hx):
        for iz in range(-4, 5):
            pz = iz * 2.55
            g["stone_quoin"].append(build_box(sx, 0.55, pz, 0.42, 0.42, 0.42, bevel=0.03))
            g["wood_oak"].append(build_beam((sx, 0.95, pz), (sx, 5.1, pz), 0.22, 0.22, bevel=0.025))
            # Curved/angled oak knee braces
            if iz < 4:
                g["wood_oak"].append(build_beam((sx, 3.6, pz), (sx, 4.95, pz + 1.05), 0.12, 0.14, bevel=0.015))
                g["wood_oak"].append(build_beam((sx, 3.6, pz + 2.55), (sx, 4.95, pz + 1.50), 0.12, 0.14, bevel=0.015))
            g["wood_oak"].append(build_beam((sx, 3.6, pz), (sx * 0.72, 4.95, pz), 0.14, 0.12, bevel=0.015))
        g["wood_oak"].append(build_beam((sx, 5.0, -hz), (sx, 5.0, hz), 0.24, 0.24, bevel=0.025))
    # Transverse tie-beams across open market hall
    for iz in range(-4, 5, 2):
        g["wood_oak"].append(build_beam((-hx, 4.95, iz * 2.55), (hx, 4.95, iz * 2.55), 0.20, 0.22, bevel=0.02))

    # Jettied upper half-timbered guild chamber (y=5.1..9.6)
    build_half_timber_story(g["plaster_warm"], g["wood_oak"], g["glass_leaded"], g["stone_quoin"],
                            0, 5.1, 0, hx + 0.55, 4.4, hz + 0.55, bays_x=4, bays_z=7,
                            windows_on=("+x", "-x", "+z", "-z"), shutters=True)
    # Steep terracotta pantile roof (y=9.5..17.6) + clock/bell cupola
    build_pitched_roof(g["roof_tile"], g["wood_oak"], 0, 9.5, 0, hx + 0.65, hz + 0.65, 7.2,
                       overhang=0.70, ridge_along_z=True, thick=0.24)
    g["wood_oak"].append(build_cylinder(0, 15.8, 18.2, 0, 1.35, 1.25, sides=8, bevel=0.03))
    g["roof_tile"].append(build_cylinder(0, 18.1, 20.0, 0, 1.65, 0.10, sides=8))
    # Outdoor striped-awning market stalls along both flanks & inside arcade
    for sz in (-6.0, 0.0, 6.0):
        build_market_stall(g["wood_oak"], g["cloth_awning"], hx + 2.1, 0.14, sz, w=3.4, d=1.9, h=2.6, yaw=math.pi * 0.5)
        build_market_stall(g["wood_oak"], g["cloth_awning"], -hx - 2.1, 0.14, sz, w=3.4, d=1.9, h=2.6, yaw=-math.pi * 0.5)
    for sz in (-4.5, 4.5):
        build_market_stall(g["wood_oak"], g["cloth_awning"], 0, 0.14, sz, w=3.8, d=2.0, h=2.5, yaw=0.0)

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 2.8, 0.95, 0.0, 0.9, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.0, 22.0),
        "plaster_warm": (g["plaster_warm"], 3.0, 0.97, 5.0, 0.4, 28.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.2, 1.0, 24.0),
        "roof_tile": (g["roof_tile"], 2.4, 0.96, 9.5, 0.7, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "cloth_awning": (g["cloth_awning"], 1.8, 0.98, 2.0, 0.3, 30.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_mkt")


def build_medieval_keep(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "wood_oak", "roof_slate", "glass_leaded", "iron_dark")}
    # Battered rock-faced ashlar plinth
    g["stone_ashlar"].append(build_box(0, 1.4, 0, 10.4, 1.65, 10.4, bevel=0.14))
    # Main Norman/Gothic stone keep body (y=2.8..27.5)
    hx, hz = 8.4, 8.4
    g["stone_ashlar"].append(build_box(0, 15.2, 0, hx, 12.4, hz, bevel=0.06))
    build_quoins(g["stone_quoin"], 0, 2.8, 27.4, 0, hx, hz, step=1.1)

    # 4 massive projecting corner turrets rising to y=33.5 with crenellated merlons
    for sx in (-1, 1):
        for sz in (-1, 1):
            tx, tz = sx * (hx - 0.6), sz * (hz - 0.6)
            g["stone_ashlar"].append(build_box(tx, 16.5, tz, 2.6, 16.5, 2.6, bevel=0.06))
            build_quoins(g["stone_quoin"], tx, 2.8, 32.5, tz, 2.6, 2.6, step=1.1)
            # Machicolation corbel ring
            g["stone_quoin"].append(build_box(tx, 32.4, tz, 2.88, 0.45, 2.88, bevel=0.04))
            # Battlement merlons around turret top
            for mx in (-2.2, 0.0, 2.2):
                for mz in (-2.5, 2.5):
                    g["stone_quoin"].append(build_box(tx + mx, 33.6, tz + mz, 0.62, 0.78, 0.38, bevel=0.03))
            for mz in (-2.2, 0.0, 2.2):
                for mx in (-2.5, 2.5):
                    g["stone_quoin"].append(build_box(tx + mx, 33.6, tz + mz, 0.38, 0.78, 0.62, bevel=0.03))
            # Pointed slate turret cap on rear corner turrets
            if sz < 0:
                g["roof_slate"].append(build_cylinder(tx, 33.0, 38.6, tz, 2.55, 0.12, sides=4, phase=math.pi * 0.25))

    # Curtain parapet merlons & central stepped buttresses on all 4 faces
    for side in (-1, 1):
        build_buttress(g["stone_ashlar"], g["stone_quoin"], side * hx, 2.6, 0, 23.0, w=1.6, depth=1.35,
                       normal_axis="+x" if side > 0 else "-x")
        build_buttress(g["stone_ashlar"], g["stone_quoin"], 0, 2.6, side * hz, 23.0, w=1.6, depth=1.35,
                       normal_axis="+z" if side > 0 else "-z")
        for m in (-4.0, -1.6, 1.6, 4.0):
            g["stone_quoin"].append(build_box(m, 28.4, side * (hz - 0.35), 0.75, 0.90, 0.42, bevel=0.03))
            g["stone_quoin"].append(build_box(side * (hx - 0.35), 28.4, m, 0.42, 0.90, 0.75, bevel=0.03))

    # Fortified forebuilding / gatehouse barbican (+Z) with pointed gothic portal & portcullis
    g["stone_ashlar"].append(build_box(0, 6.2, hz + 1.8, 3.8, 6.2, 2.0, bevel=0.05))
    build_quoins(g["stone_quoin"], 0, 0.2, 12.2, hz + 1.8, 3.8, 2.0, step=0.95)
    g["wood_oak"].append(build_box(0, 3.1, hz + 3.72, 1.85, 3.1, 0.18, bevel=0.03))
    g["stone_quoin"].append(build_beam((-2.1, 5.8, hz + 3.85), (0, 7.4, hz + 3.85), 0.26, 0.24, bevel=0.03))
    g["stone_quoin"].append(build_beam((2.1, 5.8, hz + 3.85), (0, 7.4, hz + 3.85), 0.26, 0.24, bevel=0.03))
    # Iron portcullis grille
    for gx in np.linspace(-1.5, 1.5, 6):
        g["iron_dark"].append(build_beam((gx, 1.2, hz + 3.92), (gx, 6.2, hz + 3.92), 0.045, 0.045, bevel=0.008))
    for gy in (2.2, 3.6, 5.0):
        g["iron_dark"].append(build_beam((-1.65, gy, hz + 3.92), (1.65, gy, hz + 3.92), 0.045, 0.045, bevel=0.008))

    # Recessed lancet & mullioned windows with warm torch/lantern glow
    for wy in (10.5, 17.5, 23.2):
        for off in (-3.6, 3.6):
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], off, wy, hz, 1.35, 3.1, "+z", pointed=True)
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], off, wy, -hz, 1.35, 3.1, "-z", pointed=True)
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], hx, wy, off, 1.35, 3.1, "+x", pointed=True)
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], -hx, wy, off, 1.35, 3.1, "-x", pointed=True)

    # Pitched inner slate roof rising above battlements
    build_pitched_roof(g["roof_slate"], g["stone_quoin"], 0, 27.6, 0, hx - 1.2, hz - 1.2, 6.2,
                       overhang=0.25, ridge_along_z=True, hip_inset=1.5, thick=0.24)

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 3.2, 0.95, 0.0, 1.0, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.1, 22.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.2, 1.0, 24.0),
        "roof_slate": (g["roof_slate"], 2.4, 0.96, 27.0, 0.8, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_keep")


def build_medieval_church(mats):
    g = {k: [] for k in ("stone_ashlar", "stone_quoin", "wood_oak", "roof_slate", "glass_leaded", "iron_dark")}
    # Stepped stone church plinth
    g["stone_ashlar"].append(build_box(0, 0.25, 0, 9.2, 0.50, 15.8, bevel=0.06))
    # Cruciform Nave (z = -12.5..+7.5) & Side Aisles
    g["stone_ashlar"].append(build_box(0, 7.6, -2.5, 5.4, 7.2, 10.6, bevel=0.05))
    g["stone_ashlar"].append(build_box(0, 4.2, -2.5, 8.2, 3.8, 9.6, bevel=0.04))
    # Transept arms crossing at z=-3.0
    g["stone_ashlar"].append(build_box(0, 7.6, -3.0, 9.0, 7.2, 3.6, bevel=0.05))
    build_quoins(g["stone_quoin"], 0, 0.5, 14.6, -3.0, 9.0, 3.6, step=1.0)
    # Polygonal eastern apse choir (z=-13.8)
    g["stone_ashlar"].append(build_cylinder(0, 0.5, 13.8, -13.0, 4.4, 4.3, sides=8, bevel=0.05))
    g["roof_slate"].append(build_cylinder(0, 13.8, 19.6, -13.0, 4.7, 0.2, sides=8))

    # Steeply pitched dark-slate Nave, Aisle & Transept roofs
    build_pitched_roof(g["roof_slate"], g["stone_quoin"], 0, 14.7, -2.5, 5.5, 10.8, 7.6, overhang=0.45, ridge_along_z=True)
    build_pitched_roof(g["roof_slate"], g["stone_quoin"], 0, 14.7, -3.0, 3.7, 9.1, 6.8, overhang=0.45, ridge_along_z=False)
    for sx in (-1, 1):
        g["roof_slate"].append(build_chamfer_box((sx * 6.8, 8.6, -2.5), (0.92, -sx * 0.39, 0), (sx * 0.39, 0.92, 0), (0, 0, 1),
                                                 (1.8, 0.18, 9.8), bevel_offset=0.04))

    # Stepped gothic wall buttresses & glowing pointed lancet windows along nave aisles
    for iz in (-10.2, -7.2, 1.8, 4.8):
        for sx in (-1, 1):
            build_buttress(g["stone_ashlar"], g["stone_quoin"], sx * 8.2, 0.5, iz, 13.0, w=0.95, depth=1.35,
                           normal_axis="+x" if sx > 0 else "-x")
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"],
                                  sx * 8.2, 4.4, iz + 1.4, 1.5, 3.6, "+x" if sx > 0 else "-x", pointed=True)
            build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"],
                                  sx * 5.4, 11.6, iz + 1.4, 1.4, 3.2, "+x" if sx > 0 else "-x", pointed=True)
    # Transept rose windows
    for sx in (-1, 1):
        g["stone_quoin"].append(build_cylinder(sx * 9.05, 9.6, 12.8, -3.0, 0.18, 0.18, sides=8))
        build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"],
                              sx * 9.0, 9.8, -3.0, 3.2, 4.8, "+x" if sx > 0 else "-x", pointed=True)

    # Soaring West Belltower (z=+10.6, y=0.5..33.5) + Octagonal Gothic Spire (to 58 m!)
    tz = 10.6
    th = 4.6
    g["stone_ashlar"].append(build_box(0, 17.0, tz, th, 16.5, th, bevel=0.06))
    build_quoins(g["stone_quoin"], 0, 0.5, 33.4, tz, th, th, step=1.15)
    for sx in (-1, 1):
        for sz in (-1, 1):
            build_buttress(g["stone_ashlar"], g["stone_quoin"], sx * th, 0.5, tz + sz * (th - 0.6),
                           28.0, w=1.05, depth=1.35, normal_axis="+x" if sx > 0 else "-x")
    # Deeply recessed Gothic west portal with stepped archivolts & heavy oak doors
    g["wood_oak"].append(build_box(0, 3.2, tz + th + 0.04, 1.85, 3.0, 0.16, bevel=0.03))
    for st in range(3):
        off = st * 0.28
        g["stone_quoin"].append(build_beam((-2.1 - off, 5.8 + off * 0.3, tz + th + 0.2 + off * 0.5),
                                           (0, 7.6 + off * 0.8, tz + th + 0.2 + off * 0.5), 0.22, 0.22, bevel=0.025))
        g["stone_quoin"].append(build_beam((2.1 + off, 5.8 + off * 0.3, tz + th + 0.2 + off * 0.5),
                                           (0, 7.6 + off * 0.8, tz + th + 0.2 + off * 0.5), 0.22, 0.22, bevel=0.025))
    # West rose/lancet window + belfry louvered openings on all 4 tower faces
    build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], 0, 13.8, tz + th, 3.2, 5.2, "+z", pointed=True)
    for face in ("+z", "-z", "+x", "-x"):
        wx = (th if face == "+x" else -th if face == "-x" else 0.0)
        wz = tz + (th if face == "+z" else -th if face == "-z" else 0.0)
        build_medieval_window(g["stone_quoin"], g["glass_leaded"], g["stone_quoin"], wx, 26.8, wz, 2.4, 5.6, face, pointed=True)

    # Belfry cornice, 4 corner stone pinnacles & soaring octagonal stone/slate spire to 58.0 m
    g["stone_quoin"].append(build_box(0, 33.4, tz, th + 0.45, 0.55, th + 0.45, bevel=0.05))
    for sx in (-1, 1):
        for sz in (-1, 1):
            px, pz = sx * (th - 0.3), tz + sz * (th - 0.3)
            g["stone_quoin"].append(build_box(px, 35.6, pz, 0.72, 1.8, 0.72, bevel=0.04))
            g["stone_quoin"].append(build_cylinder(px, 37.3, 41.2, pz, 0.85, 0.08, sides=4, phase=math.pi * 0.25))
    g["roof_slate"].append(build_cylinder(0, 33.8, 56.4, tz, 4.1, 0.18, sides=8))
    # Iron finial cross at 58 m
    g["iron_dark"].append(build_beam((0, 56.0, tz), (0, 58.6, tz), 0.09, 0.09, bevel=0.01))
    g["iron_dark"].append(build_beam((-0.85, 57.6, tz), (0.85, 57.6, tz), 0.08, 0.08, bevel=0.01))

    emit_groups({
        "stone_ashlar": (g["stone_ashlar"], 3.2, 0.95, 0.0, 1.0, 24.0),
        "stone_quoin": (g["stone_quoin"], 2.4, 0.97, 0.0, 1.1, 22.0),
        "wood_oak": (g["wood_oak"], 2.2, 0.94, 0.2, 1.0, 24.0),
        "roof_slate": (g["roof_slate"], 2.6, 0.96, 14.0, 0.8, 28.0),
        "glass_leaded": (g["glass_leaded"], 1.4, 1.0, None, 0.2, 20.0),
        "iron_dark": (g["iron_dark"], 1.5, 0.92, None, 1.0, 24.0),
    }, mats, "med_ch")


# =============================================================================
# 6. MAIN DRIVER
# =============================================================================
BUILDERS = [
    ("prehistoric", "prehistoric_roundhouse_cluster.glb", build_prehistoric_roundhouse_cluster),
    ("prehistoric", "prehistoric_longhouse.glb", build_prehistoric_longhouse),
    ("prehistoric", "prehistoric_enclosure.glb", build_prehistoric_enclosure),
    ("prehistoric", "prehistoric_palisade_gate.glb", build_prehistoric_palisade_gate),
    ("prehistoric", "prehistoric_stilt_house.glb", build_prehistoric_stilt_house),
    ("prehistoric", "prehistoric_stone_circle.glb", build_prehistoric_stone_circle),
    ("medieval", "medieval_townhouses.glb", build_medieval_townhouses),
    ("medieval", "medieval_merchant_house.glb", build_medieval_merchant_house),
    ("medieval", "medieval_guildhall.glb", build_medieval_guildhall),
    ("medieval", "medieval_market_hall.glb", build_medieval_market_hall),
    ("medieval", "medieval_keep.glb", build_medieval_keep),
    ("medieval", "medieval_church.glb", build_medieval_church),
]


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    out_root = argv[0] if argv else DEFAULT_OUT_ROOT
    print(f"Building AAA Prehistoric & Medieval PBR GLB packs -> {out_root}")
    with tempfile.TemporaryDirectory(prefix="wx_early_era_tex_") as tex_dir:
        generate_early_era_textures(tex_dir)
        total_tris = 0
        for era, filename, fn in BUILDERS:
            reset_scene()
            mats = create_material_library(tex_dir)
            fn(mats)
            out_path = os.path.join(out_root, era, filename)
            total_tris += export_glb(out_path)
    print(f"Done! Exported {len(BUILDERS)} AAA GLB models ({total_tris:,d} total tris).")


if __name__ == "__main__":
    main()
