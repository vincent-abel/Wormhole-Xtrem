"""Build AAA Hard-Surface PBR GLB Models for all 3 Ship Interior Cockpits.

Generates:
  - cockpit_modern.glb  : Orbital Clean pearl-white ceramic & dark brushed-titanium wrap-around cockpit
  - cockpit_classic.glb : Frontier Composite NASA-punk rugged dark-slate & off-white armored cockpit
  - cockpit_runic.glb   : Basalt & Gold Meridian sculpted dark-basalt & brushed-bronze monolithic helm

Coordinate convention (matches src/render/cockpit_mesh.h & src/render/ship_design.h):
  - Pilot eye origin at rest: (0.0, 0.0, 0.0)
  - Axes (glTF Y-up): +X = right, +Y = up, -Z = forward (bow), +Z = aft (behind pilot)
  - Blender Z-up mapping: to_bl(x, y, z) = (x, -z, y) so export_yup=True emits exact (x, y, z)

Material naming convention (mapped to roles in src/render/cockpit_renderer.cpp):
  - cockpit_dash_* / cockpit_trim_* : Role 0  (full PBR + normal map + COLOR_0 wear/AO/tone)
  - cockpit_seam_cyan               : Role 3  (emissive cyan ambient edge-lighting)
  - cockpit_seam_gold               : Role 4  (emissive warm-gold inlaid energy conduits)
  - cockpit_seam_amber              : Role 5  (emissive warm-amber instrument backlight)
  - cockpit_lamp_cabin              : Role 6  (overhead cabin lamps driven by uCabin)
  - cockpit_lamp_status             : Role 7  (status indicator LEDs & guarded pushbutton lights)
  - cockpit_throttle_*              : Role 10 (full PBR + animated throttle pivot around uLever)
  - cockpit_stick_*                 : Role 11 (full PBR + animated stick/yoke pivot around uStickAt)
  - cockpit_orb_crystal             : Role 12 (floating cyan-gold crystalline steering orb)
  - cockpit_screen                  : Role 20 (live dynamic MFD screens sampling uInstruments)
  - cockpit_key_legend              : Role 21 (live backlit keycap legends sampling uInstruments)

Usage:
  blender --background --python tools/build_cockpits_glb.py -- [out_dir]
"""
import json
import math
import os
import sys
import tempfile
import urllib.request

import numpy as np
from PIL import Image

import bmesh
import bpy
from mathutils import Euler, Matrix, Vector

CACHE_DIR = "/tmp/arch_polyhaven_cache"
ATLAS_W = 1024.0
ATLAS_H = 1024.0

# Exact instrument atlas rectangles from src/render/cockpit_mesh.h
RECT_MAIN = (0.0, 0.0, 1024.0, 284.0)
RECT_FLIGHT = (0.0, 292.0, 508.0, 320.0)
RECT_NAV = (516.0, 292.0, 508.0, 320.0)
RECT_SMALL = [
    (2.0 + i * 256.0, 620.0 + 6.0 * 39.0 + 4.0 + 3.0 * 24.0 + 4.0, 252.0, 88.0)
    for i in range(4)
]

def legend_rect(idx):
    col = idx % 8
    row = idx // 8
    return (col * 128.0, 620.0 + row * 39.0, 128.0, 39.0)


# =============================================================================
# 1. PBR TEXTURE SYNTHESIS (REUSING 2K CC0 POLY HAVEN CACHE)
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
            headers={"User-Agent": "wormhole-xtrem-cockpit-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-cockpit-builder"})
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


def make_cockpit_seam_map(n, grid_x=4, grid_y=4, seam_px=2, rivet=False):
    h = np.ones((n, n), dtype=np.float32)
    ao = np.ones((n, n), dtype=np.float32)
    step_x = n // grid_x
    step_y = n // grid_y
    for i in range(grid_x):
        x0 = i * step_x
        for dx in range(-seam_px, seam_px + 1):
            w = 1.0 - abs(dx) / (seam_px + 1.0)
            xx = (x0 + dx) % n
            h[:, xx] = np.minimum(h[:, xx], 1.0 - 0.45 * w)
            ao[:, xx] = np.minimum(ao[:, xx], 1.0 - 0.28 * w)
    for j in range(grid_y):
        y0 = j * step_y
        for dy in range(-seam_px, seam_px + 1):
            w = 1.0 - abs(dy) / (seam_px + 1.0)
            yy = (y0 + dy) % n
            h[yy, :] = np.minimum(h[yy, :], 1.0 - 0.45 * w)
            ao[yy, :] = np.minimum(ao[yy, :], 1.0 - 0.28 * w)
    if rivet:
        yy, xx = np.mgrid[0:n, 0:n]
        rx = np.minimum(xx % step_x, step_x - (xx % step_x))
        ry = np.minimum(yy % step_y, step_y - (yy % step_y))
        off = 16
        d = np.sqrt((rx - off) ** 2 + (ry - off) ** 2)
        riv = sstep(d, 4.0, 1.5)
        h -= 0.14 * riv
        ao *= 1.0 - 0.18 * riv
    return h, ao


