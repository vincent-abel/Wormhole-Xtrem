"""Build Concept 3 — "Basalt & Gold Meridian" (Neo-Monolithic) AAA PBR Outpost Prefabs (.glb).

Generates all 12 modular outpost prefabs matching data/prefabs/build.wxprefab footprints and pivots,
in the sculptural neo-monolithic lineage of prismatic_arch.glb:
  - Carved dark volcanic basalt/slate exoskeletons & stepped plinths
  - Warm honed ivory/travertine faceted inner architectural shells
  - Brushed antique bronze mullions, brackets, edge trim & telemetry spires
  - Hairline inlaid warm-gold light seams (outpost_seam_gold) tracing architectural bevels
  - Dark bronze-framed reflective panoramic glass (outpost_glass)
  - Levitating faceted cyan-gold prismatic crystal (outpost_crystal)
  - Translucent cyan holographic display pane (outpost_holo)
  - Sculpted twisted Mediterranean olive-like tree with dense botanical foliage (outpost_foliage)
  - Embedded CC0 2K Poly Haven photographic PBR textures + COLOR_0 edge-wear / cavity-AO baking

Structural modules (ids 0..5):
  0. outpost_monolith_foundation.glb   (FoundationSlab, 8 x 8 m, plinth -1.5..0.5)
  1. outpost_monolith_wall.glb         (WallSolid, 8 x 0.5 x 4 m)
  2. outpost_monolith_wall_window.glb  (WallWindow, 8 x 0.5 x 4 m)
  3. outpost_monolith_pillar.glb       (Pillar, 1 x 1 x 4 m)
  4. outpost_monolith_roof.glb         (RoofDeck, 8 x 8 x 0.4 m)
  5. outpost_monolith_ramp.glb         (Ramp, 4 x 8 x 4 m)

Hero structures (ids 6..9, ~20k-38k tris each):
  6. outpost_monolith_habitat.glb      (HabitatPod, 10 x 10 x 4.6 m hexagonal cantilevered pavilion)
  7. outpost_monolith_watchtower.glb   (WatchTower, 6 x 6 x 21.8 m sweeping stepped monolith)
  8. outpost_monolith_landingpad.glb   (LandingPad, 32 x 32 x 1 m stepped octagonal basalt/gold deck)
  9. outpost_monolith_beacon.glb       (BeaconPylon, 2.5 x 2.5 x 12.2 m split-monolith basalt obelisk)

Utility & Decor (ids 10..11):
 10. outpost_monolith_signboard.glb    (SignBoard, 6 x 0.5 x 3 m basalt/bronze holo console)
 11. outpost_monolith_planter.glb      (ParkPlanter, 6 x 6 x 5.5 m octagonal basalt planter + olive tree)

Usage:
  /usr/bin/blender --background --python tools/build_outpost_monolith.py -- [out_dir]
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
            headers={"User-Agent": "wormhole-xtrem-monolith-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-monolith-builder"})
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


def generate_monolith_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures (reusing 2K Poly Haven cache)."""
    n = 1024
    micro = fnoise(n, 0.55, 901, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 902)
    grit = fnoise(n, 0.35, 921, kmax=n * 0.45)

    # 1. Carved dark volcanic basalt (dark_rock + rock_face_03) — prismatic_arch lineage
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    ph_rk = fetch_polyhaven_maps("rock_face_03", ("Diffuse", "nor_gl", "arm"), "2k")
    c1 = fnoise(n, 1.25, 906)
    crack = sstep(-np.abs(c1 + 0.18 * grit), -0.036, -0.006) * sstep(fnoise(n, 1.4, 909), -0.30, 0.60)
    crack_n = height_to_normal_f32(-0.85 * crack + 0.10 * grit, 1.6)
    if ph_bas is not None:
        diff1 = load_img_f32(ph_bas["Diffuse"], n)
        arm1 = load_img_f32(ph_bas["arm"], n)
        nrm1 = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        ln1 = luma_norm(diff1)
        if ph_rk is not None:
            diff2 = np.tile(load_img_f32(ph_rk["Diffuse"], n // 2), (2, 2, 1))
            arm2 = np.tile(load_img_f32(ph_rk["arm"], n // 2), (2, 2, 1))
            nrm2 = np.tile(load_img_f32(ph_rk["nor_gl"], n // 2) * 2.0 - 1.0, (2, 2, 1))
            ln = np.clip(ln1 * 0.72 + luma_norm(diff2) * 0.28, 0.0, 1.0)
            ao = np.clip(arm1[..., 0] * 0.74 + arm2[..., 0] * 0.26, 0.32, 1.0)
            nrm_base = blend_normals_rnm(nrm1 * np.array([0.78, 0.78, 1.0], dtype=np.float32),
                                         nrm2 * np.array([0.45, 0.45, 1.0], dtype=np.float32), 0.55)
        else:
            ln = ln1
            ao = np.clip(arm1[..., 0], 0.34, 1.0)
            nrm_base = nrm1 * np.array([0.80, 0.80, 1.0], dtype=np.float32)
        col = mix((0.11, 0.116, 0.128), (0.27, 0.278, 0.292), sstep(ln, 0.08, 0.90))
        col = mix(col, (0.38, 0.385, 0.395), sstep(ln, 0.72, 0.98) * 0.45)
        col *= (0.72 + 0.28 * ao)[..., None] * (1.0 - 0.35 * crack)[..., None]
        rough = np.clip(0.50 + 0.30 * arm1[..., 1] + 0.10 * (1.0 - ao) + 0.08 * crack, 0.42, 0.92)
        nrm_u8 = to8(blend_normals_rnm(nrm_base, crack_n, 0.40) * 0.5 + 0.5)
    else:
        col = mix((0.11, 0.12, 0.135), (0.24, 0.25, 0.27), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.66 + 0.10 * np.tanh(-grit), 0.46, 0.88)
        nrm_u8 = to8(blend_normals_rnm(height_to_normal_f32(0.14 * subtle, 1.6), crack_n, 0.45) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "basalt_normal.jpg"))

    # 2. Honed dark slate deck pavers (slate_floor_02)
    ph_sl = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_sl is not None:
        diff = load_img_f32(ph_sl["Diffuse"], n)
        arm = load_img_f32(ph_sl["arm"], n)
        nrm = load_img_f32(ph_sl["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        sl_col = mix((0.13, 0.14, 0.158), (0.26, 0.275, 0.298), sstep(ln, 0.08, 0.92))
        sl_col *= (0.76 + 0.24 * ao)[..., None] * (0.97 + 0.03 * np.tanh(grit))[..., None]
        sl_rough = np.clip(0.46 + 0.28 * arm[..., 1] + 0.08 * (1.0 - ao), 0.38, 0.86)
        sl_nrm = to8(blend_normals_rnm(nrm * np.array([0.74, 0.74, 1.0], dtype=np.float32),
                                       height_to_normal_f32(0.08 * grit, 1.3), 0.30) * 0.5 + 0.5)
    else:
        sl_col = mix((0.13, 0.145, 0.165), (0.25, 0.265, 0.29), sstep(grit, -1.2, 1.2))
        sl_rough = np.clip(0.62 + 0.10 * np.tanh(-grit), 0.44, 0.86)
        sl_nrm = to8(height_to_normal_f32(0.14 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(sl_col, 0.0, 1.0)), os.path.join(tex_dir, "slate_albedo.jpg"))
    save_gray(sl_rough, os.path.join(tex_dir, "slate_rough.png"))
    save_rgb(sl_nrm, os.path.join(tex_dir, "slate_normal.jpg"))

    # 3. Warm honed ivory / travertine composite stone (marble_01 + concrete_floor_painted)
    ph_mb = fetch_polyhaven_maps("marble_01", ("Diffuse", "nor_gl", "arm"), "2k")
    ph_cp = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    strata = fnoise(n, 1.25, 915, ax=0.35, ay=2.4)
    if ph_cp is not None:
        diff_c = load_img_f32(ph_cp["Diffuse"], n)
        arm_c = load_img_f32(ph_cp["arm"], n)
        nrm_c = load_img_f32(ph_cp["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff_c)
        if ph_mb is not None:
            ln_m = luma_norm(load_img_f32(ph_mb["Diffuse"], n))
            ln = np.clip(ln * 0.62 + ln_m * 0.38, 0.0, 1.0)
        ao = np.clip(arm_c[..., 0], 0.54, 1.0)
        t_iv = sstep(ln * 0.68 + 0.32 * (0.5 + 0.22 * strata), 0.10, 0.90)
        iv_col = mix((0.62, 0.585, 0.515), (0.835, 0.80, 0.725), t_iv)
        iv_col *= (0.86 + 0.14 * ao)[..., None] * (1.0 + 0.02 * micro)[..., None]
        iv_rough = np.clip(0.30 + 0.22 * arm_c[..., 1] + 0.05 * (1.0 - ao), 0.24, 0.56)
        iv_nrm = to8(blend_normals_rnm(nrm_c * np.array([0.38, 0.38, 1.0], dtype=np.float32),
                                       height_to_normal_f32(0.06 * strata + 0.04 * micro, 1.0), 0.38) * 0.5 + 0.5)
    else:
        t_iv = sstep(0.6 * subtle + 0.4 * strata, -1.2, 1.2)
        iv_col = mix((0.64, 0.60, 0.53), (0.83, 0.795, 0.72), t_iv)
        iv_rough = np.clip(0.36 + 0.08 * np.tanh(-strata), 0.26, 0.52)
        iv_nrm = to8(height_to_normal_f32(0.08 * strata + 0.05 * micro, 1.1) * 0.5 + 0.5)
    save_rgb(to8(np.clip(iv_col, 0.0, 1.0)), os.path.join(tex_dir, "ivory_albedo.jpg"))
    save_gray(iv_rough, os.path.join(tex_dir, "ivory_rough.png"))
    save_rgb(iv_nrm, os.path.join(tex_dir, "ivory_normal.jpg"))

    # 4. Brushed antique bronze & dark smoked titanium (metal_plate_02)
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 911, ax=0.18, ay=3.6)
    brush_n = height_to_normal_f32(brush * 0.09, 1.4)
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        br_col = mix((0.25, 0.195, 0.125), (0.50, 0.395, 0.245), ln)
        br_rough = np.clip(0.22 + 0.20 * arm[..., 1], 0.18, 0.44)
        ti_col = mix((0.12, 0.125, 0.138), (0.24, 0.25, 0.27), ln)
        ti_rough = np.clip(0.26 + 0.22 * arm[..., 1], 0.20, 0.48)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.70, 0.70, 1.0], dtype=np.float32), brush_n, 0.40) * 0.5 + 0.5)
    else:
        t = sstep(brush, -1.0, 1.0)
        br_col = mix((0.25, 0.195, 0.125), (0.48, 0.38, 0.24), t)
        br_rough = np.clip(0.26 + 0.08 * np.tanh(brush), 0.18, 0.42)
        ti_col = mix((0.12, 0.125, 0.14), (0.24, 0.25, 0.27), t)
        ti_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.46)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
    for prefix, c, r in (("bronze", br_col, br_rough), ("titanium", ti_col, ti_rough)):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.jpg"))

    # 5. Gnarled olive-tree bark (silvery-grey-brown furrowed bark)
    sn = 512
    furrow = fnoise(sn, 1.15, 931, ax=3.8, ay=0.32)
    bark_micro = fnoise(sn, 0.55, 932, ax=1.5, ay=0.8)
    if ph_rk is not None:
        rk_d = load_img_f32(ph_rk["Diffuse"], sn)
        rk_n = load_img_f32(ph_rk["nor_gl"], sn) * 2.0 - 1.0
        ln = luma_norm(rk_d)
        t_b = sstep(0.55 * ln + 0.45 * (0.5 + 0.28 * furrow), 0.12, 0.88)
        bark_col = mix((0.14, 0.125, 0.105), (0.34, 0.31, 0.265), t_b)
        bark_nrm = to8(blend_normals_rnm(rk_n * np.array([0.65, 0.65, 1.0], dtype=np.float32),
                                         height_to_normal_f32(0.26 * furrow + 0.08 * bark_micro, 2.5), 0.75) * 0.5 + 0.5)
    else:
        t_b = sstep(furrow, -1.2, 1.2)
        bark_col = mix((0.14, 0.125, 0.105), (0.33, 0.30, 0.26), t_b)
        bark_nrm = to8(height_to_normal_f32(0.28 * furrow + 0.10 * bark_micro, 2.6) * 0.5 + 0.5)
    bark_rough = np.clip(0.82 + 0.10 * np.tanh(-furrow), 0.70, 0.96)
    save_rgb(to8(np.clip(bark_col, 0.0, 1.0)), os.path.join(tex_dir, "bark_albedo.jpg"))
    save_gray(bark_rough, os.path.join(tex_dir, "bark_rough.png"))
    save_rgb(bark_nrm, os.path.join(tex_dir, "bark_normal.jpg"))

    # 6. Dark garden soil / mulch bed
    soil_n = fnoise(sn, 0.42, 941, kmax=sn * 0.42)
    soil_m = fnoise(sn, 1.25, 942)
    soil_col = mix((0.08, 0.068, 0.052), (0.18, 0.15, 0.115), sstep(0.55 * soil_n + 0.45 * soil_m, -1.2, 1.2))
    soil_rough = np.clip(0.88 + 0.08 * np.tanh(-soil_n), 0.78, 0.97)
    soil_nrm = to8(height_to_normal_f32(0.22 * soil_n + 0.14 * soil_m, 2.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(soil_col, 0.0, 1.0)), os.path.join(tex_dir, "soil_albedo.jpg"))
    save_gray(soil_rough, os.path.join(tex_dir, "soil_rough.png"))
    save_rgb(soil_nrm, os.path.join(tex_dir, "soil_normal.jpg"))

    # 7. Botanical Mediterranean olive-tree foliage (silvery-sage to deep olive green)
    yy, xx = np.mgrid[0:sn, 0:sn].astype(np.float32) / sn
    lf_m = fnoise(sn, 1.30, 951)
    lf_f = fnoise(sn, 0.55, 952, ax=2.2, ay=0.8)
    vein = np.exp(-((xx - 0.5) * 18.0) ** 2) * 0.35
    lf_col = mix((0.14, 0.21, 0.11), (0.31, 0.39, 0.23), sstep(0.65 * lf_m + 0.35 * lf_f + vein, -1.0, 1.15))
    lf_rough = np.clip(0.56 + 0.14 * np.tanh(-lf_f), 0.42, 0.76)
    lf_nrm = to8(height_to_normal_f32(0.14 * lf_f + 0.10 * vein, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(lf_col, 0.0, 1.0)), os.path.join(tex_dir, "foliage_albedo.jpg"))
    save_gray(lf_rough, os.path.join(tex_dir, "foliage_rough.png"))
    save_rgb(lf_nrm, os.path.join(tex_dir, "foliage_normal.jpg"))

    print("  generated CC0 photographic + botanical PBR texture set for Concept 3 (Basalt & Gold Meridian)")


# =============================================================================
# 2. BLENDER MATERIALS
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
        "basalt": make_pbr_mat("outpost_basalt", tex_dir, "basalt", metallic=0.04, normal_strength=0.95),
        "slate": make_pbr_mat("outpost_slate", tex_dir, "slate", metallic=0.05, normal_strength=0.88),
        "ivory": make_pbr_mat("outpost_ivory", tex_dir, "ivory", metallic=0.04, normal_strength=0.65),
        "bronze": make_pbr_mat("outpost_bronze", tex_dir, "bronze", metallic=0.88, normal_strength=0.72),
        "titanium": make_pbr_mat("outpost_titanium", tex_dir, "titanium", metallic=0.86, normal_strength=0.78),
        "bark": make_pbr_mat("outpost_bark", tex_dir, "bark", metallic=0.0, normal_strength=0.95),
        "soil": make_pbr_mat("outpost_soil", tex_dir, "soil", metallic=0.0, normal_strength=0.90),
        "foliage": make_pbr_mat("outpost_foliage", tex_dir, "foliage", metallic=0.0, normal_strength=0.60),
        "seam_gold": make_simple_mat("outpost_seam_gold", (0.98, 0.76, 0.28), metallic=0.25, roughness=0.16,
                                     emission=(1.0, 0.78, 0.30), emission_strength=1.45),
        "glass": make_simple_mat("outpost_glass", (0.12, 0.16, 0.20), metallic=0.16, roughness=0.05),
        "crystal": make_simple_mat("outpost_crystal", (0.20, 0.76, 0.86), metallic=0.12, roughness=0.06,
                                   emission=(0.28, 0.84, 0.94), emission_strength=1.35),
        "holo": make_simple_mat("outpost_holo", (0.14, 0.72, 0.88), metallic=0.05, roughness=0.10,
                                emission=(0.24, 0.84, 0.96), emission_strength=1.15),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & SCULPTURAL NEO-MONOLITHIC BMESH PRIMITIVES
# =============================================================================
# Site / parcel coordinates: +X east, +Y up, +Z north.
# glTF export_yup=True maps Blender (bx, by, bz) -> glTF (bx, bz, -by).
# So site (x, y, z) -> Blender (x, -z, y).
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


def build_bolt_row(bm_list, p0, p1, count, radius=0.022, height=0.016, normal=(0, 1, 0)):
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


def build_frustum(cx, y0, y1, cz, r0, r1, sides=8, phase=0.0, bevel=0.02, bevel_segs=2):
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


def build_ring_tube(cx, cy, cz, r_in, r_out, half_h, sides=8, phase=0.0, bevel=0.015, bevel_segs=2):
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
                 abs(e.link_faces[0].normal.dot(e.link_faces[1].normal)) < 0.45]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_loft_profile(rings_site, bevel=0.02, bevel_segs=2, cap_ends=True):
    """Loft a closed polygon through multiple 3D rings in site coordinates with beveled edges."""
    bm = bmesh.new()
    v_rings = []
    for ring in rings_site:
        v_rings.append([bm.verts.new(S(p[0], p[1], p[2])) for p in ring])
    n_pts = len(v_rings[0])
    if cap_ends:
        bm.faces.new(list(reversed(v_rings[0])))
        bm.faces.new(v_rings[-1])
    for r in range(len(v_rings) - 1):
        for i in range(n_pts):
            j = (i + 1) % n_pts
            bm.faces.new([v_rings[r][i], v_rings[r][j], v_rings[r + 1][j], v_rings[r + 1][i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.88]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_polygon_extrude(pts_2d, origin, axis_u, axis_v, axis_n, thickness, bevel=0.02, bevel_segs=2):
    """Extrude a 2D polygon centered along axis_n by +/- thickness/2 with beveled edges."""
    orig = Vector(origin)
    u = Vector(axis_u).normalized()
    v = Vector(axis_v).normalized()
    n = Vector(axis_n).normalized()
    ht = thickness * 0.5
    r0 = [orig + u * x + v * y - n * ht for (x, y) in pts_2d]
    r1 = [orig + u * x + v * y + n * ht for (x, y) in pts_2d]
    return build_loft_profile([r0, r1], bevel=bevel, bevel_segs=bevel_segs, cap_ends=True)


def build_hollow_poly_extrude(outer_2d, inner_2d, origin, axis_u, axis_v, axis_n, thickness,
                              bevel=0.02, bevel_segs=2):
    """Extrude a closed hollow ring polygon (outer_2d vs inner_2d, same vertex count) along axis_n."""
    orig = Vector(origin)
    u = Vector(axis_u).normalized()
    v = Vector(axis_v).normalized()
    n = Vector(axis_n).normalized()
    ht = thickness * 0.5
    bm = bmesh.new()
    o0, o1, i0, i1 = [], [], [], []
    for (ox, oy), (ix, iy) in zip(outer_2d, inner_2d):
        po0 = orig + u * ox + v * oy - n * ht
        po1 = orig + u * ox + v * oy + n * ht
        pi0 = orig + u * ix + v * iy - n * ht
        pi1 = orig + u * ix + v * iy + n * ht
        o0.append(bm.verts.new(S(po0.x, po0.y, po0.z)))
        o1.append(bm.verts.new(S(po1.x, po1.y, po1.z)))
        i0.append(bm.verts.new(S(pi0.x, pi0.y, pi0.z)))
        i1.append(bm.verts.new(S(pi1.x, pi1.y, pi1.z)))
    cnt = len(outer_2d)
    for k in range(cnt):
        j = (k + 1) % cnt
        bm.faces.new([o0[k], o0[j], o1[j], o1[k]])
        bm.faces.new([i0[j], i0[k], i1[k], i1[j]])
        bm.faces.new([o1[k], o1[j], i1[j], i1[k]])
        bm.faces.new([i0[k], i0[j], o0[j], o0[k]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, offset_type="OFFSET",
                        segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_seam_polyline(bm_list, pts_site, width=0.032, depth=0.028, normal=(0, 0, 1)):
    """Build a crisp continuous hairline inlaid warm-gold light seam along a 3D polyline."""
    n_hint = Vector(normal).normalized()
    for i in range(len(pts_site) - 1):
        p0 = Vector(pts_site[i])
        p1 = Vector(pts_site[i + 1])
        d = p1 - p0
        if d.length < 1e-4:
            continue
        ax = d.normalized()
        az = n_hint - ax * n_hint.dot(ax)
        if az.length < 1e-4:
            ref = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
            az = ref - ax * ref.dot(ax)
        az.normalize()
        ay = az.cross(ax).normalized()
        mid = (p0 + p1) * 0.5
        bm_list.append(build_chamfer_box(mid, ax, ay, az, (d.length * 0.5 + width * 0.45, width * 0.5, depth * 0.5),
                                         bevel_offset=min(width, depth) * 0.16, segments=1))


def build_strut(p0, p1, radius, sides=10):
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
            u = prev_u - t * prev_u.dot(t)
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


def build_faceted_crystal(center, rx, rz, y_bot, y_mid_lo, y_mid_hi, y_top, sides=8, bevel=0.012):
    """Double-terminated elongated prismatic crystal with chamfered facets."""
    cx, _, cz = center
    bm = bmesh.new()
    v_bot = bm.verts.new(S(cx, y_bot, cz))
    v_top = bm.verts.new(S(cx, y_top, cz))
    r_lo, r_hi = [], []
    for i in range(sides):
        a = 2.0 * math.pi * i / sides + math.pi / sides
        ca, sa = math.cos(a), math.sin(a)
        asym = 1.0 + 0.08 * math.sin(a * 3.0)
        r_lo.append(bm.verts.new(S(cx + ca * rx * 0.90 * asym, y_mid_lo, cz + sa * rz * 0.90 * asym)))
        r_hi.append(bm.verts.new(S(cx + ca * rx * 1.04 * asym, y_mid_hi, cz + sa * rz * 1.04 * asym)))
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([v_bot, r_lo[j], r_lo[i]])
        bm.faces.new([r_lo[i], r_lo[j], r_hi[j], r_hi[i]])
        bm.faces.new([r_hi[i], r_hi[j], v_top])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, offset_type="OFFSET",
                        segments=2, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_dish(center_site, aim_dir, radius, depth, rings=6, segs=20):
    """Parabolic bronze telemetry dish oriented along aim_dir."""
    bm = bmesh.new()
    c = Vector(center_site)
    ax = Vector(aim_dir).normalized()
    ref = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
    u = ax.cross(ref).normalized()
    v = ax.cross(u).normalized()
    thick = 0.036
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


def subdivide_carved_basalt(bm, cuts=2, relief=0.008, seed=17):
    """Subdivide monolith stone geometry and apply subtle carved volcanic facet micro-relief."""
    bmesh.ops.subdivide_edges(bm, edges=list(bm.edges), cuts=cuts, use_grid_fill=True)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()
    if relief > 0.0:
        for v in bm.verts:
            p = v.co
            h = (math.sin(p.x * 5.3 + seed) * math.cos(p.z * 3.7 - seed * 0.7) * 0.6
                 + math.sin(p.y * 7.1 + p.z * 6.2) * 0.4)
            v.co += v.normal * (relief * h)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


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
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=34.0,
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
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.35)) if curv > 0.0003 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 20.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.65) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.42, -curv * 18.0))

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            p = loop.vert.co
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
                wear = top_f * 0.55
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


def emit_groups(groups, mats, prefix="monolith"):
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
    print(f"  exported {os.path.basename(out_path):36s} ({tris:6,d} tris, {sz_mb:.2f} MB)")
    return tris


# =============================================================================
# 4. STRUCTURAL MODULES (ids 0..5) — NEO-MONOLITHIC BASALT, IVORY & GOLD SEAMS
# =============================================================================
def build_foundation_slab(mats):
    """id 0 FoundationSlab: 8 x 8 m (halfW=4, halfD=4), stepped basalt plinth -1.5..0.5, flush slate deck."""
    basalt, slate, bronze, titanium, seam_gold = [], [], [], [], []

    # Stepped chamfered dark-basalt plinth (-1.50 .. 0.16)
    basalt.append(build_chamfer_rect_prism(0, -1.50, -0.35, 0, 4.04, 4.04, 4.02, 4.02, 0.28, 0.24, bevel=0.03))
    basalt.append(build_chamfer_rect_prism(0, -0.35, 0.18, 0, 4.00, 4.00, 3.96, 3.96, 0.22, 0.20, bevel=0.028))

    # Sculpted basalt buttress blocks along perimeter
    for side in (-1, 1):
        for off in (-2.7, -0.9, 0.9, 2.7):
            basalt.append(build_box(off, -0.45, side * 3.98, 0.26, 0.58, 0.09, bevel=0.022))
            basalt.append(build_box(side * 3.98, -0.45, off, 0.09, 0.58, 0.26, bevel=0.022))

    # Recessed dark metal reveal channel + hairline inlaid warm-gold perimeter seam
    titanium.append(build_box(0, 0.22, 0, 3.90, 0.06, 3.90, bevel=0.012))
    for s in (-1, 1):
        seam_gold.append(build_box(0, 0.23, s * 3.95, 3.68, 0.018, 0.016, bevel=0.004, segs=1))
        seam_gold.append(build_box(s * 3.95, 0.23, 0, 0.016, 0.018, 3.68, bevel=0.004, segs=1))

    # 4x4 interlocking beveled dark-slate paver tiles flush at y=0.50
    for ix in range(4):
        for iz in range(4):
            tx = -2.97 + ix * 1.98
            tz = -2.97 + iz * 1.98
            slate.append(build_box(tx, 0.37, tz, 0.96, 0.13, 0.96, bevel=0.024, segs=2))

    # Brushed antique bronze perimeter coping fascia & corner tie-down plates
    for s in (-1, 1):
        bronze.append(build_box(0, 0.42, s * 3.94, 3.84, 0.075, 0.055, bevel=0.016))
        bronze.append(build_box(s * 3.94, 0.42, 0, 0.055, 0.075, 3.84, bevel=0.016))
    for sx in (-1, 1):
        for sz in (-1, 1):
            bronze.append(build_box(sx * 3.74, 0.485, sz * 3.74, 0.24, 0.022, 0.24, bevel=0.01))
            build_bolt_row(bronze, (sx * 3.62, 0.505, sz * 3.62), (sx * 3.84, 0.505, sz * 3.84), 2, 0.024, 0.014)

    # Flush inlaid gold deck border lines (y=0.498)
    for s in (-1, 1):
        seam_gold.append(build_box(0, 0.498, s * 3.62, 3.62, 0.008, 0.018, bevel=0.002, segs=1))
        seam_gold.append(build_box(s * 3.62, 0.498, 0, 0.018, 0.008, 3.62, bevel=0.002, segs=1))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.92, -1.5, 1.0, 32.0),
        "slate": (slate, 2.2, 0.48, 0.95, 0.18, 0.9, 32.0),
        "bronze": (bronze, 1.5, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.8, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_foundation")


def build_wall_solid(mats):
    """id 1 WallSolid: 8 x 0.5 x 4 m faceted basalt & honed-ivory monolithic wall with inlaid gold seams."""
    basalt, ivory, bronze, titanium, seam_gold = [], [], [], [], []

    # Heavy chamfered dark-basalt plinth base & cornice cap
    basalt.append(build_box(0, 0.24, 0, 4.00, 0.24, 0.29, bevel=0.03))
    basalt.append(build_box(0, 3.82, 0, 4.00, 0.18, 0.28, bevel=0.028))

    # 3 sculpted dark-basalt vertical buttress pilasters (outer edges + center)
    for px in (-3.62, 0.0, 3.62):
        rings = [
            [(px - 0.36, 0.42, -0.30), (px + 0.36, 0.42, -0.30), (px + 0.36, 0.42, 0.30), (px - 0.36, 0.42, 0.30)],
            [(px - 0.32, 3.68, -0.27), (px + 0.32, 3.68, -0.27), (px + 0.32, 3.68, 0.27), (px - 0.32, 3.68, 0.27)],
        ]
        basalt.append(build_loft_profile(rings, bevel=0.025, bevel_segs=2))
        for sz in (-1, 1):
            bronze.append(build_box(px, 2.05, sz * 0.29, 0.09, 1.56, 0.022, bevel=0.008))
            seam_gold.append(build_box(px, 2.05, sz * 0.305, 0.018, 1.48, 0.010, bevel=0.003, segs=1))

    # Recessed warm honed-ivory faceted monolith wall bays (left & right of center pilaster)
    for bx in (-1.81, 1.81):
        ivory.append(build_box(bx, 2.06, 0, 1.44, 1.58, 0.22, bevel=0.025))
        # Horizontal recessed basalt reveal courses + bronze trim
        for cy in (1.28, 2.84):
            titanium.append(build_box(bx, cy, 0, 1.46, 0.045, 0.235, bevel=0.008))
            for sz in (-1, 1):
                bronze.append(build_box(bx, cy + 0.05, sz * 0.23, 1.42, 0.016, 0.015, bevel=0.004, segs=1))
        # Central faceted ivory relief panel on each bay
        for sz in (-1, 1):
            ivory.append(build_box(bx, 2.06, sz * 0.225, 1.18, 0.62, 0.035, bevel=0.02))
            bronze.append(build_box(bx, 2.06, sz * 0.252, 0.028, 0.56, 0.015, bevel=0.005, segs=1))

    # Top & bottom inlaid bronze + gold cornice lines
    for sz in (-1, 1):
        bronze.append(build_box(0, 3.65, sz * 0.285, 3.92, 0.032, 0.022, bevel=0.006))
        seam_gold.append(build_box(0, 3.65, sz * 0.300, 3.84, 0.014, 0.010, bevel=0.003, segs=1))
        bronze.append(build_box(0, 0.46, sz * 0.295, 3.92, 0.032, 0.022, bevel=0.006))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, 0.0, 1.0, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.95, 0.4, 0.85, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.8, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_wall")


def build_wall_window(mats):
    """id 2 WallWindow: 8 x 0.5 x 4 m basalt/ivory flank piers + deep-set bronze-framed glass window."""
    basalt, ivory, bronze, titanium, seam_gold, glass = [], [], [], [], [], []

    # Heavy basalt plinth sill & top cornice lintel
    basalt.append(build_box(0, 0.46, 0, 4.00, 0.46, 0.28, bevel=0.028))
    basalt.append(build_box(0, 3.62, 0, 4.00, 0.38, 0.28, bevel=0.028))

    # Left & right faceted basalt + ivory flank piers
    for sx in (-1, 1):
        basalt.append(build_box(sx * 3.12, 2.04, 0, 0.88, 1.18, 0.26, bevel=0.025))
        ivory.append(build_box(sx * 3.12, 2.04, 0, 0.62, 1.02, 0.28, bevel=0.022))
        for sz in (-1, 1):
            bronze.append(build_box(sx * 2.28, 2.04, sz * 0.26, 0.07, 1.16, 0.04, bevel=0.01))
            seam_gold.append(build_box(sx * 3.62, 2.04, sz * 0.27, 0.018, 1.10, 0.012, bevel=0.003, segs=1))

    # Deep bronze-framed trapezoidal/chamfered window surround (x=-2.22..2.22, y=0.92..3.22)
    bronze.append(build_box(0, 0.95, 0, 2.26, 0.065, 0.29, bevel=0.015))
    bronze.append(build_box(0, 3.20, 0, 2.26, 0.065, 0.29, bevel=0.015))
    for mx in (-1.10, 0.0, 1.10):
        bronze.append(build_box(mx, 2.075, 0, 0.055, 1.10, 0.18, bevel=0.012))
    # Horizontal transom bar + subtle gold accent on sill & lintel
    titanium.append(build_box(0, 2.52, 0, 2.20, 0.036, 0.14, bevel=0.008))
    for sz in (-1, 1):
        seam_gold.append(build_box(0, 0.92, sz * 0.295, 2.20, 0.014, 0.010, bevel=0.003, segs=1))
        seam_gold.append(build_box(0, 3.23, sz * 0.295, 2.20, 0.014, 0.010, bevel=0.003, segs=1))

    # Recessed dark reflective architectural glass pane
    glass.append(build_box(0, 2.075, 0, 2.20, 1.08, 0.045, bevel=0.006, segs=1))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, 0.0, 1.0, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.95, 0.8, 0.85, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.8, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_wall_window")


def build_pillar(mats):
    """id 3 Pillar: 1 x 1 x 4 m faceted octagonal basalt & ivory monolith column with gold seams."""
    basalt, ivory, bronze, seam_gold = [], [], [], []

    # Stepped octagonal dark-basalt plinth base (y=0..0.46)
    basalt.append(build_frustum(0, 0.0, 0.22, 0, 0.64, 0.60, sides=8, phase=math.pi / 8.0, bevel=0.022))
    basalt.append(build_frustum(0, 0.22, 0.46, 0, 0.58, 0.50, sides=8, phase=math.pi / 8.0, bevel=0.02))
    bronze.append(build_ring_tube(0, 0.48, 0, 0.44, 0.52, 0.032, sides=8, phase=math.pi / 8.0, bevel=0.008))

    # Central faceted octagonal honed-ivory core shaft (y=0.46..3.54)
    ivory.append(build_frustum(0, 0.46, 3.54, 0, 0.43, 0.41, sides=8, phase=math.pi / 8.0, bevel=0.016))

    # 4 heavy carved dark-basalt vertical armor fins + inlaid warm-gold hairline seams
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        basalt.append(build_chamfer_box((ca * 0.42, 2.00, sa * 0.42), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.085, 1.50, 0.14), 0.018, 2))
        seam_gold.append(build_chamfer_box((ca * 0.505, 2.00, sa * 0.505), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                           (0.010, 1.42, 0.016), 0.003, 1))

    # Mid-height bronze collar + stepped monolithic capital (y=3.54..4.00)
    bronze.append(build_ring_tube(0, 2.00, 0, 0.42, 0.51, 0.045, sides=8, phase=math.pi / 8.0, bevel=0.01))
    bronze.append(build_ring_tube(0, 3.54, 0, 0.42, 0.53, 0.036, sides=8, phase=math.pi / 8.0, bevel=0.008))
    basalt.append(build_frustum(0, 3.58, 3.82, 0, 0.52, 0.60, sides=8, phase=math.pi / 8.0, bevel=0.02))
    basalt.append(build_frustum(0, 3.82, 4.00, 0, 0.60, 0.60, sides=8, phase=math.pi / 8.0, bevel=0.02))

    emit_groups({
        "basalt": (basalt, 2.0, 0.44, 0.90, 0.0, 1.0, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.95, 0.46, 0.85, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_pillar")


def build_roof_deck(mats):
    """id 4 RoofDeck: 8 x 8 x 0.4 m chamfered basalt cornice fascia, slate/ivory roof deck & gold seams."""
    basalt, slate, ivory, bronze, seam_gold = [], [], [], [], []

    # Main chamfered basalt cornice slab (y=0.0..0.32)
    basalt.append(build_chamfer_rect_prism(0, 0.0, 0.30, 0, 4.00, 4.00, 3.94, 3.94, 0.24, 0.22, bevel=0.028))

    # Perimeter bronze trim & inlaid warm-gold fascia reveal
    for s in (-1, 1):
        bronze.append(build_box(0, 0.26, s * 3.96, 3.74, 0.035, 0.035, bevel=0.008))
        bronze.append(build_box(s * 3.96, 0.26, 0, 0.035, 0.035, 3.74, bevel=0.008))
        seam_gold.append(build_box(0, 0.16, s * 3.99, 3.62, 0.014, 0.010, bevel=0.003, segs=1))
        seam_gold.append(build_box(s * 3.99, 0.16, 0, 0.010, 0.014, 3.62, bevel=0.003, segs=1))

    # Recessed dark-slate & ivory faceted roof deck tiles (y=0.30..0.40)
    for ix in (-1, 1):
        for iz in (-1, 1):
            slate.append(build_box(ix * 1.92, 0.35, iz * 1.92, 1.80, 0.05, 1.80, bevel=0.018))
            ivory.append(build_box(ix * 1.92, 0.38, iz * 1.92, 1.25, 0.025, 1.25, bevel=0.015))

    # Central octagonal bronze vent / meridian emblem cap
    bronze.append(build_frustum(0, 0.30, 0.40, 0, 0.92, 0.84, sides=8, phase=math.pi / 8.0, bevel=0.016))
    seam_gold.append(build_ring_tube(0, 0.395, 0, 0.68, 0.72, 0.010, sides=8, phase=math.pi / 8.0, bevel=0.003, bevel_segs=1))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.92, 0.0, 1.0, 32.0),
        "slate": (slate, 2.2, 0.48, 0.95, None, 0.9, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.96, None, 0.85, 32.0),
        "bronze": (bronze, 1.5, 0.54, 0.94, None, 1.05, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_roof")


def build_ramp(mats):
    """id 5 Ramp: 4 x 8 x 4 m grand stepped monolithic basalt & bronze staircase."""
    basalt, slate, bronze, seam_gold = [], [], [], []

    # 8 grand monolithic basalt steps rising from z=-4..+4, y=0..4 (exact match to build.wxprefab)
    for i in range(8):
        z_c = -3.5 + i * 1.0
        y_top = (i + 1) * 0.5
        # Solid stepped basalt core underneath
        basalt.append(build_box(0, y_top * 0.5, z_c, 1.88, y_top * 0.5, 0.50, bevel=0.022))
        # Dark slate chamfered tread slab on top
        slate.append(build_box(0, y_top - 0.04, z_c, 1.84, 0.045, 0.49, bevel=0.014))
        # Brushed bronze step nosing + subtle inlaid warm-gold riser strip
        bronze.append(build_box(0, y_top - 0.025, z_c - 0.485, 1.82, 0.025, 0.025, bevel=0.006, segs=1))
        seam_gold.append(build_box(0, y_top - 0.07, z_c - 0.502, 1.72, 0.012, 0.008, bevel=0.002, segs=1))

    # Heavy sloped faceted dark-basalt cheek walls / parapets on both sides (x = +/- 1.92)
    for sx in (-1, 1):
        cx = sx * 1.92
        cheek_pts = [
            (-4.0, 0.0), (4.0, 0.0), (4.0, 4.22), (3.3, 4.22), (-4.0, 0.62)
        ]
        basalt.append(build_polygon_extrude(cheek_pts, (cx, 0, 0), (0, 0, 1), (0, 1, 0), (1, 0, 0),
                                            0.26, bevel=0.025, bevel_segs=2))
        # Brushed bronze sloped top handrail cap + inlaid gold seam along outer cheek face
        p0 = Vector((cx, 0.65, -3.96))
        p1 = Vector((cx, 4.25, 3.32))
        d = p1 - p0
        ax = d.normalized()
        az = Vector((0, 1, 0))
        ay = az.cross(ax).normalized()
        az = ax.cross(ay).normalized()
        bronze.append(build_chamfer_box((p0 + p1) * 0.5, ax, ay, az, (d.length * 0.5, 0.14, 0.045), 0.012, 2))
        seam_gold.append(build_chamfer_box((p0 + p1) * 0.5 + Vector((sx * 0.135, -0.18, 0)),
                                           ax, ay, az, (d.length * 0.48, 0.010, 0.016), 0.003, 1))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, 0.0, 1.0, 32.0),
        "slate": (slate, 2.0, 0.48, 0.94, None, 0.9, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_ramp")


# =============================================================================
# 5. HERO 1: HEXAGONAL CANTILEVERED PAVILION HABITAT (id 6, ~28k-38k tris)
# =============================================================================
def build_habitat_pod(mats):
    """id 6 HabitatPod: Bold faceted hexagonal cantilevered pavilion — heavy sculpted dark-basalt
    outer hexagonal frame wings wrapping warm honed-ivory faceted inner walls, recessed
    bronze-framed panoramic glass with visible interior depth, monumental entrance stairs,
    and crisp inlaid warm-gold light seams tracing the hexagonal bevels."""
    basalt, slate, ivory, bronze, titanium, seam_gold, glass = (
        [], [], [], [], [], [], []
    )

    # 1. Deep stepped dark-basalt foundation plinth (y=-1.0..0.42, ~5.15x5.15 half-extents)
    basalt.append(build_chamfer_rect_prism(0, -1.00, 0.08, 0, 5.20, 5.18, 5.14, 5.12, 0.68, 0.62, bevel=0.032))
    basalt.append(build_chamfer_rect_prism(0, 0.08, 0.42, 0, 5.06, 5.04, 4.98, 4.96, 0.58, 0.54, bevel=0.028))
    # Flush dark-slate perimeter terrace deck tiles around pavilion base (y=0.42)
    for ix in range(-2, 3):
        for iz in range(-2, 3):
            if abs(ix) == 2 or abs(iz) == 2:
                slate.append(build_box(ix * 1.92, 0.39, iz * 1.92, 0.92, 0.045, 0.92, bevel=0.015))
    # Inlaid warm-gold plinth perimeter border seam
    for s in (-1, 1):
        seam_gold.append(build_box(0, 0.10, s * 5.12, 4.45, 0.018, 0.014, bevel=0.003, segs=1))
        seam_gold.append(build_box(s * 5.14, 0.10, 0, 0.014, 0.018, 4.42, bevel=0.003, segs=1))
        bronze.append(build_box(0, 0.415, s * 4.94, 4.38, 0.025, 0.04, bevel=0.008))
        bronze.append(build_box(s * 4.96, 0.415, 0, 0.04, 0.025, 4.35, bevel=0.008))

    # 2. Heavy sculpted dark-basalt OUTER HEXAGONAL CANTILEVERED FRAME WINGS
    # Hexagonal cross-section in X-Y plane (wider at mid-height y=2.15, cantilevered outward!)
    def hex_profile(wx_bot, wx_mid, wx_top, y_bot, y_mid, y_top):
        return [
            (-wx_bot, y_bot), (wx_bot, y_bot),
            (wx_mid, y_mid), (wx_top, y_top),
            (-wx_top, y_top), (-wx_mid, y_mid),
        ]

    # 4 primary hexagonal dark-basalt exoskeleton ribs spanning Z (-4.45 .. +4.45)
    outer_hex = hex_profile(4.25, 5.18, 3.65, 0.40, 2.22, 4.58)
    inner_hex = hex_profile(3.68, 4.48, 3.12, 0.40, 2.22, 4.02)
    rib_z_specs = [
        (-4.15, 0.72),
        (-1.65, 0.62),
        (1.65, 0.62),
        (4.15, 0.72),
    ]
    for rz, rthick in rib_z_specs:
        basalt.append(build_hollow_poly_extrude(
            outer_hex, inner_hex, (0, 0, rz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
            rthick, bevel=0.032, bevel_segs=2
        ))
        # Recessed brushed-bronze inner bevel liner on each hexagonal rib
        br_out = hex_profile(3.74, 4.55, 3.18, 0.42, 2.22, 4.08)
        br_in = hex_profile(3.62, 4.42, 3.06, 0.42, 2.22, 3.96)
        bronze.append(build_hollow_poly_extrude(
            br_out, br_in, (0, 0, rz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
            rthick + 0.04, bevel=0.012, bevel_segs=1
        ))
        # Crisp hairline inlaid warm-gold light seam tracing the front & back bevel of each hex rib!
        seam_hex = hex_profile(3.96, 4.82, 3.38, 0.46, 2.22, 4.30)
        for sz in (-1, 1):
            z_face = rz + sz * (rthick * 0.5 + 0.008)
            pts_3d = [(px, py, z_face) for (px, py) in seam_hex]
            # Trace left slope -> top -> right slope -> right bottom
            build_seam_polyline(seam_gold, [pts_3d[0], pts_3d[5], pts_3d[4], pts_3d[3], pts_3d[2], pts_3d[1]],
                                width=0.036, depth=0.020, normal=(0, 0, sz))

    # Secondary cantilevered basalt hexagonal wing hoods on +/-X flanks (wrapping the side bays)
    wing_outer = hex_profile(3.85, 4.68, 3.25, 0.40, 2.22, 4.46)
    wing_inner = hex_profile(3.32, 4.06, 2.78, 0.40, 2.22, 3.94)
    for sx in (-1, 1):
        basalt.append(build_hollow_poly_extrude(
            wing_outer, wing_inner, (sx * 4.52, 0, 0), (0, 0, 1), (0, 1, 0), (1, 0, 0),
            0.56, bevel=0.028, bevel_segs=2
        ))
        w_seam = hex_profile(3.58, 4.36, 3.02, 0.46, 2.22, 4.20)
        x_face = sx * (4.52 + 0.285)
        pts_w = [(x_face, py, pz) for (pz, py) in w_seam]
        build_seam_polyline(seam_gold, [pts_w[0], pts_w[5], pts_w[4], pts_w[3], pts_w[2], pts_w[1]],
                            width=0.032, depth=0.018, normal=(sx, 0, 0))

    # Longitudinal basalt ridge beams tying the 4 hexagonal ribs across the roof & cantilevered eaves
    for sx in (-1, 1):
        basalt.append(build_box(sx * 4.78, 2.22, 0.0, 0.26, 0.28, 4.45, bevel=0.024))
        bronze.append(build_box(sx * 5.02, 2.22, 0.0, 0.04, 0.14, 4.38, bevel=0.008))
        seam_gold.append(build_box(sx * 5.06, 2.22, 0.0, 0.014, 0.024, 4.28, bevel=0.003, segs=1))
        basalt.append(build_box(sx * 3.35, 4.28, 0.0, 0.24, 0.24, 4.42, bevel=0.022))

    # 3. Warm honed-ivory FACETED INNER SHELL (lower sloped sill + upper sloped crown)
    # Lower honed-ivory chamfered plinth wall (y=0.42..1.18)
    ivory.append(build_chamfer_rect_prism(0, 0.42, 1.18, 0, 3.72, 4.18, 4.22, 4.42, 0.72, 0.85, bevel=0.025))
    # Upper honed-ivory inward-sloping faceted crown fascia (y=3.12..4.12)
    ivory.append(build_chamfer_rect_prism(0, 3.12, 4.12, 0, 4.22, 4.42, 3.28, 3.68, 0.85, 0.65, bevel=0.025))
    # Individual faceted ivory cladding panels with reveal joints on roof-slope & sill
    for sz in (-1, 1):
        for ix in (-2.2, 0.0, 2.2):
            ivory.append(build_chamfer_box((ix, 3.62, sz * 4.06), (1, 0, 0), (0, 0.82, -sz * 0.57), (0, sz * 0.57, 0.82),
                                           (0.98, 0.48, 0.06), 0.018, 2))
            bronze.append(build_box(ix, 3.14, sz * 4.36, 0.96, 0.032, 0.04, bevel=0.008))
    for sx in (-1, 1):
        for iz in (-2.4, 0.0, 2.4):
            ivory.append(build_chamfer_box((sx * 3.78, 3.62, iz), (0, 0, 1), (0, 0.82, 0), (sx, 0, 0),
                                           (1.06, 0.44, 0.06), 0.018, 2))

    # 4. Recessed dark-basalt roof deck + bronze skylight & mechanical louver bays (y=4.10..4.52)
    slate.append(build_chamfer_rect_prism(0, 4.08, 4.24, 0, 3.22, 3.62, 3.16, 3.56, 0.60, 0.58, bevel=0.02))
    # Central bronze-framed octagonal skylight dome/deck
    bronze.append(build_ring_tube(0, 4.30, 0, 1.42, 1.72, 0.09, sides=8, phase=math.pi / 8.0, bevel=0.015))
    glass.append(build_frustum(0, 4.24, 4.34, 0, 1.44, 1.38, sides=8, phase=math.pi / 8.0, bevel=0.01))
    seam_gold.append(build_ring_tube(0, 4.39, 0, 1.64, 1.69, 0.012, sides=8, phase=math.pi / 8.0, bevel=0.003, bevel_segs=1))
    # Flanking rooftop bronze louver vents
    for sz in (-2.55, 2.55):
        basalt.append(build_box(0, 4.30, sz, 1.65, 0.10, 0.52, bevel=0.018))
        for lx in (-1.2, -0.6, 0.0, 0.6, 1.2):
            bronze.append(build_box(lx, 4.39, sz, 0.22, 0.025, 0.40, bevel=0.006, segs=1))

    # 5. VISIBLE INTERIOR ARCHITECTURAL DEPTH (recessed floor, ceiling, inner columns)
    slate.append(build_box(0, 0.56, 0, 3.55, 0.14, 3.75, bevel=0.015))
    ivory.append(build_box(0, 3.25, 0, 3.45, 0.12, 3.65, bevel=0.015))
    for sx in (-1, 1):
        for sz in (-1, 1):
            basalt.append(build_box(sx * 2.15, 1.92, sz * 2.25, 0.24, 1.24, 0.24, bevel=0.02))
            seam_gold.append(build_box(sx * 2.15, 1.92, sz * 2.48, 0.022, 1.10, 0.012, bevel=0.003, segs=1))
    # Warm interior glowing architectural band at ceiling cove (visible through panoramic glass)
    seam_gold.append(build_ring_tube(0, 3.06, 0, 2.25, 2.35, 0.025, sides=8, phase=math.pi / 8.0, bevel=0.004, bevel_segs=1))

    # 6. Recessed BRONZE-FRAMED PANORAMIC GLASS WINDOWS (all 4 facades, y=1.18..3.12)
    # Front (+Z) & Rear (-Z) wrap-around glazed bays
    for sz in (-1, 1):
        z_gl = sz * 4.18
        glass.append(build_box(0, 2.15, z_gl, 3.72, 0.96, 0.045, bevel=0.005, segs=1))
        # Upper & lower heavy bronze window frames
        bronze.append(build_box(0, 1.18, z_gl + sz * 0.04, 3.82, 0.075, 0.14, bevel=0.014))
        bronze.append(build_box(0, 3.12, z_gl + sz * 0.04, 3.82, 0.075, 0.14, bevel=0.014))
        # Angled & vertical bronze mullions
        for mx in (-3.35, -2.25, -1.22, 1.22, 2.25, 3.35):
            bronze.append(build_box(mx, 2.15, z_gl + sz * 0.05, 0.062, 0.96, 0.12, bevel=0.012))
        # Mid horizontal transom bar
        titanium.append(build_box(0, 2.68, z_gl + sz * 0.03, 3.76, 0.032, 0.08, bevel=0.006))

    # Left (-X) & Right (+X) panoramic side bays
    for sx in (-1, 1):
        x_gl = sx * 4.02
        glass.append(build_box(x_gl, 2.15, 0, 0.045, 0.96, 3.68, bevel=0.005, segs=1))
        bronze.append(build_box(x_gl + sx * 0.04, 1.18, 0, 0.14, 0.075, 3.78, bevel=0.014))
        bronze.append(build_box(x_gl + sx * 0.04, 3.12, 0, 0.14, 0.075, 3.78, bevel=0.014))
        for mz in (-3.20, -2.10, -1.05, 0.0, 1.05, 2.10, 3.20):
            bronze.append(build_box(x_gl + sx * 0.05, 2.15, mz, 0.12, 0.96, 0.062, bevel=0.012))
        titanium.append(build_box(x_gl + sx * 0.03, 2.68, 0, 0.08, 0.032, 3.72, bevel=0.006))

    # 7. CHAMFERED MONUMENTAL ENTRANCE PORTAL (+Z front) + STEPPED DARK-STONE STAIRS
    portal_out = [(-1.38, 0.42), (1.38, 0.42), (1.16, 2.98), (0.72, 3.32), (-0.72, 3.32), (-1.16, 2.98)]
    portal_in = [(-1.04, 0.42), (1.04, 0.42), (0.88, 2.74), (0.56, 3.00), (-0.56, 3.00), (-0.88, 2.74)]
    basalt.append(build_hollow_poly_extrude(
        portal_out, portal_in, (0, 0, 4.52), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        0.58, bevel=0.025, bevel_segs=2
    ))
    # Bronze inner portal frame & warm-gold inlaid entrance arch seam
    p_seam = [(-1.21, 0.48), (-1.02, 2.86), (-0.64, 3.16), (0.64, 3.16), (1.02, 2.86), (1.21, 0.48)]
    build_seam_polyline(seam_gold, [(px, py, 4.82) for (px, py) in p_seam], width=0.030, depth=0.016, normal=(0, 0, 1))
    # Recessed bronze-framed double entrance doors
    titanium.append(build_box(0, 1.72, 4.34, 0.98, 1.24, 0.06, bevel=0.012))
    glass.append(build_box(-0.46, 1.78, 4.39, 0.36, 1.02, 0.025, bevel=0.005, segs=1))
    glass.append(build_box(0.46, 1.78, 4.39, 0.36, 1.02, 0.025, bevel=0.005, segs=1))
    bronze.append(build_box(0, 1.72, 4.41, 0.045, 1.22, 0.03, bevel=0.008))
    bronze.append(build_box(-0.14, 1.55, 4.44, 0.022, 0.28, 0.025, bevel=0.006, segs=1))
    bronze.append(build_box(0.14, 1.55, 4.44, 0.022, 0.28, 0.025, bevel=0.006, segs=1))

    # 5 stepped dark-stone entrance stairs (+Z, z=4.58..5.68, y=-0.10..0.42) + sloped cheek blocks
    for i in range(5):
        y_top = 0.42 - i * 0.115
        z_c = 4.68 + i * 0.23
        basalt.append(build_box(0, y_top * 0.5 - 0.12, z_c, 1.18, y_top * 0.5 + 0.12, 0.12, bevel=0.014))
        slate.append(build_box(0, y_top - 0.02, z_c, 1.15, 0.022, 0.118, bevel=0.008, segs=1))
        bronze.append(build_box(0, y_top - 0.01, z_c + 0.115, 1.14, 0.014, 0.014, bevel=0.004, segs=1))
    for sx in (-1, 1):
        cheek_pts = [(4.52, -0.24), (5.72, -0.24), (5.72, 0.08), (4.52, 0.62)]
        basalt.append(build_polygon_extrude(cheek_pts, (sx * 1.28, 0, 0), (0, 0, 1), (0, 1, 0), (1, 0, 0),
                                            0.20, bevel=0.02, bevel_segs=2))
        bronze.append(build_chamfer_box((sx * 1.28, 0.36, 5.12), (0, -0.41, 0.91), (1, 0, 0), (0, 0.91, 0.41),
                                        (0.64, 0.105, 0.028), 0.008, 1))

    # Corner machined bronze anchor brackets & bolt rows along plinth corners
    for sx in (-1, 1):
        for sz in (-1, 1):
            bronze.append(build_chamfer_box((sx * 4.82, 0.26, sz * 4.80), (sx, 0, sz), (0, 1, 0), (-sz, 0, sx),
                                            (0.18, 0.18, 0.36), 0.015, 2))
            build_bolt_row(bronze, (sx * 4.65, 0.44, sz * 4.78), (sx * 4.85, 0.44, sz * 4.58), 3, 0.022, 0.014)

    # 8. AAA ARCHITECTURAL DETAILING: Segmented basalt cladding plates, louver vents,
    #    interior modular furniture & ceiling ribs, and bronze mullion fasteners
    # Segmented beveled basalt armor cladding blocks on the 4 main hexagonal ribs
    for rz, rthick in rib_z_specs:
        for sx in (-1, 1):
            # Lower angled wing armor blocks & upper roof-slope armor blocks
            for frac, (px, py, nx, ny) in (
                (0, (sx * 4.72, 1.32, sx * 0.90, -0.44)),
                (1, (sx * 4.46, 3.38, sx * 0.78, 0.62)),
            ):
                basalt.append(build_chamfer_box((px, py, rz), (nx, ny, 0), (-ny * sx, nx * sx, 0), (0, 0, 1),
                                                (0.08, 0.56, rthick * 0.42), 0.02, 2))
                bronze.append(build_chamfer_box((px + nx * 0.075, py + ny * 0.075, rz),
                                                (nx, ny, 0), (-ny * sx, nx * sx, 0), (0, 0, 1),
                                                (0.02, 0.14, rthick * 0.44), 0.006, 1))
                build_bolt_row(bronze, (px + nx * 0.085, py + ny * 0.085, rz - rthick * 0.32),
                               (px + nx * 0.085, py + ny * 0.085, rz + rthick * 0.32), 3, 0.022, 0.014,
                               normal=(nx, ny, 0))

    # Flanking bronze mechanical louver vents on lower plinth & side wings
    for sx in (-1, 1):
        for vz in (-3.0, 0.0, 3.0):
            titanium.append(build_box(sx * 4.38, 0.78, vz, 0.12, 0.24, 0.62, bevel=0.01))
            for k in range(5):
                ly = 0.60 + k * 0.09
                bronze.append(build_box(sx * 4.48, ly, vz, 0.035, 0.018, 0.54, bevel=0.004, segs=1))

    # Interior visible architectural furniture & ceiling structural ribs
    basalt.append(build_frustum(0, 0.70, 1.38, 0, 1.15, 1.05, sides=8, phase=math.pi / 8.0, bevel=0.022))
    bronze.append(build_ring_tube(0, 1.40, 0, 0.85, 1.10, 0.035, sides=8, phase=math.pi / 8.0, bevel=0.008))
    seam_gold.append(build_ring_tube(0, 1.43, 0, 0.68, 0.74, 0.012, sides=8, phase=math.pi / 8.0, bevel=0.003, bevel_segs=1))
    # 6 interior ceiling structural bronze/basalt ribs spanning the cabin
    for iz in (-2.8, -1.4, 0.0, 1.4, 2.8):
        basalt.append(build_box(0, 3.16, iz, 3.25, 0.09, 0.11, bevel=0.015))
        bronze.append(build_box(0, 3.07, iz, 3.15, 0.022, 0.045, bevel=0.006, segs=1))
    # 4 interior cantilevered bench / workstation units near the panoramic windows
    for sx in (-1, 1):
        for sz in (-1, 1):
            basalt.append(build_box(sx * 2.75, 0.92, sz * 2.55, 0.68, 0.24, 0.42, bevel=0.018))
            ivory.append(build_box(sx * 2.75, 1.18, sz * 2.55, 0.64, 0.035, 0.38, bevel=0.01))
            bronze.append(build_box(sx * 2.75, 1.15, sz * 2.94, 0.62, 0.022, 0.022, bevel=0.005, segs=1))

    # Precision bolt rows along front/rear panoramic bronze window frames
    for sz in (-1, 1):
        build_bolt_row(bronze, (-3.6, 1.18, sz * 4.36), (3.6, 1.18, sz * 4.36), 12, 0.022, 0.014, normal=(0, 0, sz))
        build_bolt_row(bronze, (-3.6, 3.12, sz * 4.36), (3.6, 3.12, sz * 4.36), 12, 0.022, 0.014, normal=(0, 0, sz))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, -1.0, 1.05, 32.0),
        "slate": (slate, 2.2, 0.48, 0.94, 0.0, 0.9, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.95, 0.42, 0.85, 32.0),
        "bronze": (bronze, 1.5, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.8, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_habitat")


# =============================================================================
# 6. HERO 2: SWEEPING STEPPED MONOLITHIC WATCHTOWER (id 7, ~22k-32k tris)
# =============================================================================
def build_watchtower(mats):
    """id 7 WatchTower: Dramatic sweeping stepped monolithic watchtower — flared angular
    dark-basalt & ivory buttressed monolith core rising sharply to a cantilevered
    forward-jutting bronze-and-basalt observation gallery with wrap-around glass & gold
    under-trim, crowned by an asymmetric dark-stone crest & slender bronze telemetry spires."""
    basalt, slate, ivory, bronze, titanium, seam_gold, glass = (
        [], [], [], [], [], [], []
    )

    # 1. Wide stepped dark-basalt plinth base (y=-1.5..0.85, ~3.35x3.35 half-extents)
    basalt.append(build_chamfer_rect_prism(0, -1.50, 0.15, 0, 3.45, 3.45, 3.35, 3.35, 0.62, 0.58, bevel=0.032))
    basalt.append(build_chamfer_rect_prism(0, 0.15, 0.85, 0, 3.25, 3.25, 3.05, 3.05, 0.54, 0.50, bevel=0.028))
    bronze.append(build_ring_tube(0, 0.86, 0, 2.75, 3.02, 0.035, sides=8, phase=math.pi / 8.0, bevel=0.01))
    seam_gold.append(build_ring_tube(0, 0.18, 0, 3.24, 3.29, 0.016, sides=8, phase=math.pi / 8.0, bevel=0.004, bevel_segs=1))

    # Front monumental entrance stairs (+Z) & recessed bronze doorway at base (y=0.85..3.35)
    for i in range(5):
        yt = 0.85 - i * 0.18
        zc = 3.18 + i * 0.28
        basalt.append(build_box(0, yt * 0.5, zc, 1.05, yt * 0.5, 0.15, bevel=0.014))
        slate.append(build_box(0, yt - 0.02, zc, 1.02, 0.022, 0.145, bevel=0.008, segs=1))
        bronze.append(build_box(0, yt - 0.01, zc + 0.14, 1.00, 0.014, 0.014, bevel=0.004, segs=1))
    # Base doorway frame (+Z)
    basalt.append(build_box(0, 2.15, 2.68, 1.12, 1.32, 0.34, bevel=0.024))
    titanium.append(build_box(0, 2.02, 2.94, 0.76, 1.15, 0.08, bevel=0.012))
    bronze.append(build_box(0, 2.02, 2.99, 0.05, 1.12, 0.03, bevel=0.008))
    seam_gold.append(build_box(0, 3.28, 3.01, 0.92, 0.022, 0.014, bevel=0.004, segs=1))

    # 2. FLARED ANGULAR DARK-BASALT & IVORY BUTTRESSED MONOLITH CORE (y=0.85..13.85)
    # Tapered central honed-ivory faceted monolith core
    def oct_ring(y, rx, rz, cut):
        c = min(cut, rx * 0.55, rz * 0.55)
        return [
            (rx - c, y, rz), (rx, y, rz - c), (rx, y, -rz + c), (rx - c, y, -rz),
            (-rx + c, y, -rz), (-rx, y, -rz + c), (-rx, y, rz - c), (-rx + c, y, rz),
        ]

    core_rings = [
        oct_ring(0.85, 2.68, 2.68, 0.52),
        oct_ring(4.80, 2.22, 2.28, 0.44),
        oct_ring(9.50, 1.82, 1.94, 0.36),
        oct_ring(13.85, 1.62, 1.78, 0.32),
    ]
    ivory.append(build_loft_profile(core_rings, bevel=0.025, bevel_segs=2))

    # Horizontal brushed-bronze structural collar bands along the ivory core
    for cy, rx, rz in ((4.80, 2.26, 2.32), (8.20, 1.96, 2.06), (11.40, 1.76, 1.88)):
        bronze.append(build_chamfer_rect_prism(0, cy - 0.12, cy + 0.12, 0, rx, rz, rx, rz, 0.40, 0.40, bevel=0.014))

    # 4 SWEEPING ANGULAR DARK-BASALT MAIN BUTTRESS FINS (corner/diagonal dramatic sweep!)
    for sx in (-1, 1):
        for sz in (-1, 1):
            fin_rings = []
            # Sweeps from wide base (r~3.35) up to under-gallery (r~1.85), angled cleanly
            specs = [
                (0.80, 2.85, 2.85, 0.56, 0.56),
                (3.60, 2.48, 2.48, 0.48, 0.48),
                (7.80, 2.02, 2.08, 0.42, 0.42),
                (12.20, 1.78, 1.90, 0.38, 0.38),
                (13.95, 1.88, 2.10, 0.40, 0.42),
            ]
            for yy, ox, oz, wx, wz in specs:
                cx, cz = sx * ox, sz * oz
                fin_rings.append([
                    (cx - wx, yy, cz - wz), (cx + wx, yy, cz - wz),
                    (cx + wx, yy, cz + wz), (cx - wx, yy, cz + wz),
                ])
            basalt.append(build_loft_profile(fin_rings, bevel=0.028, bevel_segs=2))

            # Hairline inlaid warm-gold light seam running up the outer bevel of each sweeping fin!
            seam_pts = [
                (sx * (ox + wx * 0.72), yy, sz * (oz + wz * 0.72))
                for (yy, ox, oz, wx, wz) in specs
            ]
            build_seam_polyline(seam_gold, seam_pts, width=0.032, depth=0.022, normal=(sx, 0, sz))

    # 4 lower flared secondary dark-basalt buttress spurs (cardinal X/Z, y=0.80..6.60)
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        if k == 1:  # +Z has doorway, so put shorter flanking spurs instead
            continue
        spur_pts = [(0.0, 0.80), (1.35, 0.80), (0.85, 3.60), (0.0, 6.80)]
        basalt.append(build_polygon_extrude(
            spur_pts, (ca * 2.15, 0, sa * 2.15), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
            0.64, bevel=0.024, bevel_segs=2
        ))
        # Bronze cap & gold accent seam on each spur
        build_seam_polyline(seam_gold, [
            (ca * 3.48, 0.90, sa * 3.48),
            (ca * 3.00, 3.60, sa * 3.00),
            (ca * 2.18, 6.72, sa * 2.18),
        ], width=0.028, depth=0.018, normal=(ca, 0.3, sa))

    # Tall vertical recessed dark-basalt & gold spine on the front (+Z) monolith face above doorway
    basalt.append(build_chamfer_box((0, 8.65, 2.02), (1, 0, 0), (0, 0.995, -0.09), (0, 0.09, 0.995),
                                    (0.56, 5.10, 0.24), 0.024, 2))
    ivory.append(build_chamfer_box((0, 8.65, 2.22), (1, 0, 0), (0, 0.995, -0.09), (0, 0.09, 0.995),
                                   (0.32, 4.85, 0.08), 0.015, 2))
    for sx in (-1, 1):
        seam_gold.append(build_chamfer_box((sx * 0.44, 8.65, 2.24), (1, 0, 0), (0, 0.995, -0.09), (0, 0.09, 0.995),
                                           (0.016, 4.75, 0.014), 0.003, 1))

    # 3. CANTILEVERED FORWARD-JUTTING BRONZE-AND-BASALT OBSERVATION GALLERY (y=13.6..17.5)
    # Gallery projects dramatically forward (+Z to +3.85m, rear -Z to -2.15m)
    def gallery_ring(y, hx, z_back, z_front, cut_f, cut_b):
        return [
            (hx - cut_f, y, z_front), (hx, y, z_front - cut_f),
            (hx, y, z_back + cut_b), (hx - cut_b, y, z_back),
            (-hx + cut_b, y, z_back), (-hx, y, z_back + cut_b),
            (-hx, y, z_front - cut_f), (-hx + cut_f, y, z_front),
        ]

    # Sculpted cantilevered under-belly / soffit (y=13.55..14.65)
    soffit_rings = [
        gallery_ring(13.55, 1.85, -1.85, 2.25, 0.55, 0.40),
        gallery_ring(14.15, 2.55, -2.05, 3.25, 0.85, 0.50),
        gallery_ring(14.65, 2.88, -2.18, 3.75, 1.05, 0.55),
    ]
    basalt.append(build_loft_profile(soffit_rings, bevel=0.025, bevel_segs=2))

    # 4 heavy cantilevered dark-basalt & bronze support brackets under the jutting nose
    for sx in (-1, 1):
        for bx in (0.75, 1.85):
            brk_pts = [(1.45, 11.40), (1.75, 11.40), (3.40, 14.35), (1.65, 14.35)]
            basalt.append(build_polygon_extrude(
                brk_pts, (sx * bx, 0, 0), (0, 0, 1), (0, 1, 0), (1, 0, 0),
                0.22, bevel=0.018, bevel_segs=2
            ))
            bronze.append(build_chamfer_box((sx * bx, 12.88, 2.62), (0, 0.86, 0.51), (1, 0, 0), (0, -0.51, 0.86),
                                            (1.62, 0.12, 0.04), 0.008, 1))

    # Heavy brushed-bronze & honed-ivory lower gallery sill collar (y=14.62..15.10)
    bronze.append(build_loft_profile([
        gallery_ring(14.62, 2.92, -2.20, 3.80, 1.06, 0.56),
        gallery_ring(15.08, 2.96, -2.22, 3.86, 1.08, 0.56),
    ], bevel=0.02, bevel_segs=2))

    # Glowing warm-gold under-trim seam wrapping the entire cantilevered gallery soffit!
    gold_under = gallery_ring(14.58, 2.94, -2.22, 3.82, 1.06, 0.56)
    build_seam_polyline(seam_gold, gold_under + [gold_under[0]], width=0.042, depth=0.028, normal=(0, -1, 0))

    # Wrap-around slanted dark reflective PANORAMIC OBSERVATION GLASS (y=15.08..16.72)
    glass_rings = [
        gallery_ring(15.06, 2.68, -1.96, 3.56, 0.96, 0.48),
        gallery_ring(16.74, 2.86, -2.08, 3.78, 1.04, 0.52),
    ]
    glass.append(build_loft_profile(glass_rings, bevel=0.006, bevel_segs=1))

    # Visible recessed interior observation deck floor & central command console
    slate.append(build_loft_profile([
        gallery_ring(14.95, 2.45, -1.75, 3.25, 0.85, 0.42),
        gallery_ring(15.22, 2.45, -1.75, 3.25, 0.85, 0.42),
    ], bevel=0.015, bevel_segs=1))
    bronze.append(build_frustum(0, 15.22, 15.95, 0.85, 0.95, 0.82, sides=8, phase=math.pi / 8.0, bevel=0.015))
    seam_gold.append(build_ring_tube(0, 15.98, 0.85, 0.65, 0.72, 0.018, sides=8, phase=math.pi / 8.0, bevel=0.003, bevel_segs=1))

    # Crisp angled brushed-bronze panoramic mullions around the observation glass
    mullion_pts_lo = gallery_ring(15.05, 2.74, -2.02, 3.62, 0.98, 0.50)
    mullion_pts_hi = gallery_ring(16.75, 2.92, -2.14, 3.84, 1.06, 0.54)
    for p0, p1 in zip(mullion_pts_lo, mullion_pts_hi):
        bronze.append(build_strut(p0, p1, 0.068, sides=8))
    # Extra intermediate front & side mullions
    for t in (0.33, 0.67):
        for seg_idx in (0, 1, 5, 7):
            j = (seg_idx + 1) % len(mullion_pts_lo)
            q0 = Vector(mullion_pts_lo[seg_idx]).lerp(Vector(mullion_pts_lo[j]), t)
            q1 = Vector(mullion_pts_hi[seg_idx]).lerp(Vector(mullion_pts_hi[j]), t)
            bronze.append(build_strut(q0, q1, 0.048, sides=8))

    # Overhanging honed-ivory & basalt gallery brow roof (y=16.70..17.52)
    ivory.append(build_loft_profile([
        gallery_ring(16.70, 3.04, -2.26, 3.96, 1.10, 0.58),
        gallery_ring(17.16, 2.96, -2.20, 3.86, 1.06, 0.55),
    ], bevel=0.024, bevel_segs=2))
    basalt.append(build_loft_profile([
        gallery_ring(17.16, 2.86, -2.14, 3.70, 1.02, 0.52),
        gallery_ring(17.52, 2.52, -1.96, 3.25, 0.88, 0.46),
    ], bevel=0.024, bevel_segs=2))
    gold_brow = gallery_ring(16.74, 3.05, -2.27, 3.97, 1.10, 0.58)
    build_seam_polyline(seam_gold, gold_brow + [gold_brow[0]], width=0.032, depth=0.022, normal=(0, 0, 1))

    # 4. ASYMMETRIC DARK-STONE CREST & SLENDER BRONZE TELEMETRY SPIRES (y=17.45..21.80)
    # Sculpted asymmetric faceted dark-basalt monolith crest rising from rear-left of roof
    crest_rings = [
        [(-1.75, 17.42, -1.68), (0.68, 17.42, -1.68), (0.68, 17.42, 0.35), (-1.75, 17.42, 0.35)],
        [(-1.58, 18.65, -1.52), (0.48, 18.65, -1.52), (0.48, 18.65, 0.18), (-1.58, 18.65, 0.18)],
        [(-1.32, 19.85, -1.28), (0.18, 19.85, -1.28), (0.18, 19.85, -0.10), (-1.32, 19.85, -0.10)],
    ]
    basalt.append(build_loft_profile(crest_rings, bevel=0.028, bevel_segs=2))
    # Bronze louver bay & inlaid gold accent seam on the asymmetric crest
    for ly in (17.95, 18.28, 18.62, 18.96):
        bronze.append(build_box(-0.55, ly, 0.22, 0.62, 0.055, 0.08, bevel=0.008))
    build_seam_polyline(seam_gold, [(-1.42, 17.52, 0.32), (-1.18, 19.72, -0.08)], width=0.026, depth=0.018, normal=(0, 0, 1))
    # Secondary stepped lower basalt block on right-rear roof
    basalt.append(build_box(1.15, 17.88, -0.95, 0.68, 0.42, 0.72, bevel=0.022))
    bronze.append(build_box(1.15, 18.32, -0.95, 0.56, 0.06, 0.58, bevel=0.01))

    # Slender brushed-bronze telemetry spires (main spire to y=21.80, secondary spires)
    spire_specs = [
        ((-0.58, -0.68), 19.80, 21.80, 0.075, 0.016),
        ((-0.18, -0.92), 19.80, 20.95, 0.048, 0.012),
        ((1.32, -0.82), 18.35, 19.85, 0.042, 0.010),
        ((1.62, -0.45), 18.35, 19.25, 0.032, 0.009),
    ]
    for (sx_p, sz_p), y0, y1, r0, r1 in spire_specs:
        bronze.append(build_frustum(sx_p, y0, y1, sz_p, r0, r1, sides=10, bevel=0.004, bevel_segs=1))
        bronze.append(build_frustum(sx_p, y0 - 0.06, y0 + 0.14, sz_p, r0 * 2.2, r0 * 1.4, sides=8, bevel=0.008))
        # Subtle cross-dipole fins on main spires
        for hy in (y0 + (y1 - y0) * 0.42, y0 + (y1 - y0) * 0.68):
            bronze.append(build_box(sx_p, hy, sz_p, r0 * 4.5, 0.012, 0.014, bevel=0.003, segs=1))
            bronze.append(build_box(sx_p, hy, sz_p, 0.014, 0.012, r0 * 4.5, bevel=0.003, segs=1))
    # Warm-gold beacon tip on main telemetry spire
    seam_gold.append(build_frustum(-0.58, 21.62, 21.82, -0.68, 0.045, 0.018, sides=8, bevel=0.004, bevel_segs=1))

    # 5. AAA ARCHITECTURAL DETAILING: Tiered basalt armor plates on the 4 sweeping buttress fins,
    #    rear vertical louver spine, gallery sun-baffles, interior consoles & parabolic telemetry dishes
    # 7 stepped carved basalt armor courses & bronze tie-cleats up each of the 4 sweeping buttresses
    for sx in (-1, 1):
        for sz in (-1, 1):
            for step_i in range(7):
                t = (step_i + 0.5) / 7.0
                yy = 1.45 + t * 11.4
                ox = 2.82 * (1.0 - t) + 1.84 * t
                oz = 2.82 * (1.0 - t) + 1.98 * t
                basalt.append(build_chamfer_box((sx * (ox + 0.16), yy, sz * (oz + 0.16)),
                                                (sx, 0, sz), (0, 1, 0), (-sz, 0, sx),
                                                (0.14, 0.58, 0.42), 0.022, 2))
                bronze.append(build_chamfer_box((sx * (ox + 0.28), yy - 0.52, sz * (oz + 0.28)),
                                                (sx, 0, sz), (0, 1, 0), (-sz, 0, sx),
                                                (0.05, 0.06, 0.44), 0.01, 1))
                build_bolt_row(bronze,
                               (sx * (ox + 0.30), yy - 0.35, sz * (oz + 0.05)),
                               (sx * (ox + 0.30), yy + 0.35, sz * (oz + 0.05)),
                               3, 0.022, 0.014, normal=(sx, 0, sz))

    # Rear (-Z) recessed vertical bronze louver & conduit spine (y=2.2..13.0)
    for k in range(22):
        ly = 2.40 + k * 0.48
        z_r = -(2.42 - (ly - 2.4) * 0.055)
        bronze.append(build_box(0, ly, z_r, 0.68, 0.042, 0.12, bevel=0.008, segs=1))
    for sx in (-1, 1):
        titanium.append(build_strut((sx * 0.78, 2.2, -2.42), (sx * 0.78, 13.2, -1.82), 0.055, sides=10))

    # Exterior bronze sun-baffle fins along the observation gallery brow + roof deck safety stanchions
    for k in range(len(mullion_pts_hi)):
        j = (k + 1) % len(mullion_pts_hi)
        p0 = Vector(mullion_pts_hi[k])
        p1 = Vector(mullion_pts_hi[j])
        mid = (p0 + p1) * 0.5 + Vector((0, 0.06, 0))
        d = (p1 - p0)
        if d.length > 0.3:
            ax = d.normalized()
            az = Vector((0, 1, 0))
            ay = az.cross(ax).normalized()
            bronze.append(build_chamfer_box(mid + ay * 0.16, ax, ay, az, (d.length * 0.46, 0.14, 0.028), 0.008, 1))

    # 3 interior operator consoles inside the observation deck
    for a_deg in (-42.0, 0.0, 42.0):
        ar = math.radians(a_deg)
        cx_c = math.sin(ar) * 1.85
        cz_c = 0.85 + math.cos(ar) * 1.85
        basalt.append(build_chamfer_box((cx_c, 15.48, cz_c), (math.cos(ar), 0, -math.sin(ar)), (0, 1, 0),
                                        (math.sin(ar), 0, math.cos(ar)), (0.48, 0.28, 0.26), 0.016, 2))
        bronze.append(build_chamfer_box((cx_c, 15.78, cz_c), (math.cos(ar), 0, -math.sin(ar)), (0, 1, 0),
                                        (math.sin(ar), 0, math.cos(ar)), (0.44, 0.03, 0.24), 0.008, 1))
        seam_gold.append(build_chamfer_box((cx_c, 15.81, cz_c), (math.cos(ar), 0, -math.sin(ar)), (0, 1, 0),
                                           (math.sin(ar), 0, math.cos(ar)), (0.36, 0.010, 0.03), 0.003, 1))

    # Twin parabolic brushed-bronze telemetry dishes mounted on the upper crest & roof
    bronze.append(build_dish((0.72, 18.75, -0.35), (0.65, 0.35, 0.67), 0.54, 0.18, rings=5, segs=18))
    titanium.append(build_strut((0.45, 18.65, -0.55), (0.72, 18.75, -0.35), 0.045, sides=8))
    bronze.append(build_dish((-1.65, 18.95, -0.85), (-0.75, 0.25, 0.61), 0.42, 0.14, rings=5, segs=16))
    titanium.append(build_strut((-1.32, 18.88, -0.85), (-1.65, 18.95, -0.85), 0.04, sides=8))

    # Rooftop perimeter bronze safety rail stanchions along front gallery roof edge
    roof_ring = gallery_ring(17.56, 2.38, -1.82, 3.08, 0.82, 0.42)
    for k in range(len(roof_ring)):
        p = Vector(roof_ring[k])
        if p.z > 0.2:
            bronze.append(build_strut(p, p + Vector((0, 0.48, 0)), 0.024, sides=8))
            j = (k + 1) % len(roof_ring)
            q = Vector(roof_ring[j])
            if q.z > 0.2:
                bronze.append(build_strut(p + Vector((0, 0.46, 0)), q + Vector((0, 0.46, 0)), 0.020, sides=8))

    # Sculpted bronze under-gallery cornice dentils & flanking stair cheek walls with bolt rows
    for sx in (-1, 1):
        stair_cheek = [(3.05, 0.0), (4.45, 0.0), (4.45, 0.22), (3.05, 1.02)]
        basalt.append(build_polygon_extrude(stair_cheek, (sx * 1.15, 0, 0), (0, 0, 1), (0, 1, 0), (1, 0, 0),
                                            0.20, bevel=0.018, bevel_segs=2))
        bronze.append(build_chamfer_box((sx * 1.15, 0.64, 3.75), (0, -0.49, 0.87), (1, 0, 0), (0, 0.87, 0.49),
                                        (0.80, 0.105, 0.028), 0.008, 2))
        # Vertical side bronze architectural ribs along the honed-ivory monolith flanks
        for fy in (2.6, 5.4, 8.2, 11.0):
            t_f = (fy - 0.85) / 13.0
            rx_f = 2.68 * (1.0 - t_f) + 1.64 * t_f
            basalt.append(build_box(sx * (rx_f + 0.08), fy, 0.0, 0.14, 0.85, 0.48, bevel=0.02))
            bronze.append(build_box(sx * (rx_f + 0.22), fy, 0.0, 0.035, 0.78, 0.10, bevel=0.008))
            build_bolt_row(bronze, (sx * (rx_f + 0.25), fy - 0.60, 0.0), (sx * (rx_f + 0.25), fy + 0.60, 0.0),
                           4, 0.022, 0.014, normal=(sx, 0, 0))
    # Machined bronze gallery fascia bolt rows around cantilevered brow
    for k in range(len(gold_brow)):
        j = (k + 1) % len(gold_brow)
        p0 = Vector(gold_brow[k]) + Vector((0, 0.18, 0))
        p1 = Vector(gold_brow[j]) + Vector((0, 0.18, 0))
        if (p1 - p0).length > 0.6:
            n_out = Vector(((p0.x + p1.x) * 0.5, 0, (p0.z + p1.z) * 0.5)).normalized()
            build_bolt_row(bronze, p0 + n_out * 0.04, p1 + n_out * 0.04, 4, 0.024, 0.016, normal=n_out)

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, -1.5, 1.05, 32.0),
        "slate": (slate, 2.2, 0.48, 0.94, 0.0, 0.9, 32.0),
        "ivory": (ivory, 2.0, 0.56, 0.95, 0.85, 0.85, 32.0),
        "bronze": (bronze, 1.5, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.8, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_watchtower")


# =============================================================================
# 7. HERO 3: SPLIT-MONOLITH BASALT OBELISK BEACON (id 9, ~20k-30k tris)
# =============================================================================
def build_beacon_pylon(mats):
    """id 9 BeaconPylon: Sculptural split-monolith dark basalt obelisk — stepped geometric
    basalt plinth, twin carved dark-basalt faceted monolith blades with recessed glowing
    warm-gold energy veins rising up the inner cleft to frame a levitating faceted
    cyan-gold prismatic crystal at the crown."""
    basalt, slate, ivory, bronze, titanium, seam_gold, crystal = (
        [], [], [], [], [], [], []
    )

    # 1. Stepped geometric dark-basalt plinth (y=-1.0..0.88, ~1.45x1.45 half-extents)
    basalt.append(build_chamfer_rect_prism(0, -1.00, 0.05, 0, 1.52, 1.52, 1.44, 1.44, 0.36, 0.34, bevel=0.025))
    basalt.append(build_chamfer_rect_prism(0, 0.05, 0.52, 0, 1.38, 1.38, 1.24, 1.24, 0.32, 0.28, bevel=0.022))
    basalt.append(build_chamfer_rect_prism(0, 0.52, 0.88, 0, 1.18, 1.18, 1.04, 1.04, 0.26, 0.22, bevel=0.020))
    bronze.append(build_ring_tube(0, 0.52, 0, 1.18, 1.30, 0.028, sides=8, phase=math.pi / 8.0, bevel=0.008))
    seam_gold.append(build_ring_tube(0, 0.08, 0, 1.40, 1.44, 0.016, sides=8, phase=math.pi / 8.0, bevel=0.004, bevel_segs=1))

    # 4 projecting angled dark-basalt & ivory corner buttress claws around the plinth
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        claw_pts = [(0.55, 0.05), (1.68, 0.05), (1.42, 0.78), (0.85, 2.35), (0.55, 2.55)]
        basalt.append(build_polygon_extrude(
            claw_pts, (0, 0, 0), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
            0.34, bevel=0.022, bevel_segs=2
        ))
        ivory.append(build_polygon_extrude(
            [(0.95, 0.14), (1.62, 0.14), (1.38, 0.76), (0.95, 1.92)],
            (0, 0, 0), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
            0.16, bevel=0.012, bevel_segs=1
        ))
        build_seam_polyline(seam_gold, [
            (ca * 1.66, 0.16, sa * 1.66),
            (ca * 1.43, 0.79, sa * 1.43),
            (ca * 0.87, 2.32, sa * 0.87),
        ], width=0.026, depth=0.016, normal=(ca, 0.35, sa))

    # 2. TWIN CARVED DARK-BASALT FACETED MONOLITH BLADES (y=0.85..11.95)
    # Left (-X) and Right (+X) blades framing a dramatic vertical central cleft!
    for sx in (-1, 1):
        # Main lofted faceted monolith blade with inward-tapering pointed obelisk crown
        def blade_ring(y, x_in, x_out, hz_in, hz_out):
            # 6-sided faceted asymmetric blade cross-section
            x_mid = x_in + (x_out - x_in) * 0.68
            return [
                (sx * x_in, y, -hz_in),
                (sx * x_mid, y, -hz_out),
                (sx * x_out, y, -hz_out * 0.62),
                (sx * x_out, y, hz_out * 0.62),
                (sx * x_mid, y, hz_out),
                (sx * x_in, y, hz_in),
            ]

        blade_rings = [
            blade_ring(0.85, 0.24, 1.18, 0.82, 0.92),
            blade_ring(3.40, 0.26, 1.06, 0.74, 0.82),
            blade_ring(6.80, 0.30, 0.92, 0.64, 0.70),
            blade_ring(8.20, 0.42, 0.86, 0.56, 0.62),   # Cleft widens slightly for levitating crystal!
            blade_ring(10.65, 0.44, 0.74, 0.46, 0.50),
            blade_ring(11.65, 0.28, 0.52, 0.32, 0.34),  # Inward-sloping obelisk crown tip
            blade_ring(11.98, 0.22, 0.30, 0.16, 0.18),
        ]
        if sx < 0:
            blade_rings = [list(reversed(r)) for r in blade_rings]
        bm_blade = build_loft_profile(blade_rings, bevel=0.024, bevel_segs=2)
        subdivide_carved_basalt(bm_blade, cuts=2, relief=0.007, seed=31 if sx > 0 else 73)
        basalt.append(bm_blade)

        # Sculpted stepped outer basalt armor courses & bronze clamp plates along each blade (7 courses!)
        for ci in range(7):
            t0 = ci / 7.0
            t1 = (ci + 0.88) / 7.0
            y0 = 1.15 + t0 * 9.35
            y1 = 1.15 + t1 * 9.35
            x0 = 0.98 * (1.0 - t0) + 0.66 * t0
            x1 = 1.24 * (1.0 - t0) + 0.84 * t0
            hz = 0.56 * (1.0 - t0) + 0.30 * t0
            r_arm = [
                [(sx * x0, y0, -hz), (sx * x1, y0, -hz * 0.72), (sx * x1, y0, hz * 0.72), (sx * x0, y0, hz)],
                [(sx * (x0 - 0.04), y1, -hz * 0.92), (sx * (x1 - 0.04), y1, -hz * 0.66),
                 (sx * (x1 - 0.04), y1, hz * 0.66), (sx * (x0 - 0.04), y1, hz * 0.92)],
            ]
            if sx < 0:
                r_arm = [list(reversed(r)) for r in r_arm]
            basalt.append(build_loft_profile(r_arm, bevel=0.018, bevel_segs=2))
            ym = (y0 + y1) * 0.5
            bronze.append(build_box(sx * (x1 - 0.02), ym, 0, 0.045, (y1 - y0) * 0.44, hz * 0.28, bevel=0.008))
            build_bolt_row(bronze, (sx * (x1 + 0.025), ym, -hz * 0.42), (sx * (x1 + 0.025), ym, hz * 0.42),
                           3, 0.020, 0.014, normal=(sx, 0, 0))

        # Recessed GEOMETRIC GLOWING WARM-GOLD ENERGY VEINS on front (+Z) & rear (-Z) faces!
        # Matches the stepped chevron/meridian gold tracery in Concept 3!
        for sz in (-1, 1):
            vein_pts = [
                (sx * 0.86, 1.05, sz * 0.85),
                (sx * 0.64, 2.35, sz * 0.80),
                (sx * 0.64, 4.45, sz * 0.74),
                (sx * 0.78, 5.15, sz * 0.68),
                (sx * 0.74, 7.45, sz * 0.60),
                (sx * 0.60, 8.15, sz * 0.56),
                (sx * 0.58, 10.35, sz * 0.46),
                (sx * 0.38, 11.45, sz * 0.32),
            ]
            build_seam_polyline(seam_gold, vein_pts, width=0.032, depth=0.022, normal=(0, 0, sz))
            # Bronze channel trim framing the main vertical gold vein
            bronze.append(build_chamfer_box((sx * 0.68, 5.80, sz * 0.66), (sx * 0.04, 1, -sz * 0.04),
                                            (1, 0, 0), (0, 0, 1), (4.60, 0.06, 0.022), 0.006, 1))

        # INNER CLEFT GLOWING WARM-GOLD ENERGY CONDUITS rising up to the crystal cradle!
        cleft_pts = [
            (sx * 0.23, 0.95, 0.0),
            (sx * 0.25, 3.40, 0.0),
            (sx * 0.29, 6.80, 0.0),
            (sx * 0.41, 8.20, 0.0),
            (sx * 0.43, 10.65, 0.0),
            (sx * 0.28, 11.55, 0.0),
        ]
        build_seam_polyline(seam_gold, cleft_pts, width=0.055, depth=0.035, normal=(-sx, 0, 0))
        # Subtle bronze inner-cleft emitter ribs & crystal-cradle focus claws
        for cy in (2.2, 4.0, 5.8, 7.6):
            bronze.append(build_box(sx * 0.28, cy, 0, 0.08, 0.09, 0.42, bevel=0.01))
        for cy in (8.65, 10.75):
            bronze.append(build_chamfer_box((sx * 0.38, cy, 0), (sx, 0, 0), (0, 1, 0), (0, 0, 1),
                                            (0.10, 0.055, 0.26), 0.01, 1))

    # 3. Sculpted lower central emitter spine inside the cleft (y=0.85..6.45)
    basalt.append(build_chamfer_rect_prism(0, 0.85, 5.20, 0, 0.22, 0.56, 0.16, 0.42, 0.06, 0.05, bevel=0.016))
    bronze.append(build_chamfer_rect_prism(0, 5.20, 6.25, 0, 0.18, 0.42, 0.10, 0.24, 0.04, 0.03, bevel=0.012))
    # Radiant vertical warm-gold energy core channel in the lower cleft
    for sz in (-1, 1):
        seam_gold.append(build_box(0, 3.45, sz * 0.48, 0.045, 2.55, 0.025, bevel=0.006, segs=1))
    seam_gold.append(build_frustum(0, 6.25, 7.35, 0, 0.11, 0.03, sides=8, bevel=0.006, bevel_segs=1))

    # 4. LEVITATING FACETED CYAN-GOLD PRISMATIC CRYSTAL (y=8.35..11.15)
    # Floating cleanly in the open upper cleft between the twin monolith blades!
    crystal.append(build_faceted_crystal((0, 0, 0), 0.27, 0.31, 8.35, 9.15, 10.35, 11.15, sides=8, bevel=0.014))
    # Inner golden meridian accent core rings & harmonic containment vanes orbiting crystal
    seam_gold.append(build_ring_tube(0, 9.75, 0, 0.31, 0.34, 0.018, sides=12, phase=math.pi / 12.0, bevel=0.004, bevel_segs=1))
    bronze.append(build_ring_tube(0, 8.15, 0, 0.26, 0.32, 0.024, sides=12, phase=math.pi / 12.0, bevel=0.006, bevel_segs=2))
    bronze.append(build_ring_tube(0, 11.35, 0, 0.22, 0.28, 0.020, sides=12, phase=math.pi / 12.0, bevel=0.005, bevel_segs=2))

    # 12 radial sculpted basalt & bronze plinth paver blocks around the octagonal base
    for k in range(12):
        a = k * (2.0 * math.pi / 12.0)
        ca, sa = math.cos(a), math.sin(a)
        basalt.append(build_chamfer_box((ca * 1.48, 0.06, sa * 1.48), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.22, 0.14, 0.34), 0.018, 2))
        bronze.append(build_chamfer_box((ca * 1.36, 0.22, sa * 1.36), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.06, 0.04, 0.18), 0.008, 1))
    # 10 fine bronze harmonic emitter fins lining the inner cleft energy core + 8 radial focus clasps
    for fi in range(10):
        fy = 1.40 + fi * 0.52
        for sz in (-1, 1):
            bronze.append(build_box(0, fy, sz * 0.44, 0.24, 0.028, 0.12, bevel=0.008, segs=2))
            build_bolt_row(bronze, (-0.16, fy, sz * 0.56), (0.16, fy, sz * 0.56), 2, 0.016, 0.010, normal=(0, 0, sz))
    # Sculpted bronze collar clamps & chamfered basalt crown chevrons flanking the crystal cradle
    for sx in (-1, 1):
        for cy in (8.45, 9.75, 11.05):
            bronze.append(build_chamfer_box((sx * 0.46, cy, 0.0), (sx, 0, 0), (0, 1, 0), (0, 0, 1),
                                            (0.06, 0.11, 0.36), 0.014, 2))
            build_bolt_row(bronze, (sx * 0.52, cy, -0.24), (sx * 0.52, cy, 0.24), 3, 0.018, 0.012, normal=(sx, 0, 0))
    # Secondary faceted crystal crown shards orbiting the main levitating crystal
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        crystal.append(build_faceted_crystal((ca * 0.28, 0, sa * 0.28), 0.048, 0.048,
                                             9.35, 9.58, 9.92, 10.15, sides=6, bevel=0.005))

    emit_groups({
        "basalt": (basalt, 2.0, 0.44, 0.90, -1.0, 1.05, 30.0),
        "slate": (slate, 2.0, 0.48, 0.94, None, 0.9, 32.0),
        "ivory": (ivory, 1.8, 0.56, 0.95, 0.0, 0.85, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.6, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "crystal": (crystal, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_beacon")


# =============================================================================
# 8. HERO 4: STEPPED OCTAGONAL BASALT & GOLD LANDING PAD (id 8, ~18k-25k tris)
# =============================================================================
def build_landingpad(mats):
    """id 8 LandingPad: Stepped octagonal dark-slate & brushed-bronze landing deck (flush top
    at y=1.0), inlaid warm-gold octagonal guidance rings, recessed low-profile bronze perimeter
    uplights, and stepped monolithic side stairs."""
    basalt, slate, bronze, titanium, seam_gold = [], [], [], [], []

    # 1. Deep stepped octagonal dark-basalt plinth (y=-2.0..0.72, 16x16 half-extents, cut=5.2m)
    basalt.append(build_chamfer_rect_prism(0, -2.00, 0.15, 0, 16.05, 16.05, 15.85, 15.85, 5.20, 5.10, bevel=0.05))
    basalt.append(build_chamfer_rect_prism(0, 0.15, 0.72, 0, 15.65, 15.65, 15.45, 15.45, 4.95, 4.85, bevel=0.04))

    # Perimeter basalt armor buttress blocks & recessed bronze louver bays around the 8 sides
    oct_r = 15.65
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        tx, tz = -sa, ca
        # 3 heavy chamfered basalt armor blocks + 2 recessed bronze vent bays per side
        for off in (-3.2, 0.0, 3.2):
            px, pz = ca * oct_r + tx * off, sa * oct_r + tz * off
            basalt.append(build_chamfer_box((px, 0.22, pz), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.28, 0.48, 0.85), 0.025, 2))
        for off in (-1.6, 1.6):
            px, pz = ca * (oct_r - 0.08) + tx * off, sa * (oct_r - 0.08) + tz * off
            titanium.append(build_chamfer_box((px, 0.28, pz), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                              (0.14, 0.28, 0.62), 0.012, 1))
            for lv in range(4):
                bronze.append(build_chamfer_box((px + ca * 0.11, 0.16 + lv * 0.10, pz + sa * 0.11),
                                                (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                                (0.04, 0.018, 0.56), 0.005, 1))
            seam_gold.append(build_chamfer_box((px + ca * 0.15, 0.10, pz + sa * 0.15), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                               (0.02, 0.016, 0.56), 0.004, 1))
        # 5 beveled dark-basalt perimeter coping curb blocks along each octagonal side
        for cb_off in (-4.4, -2.2, 0.0, 2.2, 4.4):
            cx_b = ca * 15.10 + tx * cb_off
            cz_b = sa * 15.10 + tz * cb_off
            basalt.append(build_chamfer_box((cx_b, 0.90, cz_b), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.32, 0.10, 0.96), 0.02, 2))

    # 2. Flush dark-slate paver landing deck (top strictly at y=1.00!)
    # Base octagonal slate deck core (y=0.72..0.94)
    slate.append(build_chamfer_rect_prism(0, 0.72, 0.94, 0, 15.32, 15.32, 15.24, 15.24, 4.78, 4.74, bevel=0.025))
    # Tiled chamfered dark-slate paver grid flush at y=1.00 (6x6 interior grid clipped to octagon)
    tile_step = 4.65
    for ix in range(-3, 4):
        for iz in range(-3, 4):
            cx_t = ix * tile_step
            cz_t = iz * tile_step
            if abs(cx_t) + abs(cz_t) > 19.6 or abs(cx_t) > 13.8 or abs(cz_t) > 13.8:
                continue
            slate.append(build_box(cx_t, 0.96, cz_t, tile_step * 0.485, 0.04, tile_step * 0.485, bevel=0.018, segs=1))

    # Brushed antique bronze octagonal perimeter coping rim (flush at y=1.00)
    bronze.append(build_ring_tube(0, 0.94, 0, 14.55, 15.22, 0.06, sides=8, phase=math.pi / 8.0, bevel=0.018))

    # 3. INLAID WARM-GOLD OCTAGONAL GUIDANCE RINGS & MERIDIAN COMPASS (flush at y=1.002!)
    # Outer inlaid warm-gold octagonal guidance ring
    seam_gold.append(build_ring_tube(0, 1.002, 0, 14.12, 14.26, 0.010, sides=8, phase=math.pi / 8.0, bevel=0.003, bevel_segs=1))
    # Main touchdown circular/hexadecagonal bronze + warm-gold guidance ring (r ~ 8.6m)
    bronze.append(build_ring_tube(0, 0.998, 0, 8.38, 8.86, 0.012, sides=24, bevel=0.004, bevel_segs=1))
    seam_gold.append(build_ring_tube(0, 1.003, 0, 8.54, 8.70, 0.010, sides=24, bevel=0.003, bevel_segs=1))
    # Inner precision meridian ring (r ~ 4.3m)
    seam_gold.append(build_ring_tube(0, 1.003, 0, 4.22, 4.34, 0.010, sides=16, bevel=0.003, bevel_segs=1))
    # Central octagonal meridian emblem
    bronze.append(build_frustum(0, 0.985, 1.002, 0, 1.65, 1.58, sides=8, phase=math.pi / 8.0, bevel=0.008, bevel_segs=1))
    seam_gold.append(build_ring_tube(0, 1.004, 0, 1.12, 1.24, 0.008, sides=8, phase=math.pi / 8.0, bevel=0.002, bevel_segs=1))

    # 8 radial inlaid warm-gold meridian alignment spokes connecting inner & outer rings
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        for r_mid, hlen in ((6.45, 1.85), (11.45, 2.35)):
            bronze.append(build_chamfer_box((ca * r_mid, 0.998, sa * r_mid), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                            (hlen, 0.010, 0.14), 0.004, 1))
            seam_gold.append(build_chamfer_box((ca * r_mid, 1.003, sa * r_mid), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                               (hlen * 0.96, 0.009, 0.048), 0.002, 1))

    # 4. RECESSED LOW-PROFILE BRONZE PERIMETER UPLIGHTS (8 octagonal vertices + 4 cardinal markers)
    for k in range(12):
        a = k * (2.0 * math.pi / 12.0) + math.pi / 12.0
        ca, sa = math.cos(a), math.sin(a)
        tx, tz = -sa, ca
        r_l = 14.78
        basalt.append(build_chamfer_box((ca * r_l, 1.04, sa * r_l), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                        (0.36, 0.065, 0.48), 0.016, 2))
        bronze.append(build_chamfer_box((ca * r_l, 1.09, sa * r_l), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                        (0.28, 0.035, 0.38), 0.01, 2))
        seam_gold.append(build_chamfer_box((ca * (r_l - 0.06), 1.11, sa * (r_l - 0.06)), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                           (0.14, 0.020, 0.26), 0.005, 1))
        build_bolt_row(bronze,
                       (ca * (r_l + 0.14) - tx * 0.34, 1.115, sa * (r_l + 0.14) - tz * 0.34),
                       (ca * (r_l + 0.14) + tx * 0.34, 1.115, sa * (r_l + 0.14) + tz * 0.34),
                       3, 0.025, 0.014)

    # 5. STEPPED MONOLITHIC SIDE STAIRS on +Z and -X approaches (matching Concept 3)
    for axis_angle in (math.pi * 0.5, math.pi):
        ca, sa = math.cos(axis_angle), math.sin(axis_angle)
        tx, tz = -sa, ca
        for i in range(5):
            yt = 0.98 - i * 0.22
            dist = 15.42 + i * 0.34
            cx_s, cz_s = ca * dist, sa * dist
            basalt.append(build_chamfer_box((cx_s, yt * 0.5 - 0.15, cz_s), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.18, yt * 0.5 + 0.15, 3.45), 0.016, 2))
            slate.append(build_chamfer_box((cx_s, yt - 0.025, cz_s), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                           (0.175, 0.025, 3.40), 0.008, 1))
            bronze.append(build_chamfer_box((cx_s + ca * 0.17, yt - 0.015, cz_s + sa * 0.17),
                                            (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.018, 0.016, 3.38), 0.004, 1))
        # Flanking monolithic cheek blocks for each stair flight
        for side_s in (-1, 1):
            bx = ca * 16.08 + tx * (side_s * 3.68)
            bz = sa * 16.08 + tz * (side_s * 3.68)
            basalt.append(build_chamfer_box((bx, 0.42, bz), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.92, 0.58, 0.26), 0.022, 2))
            bronze.append(build_chamfer_box((bx, 1.01, bz), (ca, 0, sa), (0, 1, 0), (tx, 0, tz),
                                            (0.88, 0.028, 0.22), 0.008, 1))

    emit_groups({
        "basalt": (basalt, 3.2, 0.44, 0.90, -2.0, 1.0, 32.0),
        "slate": (slate, 3.0, 0.48, 0.95, 0.72, 0.9, 32.0),
        "bronze": (bronze, 1.8, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 2.0, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "monolith_landingpad")


# =============================================================================
# 9. UTILITY: BASALT & BRONZE HOLOGRAPHIC CONSOLE (id 10, ~4k-6k tris)
# =============================================================================
def build_signboard(mats):
    """id 10 SignBoard: Sleek carved dark-basalt & brushed-bronze sloped pedestal console
    (matching prismatic_arch.glb's console aesthetic) with a crisp floating translucent
    cyan glass holo-pane."""
    basalt, slate, bronze, titanium, seam_gold, holo = [], [], [], [], [], []

    # 1. Stepped chamfered dark-basalt base plinth (y=0.0..0.24)
    basalt.append(build_chamfer_rect_prism(0, 0.00, 0.14, 0, 1.48, 0.46, 1.42, 0.42, 0.14, 0.12, bevel=0.018))
    basalt.append(build_chamfer_rect_prism(0, 0.14, 0.26, 0, 1.24, 0.36, 1.16, 0.32, 0.10, 0.09, bevel=0.016))
    bronze.append(build_box(0, 0.145, 0, 1.38, 0.016, 0.40, bevel=0.005, segs=1))

    # 2. Sculpted faceted monolithic basalt pedestal column (y=0.26..1.04)
    ped_rings = [
        [(-1.02, 0.26, -0.26), (1.02, 0.26, -0.26), (1.08, 0.26, 0.18), (-1.08, 0.26, 0.18)],
        [(-0.96, 1.04, -0.22), (0.96, 1.04, -0.22), (1.02, 1.04, 0.26), (-1.02, 1.04, 0.26)],
    ]
    basalt.append(build_loft_profile(ped_rings, bevel=0.022, bevel_segs=2))

    # Brushed-bronze vertical side rails, sculpted basalt cheek plates & rear cooling louvers
    for sx in (-1, 1):
        bronze.append(build_box(sx * 1.04, 0.65, 0.02, 0.055, 0.40, 0.24, bevel=0.012))
        basalt.append(build_box(sx * 1.12, 0.65, 0.02, 0.045, 0.34, 0.18, bevel=0.014))
        build_bolt_row(bronze, (sx * 1.17, 0.38, 0.02), (sx * 1.17, 0.92, 0.02), 4, 0.016, 0.010, normal=(sx, 0, 0))
    for k in range(10):
        ly = 0.34 + k * 0.062
        titanium.append(build_box(0, ly, -0.25, 0.80, 0.018, 0.032, bevel=0.005, segs=1))
    # Hairline inlaid warm-gold vertical seam on front of pedestal
    seam_gold.append(build_box(0, 0.65, 0.235, 0.016, 0.36, 0.012, bevel=0.003, segs=1))

    # 3. Sloped angled basalt & brushed-bronze control console desk (y=0.98..1.26)
    desk_c = (0.0, 1.12, 0.06)
    ax_x = (1, 0, 0)
    ax_y = (0, 0.88, -0.47)
    ax_z = (0, 0.47, 0.88)
    basalt.append(build_chamfer_box(desk_c, ax_x, ax_y, ax_z, (1.36, 0.095, 0.38), 0.02, 2))
    slate.append(build_chamfer_box((0.0, 1.18, 0.09), ax_x, ax_y, ax_z, (1.22, 0.032, 0.28), 0.008, 1))
    bronze.append(build_chamfer_box((0.0, 1.14, 0.07), ax_x, ax_y, ax_z, (1.39, 0.04, 0.40), 0.01, 2))
    seam_gold.append(build_chamfer_box((0.0, 1.21, 0.28), ax_x, ax_y, ax_z, (1.16, 0.010, 0.014), 0.003, 1))
    # Tactile machined bronze console keys & optical holo-emitter lenses along the sloped desk
    for ki in range(10):
        kx = -0.90 + ki * 0.20
        bronze.append(build_chamfer_box((kx, 1.215, 0.14), ax_x, ax_y, ax_z, (0.065, 0.016, 0.048), 0.005, 1))
        if ki % 3 == 0:
            seam_gold.append(build_chamfer_box((kx, 1.23, 0.04), ax_x, ax_y, ax_z, (0.045, 0.008, 0.018), 0.002, 1))
    for ex in (-1.05, -0.35, 0.35, 1.05):
        bronze.append(build_frustum(ex, 1.22, 1.30, -0.02, 0.048, 0.036, sides=10, bevel=0.005, bevel_segs=1))

    # 4. Sleek bronze emitter posts & corner holo-clamp brackets (framing y=1.30..2.86)
    for sx in (-1, 1):
        bronze.append(build_box(sx * 1.18, 1.28, -0.02, 0.08, 0.10, 0.08, bevel=0.01))
        titanium.append(build_box(sx * 2.34, 2.08, 0.0, 0.045, 0.84, 0.055, bevel=0.008))
        bronze.append(build_box(sx * 2.34, 1.32, 0.0, 0.09, 0.06, 0.08, bevel=0.01))
        bronze.append(build_box(sx * 2.34, 2.84, 0.0, 0.09, 0.06, 0.08, bevel=0.01))
    bronze.append(build_box(0.0, 1.28, 0.0, 2.38, 0.032, 0.075, bevel=0.008))
    bronze.append(build_box(0.0, 2.88, 0.0, 2.38, 0.024, 0.065, bevel=0.006))
    seam_gold.append(build_box(0.0, 1.305, 0.0, 2.26, 0.010, 0.024, bevel=0.002, segs=1))

    # 5. Crisp floating translucent cyan glass holo-pane (single planar quad, zero double-alpha!)
    bm_holo = bmesh.new()
    v0 = bm_holo.verts.new(S(-2.30, 1.31, 0.0))
    v1 = bm_holo.verts.new(S(2.30, 1.31, 0.0))
    v2 = bm_holo.verts.new(S(2.30, 2.86, 0.0))
    v3 = bm_holo.verts.new(S(-2.30, 2.86, 0.0))
    bm_holo.faces.new([v0, v1, v2, v3])
    bmesh.ops.recalc_face_normals(bm_holo, faces=bm_holo.faces)
    holo.append(bm_holo)

    emit_groups({
        "basalt": (basalt, 1.8, 0.44, 0.90, 0.0, 1.05, 32.0),
        "slate": (slate, 1.6, 0.48, 0.94, None, 0.9, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "titanium": (titanium, 1.6, 0.46, 0.92, None, 1.0, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "holo": (holo, 1.0, 0.5, 1.0, None, 0.0, 0.0, {"planar_uv_xy": (-2.30, 2.30, 1.31, 2.86)}),
    }, mats, "monolith_signboard")


# =============================================================================
# 10. DECOR: OCTAGONAL BASALT PLANTER + TWISTED OLIVE TREE (id 11, ~10k-14k tris)
# =============================================================================
def build_olive_leaf_cluster(bm_list, center, radius, count, rng):
    """Add dense clusters of individual sculpted curved lanceolate olive leaf blades (ZERO spheres!)."""
    c = Vector(center)
    for _ in range(count):
        u_ang = rng.uniform(0.0, 2.0 * math.pi)
        v_rad = radius * (rng.uniform(0.12, 1.0) ** 0.55)
        h_off = rng.uniform(-radius * 0.42, radius * 0.48)
        p = c + Vector((math.cos(u_ang) * v_rad, h_off, math.sin(u_ang) * v_rad))

        out_dir = p - c
        if out_dir.length < 1e-4:
            out_dir = Vector((math.cos(u_ang), 0.3, math.sin(u_ang)))
        out_dir.normalize()
        fwd = (out_dir + Vector((rng.uniform(-0.45, 0.45), rng.uniform(-0.22, 0.42), rng.uniform(-0.45, 0.45)))).normalized()
        ref = Vector((0, 1, 0)) if abs(fwd.y) < 0.85 else Vector((1, 0, 0))
        side = fwd.cross(ref).normalized()
        up = side.cross(fwd).normalized()

        # Olive leaves are slender, elongated lanceolate blades
        L = rng.uniform(0.24, 0.40)
        W = L * rng.uniform(0.30, 0.44)
        arch = L * 0.13

        p0 = p
        p1 = p + fwd * (L * 0.35) + side * (W * 0.5) + up * (arch * 0.6)
        p2 = p + fwd * (L * 0.35) - side * (W * 0.5) + up * (arch * 0.6)
        p3 = p + fwd * (L * 0.72) + side * (W * 0.34) + up * (arch * 0.25)
        p4 = p + fwd * (L * 0.72) - side * (W * 0.34) + up * (arch * 0.25)
        p5 = p + fwd * L - up * (arch * 0.32)

        bm = bmesh.new()
        vs = [bm.verts.new(S(q.x, q.y, q.z)) for q in (p0, p1, p2, p3, p4, p5)]
        bm.faces.new([vs[0], vs[1], vs[2]])
        bm.faces.new([vs[1], vs[3], vs[4], vs[2]])
        bm.faces.new([vs[3], vs[5], vs[4]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm_list.append(bm)


def build_park_planter(mats):
    """id 11 ParkPlanter: Sculpted faceted dark-basalt octagonal planter with bronze rim and
    warm recessed under-glow seam, housing a sculpted twisted olive-like multi-branch tree
    with dense botanical foliage."""
    basalt, slate, bronze, seam_gold, soil, bark, foliage = (
        [], [], [], [], [], [], []
    )

    # 1. Sculpted faceted dark-basalt octagonal planter (y=-0.50..0.88, r=3.02 m)
    # Recessed lower shadow plinth (y=-0.50..0.16)
    basalt.append(build_frustum(0, -0.50, 0.16, 0, 2.86, 2.74, sides=8, phase=math.pi / 8.0, bevel=0.025))
    # Continuous warm recessed under-glow seam wrapping all 8 sides at the undercut!
    seam_gold.append(build_ring_tube(0, 0.18, 0, 2.68, 2.78, 0.028, sides=8, phase=math.pi / 8.0, bevel=0.005, bevel_segs=1))

    # Main faceted octagonal dark-basalt basin wall (y=0.20..0.82, flaring outward slightly then beveling in)
    basalt.append(build_ring_tube(0, 0.50, 0, 2.46, 3.02, 0.30, sides=8, phase=math.pi / 8.0, bevel=0.032))
    # Upper chamfered dark-slate coping lip & brushed-bronze rim trim (y=0.80..0.90)
    slate.append(build_ring_tube(0, 0.85, 0, 2.40, 2.94, 0.048, sides=8, phase=math.pi / 8.0, bevel=0.018))
    bronze.append(build_ring_tube(0, 0.89, 0, 2.38, 2.46, 0.018, sides=8, phase=math.pi / 8.0, bevel=0.005, bevel_segs=1))
    bronze.append(build_ring_tube(0, 0.78, 0, 2.96, 3.05, 0.022, sides=8, phase=math.pi / 8.0, bevel=0.006, bevel_segs=1))

    # 8 sculpted brushed-bronze corner clasps on the octagonal vertices
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi * 0.125
        ca, sa = math.cos(a), math.sin(a)
        bronze.append(build_chamfer_box((ca * 2.98, 0.52, sa * 2.98), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.045, 0.28, 0.11), 0.012, 2))

    # 2. Dark organic soil mound + faceted basalt garden stones
    soil.append(build_frustum(0, 0.42, 0.76, 0, 2.48, 2.42, sides=16, bevel=0.02))
    soil.append(build_frustum(0, 0.74, 0.90, 0, 2.05, 0.78, sides=16, bevel=0.04))
    rng = random.Random(5309)
    for _ in range(14):
        ra = rng.uniform(0.0, 2.0 * math.pi)
        rr = rng.uniform(0.75, 2.15)
        sx = rng.uniform(0.13, 0.26)
        sy = rng.uniform(0.06, 0.13)
        sz = rng.uniform(0.11, 0.22)
        basalt.append(build_chamfer_box((math.cos(ra) * rr, 0.80, math.sin(ra) * rr),
                                        (math.cos(ra), 0, math.sin(ra)), (0, 1, 0), (-math.sin(ra), 0, math.cos(ra)),
                                        (sx, sy, sz), 0.04, 2))

    # 3. SCULPTED TWISTED OLIVE-LIKE MULTI-BRANCH TREE
    # Gnarled, gently leaning & twisted main trunk
    trunk_pts = [
        (0.02, 0.72, -0.02),
        (0.10, 1.08, 0.06),
        (0.16, 1.48, -0.04),
        (0.06, 1.92, -0.10),
        (-0.04, 2.38, -0.02),
        (0.02, 2.78, 0.08),
    ]
    trunk_rads = [0.36, 0.28, 0.24, 0.21, 0.18, 0.14]
    bark.append(build_tapered_tube(trunk_pts, trunk_rads, sides=12, cap_end=True))

    # Secondary twisted companion stem (classic gnarled olive silhouette!)
    stem2_pts = [
        (-0.08, 0.82, 0.06),
        (-0.22, 1.28, 0.16),
        (-0.32, 1.78, 0.10),
        (-0.24, 2.28, 0.18),
    ]
    bark.append(build_tapered_tube(stem2_pts, [0.20, 0.16, 0.13, 0.095], sides=10, cap_end=True))

    # 6 flared surface roots gripping the soil mound
    for k in range(6):
        a = k * (2.0 * math.pi / 6.0) + 0.25
        ca, sa = math.cos(a), math.sin(a)
        r_pts = [
            (ca * 0.18, 1.08, sa * 0.18),
            (ca * 0.46, 0.86, sa * 0.46),
            (ca * 0.82, 0.72, sa * 0.82),
        ]
        bark.append(build_tapered_tube(r_pts, [0.12, 0.08, 0.036], sides=8))

    # Central crown leader
    leader_pts = [
        (0.02, 2.70, 0.08),
        (-0.08, 3.38, -0.04),
        (0.06, 4.10, 0.05),
        (0.10, 4.78, -0.02),
    ]
    bark.append(build_tapered_tube(leader_pts, [0.13, 0.095, 0.062, 0.028], sides=10))
    build_olive_leaf_cluster(foliage, (0.08, 4.92, -0.02), 1.04, 86, rng)
    build_olive_leaf_cluster(foliage, (-0.28, 4.35, -0.22), 0.90, 64, rng)
    build_olive_leaf_cluster(foliage, (0.34, 4.42, 0.24), 0.88, 62, rng)

    # 6 sculptural gnarled primary limbs + 3 secondary sub-branches each + airy olive leaf clusters
    limb_specs = [
        (0.12, 2.25, 0.44, 1.92),
        (1.18, 2.48, 0.52, 2.02),
        (2.24, 2.36, 0.46, 1.88),
        (3.30, 2.58, 0.56, 1.96),
        (4.36, 2.42, 0.48, 1.84),
        (5.42, 2.52, 0.50, 1.88),
    ]
    for az, y_start, elev, length_m in limb_specs:
        ca, sa = math.cos(az), math.sin(az)
        ce, se = math.cos(elev), math.sin(elev)
        p0 = Vector((0.0, y_start, 0.0))
        p1 = p0 + Vector((ca * ce, se, sa * ce)) * (length_m * 0.46) + Vector((rng.uniform(-0.14, 0.14), 0.14, rng.uniform(-0.14, 0.14)))
        p2 = p0 + Vector((ca * ce, se, sa * ce)) * length_m + Vector((rng.uniform(-0.14, 0.14), 0.06, rng.uniform(-0.14, 0.14)))
        bark.append(build_tapered_tube([p0, p1, p2], [0.115, 0.072, 0.034], sides=8))
        build_olive_leaf_cluster(foliage, p2 + Vector((0, 0.16, 0)), 0.94, 68, rng)

        for sub_i, (s_frac, d_az, d_el, s_len) in enumerate(((0.44, 0.56, 0.34, 0.96), (0.66, -0.54, 0.40, 0.88), (0.82, 0.16, 0.64, 0.78))):
            base = p0.lerp(p2, s_frac)
            saz = az + d_az
            sel = elev + d_el
            tip = base + Vector((math.cos(saz) * math.cos(sel), math.sin(sel), math.sin(saz) * math.cos(sel))) * s_len
            mid = base.lerp(tip, 0.52) + Vector((0, 0.08, 0))
            bark.append(build_tapered_tube([base, mid, tip], [0.052, 0.034, 0.016], sides=6))
            build_olive_leaf_cluster(foliage, tip + Vector((0, 0.12, 0)), 0.78 + 0.05 * sub_i, 52, rng)

    emit_groups({
        "basalt": (basalt, 2.0, 0.44, 0.90, -0.5, 1.0, 32.0),
        "slate": (slate, 2.0, 0.48, 0.94, 0.8, 0.9, 32.0),
        "bronze": (bronze, 1.4, 0.54, 0.94, None, 1.05, 32.0),
        "seam_gold": (seam_gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "soil": (soil, 1.8, 0.46, 0.88, None, 0.4, 34.0),
        "bark": (bark, 1.2, 0.48, 0.90, 0.75, 0.6, 42.0),
        "foliage": (foliage, 0.55, 0.52, 0.95, None, 0.0, 0.0, {"canopy_ao_center": (0.0, 4.05, 0.0, 2.50)}),
    }, mats, "monolith_planter")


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
        repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        out_dir = os.path.join(repo_root, "assets", "models")

    os.makedirs(out_dir, exist_ok=True)
    print(f"Building all 12 Concept 3 (Basalt & Gold Meridian) AAA outpost prefabs -> {out_dir}")

    with tempfile.TemporaryDirectory(prefix="outpost_monolith_tex_") as tex_dir:
        generate_monolith_textures(tex_dir)

        targets = [
            ("outpost_monolith_foundation.glb", build_foundation_slab),
            ("outpost_monolith_wall.glb", build_wall_solid),
            ("outpost_monolith_wall_window.glb", build_wall_window),
            ("outpost_monolith_pillar.glb", build_pillar),
            ("outpost_monolith_roof.glb", build_roof_deck),
            ("outpost_monolith_ramp.glb", build_ramp),
            ("outpost_monolith_habitat.glb", build_habitat_pod),
            ("outpost_monolith_watchtower.glb", build_watchtower),
            ("outpost_monolith_landingpad.glb", build_landingpad),
            ("outpost_monolith_beacon.glb", build_beacon_pylon),
            ("outpost_monolith_signboard.glb", build_signboard),
            ("outpost_monolith_planter.glb", build_park_planter),
        ]

        total_tris = 0
        for fname, builder_fn in targets:
            reset_scene()
            mats = create_materials(tex_dir)
            builder_fn(mats)
            total_tris += export_glb(os.path.join(out_dir, fname))

    print(f"Done: exported 12 Concept 3 (Basalt & Gold Meridian) GLB prefabs ({total_tris:,} total tris).")


if __name__ == "__main__":
    main()