def generate_cockpit_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures for all 3 cockpit interiors."""
    n = 1024
    micro = fnoise(n, 0.55, 901, kmax=n * 0.44)
    subtle = fnoise(n, 1.40, 902)
    brush = fnoise(n, 0.62, 911, ax=0.14, ay=4.2)
    brush_n = height_to_normal_f32(brush * 0.07, 1.3)
    seam_h, seam_ao = make_cockpit_seam_map(n, grid_x=4, grid_y=4, seam_px=2, rivet=False)
    seam_n = height_to_normal_f32(seam_h, 1.8)
    riv_h, riv_ao = make_cockpit_seam_map(n, grid_x=4, grid_y=4, seam_px=2, rivet=True)
    riv_n = height_to_normal_f32(riv_h, 2.0)

    # 1. Pearl-White Ceramic (Modern: clean aerospace pearl-white, zero concrete blotchiness!)
    #    & Warm Off-White Frontier Composite (Classic secondary trim)
    cer_sheen = fnoise(n, 1.55, 905)
    cer_col = mix((0.85, 0.88, 0.92), (0.96, 0.98, 1.00), sstep(0.5 + 0.22 * cer_sheen + 0.08 * subtle, 0.15, 0.85))
    cer_col *= (0.94 + 0.06 * seam_ao)[..., None]
    cer_rough = np.clip(0.16 + 0.06 * np.tanh(-cer_sheen) + 0.08 * (1.0 - seam_ao), 0.12, 0.30)
    cer_nrm = to8(blend_normals_rnm(height_to_normal_f32(micro * 0.02, 0.6), seam_n, 0.72) * 0.5 + 0.5)

    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao_m = np.clip(arm[..., 0], 0.76, 1.0)
        fro_col = mix((0.68, 0.68, 0.65), (0.82, 0.81, 0.77), sstep(ln * 0.35 + 0.65 * (0.5 + 0.18 * subtle), 0.15, 0.85))
        fro_col *= (0.90 + 0.10 * ao_m)[..., None] * riv_ao[..., None]
        fro_rough = np.clip(0.32 + 0.14 * arm[..., 1] + 0.10 * (1.0 - riv_ao), 0.24, 0.52)
        fro_nrm = to8(blend_normals_rnm(nrm * np.array([0.22, 0.22, 1.0], np.float32), riv_n, 0.82) * 0.5 + 0.5)
    else:
        fro_col = mix((0.70, 0.70, 0.66), (0.84, 0.82, 0.78), sstep(subtle, -1.2, 1.2)) * riv_ao[..., None]
        fro_rough = np.clip(0.38 + 0.08 * np.tanh(-subtle), 0.28, 0.54)
        fro_nrm = to8(riv_n * 0.5 + 0.5)
    save_rgb(to8(np.clip(cer_col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.jpg"))
    save_gray(cer_rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(cer_nrm, os.path.join(tex_dir, "ceramic_normal.jpg"))
    save_rgb(to8(np.clip(fro_col, 0.0, 1.0)), os.path.join(tex_dir, "frontier_albedo.jpg"))
    save_gray(fro_rough, os.path.join(tex_dir, "frontier_rough.png"))
    save_rgb(fro_nrm, os.path.join(tex_dir, "frontier_normal.jpg"))

    # 2. Satin-Anodized Titanium (Modern), Brushed Riveted Dark Alloy (Classic pillars/frame),
    #    Dark Slate Console Metal, Bright Brushed Aluminum, Warm Brushed Bronze & Specular Burnished Gold (Runic)
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_met is not None:
        mdiff = load_img_f32(ph_met["Diffuse"], n)
        marm = load_img_f32(ph_met["arm"], n)
        mnrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        mln = luma_norm(mdiff)
        # Satin-anodized dark titanium (Modern)
        ti_col = mix((0.16, 0.185, 0.225), (0.33, 0.365, 0.42), sstep(mln * 0.40 + 0.60 * (0.5 + 0.28 * brush), 0.14, 0.86))
        ti_col *= seam_ao[..., None]
        ti_rough = np.clip(0.18 + 0.16 * marm[..., 1] + 0.05 * np.tanh(-brush), 0.13, 0.40)
        ti_nrm = to8(blend_normals_rnm(mnrm * np.array([0.26, 0.26, 1.0], np.float32), brush_n, 0.90) * 0.5 + 0.5)
        # Crisp brushed riveted dark gunmetal alloy (Classic canopy pillars & structural framing!)
        ar_col = mix((0.15, 0.168, 0.192), (0.30, 0.325, 0.36), sstep(mln * 0.45 + 0.55 * (0.5 + 0.28 * brush), 0.14, 0.86))
        ar_col *= riv_ao[..., None]
        ar_rough = np.clip(0.20 + 0.18 * marm[..., 1] + 0.08 * (1.0 - riv_ao), 0.15, 0.44)
        ar_nrm = to8(blend_normals_rnm(blend_normals_rnm(mnrm * np.array([0.28, 0.28, 1.0], np.float32), brush_n, 0.85), riv_n, 0.85) * 0.5 + 0.5)
        # Dark slate NASA-punk console metal
        sl_col = mix((0.12, 0.138, 0.16), (0.24, 0.265, 0.295), sstep(mln * 0.5 + 0.5 * (0.5 + 0.22 * brush), 0.14, 0.86))
        sl_col *= riv_ao[..., None]
        sl_rough = np.clip(0.28 + 0.18 * marm[..., 1], 0.20, 0.52)
        sl_nrm = to8(blend_normals_rnm(mnrm * np.array([0.38, 0.38, 1.0], np.float32), riv_n, 0.78) * 0.5 + 0.5)
        # Bright brushed aluminum / steel
        al_col = mix((0.62, 0.64, 0.68), (0.82, 0.84, 0.88), sstep(0.5 + 0.30 * brush + 0.12 * mln, 0.14, 0.86))
        al_rough = np.clip(0.18 + 0.12 * marm[..., 1], 0.12, 0.34)
        al_nrm = to8(blend_normals_rnm(mnrm * np.array([0.20, 0.20, 1.0], np.float32), brush_n, 0.92) * 0.5 + 0.5)
        # Warm brushed bronze (Runic arch & trim)
        br_col = mix((0.50, 0.37, 0.20), (0.78, 0.61, 0.34), sstep(mln * 0.40 + 0.60 * (0.5 + 0.26 * brush), 0.14, 0.86))
        br_col *= seam_ao[..., None]
        br_rough = np.clip(0.18 + 0.14 * marm[..., 1], 0.13, 0.38)
        br_nrm = to8(blend_normals_rnm(mnrm * np.array([0.24, 0.24, 1.0], np.float32), brush_n, 0.88) * 0.5 + 0.5)
        # Specular burnished gold (Runic astrolabe rings & hero inlays: metallic 0.92, roughness 0.22!)
        gd_col = mix((0.76, 0.58, 0.22), (0.97, 0.81, 0.39), sstep(mln * 0.30 + 0.70 * (0.5 + 0.28 * brush), 0.14, 0.86))
        gd_rough = np.clip(0.16 + 0.10 * marm[..., 1] + 0.04 * np.tanh(-brush), 0.12, 0.30)
        gd_nrm = to8(blend_normals_rnm(mnrm * np.array([0.16, 0.16, 1.0], np.float32), brush_n, 0.75) * 0.5 + 0.5)
    else:
        ti_col = mix((0.16, 0.19, 0.23), (0.33, 0.37, 0.42), sstep(brush, -1.2, 1.2))
        ti_rough = np.clip(0.24 + 0.08 * np.tanh(-brush), 0.15, 0.40)
        ti_nrm = to8(brush_n * 0.5 + 0.5)
        ar_col = mix((0.15, 0.17, 0.195), (0.30, 0.325, 0.36), sstep(brush, -1.2, 1.2)) * riv_ao[..., None]
        ar_rough = np.clip(0.26 + 0.08 * np.tanh(-brush), 0.16, 0.44)
        ar_nrm = to8(blend_normals_rnm(brush_n, riv_n, 0.85) * 0.5 + 0.5)
        sl_col = mix((0.12, 0.14, 0.16), (0.24, 0.26, 0.30), sstep(subtle, -1.2, 1.2))
        sl_rough = np.clip(0.34 + 0.08 * np.tanh(subtle), 0.22, 0.50)
        sl_nrm = to8(riv_n * 0.5 + 0.5)
        al_col = mix((0.62, 0.64, 0.68), (0.82, 0.84, 0.88), sstep(brush, -1.2, 1.2))
        al_rough = np.clip(0.20 + 0.06 * np.tanh(-brush), 0.12, 0.34)
        al_nrm = to8(brush_n * 0.5 + 0.5)
        br_col = mix((0.50, 0.37, 0.20), (0.78, 0.61, 0.34), sstep(brush, -1.2, 1.2))
        br_rough = np.clip(0.22 + 0.08 * np.tanh(-brush), 0.14, 0.38)
        br_nrm = to8(brush_n * 0.5 + 0.5)
        gd_col = mix((0.76, 0.58, 0.22), (0.97, 0.81, 0.39), sstep(brush, -1.2, 1.2))
        gd_rough = np.clip(0.20 + 0.05 * np.tanh(-brush), 0.12, 0.30)
        gd_nrm = to8(brush_n * 0.5 + 0.5)

    for pref, c, r, nm in (
        ("titanium", ti_col, ti_rough, ti_nrm),
        ("alloy_riveted", ar_col, ar_rough, ar_nrm),
        ("slate", sl_col, sl_rough, sl_nrm),
        ("aluminum", al_col, al_rough, al_nrm),
        ("bronze", br_col, br_rough, br_nrm),
        ("burnished_gold", gd_col, gd_rough, gd_nrm),
    ):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{pref}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{pref}_rough.png"))
        save_rgb(nm, os.path.join(tex_dir, f"{pref}_normal.jpg"))

    # 3. Lifted Sculpted Dark Basalt / Carved Dark Marble with Subtle Mineral Veining (Runic)
    yy_m, xx_m = np.mgrid[0:n, 0:n]
    vein_warp = fnoise(n, 1.65, 945)
    vein = np.exp(-((np.sin((xx_m * 0.018 + yy_m * 0.012) + 2.4 * vein_warp)) ** 2) * 18.0)
    vein2 = np.exp(-((np.sin((xx_m * 0.011 - yy_m * 0.020) + 1.8 * subtle)) ** 2) * 26.0)
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is not None:
        bdiff = load_img_f32(ph_bas["Diffuse"], n)
        barm = load_img_f32(ph_bas["arm"], n)
        bnrm = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        bln = luma_norm(bdiff)
        bas_col = mix((0.145, 0.158, 0.188), (0.29, 0.31, 0.35), sstep(bln * 0.55 + 0.45 * (0.5 + 0.24 * subtle), 0.12, 0.88))
        # Subtle warm-gold & pale-mineral marble veins so dark console never crushes to black!
        bas_col = mix(bas_col, (0.48, 0.42, 0.31), np.clip(vein * 0.28 + vein2 * 0.16, 0.0, 0.38))
        bas_col *= seam_ao[..., None]
        bas_rough = np.clip(0.22 + 0.22 * barm[..., 1] - 0.06 * vein, 0.15, 0.48)
        bas_nrm = to8(blend_normals_rnm(bnrm * np.array([0.36, 0.36, 1.0], np.float32), seam_n, 0.65) * 0.5 + 0.5)
    else:
        bas_col = mix((0.15, 0.165, 0.195), (0.29, 0.31, 0.35), sstep(subtle, -1.2, 1.2))
        bas_col = mix(bas_col, (0.48, 0.42, 0.31), np.clip(vein * 0.28 + vein2 * 0.16, 0.0, 0.38))
        bas_rough = np.clip(0.28 + 0.10 * np.tanh(micro), 0.18, 0.46)
        bas_nrm = to8(seam_n * 0.5 + 0.5)
    save_rgb(to8(np.clip(bas_col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(bas_rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(bas_nrm, os.path.join(tex_dir, "basalt_normal.jpg"))

    # 4. Matte Padded Leather / Technical Grip Rubber
    pebble = fnoise(n, 0.48, 931, kmax=n * 0.46)
    lth_col = mix((0.055, 0.060, 0.068), (0.095, 0.102, 0.114), sstep(pebble * 0.6 + subtle * 0.4, -1.0, 1.0))
    lth_rough = np.clip(0.66 + 0.12 * np.tanh(pebble), 0.52, 0.84)
    lth_nrm = to8(height_to_normal_f32(pebble * 0.10, 1.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(lth_col, 0.0, 1.0)), os.path.join(tex_dir, "leather_albedo.jpg"))
    save_gray(lth_rough, os.path.join(tex_dir, "leather_rough.png"))
    save_rgb(lth_nrm, os.path.join(tex_dir, "leather_normal.jpg"))

    # 5. Safety Orange / Red Switch-Guard Paint (Classic)
    org_col = mix((0.72, 0.18, 0.04), (0.90, 0.28, 0.06), sstep(subtle, -1.2, 1.2))
    org_rough = np.clip(0.32 + 0.08 * np.tanh(-micro), 0.22, 0.46)
    save_rgb(to8(np.clip(org_col, 0.0, 1.0)), os.path.join(tex_dir, "orange_albedo.jpg"))
    save_gray(org_rough, os.path.join(tex_dir, "orange_rough.png"))
    save_rgb(to8(height_to_normal_f32(micro * 0.04, 0.8) * 0.5 + 0.5), os.path.join(tex_dir, "orange_normal.jpg"))

    # 6. Braided Cable Loom Texture (Classic)
    yy, xx = np.mgrid[0:n, 0:n]
    braid = 0.5 + 0.5 * np.sin((xx + yy) * (2.0 * math.pi / 32.0)) * np.sin((xx - yy) * (2.0 * math.pi / 32.0))
    cab_col = mix((0.06, 0.065, 0.072), (0.16, 0.17, 0.185), braid)
    cab_rough = np.clip(0.50 + 0.18 * (1.0 - braid), 0.38, 0.72)
    cab_nrm = to8(height_to_normal_f32(braid * 0.22, 2.2) * 0.5 + 0.5)
    save_rgb(to8(np.clip(cab_col, 0.0, 1.0)), os.path.join(tex_dir, "cable_albedo.jpg"))
    save_gray(cab_rough, os.path.join(tex_dir, "cable_rough.png"))
    save_rgb(cab_nrm, os.path.join(tex_dir, "cable_normal.jpg"))


# =============================================================================
# 2. BLENDER MATERIAL & GEOMETRY PRIMITIVES
# =============================================================================
def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_pbr_mat(name, tex_dir, prefix=None, base_color=(1, 1, 1, 1), metallic=0.0,
                 roughness=0.5, normal_strength=0.70, emissive=None, emissive_strength=1.0):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = base_color
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness

    if prefix is not None:
        alb_p = os.path.join(tex_dir, f"{prefix}_albedo.jpg")
        rgh_p = os.path.join(tex_dir, f"{prefix}_rough.png")
        nrm_p = os.path.join(tex_dir, f"{prefix}_normal.jpg")
        if os.path.isfile(alb_p):
            tex = nt.nodes.new("ShaderNodeTexImage")
            tex.image = bpy.data.images.load(alb_p, check_existing=True)
            tex.image.colorspace_settings.name = "sRGB"
            nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
        if os.path.isfile(rgh_p):
            tex = nt.nodes.new("ShaderNodeTexImage")
            tex.image = bpy.data.images.load(rgh_p, check_existing=True)
            tex.image.colorspace_settings.name = "Non-Color"
            nt.links.new(tex.outputs["Color"], bsdf.inputs["Roughness"])
        if os.path.isfile(nrm_p):
            tex = nt.nodes.new("ShaderNodeTexImage")
            tex.image = bpy.data.images.load(nrm_p, check_existing=True)
            tex.image.colorspace_settings.name = "Non-Color"
            nmap = nt.nodes.new("ShaderNodeNormalMap")
            nmap.inputs["Strength"].default_value = normal_strength
            nt.links.new(tex.outputs["Color"], nmap.inputs["Color"])
            nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

    if emissive is not None:
        bsdf.inputs["Emission Color"].default_value = (emissive[0], emissive[1], emissive[2], 1.0)
        bsdf.inputs["Emission Strength"].default_value = emissive_strength
    return mat


def make_cockpit_materials(tex_dir):
    return {
        "ceramic": make_pbr_mat("cockpit_dash_ceramic", tex_dir, "ceramic", metallic=0.06, roughness=0.22, normal_strength=0.45),
        "frontier": make_pbr_mat("cockpit_dash_frontier", tex_dir, "frontier", metallic=0.18, roughness=0.38, normal_strength=0.68),
        "alloy_riveted": make_pbr_mat("cockpit_dash_alloy_riveted", tex_dir, "alloy_riveted", metallic=0.84, roughness=0.28, normal_strength=0.78),
        "titanium": make_pbr_mat("cockpit_dash_titanium", tex_dir, "titanium", metallic=0.88, roughness=0.26, normal_strength=0.68),
        "slate": make_pbr_mat("cockpit_dash_slate", tex_dir, "slate", metallic=0.62, roughness=0.36, normal_strength=0.72),
        "aluminum": make_pbr_mat("cockpit_trim_aluminum", tex_dir, "aluminum", metallic=0.94, roughness=0.20, normal_strength=0.60),
        "bronze": make_pbr_mat("cockpit_dash_bronze", tex_dir, "bronze", metallic=0.92, roughness=0.24, normal_strength=0.65),
        "burnished_gold": make_pbr_mat("cockpit_trim_burnished_gold", tex_dir, "burnished_gold", metallic=0.92, roughness=0.22, normal_strength=0.52),
        "basalt": make_pbr_mat("cockpit_dash_basalt", tex_dir, "basalt", metallic=0.16, roughness=0.34, normal_strength=0.72),
        "leather": make_pbr_mat("cockpit_dash_leather", tex_dir, "leather", metallic=0.04, roughness=0.72, normal_strength=0.65),
        "orange": make_pbr_mat("cockpit_trim_orange", tex_dir, "orange", metallic=0.20, roughness=0.30, normal_strength=0.50),
        "cable": make_pbr_mat("cockpit_trim_cable", tex_dir, "cable", metallic=0.24, roughness=0.52, normal_strength=0.85),
        # Animated throttle & stick materials (inherit full PBR textures!)
        "throttle_ti": make_pbr_mat("cockpit_throttle_titanium", tex_dir, "titanium", metallic=0.88, roughness=0.26, normal_strength=0.65),
        "throttle_grip": make_pbr_mat("cockpit_throttle_leather", tex_dir, "leather", metallic=0.06, roughness=0.66, normal_strength=0.60),
        "throttle_bronze": make_pbr_mat("cockpit_throttle_bronze", tex_dir, "bronze", metallic=0.92, roughness=0.24, normal_strength=0.65),
        "stick_ti": make_pbr_mat("cockpit_stick_titanium", tex_dir, "titanium", metallic=0.88, roughness=0.26, normal_strength=0.65),
        "stick_grip": make_pbr_mat("cockpit_stick_leather", tex_dir, "leather", metallic=0.06, roughness=0.66, normal_strength=0.60),
        "stick_al": make_pbr_mat("cockpit_stick_aluminum", tex_dir, "aluminum", metallic=0.94, roughness=0.20, normal_strength=0.60),
        "stick_orange": make_pbr_mat("cockpit_stick_orange", tex_dir, "orange", metallic=0.20, roughness=0.30, normal_strength=0.50),
        # Emissive accents & lamps
        "seam_cyan": make_pbr_mat("cockpit_seam_cyan", tex_dir, None, base_color=(0.24, 0.88, 1.0, 1.0), emissive=(0.24, 0.88, 1.0), emissive_strength=1.35),
        "seam_gold": make_pbr_mat("cockpit_seam_gold", tex_dir, None, base_color=(1.0, 0.78, 0.26, 1.0), emissive=(1.0, 0.78, 0.26), emissive_strength=1.40),
        "seam_amber": make_pbr_mat("cockpit_seam_amber", tex_dir, None, base_color=(1.0, 0.56, 0.16, 1.0), emissive=(1.0, 0.56, 0.16), emissive_strength=1.25),
        "lamp_cabin": make_pbr_mat("cockpit_lamp_cabin", tex_dir, None, base_color=(1.0, 0.94, 0.84, 1.0), emissive=(1.0, 0.94, 0.84), emissive_strength=1.0),
        "led_green": make_pbr_mat("cockpit_lamp_status_green", tex_dir, None, base_color=(0.15, 0.95, 0.35, 1.0), emissive=(0.15, 0.95, 0.35), emissive_strength=1.4),
        "led_red": make_pbr_mat("cockpit_lamp_status_red", tex_dir, None, base_color=(1.0, 0.20, 0.14, 1.0), emissive=(1.0, 0.20, 0.14), emissive_strength=1.5),
        "led_amber": make_pbr_mat("cockpit_lamp_status_amber", tex_dir, None, base_color=(1.0, 0.68, 0.18, 1.0), emissive=(1.0, 0.68, 0.18), emissive_strength=1.4),
        "led_cyan": make_pbr_mat("cockpit_lamp_status_cyan", tex_dir, None, base_color=(0.28, 0.88, 1.0, 1.0), emissive=(0.28, 0.88, 1.0), emissive_strength=1.3),
        "orb_crystal": make_pbr_mat("cockpit_orb_crystal", tex_dir, None, base_color=(0.30, 0.88, 1.0, 1.0), metallic=0.10, roughness=0.08, emissive=(0.45, 0.85, 1.0), emissive_strength=1.6),
        # Live instrument atlas surfaces
        "screen": make_pbr_mat("cockpit_screen", tex_dir, None, base_color=(0.01, 0.015, 0.02, 1.0), metallic=0.0, roughness=0.08),
        "key_legend": make_pbr_mat("cockpit_key_legend", tex_dir, None, base_color=(0.05, 0.055, 0.062, 1.0), metallic=0.0, roughness=0.38),
        # Curved optical canopy glass (Role 30)
        "canopy_glass": make_pbr_mat("cockpit_canopy_glass", tex_dir, None, base_color=(0.90, 0.95, 1.0, 0.12), metallic=0.0, roughness=0.04),
    }


def to_bl(x, y, z):
    """Map cockpit frame (x right, y up, -z forward) -> Blender Z-up (x, -z, y)."""
    return Vector((float(x), float(-z), float(y)))


def v3(x, y, z):
    return np.array([float(x), float(y), float(z)], dtype=np.float64)


def norm3(a):
    l = np.linalg.norm(a)
    return a / l if l > 1e-9 else np.array([0.0, 1.0, 0.0])


class Frame:
    """Local orthonormal frame in cockpit (x right, y up, -z fwd) coordinates."""
    def __init__(self, origin, ax, ay, az):
        self.o = np.asarray(origin, dtype=np.float64)
        self.ax = norm3(np.asarray(ax, dtype=np.float64))
        self.ay = norm3(np.asarray(ay, dtype=np.float64))
        self.az = norm3(np.asarray(az, dtype=np.float64))

    def at(self, x, y, z):
        p = self.o + self.ax * x + self.ay * y + self.az * z
        return (float(p[0]), float(p[1]), float(p[2]))

    def moved(self, x, y, z):
        return Frame(self.o + self.ax * x + self.ay * y + self.az * z, self.ax, self.ay, self.az)


def frame_at(origin, z_dir, up_hint=(0.0, 1.0, 0.0)):
    az = norm3(np.asarray(z_dir, dtype=np.float64))
    u = np.asarray(up_hint, dtype=np.float64)
    u = u - az * np.dot(u, az)
    if np.linalg.norm(u) < 1e-6:
        u = np.array([1.0, 0.0, 0.0])
        u = u - az * np.dot(u, az)
    ay = norm3(u)
    ax = norm3(np.cross(ay, az))
    return Frame(origin, ax, ay, az)


def merge_into(dst, src):
    vmap = {}
    for v in src.verts:
        vmap[v.index] = dst.verts.new(v.co)
    for f in src.faces:
        try:
            dst.faces.new([vmap[v.index] for v in f.verts])
        except ValueError:
            pass
    src.free()


def add_box_frame(bm, f, cx, cy, cz, hx, hy, hz, bevel=0.0):
    """Add a chamfered box positioned and oriented in Frame f (hx along ax, hy along ay, hz along az)."""
    sub = bmesh.new()
    bmesh.ops.create_cube(sub, size=1.0)
    bmesh.ops.scale(sub, vec=(hx * 2.0, hy * 2.0, hz * 2.0), verts=sub.verts)
    if bevel > 0.0:
        b = min(bevel, min(hx, hy, hz) * 0.42)
        bmesh.ops.bevel(sub, geom=list(sub.edges), offset=b, segments=2, affect="EDGES", clamp_overlap=True)
    # Transform from local (lx, ly, lz) -> cockpit frame -> Blender Z-up
    origin = f.o + f.ax * cx + f.ay * cy + f.az * cz
    for v in sub.verts:
        p = origin + f.ax * v.co.x + f.ay * v.co.y + f.az * v.co.z
        v.co = to_bl(p[0], p[1], p[2])
    merge_into(bm, sub)


def add_box(bm, cx, cy, cz, hx, hy, hz, bevel=0.0, rot_euler=(0.0, 0.0, 0.0)):
    sub = bmesh.new()
    bmesh.ops.create_cube(sub, size=1.0)
    bmesh.ops.scale(sub, vec=(hx * 2.0, hz * 2.0, hy * 2.0), verts=sub.verts)
    if bevel > 0.0:
        b = min(bevel, min(hx, hy, hz) * 0.42)
        bmesh.ops.bevel(sub, geom=list(sub.edges), offset=b, segments=2, affect="EDGES", clamp_overlap=True)
    rx, ry, rz = rot_euler
    mat = Euler((rx, -rz, ry), "XYZ").to_matrix().to_4x4()
    bmesh.ops.transform(sub, matrix=mat, verts=sub.verts)
    bmesh.ops.translate(sub, vec=to_bl(cx, cy, cz), verts=sub.verts)
    merge_into(bm, sub)


def add_cyl(bm, p0, p1, r0, r1=None, segs=16, cap0=True, cap1=True, bevel=0.0):
    if r1 is None:
        r1 = r0
    v0 = to_bl(*p0)
    v1 = to_bl(*p1)
    d = v1 - v0
    if d.length < 1e-6:
        return
    az = d.normalized()
    ref = Vector((0, 0, 1)) if abs(az.z) < 0.92 else Vector((1, 0, 0))
    ax = ref.cross(az).normalized()
    ay = az.cross(ax).normalized()
    rings = []
    for t, r in ((0.0, r0), (1.0, r1)):
        c = v0.lerp(v1, t)
        rings.append([bm.verts.new(c + (ax * math.cos(2 * math.pi * i / segs) + ay * math.sin(2 * math.pi * i / segs)) * r) for i in range(segs)])
    faces = []
    for i in range(segs):
        j = (i + 1) % segs
        faces.append(bm.faces.new((rings[0][i], rings[0][j], rings[1][j], rings[1][i])))
    if cap0:
        faces.append(bm.faces.new(list(reversed(rings[0]))))
    if cap1:
        faces.append(bm.faces.new(rings[1]))
    if bevel > 0.0:
        end_edges = list({e for f in faces[-2:] for e in f.edges})
        bmesh.ops.bevel(bm, geom=end_edges, offset=bevel, segments=2, affect="EDGES", clamp_overlap=True)


def add_tube(bm, pts, r0, r1=None, segs=12, cap0=True, cap1=True):
    """Sweep a circular tube along a 3D polyline in cockpit coordinates."""
    if r1 is None:
        r1 = r0
    if len(pts) < 2:
        return
    bpts = [to_bl(*p) for p in pts]
    rings = []
    prev_ax = None
    for idx, p in enumerate(bpts):
        if idx == 0:
            t = (bpts[1] - bpts[0]).normalized()
        elif idx == len(bpts) - 1:
            t = (bpts[-1] - bpts[-2]).normalized()
        else:
            t = (bpts[idx + 1] - bpts[idx - 1]).normalized()
        if prev_ax is None:
            ref = Vector((0, 0, 1)) if abs(t.z) < 0.9 else Vector((1, 0, 0))
            ax = ref.cross(t).normalized()
        else:
            ax = prev_ax - t * prev_ax.dot(t)
            if ax.length < 1e-5:
                ref = Vector((0, 0, 1)) if abs(t.z) < 0.9 else Vector((1, 0, 0))
                ax = ref.cross(t).normalized()
            else:
                ax.normalize()
        ay = t.cross(ax).normalized()
        prev_ax = ax
        u = idx / (len(bpts) - 1)
        r = r0 + (r1 - r0) * u
        rings.append([bm.verts.new(p + (ax * math.cos(2 * math.pi * i / segs) + ay * math.sin(2 * math.pi * i / segs)) * r) for i in range(segs)])
    for r_i in range(len(rings) - 1):
        ra, rb = rings[r_i], rings[r_i + 1]
        for i in range(segs):
            j = (i + 1) % segs
            try:
                bm.faces.new((ra[i], ra[j], rb[j], rb[i]))
            except ValueError:
                pass
    if cap0:
        try:
            bm.faces.new(list(reversed(rings[0])))
        except ValueError:
            pass
    if cap1:
        try:
            bm.faces.new(rings[-1])
        except ValueError:
            pass


def add_beam(bm, p0, p1, half_w, half_h, up_hint=(0.0, 1.0, 0.0), bevel=0.0):
    """Add a chamfered rectangular strut from p0 to p1."""
    d = v3(*p1) - v3(*p0)
    length = np.linalg.norm(d)
    if length < 1e-5:
        return
    f = frame_at(0.5 * (v3(*p0) + v3(*p1)), d, up_hint)
    add_box_frame(bm, f, 0.0, 0.0, 0.0, half_w, half_h, 0.5 * length, bevel=bevel)


def add_loft(bm, rings, cap_start=True, cap_end=True, closed_loop=True):
    b_rings = [[bm.verts.new(to_bl(*pt)) for pt in ring] for ring in rings]
    n_seg = len(b_rings[0])
    count = n_seg if closed_loop else n_seg - 1
    for r in range(len(b_rings) - 1):
        r0, r1 = b_rings[r], b_rings[r + 1]
        for i in range(count):
            j = (i + 1) % n_seg
            try:
                bm.faces.new((r0[i], r0[j], r1[j], r1[i]))
            except ValueError:
                pass
    if cap_start and closed_loop and n_seg >= 3:
        try:
            bm.faces.new(list(reversed(b_rings[0])))
        except ValueError:
            pass
    if cap_end and closed_loop and n_seg >= 3:
        try:
            bm.faces.new(b_rings[-1])
        except ValueError:
            pass


def add_torus_frame(bm, f, major_r, minor_r, major_segs=32, minor_segs=10):
    rings = []
    for i in range(major_segs):
        a = 2.0 * math.pi * i / major_segs
        ca, sa = math.cos(a), math.sin(a)
        rad_dir = f.ax * ca + f.ay * sa
        c = f.o + rad_dir * major_r
        ring = []
        for j in range(minor_segs):
            b = 2.0 * math.pi * j / minor_segs
            p = c + rad_dir * (minor_r * math.cos(b)) + f.az * (minor_r * math.sin(b))
            ring.append(bm.verts.new(to_bl(p[0], p[1], p[2])))
        rings.append(ring)
    for i in range(major_segs):
        i2 = (i + 1) % major_segs
        for j in range(minor_segs):
            j2 = (j + 1) % minor_segs
            bm.faces.new((rings[i][j], rings[i2][j], rings[i2][j2], rings[i][j2]))


def add_atlas_quad(bm, f, hw, hh, z_off, rect):
    """Add a UV-mapped quad in Frame f targeting exact rect=(x,y,w,h) in the 1024x1024 instrument atlas.
    Note: Blender glTF export flips V (v_gltf = 1 - v_bl), and OpenGL FBO has y=0 at v_gl=1.0,
    so top of quad uses v_bl = rect_y / 1024.0 -> v_gltf = 1 - rect_y / 1024.0.
    """
    uv_layer = bm.loops.layers.uv.verify()
    rx, ry, rw, rh = rect
    u0 = rx / ATLAS_W
    u1 = (rx + rw) / ATLAS_W
    v_top = ry / ATLAS_H
    v_bot = (ry + rh) / ATLAS_H
    # Quad corners facing +f.az: top-left, bottom-left, bottom-right, top-right (CCW looking down +az)
    v_tl = bm.verts.new(to_bl(*f.at(-hw, hh, z_off)))
    v_bl = bm.verts.new(to_bl(*f.at(-hw, -hh, z_off)))
    v_br = bm.verts.new(to_bl(*f.at(hw, -hh, z_off)))
    v_tr = bm.verts.new(to_bl(*f.at(hw, hh, z_off)))
    face = bm.faces.new((v_tl, v_bl, v_br, v_tr))
    uvs = [(u0, v_top), (u0, v_bot), (u1, v_bot), (u1, v_top)]
    for loop, uv in zip(face.loops, uvs):
        loop[uv_layer].uv = uv


# =============================================================================
# 3. REUSABLE COCKPIT HARD-SURFACE MODULES
# =============================================================================
def add_recessed_mfd(g, f, hw, hh, rect, outer_key, inner_key, trim_key, seam_key=None, bolts=True, soft_keys=None):
    """Build a sculpted recessed MFD bezel with live UV-mapped screen, corner fasteners, and optional soft keys."""
    bw = 0.018
    bh = 0.016
    depth = 0.014
    # Outer bezel frame (4 chamfered bars)
    add_box_frame(g[outer_key], f, 0.0, hh + bh * 0.5, depth * 0.5, hw + bw, bh * 0.5, depth * 0.5, bevel=0.003)
    add_box_frame(g[outer_key], f, 0.0, -(hh + bh * 0.5), depth * 0.5, hw + bw, bh * 0.5, depth * 0.5, bevel=0.003)
    add_box_frame(g[outer_key], f, -(hw + bw * 0.5), 0.0, depth * 0.5, bw * 0.5, hh, depth * 0.5, bevel=0.003)
    add_box_frame(g[outer_key], f, +(hw + bw * 0.5), 0.0, depth * 0.5, bw * 0.5, hh, depth * 0.5, bevel=0.003)
    # Inner chamfered collar
    ib = 0.005
    add_box_frame(g[inner_key], f, 0.0, hh + ib * 0.4, depth * 0.72, hw + ib, ib * 0.5, 0.003, bevel=0.001)
    add_box_frame(g[inner_key], f, 0.0, -(hh + ib * 0.4), depth * 0.72, hw + ib, ib * 0.5, 0.003, bevel=0.001)
    add_box_frame(g[inner_key], f, -(hw + ib * 0.4), 0.0, depth * 0.72, ib * 0.5, hh, 0.003, bevel=0.001)
    add_box_frame(g[inner_key], f, +(hw + ib * 0.4), 0.0, depth * 0.72, ib * 0.5, hh, 0.003, bevel=0.001)
    # Dark backing recess + live MFD screen quad
    add_box_frame(g[inner_key], f, 0.0, 0.0, 0.001, hw + 0.004, hh + 0.004, 0.002)
    add_atlas_quad(g["screen"], f, hw, hh, 0.0055, rect)
    # Corner fasteners
    if bolts:
        for sx in (-1.0, 1.0):
            for sy in (-1.0, 1.0):
                p0 = f.at(sx * (hw + bw * 0.55), sy * (hh + bh * 0.55), depth - 0.001)
                p1 = f.at(sx * (hw + bw * 0.55), sy * (hh + bh * 0.55), depth + 0.0025)
                add_cyl(g[trim_key], p0, p1, 0.0026, 0.0022, segs=6)
    # Subtle accent strip along lower lip
    if seam_key is not None:
        add_box_frame(g[seam_key], f, 0.0, -(hh + bh + 0.002), depth * 0.65, hw * 0.78, 0.0016, 0.0016)
    # Optional backlit soft-key strip under the bezel
    if soft_keys:
        n_k = len(soft_keys)
        pitch = min(0.044, (2.0 * hw - 0.01) / max(n_k, 1))
        kw = pitch * 0.38
        kh = 0.0085
        for i, leg_idx in enumerate(soft_keys):
            kx = (i - 0.5 * (n_k - 1)) * pitch
            kf = f.moved(kx, -(hh + bh + 0.016), 0.0)
            add_box_frame(g[inner_key], kf, 0.0, 0.0, 0.0035, kw, kh, 0.0035, bevel=0.001)
            add_atlas_quad(g["key_legend"], kf, kw * 0.86, kh * 0.82, 0.0073, legend_rect(leg_idx))


def add_toggle_switch(g, f, up=True, guarded=False, base_key="aluminum", guard_key="orange"):
    """Detailed 3D metal toggle switch with hex nut, bat lever, and optional safety guard."""
    add_cyl(g[base_key], f.at(0, 0, -0.001), f.at(0, 0, 0.003), 0.0055, 0.0052, segs=6)
    add_cyl(g[base_key], f.at(0, 0, 0.003), f.at(0, 0, 0.006), 0.0032, 0.0032, segs=8)
    tilt = 0.0085 if up else -0.0085
    p_tip = f.at(0.0, tilt, 0.022)
    add_cyl(g[base_key], f.at(0, 0, 0.005), p_tip, 0.0018, 0.0028, segs=8)
    if guarded:
        for sx in (-1.0, 1.0):
            add_box_frame(g[guard_key], f, sx * 0.0095, 0.0, 0.010, 0.0014, 0.0065, 0.010, bevel=0.0005)
        add_box_frame(g[guard_key], f, 0.0, 0.0055, 0.019, 0.0105, 0.0016, 0.0016, bevel=0.0004)


def add_rotary_knob(g, f, r=0.011, h=0.014, body_key="titanium", ring_key="aluminum", led_key="seam_cyan"):
    add_cyl(g[ring_key], f.at(0, 0, -0.001), f.at(0, 0, 0.003), r + 0.003, r + 0.0025, segs=14)
    add_cyl(g[body_key], f.at(0, 0, 0.003), f.at(0, 0, h), r, r * 0.90, segs=14, bevel=0.0012)
    add_box_frame(g[led_key], f, 0.0, r * 0.42, h + 0.0008, 0.0012, r * 0.36, 0.0008)


def add_pushbutton(g, f, hw=0.011, hh=0.008, housing_key="slate", cap_key="led_amber", guarded=False, guard_key="orange"):
    add_box_frame(g[housing_key], f, 0.0, 0.0, 0.0025, hw + 0.0025, hh + 0.0025, 0.0025, bevel=0.0008)
    add_box_frame(g[cap_key], f, 0.0, 0.0, 0.0065, hw, hh, 0.003, bevel=0.001)
    if guarded:
        for sx in (-1.0, 1.0):
            add_box_frame(g[guard_key], f, sx * (hw + 0.0035), 0.0, 0.007, 0.0016, hh + 0.003, 0.007, bevel=0.0005)


def add_vent_grille(g, f, hw, hh, slats=5, frame_key="titanium", slat_key="slate"):
    add_box_frame(g[frame_key], f, 0.0, hh + 0.004, 0.003, hw + 0.006, 0.004, 0.004, bevel=0.001)
    add_box_frame(g[frame_key], f, 0.0, -(hh + 0.004), 0.003, hw + 0.006, 0.004, 0.004, bevel=0.001)
    add_box_frame(g[frame_key], f, -(hw + 0.004), 0.0, 0.003, 0.004, hh, 0.004, bevel=0.001)
    add_box_frame(g[frame_key], f, +(hw + 0.004), 0.0, 0.003, 0.004, hh, 0.004, bevel=0.001)
    for i in range(slats):
        y = -hh + (i + 0.5) * (2.0 * hh / slats)
        add_box_frame(g[slat_key], f, 0.0, y, 0.002, hw, 0.0018, 0.004)


def add_key_bank(g, f, cols, rows, kw, kh, px, py, legends, plate_key="titanium", cap_key="slate"):
    pw = 0.5 * ((cols - 1) * px + kw) + 0.008
    ph = 0.5 * ((rows - 1) * py + kh) + 0.008
    add_box_frame(g[plate_key], f, 0.0, 0.0, 0.002, pw, ph, 0.0025, bevel=0.001)
    for r in range(rows):
        for c in range(cols):
            idx = r * cols + c
            kf = f.moved((c - 0.5 * (cols - 1)) * px, (0.5 * (rows - 1) - r) * py, 0.004)
            add_box_frame(g[cap_key], kf, 0.0, 0.0, 0.003, kw * 0.48, kh * 0.48, 0.003, bevel=0.0008)
            if idx < len(legends) and legends[idx] >= 0:
                add_atlas_quad(g["key_legend"], kf, kw * 0.42, kh * 0.40, 0.0063, legend_rect(legends[idx]))


# Exact wrap-around dashboard line from src/render/cockpit_mesh.cpp
LIP_PTS = [
    (-0.98, -0.150, -0.30),
    (-0.66, -0.150, -0.66),
    (-0.40, -0.150, -0.85),
    (-0.34, -0.240, -0.87),
    (+0.34, -0.240, -0.87),
    (+0.40, -0.150, -0.85),
    (+0.66, -0.150, -0.66),
    (+0.98, -0.150, -0.30),
]

SILL_PTS = [
    (-1.30, -0.42, -0.30),
    (-0.95, -0.89, -2.75),
    (-0.55, -0.89, -2.75),
    (-0.30, -0.89, -2.75),
    (+0.30, -0.89, -2.75),
    (+0.55, -0.89, -2.75),
    (+0.95, -0.89, -2.75),
    (+1.30, -0.42, -0.30),
]


def compute_dash_geometry():
    pts = [v3(*p) for p in LIP_PTS]
    along = []
    facing = []
    lengths = []
    for i in range(len(pts) - 1):
        step = pts[i + 1] - pts[i]
        l = np.linalg.norm(step)
        lengths.append(l)
        along.append(step / l)
        n = norm3(np.array([-step[2], 0.0, step[0]]))
        mid = 0.5 * (pts[i] + pts[i + 1])
        if np.dot(n, -mid) < 0:
            n = -n
        facing.append(n)
    mitres = []
    for i in range(len(pts)):
        b = facing[max(i - 1, 0)]
        a = facing[min(i, len(pts) - 2)]
        mitres.append((b + a) / (1.0 + np.dot(b, a)))
    return pts, along, facing, lengths, mitres


def dash_face_frame(pts, along, facing, stretch, along_m, down_t, lift=0.0):
    """Exact frame on the angled dashboard face matching cockpit_mesh.cpp."""
    # Profile face runs from (-0.028, -0.041) to (+0.050, -0.225) relative to lip
    dd = 0.050 - (-0.028)
    dy = -0.225 - (-0.041)
    az = norm3(facing[stretch] * (-dy) + np.array([0.0, dd, 0.0]))
    ax = norm3(np.array([along[stretch][0], 0.0, along[stretch][2]]))
    ay = norm3(np.cross(az, ax))
    p = (
        pts[stretch]
        + ax * along_m
        + facing[stretch] * (-0.028 + dd * down_t)
        + np.array([0.0, -0.041 + dy * down_t, 0.0])
        + az * lift
    )
    return Frame(p, ax, ay, az)


def add_wrap_dashboard_shell(g, pts, mitres, cowl_key, deck_key, pad_key, lower_key, trim_key, seam_key):
    """Build the full multi-layered sculpted wrap-around dashboard shell, glare shield, knee bolster & floor."""
    # Cross-section profile: (inward_from_lip, dy_from_lip)
    # 0..3: padded hood roll, 4..5: recessed face deck, 6..8: knee bolster, 9: floor
    prof = [
        (0.000,  0.000),
        (0.016, -0.008),
        (0.022, -0.022),
        (0.006, -0.036),
        (-0.028, -0.040),
        (0.052, -0.228),
        (0.072, -0.244),
        (0.068, -0.264),
        (0.042, -0.278),
        (-0.140, -0.900),
    ]
    def p_at(i, j):
        p = pts[i] + mitres[i] * prof[j][0]
        y = -1.15 if j == len(prof) - 1 else pts[i][1] + prof[j][1]
        return (float(p[0]), float(y), float(p[2]))

    # Build continuous strips along the 7 stretches
    for i in range(len(pts) - 1):
        # Hood / glare shield roll
        roll_key = cowl_key if i in (0, 1, 5, 6) else pad_key
        for j in range(3):
            add_loft(g[roll_key], [[p_at(i, j), p_at(i, j + 1)], [p_at(i + 1, j), p_at(i + 1, j + 1)]], False, False, False)
        # Underside of hood + instrument deck face
        add_loft(g[deck_key], [[p_at(i, 3), p_at(i, 4), p_at(i, 5)], [p_at(i + 1, 3), p_at(i + 1, 4), p_at(i + 1, 5)]], False, False, False)
        # Knee bolster
        add_loft(g[pad_key], [[p_at(i, 5), p_at(i, 6), p_at(i, 7), p_at(i, 8)], [p_at(i + 1, 5), p_at(i + 1, 6), p_at(i + 1, 7), p_at(i + 1, 8)]], False, False, False)
        # Lower kick panel to floor
        add_loft(g[lower_key], [[p_at(i, 8), p_at(i, 9)], [p_at(i + 1, 8), p_at(i + 1, 9)]], False, False, False)
        # Forward glare shield top surface from lip out to windscreen sill
        s0, s1 = SILL_PTS[i], SILL_PTS[i + 1]
        add_loft(g[pad_key], [[p_at(i, 0), s0], [p_at(i + 1, 0), s1]], False, False, False)
        # Brushed trim rail along bottom of instrument deck
        add_tube(g[trim_key], [p_at(i, 5), p_at(i + 1, 5)], 0.0055, 0.0055, segs=8)
        # Subtle recessed accent light under the brow & knee roll
        if i in (1, 2, 3, 4, 5):
            a_brow = v3(*p_at(i, 3)) + np.array([0.0, -0.004, 0.004])
            b_brow = v3(*p_at(i + 1, 3)) + np.array([0.0, -0.004, 0.004])
            add_tube(g[seam_key], [tuple(a_brow), tuple(b_brow)], 0.0032, 0.0032, segs=6)

    # Cockpit floor, side consoles, pilot seat & aft bulkhead (360-degree completeness)
    add_box(g[pad_key], 0.0, -1.16, -0.25, 1.32, 0.04, 1.55, bevel=0.01)
    for s in (-1.0, 1.0):
        # Outer side console housing from dashboard wing back to aft wall
        add_box(g[cowl_key], s * 1.08, -0.78, 0.35, 0.24, 0.36, 0.72, bevel=0.025)
        add_box(g[deck_key], s * 1.02, -0.43, 0.32, 0.20, 0.03, 0.68, bevel=0.01)
        # Inner forward-reaching side armrest / HOTAS shelf visible in lower corners!
        add_box(g[cowl_key], s * 0.62, -0.68, -0.35, 0.18, 0.24, 0.42, bevel=0.02)
        add_box(g[deck_key], s * 0.56, -0.46, -0.44, 0.16, 0.028, 0.34, bevel=0.01)
        add_tube(g[seam_key], [(s * 0.42, -0.44, -0.74), (s * 0.42, -0.44, -0.14)], 0.003, 0.003, segs=6)
        # Side cabin wall below canopy sill
        add_box(g[lower_key], s * 1.32, -0.78, 0.15, 0.04, 0.38, 0.96, bevel=0.01)
        # Small live displays on outer side consoles
        if s < 0:
            sf1 = frame_at((-0.95, -0.40, 0.08), (0.35, 0.92, -0.10), (0, 0, -1))
            sf2 = frame_at((-0.95, -0.40, 0.42), (0.35, 0.92, -0.10), (0, 0, -1))
            add_recessed_mfd(g, sf1, 0.11, 0.038, RECT_SMALL[0], deck_key, trim_key, trim_key, bolts=False)
            add_recessed_mfd(g, sf2, 0.11, 0.038, RECT_SMALL[1], deck_key, trim_key, trim_key, bolts=False)
        else:
            sf3 = frame_at((0.95, -0.40, 0.08), (-0.35, 0.92, -0.10), (0, 0, -1))
            sf4 = frame_at((0.95, -0.40, 0.42), (-0.35, 0.92, -0.10), (0, 0, -1))
            add_recessed_mfd(g, sf3, 0.11, 0.038, RECT_SMALL[2], deck_key, trim_key, trim_key, bolts=False)
            add_recessed_mfd(g, sf4, 0.11, 0.038, RECT_SMALL[3], deck_key, trim_key, trim_key, bolts=False)

    # Aft cabin bulkhead & pressurized door (z = +1.05)
    add_box(g[cowl_key], 0.0, -0.22, 1.06, 1.32, 0.94, 0.05, bevel=0.02)
    add_box(g[deck_key], 0.0, -0.35, 1.01, 0.46, 0.72, 0.03, bevel=0.015)
    # Pilot seat behind eye (z = +0.28..+0.48, safely behind camera!)
    add_box(g[pad_key], 0.0, -0.78, 0.04, 0.28, 0.09, 0.28, bevel=0.025)
    add_box(g[cowl_key], 0.0, -0.32, 0.38, 0.27, 0.40, 0.06, bevel=0.02, rot_euler=(0.20, 0.0, 0.0))
    add_box(g[pad_key], 0.0, -0.30, 0.34, 0.23, 0.36, 0.04, bevel=0.02, rot_euler=(0.20, 0.0, 0.0))


def add_hotas_throttle(g, hx, hy, hz, style="modern"):
    """Detailed animated ergonomic HOTAS twin-lever throttle quadrant hinged at (hx, hy, hz)."""
    base_k = "titanium" if style == "modern" else ("slate" if style == "classic" else "basalt")
    trim_k = "aluminum" if style != "runic" else "burnished_gold"
    seam_k = "seam_cyan" if style == "modern" else ("seam_amber" if style == "classic" else "seam_gold")
    # Sculpted chamfered base housing, twin slotted detent channels & side friction wheel
    add_box(g[base_k], hx, hy + 0.010, hz, 0.078, 0.036, 0.120, bevel=0.012)
    add_box(g[trim_k], hx, hy + 0.046, hz, 0.066, 0.008, 0.102, bevel=0.003)
    # Recessed dark guide slots
    for sx in (-0.022, 0.022):
        add_box(g["leather"], hx + sx, hy + 0.052, hz, 0.007, 0.004, 0.088, bevel=0.001)
    # Side tension friction dial
    add_cyl(g[trim_k], (hx - 0.078, hy + 0.016, hz), (hx - 0.092, hy + 0.016, hz), 0.018, 0.016, segs=20, bevel=0.002)
    # Illuminated detent scale ticks along inner edge
    for k in range(8):
        zk = hz - 0.078 + k * 0.022
        add_box(g[seam_k], hx + 0.052, hy + 0.055, zk, 0.009, 0.0016, 0.0026)

    # Moving twin throttle arms & sculpted contoured split grip (uses cockpit_throttle_* materials!)
    arm_k = "throttle_bronze" if style == "runic" else "throttle_ti"
    grip_k = "throttle_grip"
    for sx in (-0.024, 0.024):
        add_cyl(g[arm_k], (hx + sx, hy, hz), (hx + sx, hy + 0.118, hz - 0.028), 0.012, 0.0095, segs=16)
        # Arm reinforcement collar
        add_cyl(g[arm_k], (hx + sx, hy + 0.055, hz - 0.012), (hx + sx, hy + 0.072, hz - 0.016), 0.015, 0.014, segs=16)
    # Ergonomic contoured split palm grips (left & right halves joined by machined lock bridge)
    for sx in (-0.036, 0.036):
        add_box(g[grip_k], hx + sx, hy + 0.134, hz - 0.034, 0.032, 0.024, 0.034, bevel=0.011, rot_euler=(-0.20, 0.0, 0.0))
        add_box(g[arm_k], hx + sx, hy + 0.120, hz - 0.044, 0.026, 0.012, 0.016, bevel=0.005, rot_euler=(-0.20, 0.0, 0.0))
    # Machined center throttle-lock bridge & finger-lift tabs
    add_box(g[arm_k], hx, hy + 0.135, hz - 0.034, 0.011, 0.026, 0.036, bevel=0.004, rot_euler=(-0.20, 0.0, 0.0))
    # Thumb 4-way castle hat switch + rotary encoder on outer right grip face
    add_cyl(g[arm_k], (hx + 0.054, hy + 0.146, hz - 0.022), (hx + 0.068, hy + 0.160, hz - 0.016), 0.0085, 0.0105, segs=14, bevel=0.0015)
    add_cyl(g[arm_k], (hx + 0.064, hy + 0.126, hz - 0.036), (hx + 0.076, hy + 0.126, hz - 0.036), 0.0095, 0.0095, segs=16, bevel=0.001)
    # Tactile micro-switches along top brow of throttle grip
    for bx in (-0.044, -0.024, 0.024, 0.042):
        add_box(g[arm_k], hx + bx, hy + 0.157, hz - 0.040, 0.0055, 0.0045, 0.0065, bevel=0.0018)


def add_hotas_stick(g, hx, hy, hz):
    """Detailed animated ergonomic HOTAS flight stick hinged at (hx, hy, hz)."""
    # Static machined titanium gimbal collar, illuminated status ring & pleated rubber dust boot
    add_cyl(g["titanium"], (hx, hy - 0.018, hz), (hx, hy + 0.024, hz), 0.058, 0.048, segs=24, bevel=0.005)
    add_torus_frame(g["seam_cyan"], frame_at((hx, hy + 0.024, hz), (0, 1, 0), (0, 0, 1)), 0.047, 0.0022, major_segs=32, minor_segs=8)
    # Pleated bellows boot (4 stepped rings)
    boot_rings = [
        (0.022, 0.042), (0.032, 0.033), (0.040, 0.037),
        (0.048, 0.027), (0.056, 0.030), (0.064, 0.020),
    ]
    for k in range(len(boot_rings) - 1):
        y0, r0 = boot_rings[k]
        y1, r1 = boot_rings[k + 1]
        add_cyl(g["leather"], (hx, hy + y0, hz), (hx, hy + y1, hz), r0, r1, segs=20, cap0=False, cap1=False)

    # Moving shaft & contoured ergonomic grip (uses cockpit_stick_* materials!)
    add_cyl(g["stick_ti"], (hx, hy + 0.035, hz), (hx, hy + 0.106, hz - 0.010), 0.014, 0.016, segs=18)
    # Sculpted ergonomic palm-rest flange with aluminum trim
    add_box(g["stick_ti"], hx + 0.012, hy + 0.096, hz - 0.004, 0.038, 0.0075, 0.028, bevel=0.0045, rot_euler=(-0.08, 0.0, -0.10))
    add_box(g["stick_al"], hx + 0.012, hy + 0.090, hz - 0.004, 0.030, 0.003, 0.022, bevel=0.001)
    # Contoured ergonomic grip shaft (3 sculpted tapered sections with palm swell!)
    add_cyl(g["stick_grip"], (hx, hy + 0.098, hz - 0.010), (hx, hy + 0.135, hz - 0.015), 0.018, 0.023, segs=20)
    add_cyl(g["stick_grip"], (hx, hy + 0.135, hz - 0.015), (hx, hy + 0.175, hz - 0.021), 0.023, 0.021, segs=20)
    add_cyl(g["stick_grip"], (hx, hy + 0.175, hz - 0.021), (hx - 0.002, hy + 0.198, hz - 0.024), 0.021, 0.024, segs=20)
    # Flared tactical head with angled thumb shelf
    add_box(g["stick_ti"], hx - 0.004, hy + 0.208, hz - 0.024, 0.028, 0.020, 0.030, bevel=0.008, rot_euler=(-0.24, 0.0, 0.0))
    add_box(g["stick_ti"], hx - 0.026, hy + 0.196, hz - 0.014, 0.014, 0.014, 0.016, bevel=0.005, rot_euler=(-0.18, 0.0, 0.25))
    # 4-way castle hat switch (left-top) + secondary trim hat (center) + safety-orange weapon release (right)
    add_cyl(g["stick_al"], (hx - 0.014, hy + 0.222, hz - 0.016), (hx - 0.017, hy + 0.239, hz - 0.009), 0.007, 0.011, segs=16, bevel=0.0015)
    add_cyl(g["stick_ti"], (hx + 0.002, hy + 0.224, hz - 0.026), (hx + 0.002, hy + 0.237, hz - 0.022), 0.006, 0.0085, segs=12, bevel=0.001)
    add_cyl(g["stick_orange"], (hx + 0.016, hy + 0.220, hz - 0.024), (hx + 0.018, hy + 0.235, hz - 0.020), 0.006, 0.006, segs=14, bevel=0.0015)
    # Side thumb slew switch
    add_cyl(g["stick_al"], (hx - 0.034, hy + 0.196, hz - 0.014), (hx - 0.044, hy + 0.198, hz - 0.014), 0.0065, 0.0075, segs=12)
    # Dual-stage aluminum forward trigger & sculpted trigger guard + pinky paddle lever
    add_box(g["stick_al"], hx, hy + 0.174, hz - 0.046, 0.0045, 0.019, 0.007, bevel=0.002, rot_euler=(0.32, 0.0, 0.0))
    add_tube(g["stick_ti"], [(hx, hy + 0.195, hz - 0.044), (hx, hy + 0.176, hz - 0.058), (hx, hy + 0.150, hz - 0.044)], 0.0032, 0.0032, segs=8)
    add_box(g["stick_al"], hx, hy + 0.118, hz - 0.036, 0.004, 0.016, 0.006, bevel=0.0015, rot_euler=(-0.35, 0.0, 0.0))


def add_canopy_glass_dome(bm, z_front, z_mid, z_back, hw_front, hw_mid, top_y_front, top_y_mid, ht, rounding, sill_y_front, sill_y_mid, segs_u=56, segs_v=24):
    """Build a smooth curved panoramic canopy glass dome with exact (u,v) in [0,1]x[0,1] and inward normals."""
    uv_layer = bm.loops.layers.uv.verify()
    grid = []
    for iv in range(segs_v + 1):
        tv = iv / segs_v  # 0 = forward/bottom sill, 1 = aft overhead arch
        # Smooth longitudinal sweep from nose sill back over the pilot's head
        z = z_front * (1.0 - tv) ** 2 + 2.0 * z_mid * tv * (1.0 - tv) + z_back * (tv ** 2)
        dome_rise = math.sin(0.5 * math.pi * tv) ** 0.40
        hw = hw_front + (hw_mid - hw_front) * dome_rise
        top_y = top_y_front + (top_y_mid - top_y_front) * dome_rise
        sill_y = sill_y_front + (sill_y_mid - sill_y_front) * tv
        row = []
        for iu in range(segs_u + 1):
            tu = iu / segs_u  # 0 = left sill, 1 = right sill
            a = math.pi * (1.0 - tu)  # pi (left) -> 0 (right)
            ca, sa = math.cos(a), math.sin(a)
            x = ca * (hw * (1.0 - 0.42 * sa) + ht * 0.42 * sa)
            y = sill_y + (top_y - sill_y) * (sa ** (0.85 if rounding < 0.45 else 0.78))
            # Push slightly outward by 6mm so it sits cleanly behind/outside the inner arch trim
            row.append(bm.verts.new(to_bl(x, y, z)))
        grid.append(row)
    for iv in range(segs_v):
        v0 = iv / segs_v
        v1 = (iv + 1) / segs_v
        for iu in range(segs_u):
            u0 = iu / segs_u
            u1 = (iu + 1) / segs_u
            try:
                f = bm.faces.new((grid[iv][iu], grid[iv][iu + 1], grid[iv + 1][iu + 1], grid[iv + 1][iu]))
                for loop, uv in zip(f.loops, ((u0, v0), (u1, v0), (u1, v1), (u0, v1))):
                    loop[uv_layer].uv = uv
            except ValueError:
                pass


def add_curved_glass_pane(bm, p_bl, p_br, p_tr, p_tl, bulge_fwd=0.05, segs_u=28, segs_v=18):
    """Build a gently curved rectangular canopy glass pane with exact (u,v) in [0,1]x[0,1]."""
    uv_layer = bm.loops.layers.uv.verify()
    p00, p10, p11, p01 = v3(*p_bl), v3(*p_br), v3(*p_tr), v3(*p_tl)
    # Outward normal approximation for subtle optical curvature
    n_out = norm3(np.cross(p10 - p00, p01 - p00))
    if n_out[2] > 0:
        n_out = -n_out
    grid = []
    for iv in range(segs_v + 1):
        tv = iv / segs_v
        row = []
        for iu in range(segs_u + 1):
            tu = iu / segs_u
            p = (1 - tu) * (1 - tv) * p00 + tu * (1 - tv) * p10 + tu * tv * p11 + (1 - tu) * tv * p01
            # Subtle dome curvature (0 at edges so it seals flush into the frame!)
            b = bulge_fwd * math.sin(math.pi * tu) * math.sin(math.pi * tv)
            p = p + n_out * b
            row.append(bm.verts.new(to_bl(p[0], p[1], p[2])))
        grid.append(row)
    for iv in range(segs_v):
        v0, v1 = iv / segs_v, (iv + 1) / segs_v
        for iu in range(segs_u):
            u0, u1 = iu / segs_u, (iu + 1) / segs_u
            try:
                f = bm.faces.new((grid[iv][iu], grid[iv][iu + 1], grid[iv + 1][iu + 1], grid[iv + 1][iu]))
                for loop, uv in zip(f.loops, ((u0, v0), (u1, v0), (u1, v1), (u0, v1))):
                    loop[uv_layer].uv = uv
            except ValueError:
                pass


def add_classic_yoke(g, hx, hy, hz):
    """Sturdy NASA-punk dual-grip flight yoke on central steel column hinged at (hx, hy, hz)."""
    # Static floor pedestal boot
    add_cyl(g["slate"], (hx, -1.15, hz - 0.04), (hx, hy + 0.02, hz), 0.052, 0.040, segs=14)
    add_cyl(g["leather"], (hx, hy - 0.02, hz), (hx, hy + 0.04, hz), 0.044, 0.026, segs=12)
    # Moving column, hub, crossbar & twin vertical grips (cockpit_stick_*)
    hub_y = hy + 0.145
    hub_z = hz - 0.015
    add_cyl(g["stick_ti"], (hx, hy, hz), (hx, hub_y, hub_z), 0.020, 0.022, segs=14)
    add_box(g["stick_ti"], hx, hub_y, hub_z, 0.054, 0.032, 0.028, bevel=0.008)
    add_box(g["stick_al"], hx, hub_y, hub_z + 0.026, 0.034, 0.018, 0.006, bevel=0.002)
    # Heavy horizontal yoke crossbar (wide so grips flank the center MFD cleanly!)
    add_cyl(g["stick_ti"], (hx - 0.215, hub_y - 0.008, hub_z), (hx + 0.215, hub_y - 0.008, hub_z), 0.014, 0.014, segs=12)
    # Twin rugged contoured grips with thumb buttons & orange PTT triggers
    for s in (-1.0, 1.0):
        gx = hx + s * 0.215
        add_cyl(g["stick_grip"], (gx, hub_y - 0.026, hub_z), (gx + s * 0.014, hub_y + 0.072, hub_z - 0.008), 0.017, 0.015, segs=12, bevel=0.004)
        add_box(g["stick_ti"], gx + s * 0.014, hub_y + 0.078, hub_z - 0.008, 0.019, 0.014, 0.019, bevel=0.005)
        add_cyl(g["stick_orange"], (gx + s * 0.008, hub_y + 0.084, hub_z + 0.008), (gx + s * 0.008, hub_y + 0.090, hub_z + 0.018), 0.006, 0.006, segs=8)
        add_cyl(g["stick_al"], (gx + s * 0.022, hub_y + 0.082, hub_z + 0.008), (gx + s * 0.022, hub_y + 0.088, hub_z + 0.016), 0.005, 0.005, segs=8)


def add_bubble_arch(bm, z_pos, hw, top_y, ht, rounding, sill_y, radius=0.028, segs=22, tube_segs=10):
    """Build a smooth curved canopy arch matching kModernCanopy / kRunicCanopy."""
    pts = []
    for i in range(segs + 1):
        a = math.pi * i / segs
        ca, sa = math.cos(a), math.sin(a)
        x = ca * (hw * (1.0 - 0.42 * sa) + ht * 0.42 * sa)
        y = sill_y + (top_y - sill_y) * (sa ** (0.85 if rounding < 0.45 else 0.78))
        pts.append((x, y, z_pos))
    add_tube(bm, pts, radius, radius, segs=tube_segs)
    return pts


# =============================================================================
# 4. COCKPIT 1: MODERN ("Orbital Clean")
# =============================================================================
def build_modern_cockpit(tex_dir, out_path):
    reset_scene()
    mats = make_cockpit_materials(tex_dir)
    g = {k: bmesh.new() for k in mats}

    pts, along, facing, lengths, mitres = compute_dash_geometry()
    # 1. Wrap-around pearl-white ceramic & dark brushed-titanium dashboard
    add_wrap_dashboard_shell(g, pts, mitres,
                             cowl_key="ceramic", deck_key="titanium",
                             pad_key="leather", lower_key="ceramic",
                             trim_key="aluminum", seam_key="seam_cyan")

    # 2. Recessed sculpted MFD bezels aligned with live instrument screens
    # Center wide display (stretch 3 = middle, length 0.68m)
    f_main = dash_face_frame(pts, along, facing, 3, 0.34, 0.44, lift=0.002)
    add_recessed_mfd(g, f_main, 0.285, 0.079, RECT_MAIN,
                     outer_key="titanium", inner_key="aluminum", trim_key="aluminum",
                     seam_key="seam_cyan", bolts=True, soft_keys=[0, 1, 2, 3, 4, 5])
    # Left Flight MFD (stretch 1 = left side)
    f_left = dash_face_frame(pts, along, facing, 1, lengths[1] * 0.50, 0.46, lift=0.002)
    add_recessed_mfd(g, f_left, 0.115, 0.072, RECT_FLIGHT,
                     outer_key="titanium", inner_key="aluminum", trim_key="aluminum",
                     seam_key="seam_cyan", bolts=True, soft_keys=[6, 7, 8, 9])
    # Right Nav MFD (stretch 5 = right side)
    f_right = dash_face_frame(pts, along, facing, 5, lengths[5] * 0.50, 0.46, lift=0.002)
    add_recessed_mfd(g, f_right, 0.115, 0.072, RECT_NAV,
                     outer_key="titanium", inner_key="aluminum", trim_key="aluminum",
                     seam_key="seam_cyan", bolts=True, soft_keys=[11, 12, 13, 14])

    # Shoulder control clusters (stretches 2 and 4): rotary knobs + backlit keys + status LEDs
    for stretch, legs in ((2, [24, 25, 26]), (4, [14, 31, 19])):
        fs = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.5, 0.48, lift=0.002)
        add_key_bank(g, fs.moved(0.0, 0.024, 0.0), 1, 3, 0.026, 0.015, 0.0, 0.021, legs, plate_key="titanium", cap_key="slate")
        add_rotary_knob(g, fs.moved(0.0, -0.048, 0.0), r=0.011, h=0.014, body_key="titanium", ring_key="aluminum", led_key="seam_cyan")

    # Wing instrument clusters (stretches 0 and 6): sleek vents, rotary dials, backlit keys
    for stretch, legs in ((0, [17, 18, 20, 21, 30, 41]), (6, [15, 16, 22, 23, 28, 29])):
        fw = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.48, 0.46, lift=0.002)
        add_key_bank(g, fw.moved(0.0, 0.018, 0.0), 3, 2, 0.032, 0.018, 0.038, 0.024, legs, plate_key="titanium", cap_key="slate")
        add_rotary_knob(g, fw.moved(-0.048, -0.046, 0.0), r=0.012, h=0.014, body_key="titanium", ring_key="aluminum", led_key="seam_cyan")
        add_rotary_knob(g, fw.moved(+0.048, -0.046, 0.0), r=0.012, h=0.014, body_key="titanium", ring_key="aluminum", led_key="seam_cyan")
        add_vent_grille(g, fw.moved(0.0, -0.145, -0.015), 0.085, 0.020, slats=4, frame_key="titanium", slat_key="slate")

    # Lower center console vents & illuminated status bar
    f_low = frame_at((0.0, -0.58, -0.82), (0.0, 0.25, 0.96), (0.0, 1.0, 0.0))
    add_vent_grille(g, f_low.moved(-0.14, 0.0, 0.0), 0.09, 0.022, slats=4, frame_key="titanium", slat_key="slate")
    add_vent_grille(g, f_low.moved(+0.14, 0.0, 0.0), 0.09, 0.022, slats=4, frame_key="titanium", slat_key="slate")

    # Recessed holographic collimating bar on center glare shield (low profile, zero sightline obstruction)
    add_box(g["titanium"], 0.0, -0.238, -0.95, 0.19, 0.008, 0.036, bevel=0.003)
    add_box(g["aluminum"], 0.0, -0.230, -0.95, 0.165, 0.003, 0.022, bevel=0.001)
    add_box(g["seam_cyan"], 0.0, -0.227, -0.95, 0.145, 0.0018, 0.006)
    # Sculpted titanium rib fins & fastener rows along glare-shield cowl
    for s in (-1.0, 1.0):
        # Flanking vertical status strips & micro-buttons beside main MFD
        f_flank = dash_face_frame(pts, along, facing, 3, 0.34 + s * 0.312, 0.44, lift=0.004)
        add_box_frame(g["titanium"], f_flank, 0.0, 0.0, 0.004, 0.014, 0.072, 0.005, bevel=0.002)
        for r in range(5):
            ry = -0.048 + r * 0.024
            add_box_frame(g["aluminum"], f_flank, 0.0, ry, 0.009, 0.008, 0.005, 0.003, bevel=0.001)
            add_box_frame(g["seam_cyan"], f_flank, -s * 0.006, ry, 0.011, 0.002, 0.004, 0.001)
        # Sculpted beveled pearl-white ceramic & satin-anodized titanium side bolsters (lower & upper armrests)
        add_box(g["ceramic"], s * 0.62, -0.455, -0.46, 0.165, 0.018, 0.35, bevel=0.008)
        add_box(g["titanium"], s * 0.56, -0.436, -0.46, 0.125, 0.010, 0.30, bevel=0.004)
        add_box(g["aluminum"], s * 0.435, -0.436, -0.46, 0.008, 0.012, 0.31, bevel=0.002)
        add_box(g["ceramic"], s * 0.78, -0.34, -0.58, 0.045, 0.11, 0.24, bevel=0.012, rot_euler=(0.0, s * 0.35, s * 0.18))
        add_box(g["titanium"], s * 0.74, -0.33, -0.58, 0.016, 0.085, 0.20, bevel=0.004, rot_euler=(0.0, s * 0.35, s * 0.18))
        # Side console secondary switch banks & rotary encoders
        sc_f = frame_at((s * 0.56, -0.422, -0.34), (0.0, 1.0, 0.0), (0.0, 0.0, -1.0))
        for r in range(3):
            for c in range(2):
                add_rotary_knob(g, sc_f.moved((c - 0.5) * 0.048, -0.08 + r * 0.052, 0.0), r=0.012, h=0.014,
                                body_key="titanium", ring_key="aluminum", led_key="seam_cyan")
        # Sculpted ceramic headrest bolsters & harness buckles
        add_box(g["ceramic"], s * 0.16, 0.08, 0.44, 0.06, 0.14, 0.05, bevel=0.015, rot_euler=(0.12, -s * 0.25, 0.0))
        add_box(g["aluminum"], s * 0.10, -0.05, 0.39, 0.028, 0.016, 0.012, bevel=0.003)

    # 3. Ergonomic HOTAS Throttle Quadrant (left) & Flight Stick (right) — cleanly framing lower corners
    add_hotas_throttle(g, -0.56, -0.47, -0.54, style="modern")
    add_hotas_stick(g, +0.56, -0.50, -0.54)

    # 4. Slender Chamfered Panoramic Canopy Struts & Sill Rails (100% open forward center!)
    # Sleek forward bow arch at z=-1.32, smooth 96-segment curvature for zero faceting at QHD!
    arch_fwd = add_bubble_arch(g["ceramic"], -1.32, 1.32, 0.70, 0.68, 0.38, -0.58, radius=0.024, segs=96, tube_segs=24)
    add_bubble_arch(g["titanium"], -1.30, 1.30, 0.68, 0.66, 0.38, -0.58, radius=0.013, segs=96, tube_segs=18)
    # Subtle cyan edge-lighting along inner side ribs of forward bow (left & right only, clear top)
    add_tube(g["seam_cyan"], arch_fwd[6:30], 0.0038, 0.0038, segs=8)
    add_tube(g["seam_cyan"], arch_fwd[66:90], 0.0038, 0.0038, segs=8)
    # Mid & aft hoops
    add_bubble_arch(g["ceramic"], -0.38, 1.36, 0.80, 0.72, 0.42, -0.42, radius=0.036, segs=48, tube_segs=16)
    add_bubble_arch(g["titanium"], -0.36, 1.33, 0.77, 0.70, 0.42, -0.42, radius=0.016, segs=48, tube_segs=12)
    add_bubble_arch(g["ceramic"], +0.58, 1.36, 0.78, 0.72, 0.42, -0.42, radius=0.044, segs=48, tube_segs=16)
    # Curved panoramic canopy glass closing smoothly down to the nose sill (zero seam across viewport!)
    add_canopy_glass_dome(g["canopy_glass"], -2.75, -1.65, -0.38, 1.05, 1.35, -0.68, 0.78, 0.68, 0.38, -0.88, -0.42, segs_u=64, segs_v=32)
    # Sleek lateral canopy sill rails
    for s in (-1.0, 1.0):
        sill_pts = [(s * 0.98, -0.88, -2.75), (s * 1.16, -0.68, -1.75), (s * 1.30, -0.42, -0.55), (s * 1.34, -0.42, 0.60)]
        add_tube(g["ceramic"], sill_pts, 0.032, 0.036, segs=14)
        add_tube(g["titanium"], [(p[0] - s * 0.02, p[1] + 0.018, p[2]) for p in sill_pts], 0.014, 0.014, segs=10)
        add_tube(g["seam_cyan"], [(p[0] - s * 0.032, p[1] + 0.012, p[2]) for p in sill_pts[1:]], 0.0035, 0.0035, segs=8)

    # 5. Sleek Overhead Switch Console (mounted cleanly at top z=-1.18..-0.42, y=+0.63..+0.78)
    ov_f = frame_at((0.0, 0.68, -0.82), (0.0, -0.94, 0.34), (0.0, 0.34, 0.94))
    add_box_frame(g["ceramic"], ov_f, 0.0, 0.0, -0.025, 0.34, 0.32, 0.032, bevel=0.014)
    add_box_frame(g["titanium"], ov_f, 0.0, 0.0, 0.008, 0.28, 0.26, 0.008, bevel=0.004)
    add_box_frame(g["seam_cyan"], ov_f, 0.0, -0.27, 0.012, 0.26, 0.003, 0.003)
    # Overhead switches, rotaries & cabin reading light strips
    for i in range(6):
        tx = (i - 2.5) * 0.044
        add_toggle_switch(g, ov_f.moved(tx, -0.14, 0.016), up=(i % 2 == 0), guarded=(i in (0, 5)), base_key="aluminum", guard_key="titanium")
    for i in range(4):
        kx = (i - 1.5) * 0.068
        add_rotary_knob(g, ov_f.moved(kx, -0.02, 0.016), r=0.012, h=0.012, body_key="titanium", ring_key="aluminum", led_key="seam_cyan")
    add_key_bank(g, ov_f.moved(0.0, 0.11, 0.016), 4, 2, 0.036, 0.018, 0.044, 0.026, [32, 33, 34, 35, 40, 41, 42, 43], plate_key="titanium", cap_key="slate")
    for s in (-1.0, 1.0):
        add_box_frame(g["lamp_cabin"], ov_f, s * 0.30, 0.0, 0.006, 0.014, 0.20, 0.004)

    # Finalize & export
    specs = [
        ("ceramic", 1.2, 0.52, 0.98, 0.8, 55.0, False),
        ("titanium", 0.9, 0.48, 0.94, 1.2, 50.0, False),
        ("slate", 0.9, 0.46, 0.92, 1.0, 32.0, False),
        ("aluminum", 0.8, 0.54, 0.96, 1.3, 40.0, False),
        ("leather", 0.6, 0.46, 0.90, 0.4, 48.0, False),
        ("throttle_ti", 0.6, 0.50, 0.94, 1.2, 42.0, False),
        ("throttle_grip", 0.5, 0.46, 0.90, 0.5, 48.0, False),
        ("stick_ti", 0.6, 0.50, 0.94, 1.2, 42.0, False),
        ("stick_grip", 0.5, 0.46, 0.90, 0.5, 52.0, False),
        ("stick_al", 0.5, 0.54, 0.96, 1.2, 42.0, False),
        ("stick_orange", 0.5, 0.52, 0.96, 0.8, 40.0, False),
        ("seam_cyan", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("lamp_cabin", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("screen", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("key_legend", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("canopy_glass", 1.0, 0.50, 1.0, 0.0, 80.0, True),
    ]
    for key, tile_m, tone, ao, wear, sm, keep_uv in specs:
        finalize_mesh_obj(f"cockpit_modern_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear,
                          smooth_angle_deg=sm, preserve_uv=keep_uv)
    for k, bm in g.items():
        if bm.is_valid:
            bm.free()
    return export_glb(out_path)


# =============================================================================
# 5. COCKPIT 2: CLASSIC ("Frontier Composite / NASA-punk")
# =============================================================================
def build_classic_cockpit(tex_dir, out_path):
    reset_scene()
    mats = make_cockpit_materials(tex_dir)
    g = {k: bmesh.new() for k in mats}

    pts, along, facing, lengths, mitres = compute_dash_geometry()
    # 1. Rugged brushed riveted dark-alloy & dark-slate armored wrap-around console
    add_wrap_dashboard_shell(g, pts, mitres,
                             cowl_key="alloy_riveted", deck_key="slate",
                             pad_key="leather", lower_key="alloy_riveted",
                             trim_key="aluminum", seam_key="seam_amber")

    # Low-profile bolted glare-shield defogger vents along the armored brow
    for s in (-1.0, 1.0):
        vf = frame_at((s * 0.52, -0.150, -0.82), (0.0, 0.96, 0.28), (0.0, 0.28, -0.96))
        add_vent_grille(g, vf, 0.065, 0.016, slats=3, frame_key="slate", slat_key="titanium")

    # 2. Deep Bolted MFD Housings + Live Screens + Soft Keys
    f_main = dash_face_frame(pts, along, facing, 3, 0.34, 0.44, lift=0.004)
    add_recessed_mfd(g, f_main, 0.280, 0.077, RECT_MAIN,
                     outer_key="slate", inner_key="titanium", trim_key="aluminum",
                     seam_key="seam_amber", bolts=True, soft_keys=[0, 1, 2, 3, 4, 5])
    f_left = dash_face_frame(pts, along, facing, 1, lengths[1] * 0.50, 0.46, lift=0.004)
    add_recessed_mfd(g, f_left, 0.114, 0.071, RECT_FLIGHT,
                     outer_key="slate", inner_key="titanium", trim_key="aluminum",
                     seam_key="seam_amber", bolts=True, soft_keys=[6, 7, 8, 9])
    f_right = dash_face_frame(pts, along, facing, 5, lengths[5] * 0.50, 0.46, lift=0.004)
    add_recessed_mfd(g, f_right, 0.114, 0.071, RECT_NAV,
                     outer_key="slate", inner_key="titanium", trim_key="aluminum",
                     seam_key="seam_amber", bolts=True, soft_keys=[11, 12, 13, 14])

    # 3. Tactile Toggle-Switch Banks & Guarded Red/Amber Pushbuttons
    # On shoulders (stretches 2 & 4): guarded red/amber emergency pushbuttons + toggles
    for stretch, led_k in ((2, "led_amber"), (4, "led_red")):
        fs = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.50, 0.46, lift=0.004)
        add_box_frame(g["titanium"], fs, 0.0, 0.0, 0.002, 0.026, 0.074, 0.003, bevel=0.001)
        add_pushbutton(g, fs.moved(0.0, 0.045, 0.004), hw=0.012, hh=0.009, housing_key="slate", cap_key=led_k, guarded=True, guard_key="orange")
        add_toggle_switch(g, fs.moved(0.0, 0.005, 0.004), up=True, guarded=True, base_key="aluminum", guard_key="orange")
        add_toggle_switch(g, fs.moved(0.0, -0.036, 0.004), up=False, guarded=False, base_key="aluminum", guard_key="orange")
        add_rotary_knob(g, fs.moved(0.0, -0.064, 0.004), r=0.010, h=0.013, body_key="slate", ring_key="aluminum", led_key="seam_amber")

    # On left & right wings (stretches 0 & 6): dense NASA-punk toggle banks, guarded switches, annunciator buttons
    for stretch in (0, 6):
        fw = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.48, 0.46, lift=0.004)
        add_box_frame(g["titanium"], fw, 0.0, 0.0, 0.002, 0.135, 0.082, 0.003, bevel=0.002)
        # Top row: 6 metal bat-handle toggle switches (first 2 guarded in safety orange!)
        for k in range(6):
            tx = (k - 2.5) * 0.038
            add_toggle_switch(g, fw.moved(tx, 0.044, 0.005), up=((k + stretch) % 3 != 0), guarded=(k < 2), base_key="aluminum", guard_key="orange")
        # Middle row: 4 illuminated pushbuttons (green/amber/red)
        caps = ["led_green", "led_amber", "led_amber", "led_red"]
        for k in range(4):
            bx = (k - 1.5) * 0.048
            add_pushbutton(g, fw.moved(bx, -0.002, 0.005), hw=0.013, hh=0.009, housing_key="slate", cap_key=caps[k], guarded=(k == 3), guard_key="orange")
        # Bottom row: 3 chunky rotary knobs + heavy vent grille below
        for k in range(3):
            kx = (k - 1.0) * 0.062
            add_rotary_knob(g, fw.moved(kx, -0.048, 0.005), r=0.013, h=0.016, body_key="slate", ring_key="aluminum", led_key="seam_amber")
        add_vent_grille(g, fw.moved(0.0, -0.145, -0.015), 0.095, 0.024, slats=5, frame_key="frontier", slat_key="slate")

    # 4. Sturdy Dual-Grip Flight Yoke (center) & Heavy Throttle Quadrant (left)
    add_classic_yoke(g, 0.0, -0.565, -0.58)
    add_hotas_throttle(g, -0.54, -0.47, -0.54, style="classic")

    # 5. Sleek Outward-Angled Brushed Riveted-Alloy Canopy Framing (100% open center viewport!)
    for s in (-1.0, 1.0):
        # Widened & outward-angled A-pillars framing the periphery cleanly (zero planet obstruction!)
        fA = (s * 1.22, -0.58, -1.52)
        hA = (s * 0.92,  0.68, -1.04)
        fB = (s * 1.32, -0.42, -0.45)
        hB = (s * 0.84,  0.68, -0.34)
        fC = (s * 1.32, -0.42,  0.55)
        hC = (s * 0.78,  0.66,  0.55)
        # Slim chamfered brushed riveted-alloy A, B, C pillars + inner dark-slate structural channel
        add_beam(g["alloy_riveted"], fA, hA, 0.024, 0.028, up_hint=(0, 1, 0), bevel=0.005)
        add_beam(g["slate"], (fA[0] - s * 0.014, fA[1] + 0.008, fA[2] + 0.014),
                 (hA[0] - s * 0.014, hA[1] - 0.008, hA[2] + 0.014), 0.013, 0.015, bevel=0.003)
        add_beam(g["alloy_riveted"], fB, hB, 0.032, 0.036, up_hint=(0, 0, 1), bevel=0.006)
        add_beam(g["alloy_riveted"], fC, hC, 0.038, 0.042, up_hint=(0, 0, 1), bevel=0.006)
        # Sill & roof longitudinal beams
        add_beam(g["alloy_riveted"], fA, fB, 0.032, 0.030, up_hint=(0, 1, 0), bevel=0.005)
        add_beam(g["alloy_riveted"], fB, fC, 0.034, 0.032, up_hint=(0, 1, 0), bevel=0.005)
        add_beam(g["alloy_riveted"], hA, hB, 0.030, 0.028, up_hint=(0, 1, 0), bevel=0.005)
        add_beam(g["alloy_riveted"], hB, hC, 0.034, 0.032, up_hint=(0, 1, 0), bevel=0.005)
        # Crisp machined aluminum hex-bolt row along inner A-pillar flange
        for k in range(8):
            t = 0.16 + k * 0.10
            bp = (fA[0] + (hA[0] - fA[0]) * t - s * 0.022,
                  fA[1] + (hA[1] - fA[1]) * t,
                  fA[2] + (hA[2] - fA[2]) * t + 0.018)
            add_cyl(g["aluminum"], bp, (bp[0] - s * 0.005, bp[1], bp[2] + 0.005), 0.0045, 0.0040, segs=6)
        # Ergonomic rounded tubular GRAB HANDLE with bolted machined-aluminum mounting brackets along outer A-pillar
        gh0 = (fA[0] + (hA[0] - fA[0]) * 0.44 - s * 0.020, fA[1] + (hA[1] - fA[1]) * 0.44, fA[2] + (hA[2] - fA[2]) * 0.44 + 0.016)
        gh1 = (fA[0] + (hA[0] - fA[0]) * 0.74 - s * 0.020, fA[1] + (hA[1] - fA[1]) * 0.74, fA[2] + (hA[2] - fA[2]) * 0.74 + 0.016)
        # Smoothly rounded ergonomic bend points
        p_mid0 = (gh0[0] - s * 0.022, gh0[1] + 0.012, gh0[2] + 0.020)
        p_in0  = (gh0[0] - s * 0.036, gh0[1] + 0.042, gh0[2] + 0.032)
        p_in1  = (gh1[0] - s * 0.036, gh1[1] - 0.042, gh1[2] + 0.032)
        p_mid1 = (gh1[0] - s * 0.022, gh1[1] - 0.012, gh1[2] + 0.020)
        # Bolted aluminum mounting flanges & collar sleeves
        for gp in (gh0, gh1):
            add_box(g["aluminum"], gp[0], gp[1], gp[2], 0.014, 0.022, 0.014, bevel=0.003)
            add_cyl(g["slate"], (gp[0] - s * 0.004, gp[1] + 0.012, gp[2] + 0.008),
                    (gp[0] - s * 0.010, gp[1] + 0.012, gp[2] + 0.012), 0.0035, 0.0032, segs=6)
            add_cyl(g["slate"], (gp[0] - s * 0.004, gp[1] - 0.012, gp[2] + 0.008),
                    (gp[0] - s * 0.010, gp[1] - 0.012, gp[2] + 0.012), 0.0035, 0.0032, segs=6)
        # Smooth 16-segment curved tubular handle + ergonomic ribbed safety-orange grip sleeve
        add_tube(g["aluminum"], [gh0, p_mid0, p_in0, p_in1, p_mid1, gh1], 0.0095, 0.0095, segs=16)
        add_cyl(g["orange"], p_in0, p_in1, 0.0125, 0.0125, segs=18, bevel=0.003)
        for rk in range(5):
            rt = 0.16 + rk * 0.17
            rp0 = tuple(p_in0[j] + (p_in1[j] - p_in0[j]) * rt for j in range(3))
            rp1 = tuple(p_in0[j] + (p_in1[j] - p_in0[j]) * (rt + 0.04) for j in range(3))
            add_cyl(g["leather"], rp0, rp1, 0.0132, 0.0132, segs=18)
        # Braided cable looms visibly snaking along the outer dash corner & A-pillar base with aluminum P-clamps
        loom_pts = [
            (s * 0.68, -0.18, -0.82),
            (s * 0.78, -0.17, -0.70),
            (s * 0.90, -0.20, -0.54),
            (s * 1.06, -0.29, -0.34),
            (s * 1.22, -0.42, -0.05),
        ]
        add_tube(g["cable"], loom_pts, 0.017, 0.015, segs=12)
        add_tube(g["cable"], [(p[0] - s * 0.018, p[1] - 0.016, p[2] + 0.010) for p in loom_pts], 0.011, 0.010, segs=10)
        for lp in loom_pts[1:-1]:
            add_box(g["aluminum"], lp[0], lp[1], lp[2], 0.020, 0.020, 0.011, bevel=0.003)

    # Sleek top windscreen header bar (widened to ±0.92, raised to y=0.68) + aft header bars
    add_beam(g["alloy_riveted"], (-0.93, 0.68, -1.04), (0.93, 0.68, -1.04), 0.026, 0.030, up_hint=(0, 1, 0), bevel=0.006)
    add_beam(g["slate"], (-0.88, 0.648, -1.02), (0.88, 0.648, -1.02), 0.014, 0.012, up_hint=(0, 1, 0), bevel=0.003)
    add_beam(g["seam_amber"], (-0.42, 0.638, -1.00), (0.42, 0.638, -1.00), 0.0030, 0.0030, up_hint=(0, 1, 0))
    add_beam(g["alloy_riveted"], (-0.85, 0.68, -0.34), (0.85, 0.68, -0.34), 0.034, 0.034, up_hint=(0, 1, 0), bevel=0.006)
    add_beam(g["alloy_riveted"], (-0.79, 0.66,  0.55), (0.79, 0.66,  0.55), 0.040, 0.038, up_hint=(0, 1, 0), bevel=0.006)
    # Solid aft ceiling between headB and headC
    add_box(g["alloy_riveted"], 0.0, 0.69, 0.10, 0.80, 0.035, 0.48, bevel=0.01)

    # Curved 3-pane armored canopy glass fitted flush to the new widened A-pillars & header!
    add_curved_glass_pane(g["canopy_glass"], (-1.22, -0.58, -1.52), (+1.22, -0.58, -1.52),
                          (+0.92, 0.68, -1.04), (-0.92, 0.68, -1.04), bulge_fwd=0.065, segs_u=36, segs_v=22)
    add_curved_glass_pane(g["canopy_glass"], (-1.32, -0.42, -0.45), (-1.22, -0.58, -1.52),
                          (-0.92, 0.68, -1.04), (-0.84, 0.68, -0.34), bulge_fwd=0.025, segs_u=18, segs_v=16)
    add_curved_glass_pane(g["canopy_glass"], (+1.22, -0.58, -1.52), (+1.32, -0.42, -0.45),
                          (+0.84, 0.68, -0.34), (+0.92, 0.68, -1.04), bulge_fwd=0.025, segs_u=18, segs_v=16)

    # Overhead NASA-punk breaker & toggle panel between headA and headB
    ov_f = frame_at((0.0, 0.67, -0.70), (0.0, -0.96, 0.28), (0.0, 0.28, 0.96))
    add_box_frame(g["slate"], ov_f, 0.0, 0.0, -0.02, 0.26, 0.30, 0.022, bevel=0.006)
    for row in range(2):
        for col in range(6):
            tx = (col - 2.5) * 0.042
            ty = -0.16 + row * 0.095
            add_toggle_switch(g, ov_f.moved(tx, ty, 0.006), up=((row + col) % 2 == 0), guarded=(row == 0 and col in (0, 5)), base_key="aluminum", guard_key="orange")
    # Pull-out circuit breaker cylinder array on overhead panel
    for row in range(2):
        for col in range(8):
            bx = (col - 3.5) * 0.028
            by = 0.01 + row * 0.036
            bf = ov_f.moved(bx, by, 0.004)
            add_cyl(g["aluminum"], bf.at(0, 0, 0.0), bf.at(0, 0, 0.008), 0.007, 0.0065, segs=10)
            add_cyl(g["titanium"], bf.at(0, 0, 0.008), bf.at(0, 0, 0.016), 0.005, 0.005, segs=10)
    add_key_bank(g, ov_f.moved(0.0, 0.13, 0.006), 4, 2, 0.036, 0.018, 0.044, 0.026, [36, 37, 38, 39, 44, 45, 46, 47], plate_key="titanium", cap_key="slate")
    for s in (-1.0, 1.0):
        add_box_frame(g["lamp_cabin"], ov_f, s * 0.28, 0.0, 0.0, 0.016, 0.22, 0.006)
        # Bolted A-pillar / header corner gusset plates at the outer corners
        add_box(g["slate"], s * 0.90, 0.64, -1.03, 0.045, 0.038, 0.022, bevel=0.004, rot_euler=(0.0, 0.0, s * 0.35))
        # Recessed beveled avionics instrument pods (replacing low-poly strut-base dials!)
        gf = frame_at((s * 0.31, -0.222, -0.92), (-s * 0.18, 0.22, 0.96), (0, 1, 0))
        # Chamfered rectangular outer avionics housing with 4 corner screws
        add_box_frame(g["alloy_riveted"], gf, 0.0, 0.0, -0.006, 0.036, 0.028, 0.016, bevel=0.004)
        add_box_frame(g["slate"], gf, 0.0, 0.0, 0.008, 0.030, 0.022, 0.004, bevel=0.0015)
        for sx in (-1.0, 1.0):
            for sy in (-1.0, 1.0):
                add_cyl(g["aluminum"], gf.at(sx * 0.029, sy * 0.021, 0.009), gf.at(sx * 0.029, sy * 0.021, 0.0125), 0.0022, 0.0020, segs=6)
        # Smooth 32-segment recessed machined aluminum bezel ring + dark dial face + crisp amber indices
        add_torus_frame(g["aluminum"], gf.moved(0, 0, 0.0115), 0.0175, 0.0024, major_segs=32, minor_segs=10)
        add_cyl(g["leather"], gf.at(0, 0, 0.009), gf.at(0, 0, 0.011), 0.016, 0.016, segs=28)
        add_box_frame(g["seam_amber"], gf, 0.0, 0.005, 0.0122, 0.0014, 0.010, 0.0008)
        for tk in (-1, 0, 1):
            add_box_frame(g["led_amber"], gf, tk * 0.008, -0.010, 0.0122, 0.0018, 0.0012, 0.0006)
        # Side console heavy toggle & breaker shelf
        sc_f = frame_at((s * 0.56, -0.43, -0.32), (0.0, 1.0, 0.0), (0.0, 0.0, -1.0))
        for k in range(5):
            add_toggle_switch(g, sc_f.moved(-0.04, -0.10 + k * 0.045, 0.0), up=(k % 2 == 0), guarded=(k == 0), base_key="aluminum", guard_key="orange")
            add_pushbutton(g, sc_f.moved(+0.04, -0.10 + k * 0.045, 0.0), hw=0.012, hh=0.009, housing_key="slate",
                           cap_key="led_green" if k % 2 == 0 else "led_amber", guarded=(k == 4), guard_key="orange")

    specs = [
        ("alloy_riveted", 1.0, 0.48, 0.94, 1.3, 38.0, False),
        ("frontier", 1.2, 0.50, 0.96, 1.1, 32.0, False),
        ("slate", 1.0, 0.46, 0.92, 1.2, 32.0, False),
        ("titanium", 0.9, 0.48, 0.94, 1.2, 34.0, False),
        ("aluminum", 0.8, 0.54, 0.96, 1.3, 45.0, False),
        ("leather", 0.6, 0.46, 0.90, 0.5, 45.0, False),
        ("orange", 0.8, 0.52, 0.96, 0.9, 45.0, False),
        ("cable", 0.35, 0.48, 0.92, 0.8, 42.0, False),
        ("throttle_ti", 0.6, 0.50, 0.94, 1.2, 42.0, False),
        ("throttle_grip", 0.5, 0.46, 0.90, 0.5, 46.0, False),
        ("stick_ti", 0.6, 0.50, 0.94, 1.2, 42.0, False),
        ("stick_grip", 0.5, 0.46, 0.90, 0.5, 46.0, False),
        ("stick_al", 0.5, 0.54, 0.96, 1.2, 42.0, False),
        ("stick_orange", 0.5, 0.52, 0.96, 0.9, 42.0, False),
        ("seam_amber", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("lamp_cabin", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("led_green", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("led_red", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("led_amber", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("screen", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("key_legend", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("canopy_glass", 1.0, 0.50, 1.0, 0.0, 80.0, True),
    ]
    for key, tile_m, tone, ao, wear, sm, keep_uv in specs:
        finalize_mesh_obj(f"cockpit_classic_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear,
                          smooth_angle_deg=sm, preserve_uv=keep_uv)
    for k, bm in g.items():
        if bm.is_valid:
            bm.free()
    return export_glb(out_path)


# =============================================================================
# 6. COCKPIT 3: RUNIC ("Basalt & Gold Meridian")
# =============================================================================
def build_runic_cockpit(tex_dir, out_path):
    reset_scene()
    mats = make_cockpit_materials(tex_dir)
    g = {k: bmesh.new() for k in mats}

    pts, along, facing, lengths, mitres = compute_dash_geometry()
    # 1. Sculpted Dark-Basalt & Brushed-Bronze Monolithic Helm
    add_wrap_dashboard_shell(g, pts, mitres,
                             cowl_key="basalt", deck_key="basalt",
                             pad_key="basalt", lower_key="basalt",
                             trim_key="bronze", seam_key="seam_gold")

    # Carved geometric bronze meridian chevrons & inlaid gold energy conduits along the brow
    for i in range(len(pts) - 1):
        mid = 0.5 * (pts[i] + pts[i + 1])
        a_dir = along[i]
        # Stepped bronze monolithic cap ridge
        add_beam(g["bronze"], tuple(pts[i] + np.array([0, 0.008, -0.025])), tuple(pts[i + 1] + np.array([0, 0.008, -0.025])),
                 0.012, 0.010, up_hint=(0, 1, 0), bevel=0.003)
        # Inlaid warm-gold conduit recessed parallel to the bronze ridge
        add_beam(g["seam_gold"], tuple(pts[i] + np.array([0, 0.013, -0.042])), tuple(pts[i + 1] + np.array([0, 0.013, -0.042])),
                 0.004, 0.004, up_hint=(0, 1, 0))
        # Carved geometric bronze rib fins stepping down the glare shield
        if i in (0, 1, 5, 6):
            add_box(g["bronze"], mid[0], mid[1] + 0.018, mid[2] - 0.14, 0.022, 0.014, 0.12, bevel=0.004)
            add_box(g["seam_gold"], mid[0], mid[1] + 0.032, mid[2] - 0.14, 0.005, 0.004, 0.09)

    # 2. Bronze-Cradled Monolithic MFD Screens + Live Instruments
    f_main = dash_face_frame(pts, along, facing, 3, 0.34, 0.44, lift=0.004)
    add_recessed_mfd(g, f_main, 0.282, 0.078, RECT_MAIN,
                     outer_key="bronze", inner_key="basalt", trim_key="bronze",
                     seam_key="seam_gold", bolts=True, soft_keys=[0, 1, 2, 3, 4, 5])
    f_left = dash_face_frame(pts, along, facing, 1, lengths[1] * 0.50, 0.46, lift=0.004)
    add_recessed_mfd(g, f_left, 0.115, 0.072, RECT_FLIGHT,
                     outer_key="bronze", inner_key="basalt", trim_key="bronze",
                     seam_key="seam_gold", bolts=True, soft_keys=[6, 7, 8, 9])
    f_right = dash_face_frame(pts, along, facing, 5, lengths[5] * 0.50, 0.46, lift=0.004)
    add_recessed_mfd(g, f_right, 0.115, 0.072, RECT_NAV,
                     outer_key="bronze", inner_key="basalt", trim_key="bronze",
                     seam_key="seam_gold", bolts=True, soft_keys=[11, 12, 13, 14])

    # Carved bronze corner brackets & glowing rune touch-stones on shoulders & wings
    for stretch in (2, 4):
        fs = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.5, 0.48, lift=0.004)
        add_box_frame(g["bronze"], fs, 0.0, 0.0, 0.003, 0.022, 0.072, 0.004, bevel=0.002)
        for sy in (-0.044, 0.0, 0.044):
            add_box_frame(g["basalt"], fs, 0.0, sy, 0.009, 0.014, 0.014, 0.005, bevel=0.004)
            add_box_frame(g["seam_gold"], fs, 0.0, sy, 0.014, 0.007, 0.003, 0.002)
            add_box_frame(g["seam_cyan"], fs, 0.0, sy, 0.014, 0.003, 0.007, 0.002)

    for stretch in (0, 6):
        fw = dash_face_frame(pts, along, facing, stretch, lengths[stretch] * 0.48, 0.46, lift=0.004)
        add_box_frame(g["bronze"], fw, 0.0, 0.0, 0.003, 0.128, 0.078, 0.004, bevel=0.003)
        # Sculpted crystal touch-stone ring & geometric bronze inlays
        for k in range(6):
            a = 2.0 * math.pi * k / 6.0
            rx, ry = 0.046 * math.cos(a), 0.038 * math.sin(a)
            add_box_frame(g["basalt"], fw, rx, ry, 0.009, 0.013, 0.011, 0.005, bevel=0.004)
            add_box_frame(g["seam_gold"], fw, rx, ry, 0.014, 0.006, 0.0025, 0.0018)
        # Central bronze ring inlay
        add_torus_frame(g["bronze"], fw.moved(0.0, 0.0, 0.008), 0.024, 0.0045, major_segs=18, minor_segs=8)
        add_box_frame(g["seam_cyan"], fw, 0.0, 0.0, 0.009, 0.009, 0.009, 0.003, bevel=0.002)

    # 3. High-Subdivision Sculpted Crystalline Gem & Specular Burnished-Gold Astrolabe (visible lower-right foreground!)
    ox, oy, oz = 0.44, -0.30, -0.58
    # Stepped octagonal carved dark-basalt & brushed-bronze pedestal rising from inner right console
    add_cyl(g["basalt"], (ox, -0.62, oz), (ox, oy - 0.085, oz), 0.074, 0.058, segs=16, bevel=0.005)
    add_cyl(g["bronze"], (ox, oy - 0.090, oz), (ox, oy - 0.055, oz), 0.068, 0.058, segs=32, bevel=0.004)
    add_torus_frame(g["burnished_gold"], frame_at((ox, oy - 0.056, oz), (0, 1, 0), (0, 0, 1)), 0.062, 0.0042, major_segs=96, minor_segs=20)
    add_torus_frame(g["seam_gold"], frame_at((ox, oy - 0.060, oz), (0, 1, 0), (0, 0, 1)), 0.065, 0.0018, major_segs=64, minor_segs=10)
    # Smooth high-segment (96x24) SPECULAR BURNISHED-GOLD astrolabe gimbal rings cradling the crystal!
    add_torus_frame(g["burnished_gold"], frame_at((ox, oy, oz), (0.28, 0.92, 0.26), (0, 0, 1)), 0.066, 0.0048, major_segs=96, minor_segs=24)
    add_torus_frame(g["burnished_gold"], frame_at((ox, oy, oz), (-0.34, 0.88, -0.32), (0, 0, 1)), 0.055, 0.0040, major_segs=96, minor_segs=24)
    add_torus_frame(g["burnished_gold"], frame_at((ox, oy, oz), (0.0, 1.0, 0.0), (0, 0, 1)), 0.072, 0.0036, major_segs=96, minor_segs=24)
    add_torus_frame(g["burnished_gold"], frame_at((ox, oy + 0.004, oz), (0.15, 0.96, 0.22), (0, 0, 1)), 0.044, 0.0034, major_segs=96, minor_segs=22)
    add_torus_frame(g["bronze"], frame_at((ox, oy + 0.004, oz), (-0.65, 0.70, 0.28), (0, 0, 1)), 0.050, 0.0038, major_segs=96, minor_segs=22)
    # High-subdivision smooth sculpted crystalline gem (subdivisions=4, smooth-shaded — ZERO low-poly faceting!)
    sub_orb = bmesh.new()
    bmesh.ops.create_icosphere(sub_orb, subdivisions=4, radius=0.035)
    # Gently sculpt into an elongated teardrop/meridian jewel profile
    for v in sub_orb.verts:
        r_xy = math.sqrt(v.co.x * v.co.x + v.co.y * v.co.y)
        taper = 1.0 - 0.14 * abs(v.co.z / 0.035) ** 1.6
        v.co.x *= taper
        v.co.y *= taper
        v.co.z *= 1.32
    bmesh.ops.translate(sub_orb, vec=to_bl(ox, oy + 0.004, oz), verts=sub_orb.verts)
    merge_into(g["orb_crystal"], sub_orb)
    # Delicate burnished-gold polar crown finials & 6 carved bronze astrolabe nodes around the base
    add_cyl(g["burnished_gold"], (ox, oy + 0.047, oz), (ox, oy + 0.056, oz), 0.008, 0.002, segs=24)
    add_cyl(g["burnished_gold"], (ox, oy - 0.039, oz), (ox, oy - 0.048, oz), 0.008, 0.002, segs=24)
    for k in range(6):
        a = 2.0 * math.pi * k / 6.0
        px = ox + 0.068 * math.cos(a)
        pz = oz + 0.068 * math.sin(a)
        add_box(g["bronze"], px, oy - 0.048, pz, 0.010, 0.018, 0.010, bevel=0.0025, rot_euler=(0.0, a, 0.0))
        add_box(g["burnished_gold"], px, oy - 0.028, pz, 0.0055, 0.0055, 0.0055, bevel=0.0015)
        add_box(g["seam_gold"], px, oy - 0.022, pz, 0.0025, 0.0025, 0.0025)
    # Center glare-shield miniature meridian compass spire (smooth subdivisions=3 crystal + burnished gold ring!)
    add_cyl(g["bronze"], (0.0, -0.242, -0.94), (0.0, -0.228, -0.94), 0.038, 0.028, segs=24, bevel=0.003)
    add_torus_frame(g["burnished_gold"], frame_at((0.0, -0.226, -0.94), (0, 1, 0), (0, 0, 1)), 0.032, 0.0028, major_segs=64, minor_segs=16)
    sub_mini = bmesh.new()
    bmesh.ops.create_icosphere(sub_mini, subdivisions=3, radius=0.014)
    bmesh.ops.scale(sub_mini, vec=(1.0, 1.0, 1.38), verts=sub_mini.verts)
    bmesh.ops.translate(sub_mini, vec=to_bl(0.0, -0.214, -0.94), verts=sub_mini.verts)
    merge_into(g["orb_crystal"], sub_mini)
    # Carved geometric bronze & burnished-gold chevron frieze on side consoles
    for s in (-1.0, 1.0):
        for k in range(6):
            zk = -0.72 + k * 0.11
            add_box(g["bronze"], s * 0.56, -0.435, zk, 0.068, 0.010, 0.028, bevel=0.003, rot_euler=(0.0, s * 0.25, 0.0))
            add_box(g["basalt"], s * 0.56, -0.422, zk, 0.044, 0.008, 0.014, bevel=0.002, rot_euler=(0.0, s * 0.25, 0.0))
            add_box(g["burnished_gold"], s * 0.56, -0.413, zk, 0.028, 0.003, 0.004, bevel=0.001, rot_euler=(0.0, s * 0.25, 0.0))
        # Carved bronze ribs fanning across the basalt glare-shield wings
        for k in range(5):
            t = k / 4.0
            rx = s * (0.28 + 0.58 * t)
            rz = -0.95 - 0.35 * (1.0 - t)
            add_box(g["bronze"], rx, -0.25 - 0.12 * (1.0 - t), rz, 0.018, 0.012, 0.11, bevel=0.003, rot_euler=(0.12, -s * 0.35 * t, 0.0))
            add_box(g["burnished_gold"], rx, -0.238 - 0.12 * (1.0 - t), rz, 0.005, 0.0035, 0.088, bevel=0.001, rot_euler=(0.12, -s * 0.35 * t, 0.0))
        # Monolithic carved bronze & burnished-gold arch collar clasps along the 96-segment forward arch
        for k in range(5):
            a = math.pi * (0.12 + 0.16 * k) if s > 0 else math.pi * (0.88 - 0.16 * k)
            ca, sa = math.cos(a), math.sin(a)
            ax_p = ca * (1.33 * (1.0 - 0.42 * sa) + 0.56 * 0.42 * sa)
            ay_p = -0.62 + (0.74 + 0.62) * (sa ** 0.78)
            add_box(g["bronze"], ax_p, ay_p, -1.42, 0.040, 0.015, 0.032, bevel=0.005, rot_euler=(0.0, 0.0, a))
            add_box(g["burnished_gold"], ax_p * 0.985, ay_p - 0.010, -1.39, 0.014, 0.005, 0.016, bevel=0.0015, rot_euler=(0.0, 0.0, a))

    # Sculpted bronze gravitic thrust lever on left inner console
    add_hotas_throttle(g, -0.46, -0.44, -0.56, style="runic")

    # 4. High-Segment Smooth Curved Bronze Canopy Arch (96x24 — ZERO chord faceting!) with Burnished-Gold Inlay
    r_fwd = add_bubble_arch(g["bronze"], -1.42, 1.33, 0.74, 0.56, 0.50, -0.62, radius=0.028, segs=96, tube_segs=24)
    add_bubble_arch(g["basalt"], -1.46, 1.35, 0.77, 0.58, 0.50, -0.62, radius=0.022, segs=96, tube_segs=18)
    # Specular burnished-gold inner trim rail + thin recessed glowing gold energy filament
    add_tube(g["burnished_gold"], [(p[0] * 0.980, p[1] - 0.012, p[2] + 0.018) for p in r_fwd[2:-2]], 0.0065, 0.0065, segs=16)
    add_tube(g["seam_gold"], [(p[0] * 0.972, p[1] - 0.018, p[2] + 0.024) for p in r_fwd[4:-4]], 0.0024, 0.0024, segs=8)
    # Mid & aft monolithic bronze arches
    r_mid = add_bubble_arch(g["bronze"], -0.42, 1.37, 0.78, 0.52, 0.58, -0.42, radius=0.044, segs=48, tube_segs=16)
    add_tube(g["burnished_gold"], [(p[0] * 0.97, p[1] - 0.022, p[2] + 0.022) for p in r_mid[1:-1]], 0.006, 0.006, segs=12)
    add_bubble_arch(g["basalt"], +0.58, 1.37, 0.74, 0.50, 0.58, -0.42, radius=0.052, segs=48, tube_segs=16)
    # Curved meridian canopy glass closing smoothly down to the nose sill (zero seam across viewport!)
    add_canopy_glass_dome(g["canopy_glass"], -2.75, -1.72, -0.42, 1.05, 1.36, -0.70, 0.80, 0.56, 0.50, -0.88, -0.42, segs_u=64, segs_v=32)
    # Sculpted monolithic sill rails & carved geometric chevron trim
    for s in (-1.0, 1.0):
        sill_pts = [(s * 0.98, -0.88, -2.75), (s * 1.18, -0.68, -1.75), (s * 1.34, -0.42, -0.55), (s * 1.37, -0.42, 0.60)]
        add_tube(g["basalt"], sill_pts, 0.040, 0.044, segs=12)
        add_tube(g["bronze"], [(p[0] - s * 0.024, p[1] + 0.020, p[2]) for p in sill_pts], 0.016, 0.016, segs=12)
        add_tube(g["burnished_gold"], [(p[0] - s * 0.036, p[1] + 0.016, p[2]) for p in sill_pts[1:]], 0.005, 0.005, segs=10)

    # 5. Monolithic Overhead Meridian Spine (z=-1.35..-0.42, y=+0.66..+0.78)
    ov_f = frame_at((0.0, 0.69, -0.88), (0.0, -0.94, 0.34), (0.0, 0.34, 0.94))
    add_box_frame(g["basalt"], ov_f, 0.0, 0.0, -0.028, 0.24, 0.42, 0.032, bevel=0.014)
    add_box_frame(g["bronze"], ov_f, 0.0, 0.0, 0.006, 0.16, 0.38, 0.008, bevel=0.004)
    for s in (-1.0, 1.0):
        add_box_frame(g["burnished_gold"], ov_f, s * 0.175, 0.0, 0.006, 0.006, 0.36, 0.004, bevel=0.001)
        add_box_frame(g["lamp_cabin"], ov_f, s * 0.22, 0.0, 0.0, 0.012, 0.24, 0.005)
    for k in range(5):
        yk = -0.24 + k * 0.12
        add_box_frame(g["basalt"], ov_f, 0.0, yk, 0.014, 0.045, 0.024, 0.006, bevel=0.004)
        add_box_frame(g["seam_cyan"], ov_f, 0.0, yk, 0.020, 0.026, 0.004, 0.002)

    specs = [
        ("basalt", 1.1, 0.50, 0.96, 1.0, 38.0, False),
        ("bronze", 0.9, 0.52, 0.96, 1.3, 55.0, False),
        ("burnished_gold", 0.8, 0.54, 0.98, 1.1, 60.0, False),
        ("throttle_bronze", 0.6, 0.52, 0.96, 1.2, 42.0, False),
        ("throttle_grip", 0.5, 0.46, 0.90, 0.5, 46.0, False),
        ("seam_gold", 1.0, 0.50, 1.0, 0.0, 50.0, False),
        ("seam_cyan", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("lamp_cabin", 1.0, 0.50, 1.0, 0.0, 0.0, False),
        ("orb_crystal", 1.0, 0.50, 1.0, 0.0, 68.0, False),
        ("screen", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("key_legend", 1.0, 0.50, 1.0, 0.0, 0.0, True),
        ("canopy_glass", 1.0, 0.50, 1.0, 0.0, 80.0, True),
    ]
    for key, tile_m, tone, ao, wear, sm, keep_uv in specs:
        finalize_mesh_obj(f"cockpit_runic_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear,
                          smooth_angle_deg=sm, preserve_uv=keep_uv)
    for k, bm in g.items():
        if bm.is_valid:
            bm.free()
    return export_glb(out_path)


# =============================================================================
# 7. VERTEX COLOR CURVATURE / CAVITY AO BAKING & EXPORT
# =============================================================================
def finalize_mesh_obj(name, bm, mat, tile_m=1.0, block_tone=0.5, base_ao=1.0,
                      edge_wear_boost=1.0, smooth_angle_deg=30.0, preserve_uv=False):
    if len(bm.verts) == 0 or len(bm.faces) == 0:
        bm.free()
        return None
    if not preserve_uv:
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    if smooth_angle_deg > 0.0 and not preserve_uv:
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
    if not preserve_uv:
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
            angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.35)) if curv > 0.0002 else 0.0
            ridge_wear = max(0.0, min(1.0, curv * 24.0))
            vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.65) * edge_wear_boost))
            vert_cav[v.index] = 1.0 - max(0.0, min(0.42, -curv * 20.0))

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        fc = f.calc_center_median()
        panel_hash = math.sin(math.floor(fc.x * 2.5) * 12.9898 + math.floor(fc.y * 2.5) * 78.233 + math.floor(fc.z * 2.5) * 37.719) * 43758.5453
        panel_var = (panel_hash - math.floor(panel_hash)) - 0.5
        for loop in f.loops:
            if not preserve_uv:
                p = loop.vert.co
                if ax >= ay and ax >= az:
                    u, v_coord = p.y / tile_m, p.z / tile_m
                elif ay >= ax and ay >= az:
                    u, v_coord = p.x / tile_m, p.z / tile_m
                else:
                    u, v_coord = p.x / tile_m, p.y / tile_m
                loop[uv_layer].uv = (u, v_coord)
                wear = vert_wear.get(loop.vert.index, 0.0)
                ao = base_ao * vert_cav.get(loop.vert.index, 1.0)
                if n.z < -0.35:
                    ao *= 0.80
                tone = block_tone + 0.14 * panel_var
                loop[col_layer] = (wear, max(0.32, min(1.0, ao)), max(0.10, min(0.90, tone)), 1.0)
            else:
                loop[col_layer] = (0.0, 1.0, 0.5, 1.0)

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
    print(f"  exported {os.path.basename(out_path):24s} ({tris:6,d} tris, {sz_mb:.2f} MB)")
    return tris


def main():
    argv = sys.argv
    out_dir = argv[argv.index("--") + 1] if "--" in argv and argv.index("--") + 1 < len(argv) else "assets/models"
    out_dir = os.path.abspath(out_dir)
    os.makedirs(out_dir, exist_ok=True)
    print(f"Building AAA PBR interior cockpits into {out_dir} ...")
    with tempfile.TemporaryDirectory(prefix="wx_cockpits_tex_") as tex_dir:
        generate_cockpit_textures(tex_dir)
        t_mod = build_modern_cockpit(tex_dir, os.path.join(out_dir, "cockpit_modern.glb"))
        t_cls = build_classic_cockpit(tex_dir, os.path.join(out_dir, "cockpit_classic.glb"))
        t_run = build_runic_cockpit(tex_dir, os.path.join(out_dir, "cockpit_runic.glb"))
    print(f"Done! Triangles: modern={t_mod:,d}, classic={t_cls:,d}, runic={t_run:,d}")


if __name__ == "__main__":
    main()
