"""Build AAA HD PBR Outpost Prefab Models (.glb) in Blender with CC0 2K Poly Haven PBR textures.

Generates all 12 modular outpost prefabs matching data/prefabs/build.wxprefab footprints and pivots,
matching the dark-basalt + brushed-titanium + warm-bronze + aerospace-ceramic visual standard of
prismatic_arch.glb and wormhole_relay.glb:

  Structural modules (ids 0..5):
    0. outpost_foundation.glb   (FoundationSlab, 4 x 4 x 0.5 m, plinth -1.5..0.5)
    1. outpost_wall.glb         (WallSolid, 4 x 0.25 x 4 m)
    2. outpost_wall_window.glb  (WallWindow, 4 x 0.25 x 4 m)
    3. outpost_pillar.glb       (Pillar, 0.5 x 0.5 x 4 m)
    4. outpost_roof.glb         (RoofDeck, 4 x 4 x 0.4 m)
    5. outpost_ramp.glb         (Ramp, 2 x 4 x 4 m)

  Hero structures (ids 6..9, ~15k-35k tris each):
    6. outpost_habitat.glb      (HabitatPod, 5 x 5 x 4.5 m, stackable)
    7. outpost_watchtower.glb   (WatchTower, 3 x 3 x 18..21.8 m)
    8. outpost_landingpad.glb   (LandingPad, 16 x 16 x 1 m)
    9. outpost_beacon.glb       (BeaconPylon, 1 x 1 x 12.2 m)

  Utility & Decor (ids 10..11):
   10. outpost_signboard.glb    (SignBoard, 3 x 0.25 x 3 m — holographic info terminal)
   11. outpost_planter.glb      (ParkPlanter, 3 x 3 x 1 m + sculpted multi-branch tree)

Usage:
  /usr/bin/blender --background --python tools/build_outpost_glb.py -- [out_dir]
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
from mathutils import Matrix, Vector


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
            headers={"User-Agent": "wormhole-xtrem-outpost-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-outpost-builder"})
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


def generate_outpost_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures (reusing 2K Poly Haven cache)."""
    n = 1024
    micro = fnoise(n, 0.55, 801, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 802)
    grit = fnoise(n, 0.35, 821, kmax=n * 0.45)

    # 1. Dark architectural basalt (dark_rock) — matches prismatic_arch.glb
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is not None:
        diff = load_img_f32(ph_bas["Diffuse"], n)
        arm = load_img_f32(ph_bas["arm"], n)
        nrm = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        col = mix((0.10, 0.11, 0.125), (0.24, 0.255, 0.28), sstep(ln, 0.08, 0.92))
        col *= (0.76 + 0.24 * ao)[..., None] * (0.97 + 0.03 * np.tanh(grit))[..., None]
        rough = np.clip(0.52 + 0.30 * arm[..., 1] + 0.08 * (1.0 - ao), 0.44, 0.90)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.78, 0.78, 1.0], dtype=np.float32),
                                       height_to_normal_f32(0.08 * grit, 1.4), 0.35) * 0.5 + 0.5)
    else:
        col = mix((0.11, 0.12, 0.135), (0.22, 0.235, 0.26), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.68 + 0.10 * np.tanh(-grit), 0.48, 0.88)
        nrm_u8 = to8(height_to_normal_f32(0.14 * subtle + 0.10 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "basalt_normal.jpg"))

    # 2. Aerospace weathered pearl-slate ceramic composite (concrete_floor_painted)
    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.52, 1.0)
        col = mix((0.62, 0.65, 0.69), (0.82, 0.84, 0.865), sstep(ln * 0.65 + 0.35 * (0.5 + 0.22 * subtle), 0.10, 0.90))
        col *= (0.84 + 0.16 * ao)[..., None] * (1.0 + 0.025 * micro)[..., None]
        rough = np.clip(0.32 + 0.22 * arm[..., 1] + 0.05 * (1.0 - ao), 0.26, 0.56)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.42, 0.42, 1.0], dtype=np.float32),
                                       height_to_normal_f32(0.06 * micro, 1.0), 0.40) * 0.5 + 0.5)
    else:
        col = mix((0.64, 0.67, 0.71), (0.82, 0.84, 0.86), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.38 + 0.08 * np.tanh(-subtle), 0.28, 0.52)
        nrm_u8 = to8(height_to_normal_f32(0.08 * micro, 1.1) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "ceramic_normal.jpg"))

    # 3. Dark brushed titanium, satin aluminum trim, and warm brushed bronze (metal_plate_02)
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 811, ax=0.18, ay=3.6)
    brush_n = height_to_normal_f32(brush * 0.09, 1.4)
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ti_col = mix((0.14, 0.155, 0.18), (0.29, 0.315, 0.35), ln)
        ti_rough = np.clip(0.24 + 0.24 * arm[..., 1], 0.20, 0.50)
        al_col = mix((0.50, 0.535, 0.575), (0.72, 0.755, 0.795), ln)
        al_rough = np.clip(0.22 + 0.18 * arm[..., 1], 0.18, 0.42)
        br_col = mix((0.16, 0.13, 0.095), (0.34, 0.27, 0.185), ln)
        br_rough = np.clip(0.24 + 0.22 * arm[..., 1], 0.20, 0.48)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.72, 0.72, 1.0], dtype=np.float32), brush_n, 0.38) * 0.5 + 0.5)
    else:
        t = sstep(brush, -1.0, 1.0)
        ti_col = mix((0.15, 0.165, 0.19), (0.28, 0.305, 0.34), t)
        ti_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.46)
        al_col = mix((0.52, 0.55, 0.59), (0.72, 0.75, 0.79), t)
        al_rough = np.clip(0.24 + 0.07 * np.tanh(brush), 0.16, 0.38)
        br_col = mix((0.16, 0.13, 0.095), (0.32, 0.26, 0.18), t)
        br_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.46)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
    for prefix, c, r in (("titanium", ti_col, ti_rough), ("trim", al_col, al_rough), ("bronze", br_col, br_rough)):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.jpg"))

    # 4. Dark composite asphalt deck (slate_floor_02) & architectural concrete (concrete_floor_02)
    ph_asp = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_asp is not None:
        diff = load_img_f32(ph_asp["Diffuse"], n)
        arm = load_img_f32(ph_asp["arm"], n)
        nrm = load_img_f32(ph_asp["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        asp_col = mix((0.12, 0.135, 0.16), (0.24, 0.26, 0.295), sstep(ln, 0.08, 0.92))
        asp_col *= (0.76 + 0.24 * ao)[..., None] * (0.96 + 0.04 * np.tanh(grit))[..., None]
        asp_rough = np.clip(0.52 + 0.30 * arm[..., 1] + 0.08 * (1.0 - ao), 0.46, 0.90)
        asp_nrm = to8(blend_normals_rnm(nrm * np.array([0.75, 0.75, 1.0], dtype=np.float32),
                                        height_to_normal_f32(0.10 * grit, 1.5), 0.35) * 0.5 + 0.5)
    else:
        asp_col = mix((0.13, 0.145, 0.17), (0.23, 0.25, 0.28), sstep(grit, -1.2, 1.2))
        asp_rough = np.clip(0.68 + 0.10 * np.tanh(-grit), 0.50, 0.88)
        asp_nrm = to8(height_to_normal_f32(0.16 * grit, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(asp_col, 0.0, 1.0)), os.path.join(tex_dir, "asphalt_albedo.jpg"))
    save_gray(asp_rough, os.path.join(tex_dir, "asphalt_rough.png"))
    save_rgb(asp_nrm, os.path.join(tex_dir, "asphalt_normal.jpg"))

    ph_con = fetch_polyhaven_maps("concrete_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_con is not None:
        diff = load_img_f32(ph_con["Diffuse"], n)
        arm = load_img_f32(ph_con["arm"], n)
        nrm = load_img_f32(ph_con["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.42, 1.0)
        con_col = mix((0.26, 0.28, 0.31), (0.43, 0.45, 0.48), sstep(ln, 0.10, 0.90))
        con_col *= (0.78 + 0.22 * ao)[..., None]
        con_rough = np.clip(0.56 + 0.26 * arm[..., 1] + 0.08 * (1.0 - ao), 0.48, 0.90)
        con_nrm = to8(nrm * 0.5 + 0.5)
    else:
        con_col = mix((0.27, 0.29, 0.32), (0.42, 0.44, 0.47), sstep(subtle, -1.1, 1.1))
        con_rough = np.clip(0.66 + 0.12 * np.tanh(-subtle), 0.48, 0.88)
        con_nrm = to8(height_to_normal_f32(0.18 * subtle + 0.10 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(con_col, 0.0, 1.0)), os.path.join(tex_dir, "concrete_albedo.jpg"))
    save_gray(con_rough, os.path.join(tex_dir, "concrete_rough.png"))
    save_rgb(con_nrm, os.path.join(tex_dir, "concrete_normal.jpg"))

    # 5. Photovoltaic solar cell grid (512x512)
    sn = 512
    yy, xx = np.mgrid[0:sn, 0:sn].astype(np.float32) / sn
    cell_x = np.abs(np.mod(xx * 6.0, 1.0) - 0.5)
    cell_y = np.abs(np.mod(yy * 12.0, 1.0) - 0.5)
    bus = np.maximum(sstep(cell_x, 0.46, 0.49), sstep(cell_y, 0.44, 0.48))
    fine = sstep(np.abs(np.mod(xx * 36.0, 1.0) - 0.5), 0.45, 0.49) * 0.35
    grid = np.clip(bus + fine, 0.0, 1.0)
    sol_col = mix((0.04, 0.09, 0.20), (0.56, 0.62, 0.70), grid)
    sol_rough = mix(0.16, 0.36, grid)
    sol_nrm = to8(height_to_normal_f32(-0.20 * bus, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(sol_col, 0.0, 1.0)), os.path.join(tex_dir, "solar_albedo.jpg"))
    save_gray(sol_rough, os.path.join(tex_dir, "solar_rough.png"))
    save_rgb(sol_nrm, os.path.join(tex_dir, "solar_normal.jpg"))

    # 6. Organic furrowed tree bark (from rock_face_03 + directional bark fissures)
    ph_rk = fetch_polyhaven_maps("rock_face_03", ("Diffuse", "nor_gl", "arm"), "2k")
    furrow = fnoise(sn, 1.15, 831, ax=3.8, ay=0.32)
    bark_micro = fnoise(sn, 0.55, 832, ax=1.5, ay=0.8)
    if ph_rk is not None:
        rk_d = load_img_f32(ph_rk["Diffuse"], sn)
        rk_n = load_img_f32(ph_rk["nor_gl"], sn) * 2.0 - 1.0
        ln = luma_norm(rk_d)
        t_b = sstep(0.55 * ln + 0.45 * (0.5 + 0.28 * furrow), 0.12, 0.88)
        bark_col = mix((0.11, 0.082, 0.062), (0.29, 0.225, 0.165), t_b)
        bark_nrm = to8(blend_normals_rnm(rk_n * np.array([0.65, 0.65, 1.0], dtype=np.float32),
                                         height_to_normal_f32(0.24 * furrow + 0.08 * bark_micro, 2.4), 0.75) * 0.5 + 0.5)
    else:
        t_b = sstep(furrow, -1.2, 1.2)
        bark_col = mix((0.11, 0.082, 0.062), (0.28, 0.22, 0.16), t_b)
        bark_nrm = to8(height_to_normal_f32(0.28 * furrow + 0.10 * bark_micro, 2.6) * 0.5 + 0.5)
    bark_rough = np.clip(0.80 + 0.12 * np.tanh(-furrow), 0.68, 0.96)
    save_rgb(to8(np.clip(bark_col, 0.0, 1.0)), os.path.join(tex_dir, "bark_albedo.jpg"))
    save_gray(bark_rough, os.path.join(tex_dir, "bark_rough.png"))
    save_rgb(bark_nrm, os.path.join(tex_dir, "bark_normal.jpg"))

    # 7. Dark garden mulch / soil bed
    soil_n = fnoise(sn, 0.42, 841, kmax=sn * 0.42)
    soil_m = fnoise(sn, 1.25, 842)
    soil_col = mix((0.085, 0.065, 0.048), (0.19, 0.145, 0.105), sstep(0.55 * soil_n + 0.45 * soil_m, -1.2, 1.2))
    soil_rough = np.clip(0.88 + 0.08 * np.tanh(-soil_n), 0.78, 0.97)
    soil_nrm = to8(height_to_normal_f32(0.22 * soil_n + 0.14 * soil_m, 2.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(soil_col, 0.0, 1.0)), os.path.join(tex_dir, "soil_albedo.jpg"))
    save_gray(soil_rough, os.path.join(tex_dir, "soil_rough.png"))
    save_rgb(soil_nrm, os.path.join(tex_dir, "soil_normal.jpg"))

    # 8. Botanical veined foliage texture (natural olive/emerald/sage leaf variation)
    lf_m = fnoise(sn, 1.30, 851)
    lf_f = fnoise(sn, 0.55, 852, ax=2.2, ay=0.8)
    vein = np.exp(-((xx - 0.5) * 18.0) ** 2) * 0.35
    lf_col = mix((0.12, 0.25, 0.09), (0.28, 0.44, 0.17), sstep(0.65 * lf_m + 0.35 * lf_f + vein, -1.0, 1.15))
    lf_rough = np.clip(0.58 + 0.14 * np.tanh(-lf_f), 0.44, 0.78)
    lf_nrm = to8(height_to_normal_f32(0.14 * lf_f + 0.10 * vein, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(lf_col, 0.0, 1.0)), os.path.join(tex_dir, "foliage_albedo.jpg"))
    save_gray(lf_rough, os.path.join(tex_dir, "foliage_rough.png"))
    save_rgb(lf_nrm, os.path.join(tex_dir, "foliage_normal.jpg"))

    print("  generated CC0 photographic + botanical PBR texture set for all 12 outpost prefabs")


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
        "ceramic": make_pbr_mat("outpost_ceramic", tex_dir, "ceramic", metallic=0.08, normal_strength=0.65),
        "titanium": make_pbr_mat("outpost_titanium", tex_dir, "titanium", metallic=0.88, normal_strength=0.80),
        "trim": make_pbr_mat("outpost_trim", tex_dir, "trim", metallic=0.85, normal_strength=0.60),
        "bronze": make_pbr_mat("outpost_bronze", tex_dir, "bronze", metallic=0.82, normal_strength=0.70),
        "asphalt": make_pbr_mat("outpost_asphalt", tex_dir, "asphalt", metallic=0.04, normal_strength=0.88),
        "concrete": make_pbr_mat("outpost_concrete", tex_dir, "concrete", metallic=0.03, normal_strength=0.82),
        "solar": make_pbr_mat("outpost_solar", tex_dir, "solar", metallic=0.55, normal_strength=0.55),
        "bark": make_pbr_mat("outpost_bark", tex_dir, "bark", metallic=0.0, normal_strength=0.95),
        "soil": make_pbr_mat("outpost_soil", tex_dir, "soil", metallic=0.0, normal_strength=0.90),
        "foliage": make_pbr_mat("outpost_foliage", tex_dir, "foliage", metallic=0.0, normal_strength=0.60),
        "glass": make_simple_mat("outpost_glass", (0.16, 0.36, 0.54), metallic=0.12, roughness=0.06),
        "holo": make_simple_mat("outpost_holo", (0.14, 0.72, 0.88), metallic=0.05, roughness=0.10,
                                emission=(0.24, 0.84, 0.96), emission_strength=1.1),
        "crystal": make_simple_mat("outpost_crystal", (0.16, 0.72, 0.88), metallic=0.10, roughness=0.08,
                                   emission=(0.22, 0.80, 0.96), emission_strength=1.25),
        "cyan": make_simple_mat("outpost_cyan", (0.18, 0.78, 0.94), metallic=0.15, roughness=0.16,
                                emission=(0.24, 0.82, 0.96), emission_strength=1.25),
        "amber": make_simple_mat("outpost_amber", (0.94, 0.66, 0.22), metallic=0.15, roughness=0.18,
                                 emission=(0.98, 0.70, 0.24), emission_strength=1.20),
        "paint_white": make_simple_mat("outpost_paint_white", (0.86, 0.89, 0.92), metallic=0.02, roughness=0.58),
        "paint_amber": make_simple_mat("outpost_paint_amber", (0.86, 0.66, 0.20), metallic=0.02, roughness=0.54),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & HIGH-DETAIL BMESH PRIMITIVES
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
        c = min(cut, hx * 0.6, hz * 0.6)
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
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.35)) if curv > 0.0003 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 20.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.65) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.42, -curv * 18.0))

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


def emit_groups(groups, mats, prefix="outpost"):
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
    print(f"  exported {os.path.basename(out_path):28s} ({tris:6,d} tris, {sz_mb:.2f} MB)")
    return tris


# =============================================================================
# 4. STRUCTURAL MODULES (ids 0..5)
# =============================================================================
def build_foundation_slab(mats):
    """id 0 FoundationSlab: 8 x 8 m (halfW=4, halfD=4), plinth y=-1.5..0.14, deck flush at y=0.5."""
    basalt, concrete, titanium, trim, bronze, cyan = [], [], [], [], [], []

    # Deep dark basalt foundation plinth (grounds cleanly on uneven terrain)
    basalt.append(build_chamfer_rect_prism(0, -1.5, 0.14, 0, 4.02, 4.02, 3.98, 3.98, 0.22, 0.20, bevel=0.03))
    # Buttress ribs around perimeter of plinth
    for side in (-1, 1):
        for off in (-2.8, -1.0, 1.0, 2.8):
            basalt.append(build_box(off, -0.45, side * 3.98, 0.22, 0.56, 0.08, bevel=0.02))
            basalt.append(build_box(side * 3.98, -0.45, off, 0.08, 0.56, 0.22, bevel=0.02))

    # Recessed dark titanium expansion channel between plinth and deck
    titanium.append(build_box(0, 0.18, 0, 3.92, 0.07, 3.92, bevel=0.015))

    # Interlocking 4x4 beveled architectural concrete deck tiles (top flush at y=0.50)
    tile_w = 1.94
    for ix in range(4):
        for iz in range(4):
            tx = -2.97 + ix * 1.98
            tz = -2.97 + iz * 1.98
            concrete.append(build_box(tx, 0.36, tz, tile_w * 0.49, 0.14, tile_w * 0.49, bevel=0.022, segs=2))

    # Brushed titanium perimeter fascia beams & corner tie-down plates with bolts
    for s in (-1, 1):
        titanium.append(build_box(0, 0.32, s * 3.94, 3.96, 0.16, 0.07, bevel=0.018))
        titanium.append(build_box(s * 3.94, 0.32, 0, 0.07, 0.16, 3.96, bevel=0.018))
    for sx in (-1, 1):
        for sz in (-1, 1):
            trim.append(build_box(sx * 3.68, 0.485, sz * 3.68, 0.24, 0.02, 0.24, bevel=0.01))
            build_bolt_row(bronze, (sx * 3.56, 0.505, sz * 3.56), (sx * 3.80, 0.505, sz * 3.80), 2, 0.025, 0.014)

    # Subtle bronze-framed recessed edge marker on front edge (+Z)
    bronze.append(build_box(0, 0.30, 3.99, 2.40, 0.055, 0.03, bevel=0.01))
    cyan.append(build_box(0, 0.30, 4.01, 2.25, 0.022, 0.012, bevel=0.004, segs=1))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.92, -1.5, 1.0, 34.0),
        "concrete": (concrete, 2.2, 0.54, 0.96, 0.14, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.5, 0.56, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "foundation")


def build_wall_solid(mats):
    """id 1 WallSolid: 8 x 0.5 x 4 m (x in [-4, 4], z in [-0.25, 0.25], y in [0, 4])."""
    basalt, ceramic, titanium, trim, bronze = [], [], [], [], []

    # Heavy dark basalt dado base (y=0..0.46)
    basalt.append(build_box(0, 0.23, 0, 4.0, 0.23, 0.28, bevel=0.024, segs=2))
    # Recessed horizontal reveal seam
    titanium.append(build_box(0, 0.49, 0, 3.98, 0.04, 0.22, bevel=0.01))

    # Interlocking multi-tier composite hull panels (3 bays x 2 tiers)
    bay_xs = (-2.64, 0.0, 2.64)
    for bx in bay_xs:
        ceramic.append(build_box(bx, 1.32, 0, 1.24, 0.78, 0.235, bevel=0.022, segs=2))
        ceramic.append(build_box(bx, 2.94, 0, 1.24, 0.78, 0.235, bevel=0.022, segs=2))
        # Recessed horizontal belt trim between upper & lower panels
        titanium.append(build_box(bx, 2.13, 0, 1.20, 0.038, 0.255, bevel=0.01))
        # Subtle recessed ventilation louver inset on lower bay
        for side in (-1, 1):
            for ly in (0.85, 0.97, 1.09):
                bronze.append(build_box(bx, ly, side * 0.245, 0.42, 0.025, 0.02, bevel=0.006, segs=1))

    # 4 heavy vertical brushed-titanium exo-ribs with bolted gusset brackets
    for rx in (-3.92, -1.32, 1.32, 3.92):
        titanium.append(build_box(rx, 2.02, 0, 0.11, 1.92, 0.30, bevel=0.02, segs=2))
        # Base & top gusset brackets
        for gy in (0.58, 3.68):
            trim.append(build_box(rx, gy, 0, 0.16, 0.12, 0.32, bevel=0.014))
        for side in (-1, 1):
            build_bolt_row(bronze, (rx, 0.72, side * 0.30), (rx, 3.55, side * 0.30), 5, 0.022, 0.015, (0, 0, side))

    # Top coping cap (y=3.76..4.0)
    titanium.append(build_box(0, 3.88, 0, 4.0, 0.12, 0.29, bevel=0.022, segs=2))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.92, 0.0, 1.0, 34.0),
        "ceramic": (ceramic, 2.4, 0.54, 0.96, 0.46, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.56, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
    }, mats, "wall")


def build_wall_window(mats):
    """id 2 WallWindow: 8 x 0.5 x 4 m with deep-recessed framed glass bay."""
    basalt, ceramic, titanium, trim, bronze, glass = [], [], [], [], [], []

    # Heavy dark basalt sill base (y=0..0.90)
    basalt.append(build_box(0, 0.45, 0, 4.0, 0.45, 0.28, bevel=0.024, segs=2))
    # End ceramic piers (x in [-4, -2.2] and [2.2, 4])
    for sx in (-1, 1):
        ceramic.append(build_box(sx * 3.10, 2.45, 0, 0.88, 1.50, 0.24, bevel=0.022, segs=2))
        titanium.append(build_box(sx * 3.92, 2.02, 0, 0.10, 1.92, 0.30, bevel=0.02, segs=2))
        titanium.append(build_box(sx * 2.22, 2.05, 0, 0.10, 1.25, 0.31, bevel=0.02, segs=2))
        for side in (-1, 1):
            build_bolt_row(bronze, (sx * 2.22, 1.05, side * 0.31), (sx * 2.22, 3.05, side * 0.31), 4, 0.022, 0.015, (0, 0, side))

    # Upper lintel beam & overhang drip cornice (y=3.20..4.0)
    ceramic.append(build_box(0, 3.55, 0, 2.24, 0.30, 0.25, bevel=0.02, segs=2))
    titanium.append(build_box(0, 3.88, 0, 4.0, 0.12, 0.31, bevel=0.022, segs=2))

    # Deep chamfered window surround & sill ledge
    titanium.append(build_box(0, 0.92, 0, 2.26, 0.06, 0.32, bevel=0.016))
    titanium.append(build_box(0, 3.22, 0, 2.26, 0.06, 0.32, bevel=0.016))
    # 3 vertical mullions + 1 horizontal transom bar
    for mx in (-1.08, 0.0, 1.08):
        trim.append(build_box(mx, 2.07, 0, 0.055, 1.12, 0.16, bevel=0.012))
    trim.append(build_box(0, 2.55, 0, 2.16, 0.04, 0.12, bevel=0.01))
    # Recessed bronze glazing gaskets
    for side in (-1, 1):
        bronze.append(build_box(0, 0.98, side * 0.10, 2.16, 0.025, 0.025, bevel=0.006, segs=1))
        bronze.append(build_box(0, 3.16, side * 0.10, 2.16, 0.025, 0.025, bevel=0.006, segs=1))

    # Recessed architectural glass pane
    glass.append(build_box(0, 2.07, 0, 2.14, 1.09, 0.04, bevel=0.0, segs=1))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.92, 0.0, 1.0, 34.0),
        "ceramic": (ceramic, 2.4, 0.54, 0.96, 0.90, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.56, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "wall_window")


def build_pillar(mats):
    """id 3 Pillar: 1 x 1 x 4 m structural column with basalt pedestal & bolted capital."""
    basalt, titanium, trim, bronze = [], [], [], []

    # Sculpted octagonal basalt pedestal base (y=0..0.44)
    basalt.append(build_frustum(0, 0.0, 0.24, 0, 0.64, 0.60, sides=8, phase=math.pi / 8.0, bevel=0.022))
    basalt.append(build_frustum(0, 0.24, 0.44, 0, 0.56, 0.48, sides=8, phase=math.pi / 8.0, bevel=0.02))
    # 4 bolted anchor gussets at base
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_chamfer_box((ca * 0.46, 0.48, sa * 0.46), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                          (0.14, 0.22, 0.055), 0.012, 2))

    # Main fluted titanium column core (y=0.44..3.58)
    titanium.append(build_frustum(0, 0.44, 3.58, 0, 0.42, 0.40, sides=16, bevel=0.015))
    # 8 vertical stiffening ribs around shaft
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        trim.append(build_chamfer_box((ca * 0.43, 2.01, sa * 0.43), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                      (0.045, 1.48, 0.042), 0.01, 2))
    # 3 structural collar rings with bolts
    for cy in (1.15, 2.00, 2.85):
        bronze.append(build_ring_tube(0, cy, 0, 0.39, 0.485, 0.055, sides=16, bevel=0.01))

    # Flared load-bearing capital (y=3.58..4.00)
    titanium.append(build_frustum(0, 3.58, 3.84, 0, 0.46, 0.58, sides=8, phase=math.pi / 8.0, bevel=0.018))
    trim.append(build_chamfer_rect_prism(0, 3.84, 4.00, 0, 0.58, 0.58, 0.58, 0.58, 0.14, 0.14, bevel=0.016))

    emit_groups({
        "basalt": (basalt, 1.8, 0.44, 0.92, 0.0, 1.0, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, 0.44, 1.1, 34.0),
        "trim": (trim, 1.6, 0.56, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
    }, mats, "pillar")


def build_roof_deck(mats):
    """id 4 RoofDeck: 8 x 8 x 0.4 m coffered structural roof slab."""
    basalt, concrete, titanium, trim, solar = [], [], [], [], []

    # Perimeter structural fascia frame (y=0..0.36)
    for s in (-1, 1):
        titanium.append(build_box(0, 0.18, s * 3.86, 4.0, 0.18, 0.14, bevel=0.022, segs=2))
        titanium.append(build_box(s * 3.86, 0.18, 0, 0.14, 0.18, 3.74, bevel=0.022, segs=2))
    # Underside coffered cross-beams
    for off in (-2.0, 0.0, 2.0):
        basalt.append(build_box(off, 0.12, 0, 0.14, 0.12, 3.74, bevel=0.014))
        basalt.append(build_box(0, 0.12, off, 3.74, 0.12, 0.14, bevel=0.014))

    # Recessed interlocking roof deck panels (top flush at y=0.40)
    for ix in (-1, 1):
        for iz in (-1, 1):
            concrete.append(build_box(ix * 1.86, 0.30, iz * 1.86, 1.80, 0.10, 1.80, bevel=0.018))
            # Low-profile recessed photovoltaic strip inset
            solar.append(build_box(ix * 1.86, 0.395, iz * 1.86, 1.35, 0.014, 1.35, bevel=0.006, segs=1))

    # Corner lifting lugs & drainage scuppers
    for sx in (-1, 1):
        for sz in (-1, 1):
            trim.append(build_box(sx * 3.72, 0.38, sz * 3.72, 0.24, 0.03, 0.24, bevel=0.01))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, 0.0, 0.95, 34.0),
        "concrete": (concrete, 2.2, 0.52, 0.96, None, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.5, 0.56, 0.96, None, 1.0, 34.0),
        "solar": (solar, 1.4, 0.50, 0.96, None, 0.4, 24.0),
    }, mats, "roof")


def build_ramp(mats):
    """id 5 Ramp: 4 x 8 x 4 m (x in [-2, 2], z in [-4, 4], rises y=0 at z=-4 to y=4 at z=+4)."""
    basalt, asphalt, titanium, trim, bronze = [], [], [], [], []

    # Sloped structural stringer beams & solid foundation under-wedge
    n_steps = 16
    dz = 8.0 / n_steps
    dy = 4.0 / n_steps
    for i in range(n_steps):
        z_c = -4.0 + (i + 0.5) * dz
        top_y = (i + 1) * dy
        # Solid dark basalt under-support stepping up
        basalt.append(build_box(0, top_y * 0.5 - 0.05, z_c, 1.84, max(0.08, top_y * 0.5 - 0.05), dz * 0.495, bevel=0.014, segs=1))
        # Anti-slip beveled asphalt/steel stair tread
        asphalt.append(build_box(0, top_y - 0.055, z_c, 1.80, 0.055, dz * 0.49, bevel=0.014, segs=2))
        # Brushed aluminum nosing strip on each step front edge
        trim.append(build_box(0, top_y - 0.012, z_c - dz * 0.46, 1.78, 0.016, 0.025, bevel=0.005, segs=1))

    # Inclined heavy titanium side stringers & safety curbs
    slope_dir = Vector((0, 4.0, 8.0)).normalized()
    slope_up = Vector((0, 8.0, -4.0)).normalized()
    slope_len = math.hypot(4.0, 8.0)
    for sx in (-1, 1):
        titanium.append(build_chamfer_box((sx * 1.90, 2.05, 0.0), (1, 0, 0), slope_up, slope_dir,
                                          (0.11, 0.24, slope_len * 0.50), 0.018, 2))
        # Handrail stanchion posts along ramp
        for k in range(5):
            t = k / 4.0
            pz = -3.75 + t * 7.5
            py = t * 3.75 + 0.22
            titanium.append(build_strut((sx * 1.90, py, pz), (sx * 1.90, py + 0.96, pz), 0.036, 10))
            bronze.append(build_box(sx * 1.90, py + 0.06, pz, 0.06, 0.06, 0.06, bevel=0.01, segs=1))
        # Twin brushed-steel tubular handrails
        trim.append(build_strut((sx * 1.90, 1.18, -3.75), (sx * 1.90, 4.93, 3.75), 0.032, 12))
        trim.append(build_strut((sx * 1.90, 0.72, -3.75), (sx * 1.90, 4.47, 3.75), 0.022, 10))

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, 0.0, 0.95, 34.0),
        "asphalt": (asphalt, 2.0, 0.50, 0.94, None, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.58, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
    }, mats, "ramp")


# =============================================================================
# 5. HERO MODEL 1: HABITAT POD (id 6, 10 x 10 x 4.5 m, stackable)
# =============================================================================
def build_habitat_pod(mats):
    """id 6 HabitatPod: Multi-tier pressurized sci-fi habitat with hydraulic legs,
    ribbed chamfered hull plates, armored airlock hatches, deep recessed viewports
    with interior floor/bulkhead depth, roof HVAC/comms array, and exterior piping."""
    basalt, ceramic, titanium, trim, bronze, solar, glass, cyan, amber = (
        [], [], [], [], [], [], [], [], []
    )

    # 1. Heavy dark basalt foundation plinth (y=-1.0..0.42) + 4 hydraulic landing/stacking legs
    basalt.append(build_chamfer_rect_prism(0, -1.0, 0.36, 0, 5.10, 5.10, 4.95, 4.95, 0.85, 0.80, bevel=0.035, bevel_segs=2))
    titanium.append(build_chamfer_rect_prism(0, 0.36, 0.52, 0, 4.92, 4.92, 4.86, 4.86, 0.78, 0.76, bevel=0.022))
    for sx in (-1, 1):
        for sz in (-1, 1):
            # Footpad + angled hydraulic shock strut into corner bulkhead
            basalt.append(build_chamfer_rect_prism(sx * 4.55, -1.0, 0.16, sz * 4.55, 0.62, 0.62, 0.54, 0.54, 0.14, 0.12, bevel=0.02))
            titanium.append(build_strut((sx * 4.55, 0.12, sz * 4.55), (sx * 4.25, 1.05, sz * 4.25), 0.16, 14))
            trim.append(build_strut((sx * 4.55, 0.25, sz * 4.55), (sx * 4.32, 0.88, sz * 4.32), 0.10, 12))
            bronze.append(build_ring_tube(sx * 4.44, 0.48, sz * 4.44, 0.12, 0.20, 0.05, sides=14, bevel=0.01))

    # 2. Inner dark pressurized structural hull core (provides deep recessed interior behind windows!)
    basalt.append(build_chamfer_rect_prism(0, 0.52, 4.18, 0, 4.28, 4.28, 4.24, 4.24, 0.65, 0.65, bevel=0.02))
    # Interior floor/ceiling bulkhead trim shelves visible inside window recesses
    for iy in (1.18, 2.10, 3.02):
        titanium.append(build_chamfer_rect_prism(0, iy - 0.04, iy + 0.04, 0, 4.44, 4.44, 4.44, 4.44, 0.68, 0.68, bevel=0.01))

    # 3. Chamfered pearl-ceramic exterior armor wall panels with deep recessed seams
    # 4 heavy corner armor piers (45-deg chamfered corners)
    for sx in (-1, 1):
        for sz in (-1, 1):
            cx_c, cz_c = sx * 4.15, sz * 4.15
            ceramic.append(build_chamfer_rect_prism(cx_c, 0.52, 4.14, cz_c, 0.72, 0.72, 0.68, 0.68, 0.26, 0.24, bevel=0.024))
            # Corner titanium exo-rib spine with bolts
            d_ang = math.atan2(sz, sx)
            ca, sa = math.cos(d_ang), math.sin(d_ang)
            titanium.append(build_chamfer_box((sx * 4.56, 2.34, sz * 4.56), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                              (0.14, 1.84, 0.24), 0.02, 2))
            build_bolt_row(bronze, (sx * 4.66, 0.78, sz * 4.66), (sx * 4.66, 3.92, sz * 4.66), 7, 0.025, 0.016, (ca, 0, sa))

    # Lower dado & upper header ceramic armor bands on all 4 facades
    for s in (-1, 1):
        # North/South (+/-Z) facades: flanking airlock bays & upper header
        for bx in (-2.55, 2.55):
            ceramic.append(build_box(bx, 0.88, s * 4.62, 1.05, 0.34, 0.16, bevel=0.022))
            ceramic.append(build_box(bx, 3.60, s * 4.62, 1.05, 0.52, 0.16, bevel=0.022))
        ceramic.append(build_box(0.0, 3.68, s * 4.64, 1.44, 0.44, 0.18, bevel=0.022))

        # East/West (+/-X) facades: panoramic recessed window bay with lower & upper hull plates
        for bz in (-1.85, 0.0, 1.85):
            ceramic.append(build_box(s * 4.62, 0.88, bz, 0.16, 0.34, 0.86, bevel=0.022))
            ceramic.append(build_box(s * 4.62, 3.60, bz, 0.16, 0.52, 0.86, bevel=0.022))

    # 4. Armored dual-leaf airlock hatches on front (-Z) and rear (+Z) with keypad & status LEDs
    for s in (-1, 1):
        # Deep chamfered titanium airlock bulkhead frame
        titanium.append(build_box(0.0, 1.92, s * 4.66, 1.38, 1.38, 0.24, bevel=0.025, segs=2))
        # Inner dark armored dual-leaf door panels with seam & grab handles
        for dx in (-0.54, 0.54):
            basalt.append(build_box(dx, 1.86, s * 4.76, 0.50, 1.18, 0.08, bevel=0.018))
            trim.append(build_box(dx, 2.38, s * 4.82, 0.34, 0.22, 0.03, bevel=0.01))
            bronze.append(build_box(dx * 0.35, 1.72, s * 4.85, 0.04, 0.24, 0.035, bevel=0.008))
        # Threshold step plate
        titanium.append(build_box(0.0, 0.46, s * 4.98, 1.28, 0.08, 0.32, bevel=0.016))
        # Keypad housing + warm/cyan status LEDs
        titanium.append(build_box(1.18, 1.76, s * 4.88, 0.11, 0.18, 0.05, bevel=0.01))
        cyan.append(build_box(1.18, 1.86, s * 4.93, 0.06, 0.025, 0.012, bevel=0.004, segs=1))
        amber.append(build_box(1.18, 1.78, s * 4.93, 0.025, 0.02, 0.012, bevel=0.004, segs=1))
        # Subtle recessed over-door transom light strip
        bronze.append(build_box(0.0, 3.16, s * 4.88, 0.96, 0.06, 0.04, bevel=0.01))
        cyan.append(build_box(0.0, 3.16, s * 4.91, 0.84, 0.022, 0.012, bevel=0.004, segs=1))

    # 5. Deep-recessed framed viewport windows on all 4 walls
    for s in (-1, 1):
        # Flanking viewports on +/-Z walls
        for bx in (-2.55, 2.55):
            titanium.append(build_box(bx, 1.24, s * 4.62, 1.02, 0.07, 0.20, bevel=0.014))
            titanium.append(build_box(bx, 3.06, s * 4.62, 1.02, 0.07, 0.20, bevel=0.014))
            for mx in (-0.98, 0.0, 0.98):
                trim.append(build_box(bx + mx, 2.15, s * 4.58, 0.06, 0.88, 0.16, bevel=0.012))
            glass.append(build_box(bx, 2.15, s * 4.46, 0.96, 0.86, 0.035, bevel=0.0, segs=1))

        # Wide 3-bay panoramic viewports on +/-X walls
        titanium.append(build_box(s * 4.62, 1.24, 0.0, 0.20, 0.07, 2.86, bevel=0.014))
        titanium.append(build_box(s * 4.62, 3.06, 0.0, 0.20, 0.07, 2.86, bevel=0.014))
        for mz in (-2.78, -0.94, 0.94, 2.78):
            trim.append(build_box(s * 4.58, 2.15, mz, 0.16, 0.88, 0.065, bevel=0.012))
        glass.append(build_box(s * 4.46, 2.15, 0.0, 0.035, 0.86, 2.76, bevel=0.0, segs=1))

    # 6. Heavy vertical titanium exo-ribs & exterior pressure-piping manifolds
    for s in (-1, 1):
        for off in (-3.62, -1.48, 1.48, 3.62):
            titanium.append(build_box(off, 2.34, s * 4.78, 0.09, 1.84, 0.12, bevel=0.016))
            build_bolt_row(bronze, (off, 0.74, s * 4.89), (off, 3.92, s * 4.89), 6, 0.02, 0.014, (0, 0, s))
        for off in (-2.88, 2.88):
            titanium.append(build_box(s * 4.78, 2.34, off, 0.12, 1.84, 0.09, bevel=0.016))
            build_bolt_row(bronze, (s * 4.89, 0.74, off), (s * 4.89, 3.92, off), 6, 0.02, 0.014, (s, 0, 0))
        # Exterior life-support piping bundle along East/West lower hull
        for py in (0.76, 0.92):
            bronze.append(build_strut((s * 4.76, py, -3.4), (s * 4.76, py, 3.4), 0.045, 10))
        for pz in (-2.4, -0.8, 0.8, 2.4):
            titanium.append(build_box(s * 4.76, 0.84, pz, 0.07, 0.16, 0.06, bevel=0.01, segs=1))

    # 7. Flat interlocking upper bulkhead deck (top flush at y=4.50 so stacked habitats align cleanly!)
    titanium.append(build_chamfer_rect_prism(0, 4.14, 4.42, 0, 4.96, 4.96, 4.88, 4.88, 0.82, 0.80, bevel=0.024))
    ceramic.append(build_chamfer_rect_prism(0, 4.42, 4.50, 0, 4.76, 4.76, 4.72, 4.72, 0.76, 0.74, bevel=0.016))
    # Low-profile recessed skylight + solar array + perimeter HVAC/vent pods (kept compact y<=4.92)
    titanium.append(build_chamfer_rect_prism(0, 4.50, 4.66, 0, 2.65, 2.65, 2.52, 2.52, 0.42, 0.40, bevel=0.018))
    glass.append(build_chamfer_rect_prism(0, 4.62, 4.69, 0, 2.36, 2.36, 2.28, 2.28, 0.36, 0.34, bevel=0.01, bevel_segs=1))
    for off in (-0.80, 0.0, 0.80):
        trim.append(build_box(off, 4.68, 0, 0.045, 0.03, 2.38, bevel=0.008, segs=1))
        trim.append(build_box(0, 4.68, off, 2.38, 0.03, 0.045, bevel=0.008, segs=1))
    # 4 compact rooftop HVAC louver pods & photovoltaic wings along perimeter
    for sx in (-1, 1):
        solar.append(build_box(sx * 3.55, 4.54, 0.0, 0.72, 0.035, 2.60, bevel=0.01, segs=1))
        for sz in (-1, 1):
            titanium.append(build_box(sx * 3.35, 4.68, sz * 3.35, 0.55, 0.18, 0.45, bevel=0.018))
            for ly in (4.58, 4.66, 4.74):
                bronze.append(build_box(sx * 3.35, ly, sz * 3.80, 0.42, 0.02, 0.03, bevel=0.005, segs=1))
    # Compact comms whip mast at corner
    titanium.append(build_frustum(3.95, 4.50, 4.76, 3.95, 0.18, 0.12, sides=10, bevel=0.01))
    trim.append(build_strut((3.95, 4.76, 3.95), (3.95, 5.85, 3.95), 0.025, 8))
    amber.append(build_frustum(3.95, 5.85, 5.95, 3.95, 0.04, 0.02, sides=8, bevel=0.005))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, -1.0, 1.0, 34.0),
        "ceramic": (ceramic, 2.6, 0.54, 0.96, 0.45, 0.85, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.56, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "solar": (solar, 1.4, 0.50, 0.96, None, 0.4, 24.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "habitat")


# =============================================================================
# 6. HERO MODEL 2: WATCHTOWER (id 7, 6 x 6 x 21.8 m)
# =============================================================================
def build_watchtower(mats):
    """id 7 WatchTower: Sculpted tapered basalt/titanium observation tower with
    structural X-bracing, exterior caged maintenance ladder, catwalk balcony & handrail,
    panoramic recessed tinted observation deck with interior console silhouettes,
    tilted parabolic radar dish, twin comms masts & subtle aviation strobe tips."""
    basalt, ceramic, titanium, trim, bronze, glass, cyan, amber = (
        [], [], [], [], [], [], [], []
    )

    # 1. Heavy octagonal basalt anchor plinth (y=-1.5..1.10) + 4 sloped buttress piers
    basalt.append(build_frustum(0, -1.5, 0.85, 0, 3.45, 3.25, sides=8, phase=math.pi / 8.0, bevel=0.04))
    titanium.append(build_frustum(0, 0.85, 1.15, 0, 3.15, 2.95, sides=8, phase=math.pi / 8.0, bevel=0.03))
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        # Heavy angled buttress fin
        basalt.append(build_chamfer_box((ca * 2.55, 2.35, sa * 2.55), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.55, 1.55, 0.34), 0.025, 2))
        titanium.append(build_strut((ca * 3.05, 1.05, sa * 3.05), (ca * 2.05, 5.40, sa * 2.05), 0.16, 12))

    # Armored ground-level entrance airlock on -Z face
    titanium.append(build_box(0, 2.05, -2.55, 0.82, 1.08, 0.55, bevel=0.022))
    basalt.append(build_box(0, 1.98, -3.05, 0.58, 0.92, 0.08, bevel=0.015))
    cyan.append(build_box(0, 2.98, -3.06, 0.52, 0.025, 0.015, bevel=0.004, segs=1))

    # 2. Tapered armored monolith shaft (y=1.15..13.95) with recessed ceramic armor panels & rings
    basalt.append(build_frustum(0, 1.15, 5.60, 0, 2.65, 2.05, sides=8, phase=math.pi / 8.0, bevel=0.03))
    ceramic.append(build_frustum(0, 5.60, 13.95, 0, 1.92, 1.72, sides=8, phase=math.pi / 8.0, bevel=0.025))

    # 8 structural exoskeleton corner columns + 4-tier X-bracing trusses + bolted collar flanges
    tiers = [(1.30, 5.40, 2.75, 2.15), (5.40, 8.25, 2.15, 2.05), (8.25, 11.10, 2.05, 1.96), (11.10, 13.95, 1.96, 1.88)]
    for y0, y1, r0, r1 in tiers:
        titanium.append(build_ring_tube(0, y1, 0, r1 - 0.24, r1 + 0.12, 0.11, sides=16, bevel=0.015))
        for k in range(8):
            a0 = k * math.pi * 0.25 + math.pi / 8.0
            a1 = (k + 1) * math.pi * 0.25 + math.pi / 8.0
            ca0, sa0 = math.cos(a0), math.sin(a0)
            p00 = (ca0 * r0, y0, sa0 * r0)
            p01 = (ca0 * r1, y1, sa0 * r1)
            p10 = (math.cos(a1) * r0, y0, math.sin(a1) * r0)
            p11 = (math.cos(a1) * r1, y1, math.sin(a1) * r1)
            titanium.append(build_strut(p00, p01, 0.085, 10))
            build_bolt_row(bronze, (ca0 * (r1 + 0.12), y1 - 0.04, sa0 * (r1 + 0.12)),
                           (ca0 * (r1 + 0.12), y1 + 0.04, sa0 * (r1 + 0.12)), 2, 0.024, 0.018, (ca0, 0, sa0))
            if k % 2 == 0:  # X-brace every alternate bay for clean architectural rhythm
                trim.append(build_strut(p00, p11, 0.048, 8))
                trim.append(build_strut(p10, p01, 0.048, 8))
        # Vertical insulated cable conduit on +X and -X
        for sx in (-1, 1):
            bronze.append(build_strut((sx * (r0 + 0.04), y0, 0.18), (sx * (r1 + 0.04), y1, 0.18), 0.048, 10))
            bronze.append(build_strut((sx * (r0 + 0.04), y0, -0.18), (sx * (r1 + 0.04), y1, -0.18), 0.048, 10))

    # Secondary roof sensor dish & weather vane on observation deck roof
    titanium.append(build_frustum(0.95, 18.42, 19.02, -0.78, 0.16, 0.11, sides=10, bevel=0.01))
    trim.append(build_dish((0.95, 19.24, -0.78), (0.62, 0.42, -0.66), 0.62, 0.18, rings=5, segs=20))

    # 3. Exterior caged maintenance ladder on +Z side (y=1.4..13.9)
    for lx in (-0.24, 0.24):
        trim.append(build_strut((lx, 1.40, 2.28), (lx, 13.95, 2.02), 0.028, 8))
    n_rungs = 36
    for i in range(n_rungs):
        t = i / (n_rungs - 1)
        ry = 1.55 + t * 12.2
        rz = 2.27 - t * 0.25
        trim.append(build_strut((-0.24, ry, rz), (0.24, ry, rz), 0.018, 6))
        if i % 5 == 0 and ry > 3.2:
            # Safety cage hoop around ladder
            bronze.append(build_ring_tube(0.0, ry, rz + 0.28, 0.30, 0.34, 0.02, sides=12, bevel=0.004, bevel_segs=1))

    # 4. Cantilevered octagonal observation deck + exterior catwalk balcony (y=13.95..17.45)
    # Angled support brackets underneath deck
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_strut((ca * 1.78, 12.65, sa * 1.78), (ca * 3.15, 14.15, sa * 3.15), 0.11, 10))

    # Lower observation deck floor slab & catwalk rim
    titanium.append(build_frustum(0, 13.95, 14.48, 0, 2.35, 3.35, sides=16, bevel=0.025))
    basalt.append(build_frustum(0, 14.48, 14.66, 0, 3.35, 3.35, sides=16, bevel=0.02))

    # Exterior catwalk handrail stanchions & dual rails (r = 3.25)
    for k in range(16):
        a = k * math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        trim.append(build_strut((ca * 3.24, 14.64, sa * 3.24), (ca * 3.24, 15.62, sa * 3.24), 0.028, 8))
    trim.append(build_ring_tube(0, 15.60, 0, 3.21, 3.27, 0.028, sides=24, bevel=0.006, bevel_segs=1))
    trim.append(build_ring_tube(0, 15.14, 0, 3.22, 3.26, 0.02, sides=24, bevel=0.004, bevel_segs=1))

    # Interior observation deck core & console ring silhouettes (visible behind panoramic glass!)
    basalt.append(build_frustum(0, 14.66, 17.20, 0, 1.10, 1.05, sides=12, bevel=0.02))
    titanium.append(build_ring_tube(0, 15.18, 0, 1.85, 2.25, 0.42, sides=16, bevel=0.015))
    # Subtle warm console status accents inside cab
    amber.append(build_ring_tube(0, 15.62, 0, 1.92, 2.12, 0.02, sides=16, bevel=0.004, bevel_segs=1))

    # Angled panoramic tinted observation glass + 12 heavy inclined titanium mullions
    glass.append(build_frustum(0, 14.66, 17.22, 0, 2.66, 2.90, sides=24, bevel=0.0, bevel_segs=1))
    for k in range(12):
        a = k * math.pi / 6.0
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_strut((ca * 2.70, 14.64, sa * 2.70), (ca * 2.94, 17.24, sa * 2.94), 0.075, 10))

    # 5. Stepped armored roof cornice & radome cap (y=17.22..18.70)
    titanium.append(build_frustum(0, 17.22, 17.65, 0, 3.12, 3.04, sides=16, bevel=0.025))
    ceramic.append(build_frustum(0, 17.65, 18.28, 0, 2.86, 2.15, sides=16, bevel=0.025))
    titanium.append(build_frustum(0, 18.28, 18.68, 0, 1.95, 1.45, sides=12, bevel=0.02))

    # 6. Tilted parabolic radar dish + feed horn + twin comms masts + subtle aviation strobe tips
    titanium.append(build_frustum(-0.85, 18.45, 19.35, 0.55, 0.24, 0.18, sides=10, bevel=0.012))
    trim.append(build_dish((-0.85, 19.75, 0.55), (-0.65, 0.48, -0.58), 1.15, 0.34, rings=6, segs=24))
    bronze.append(build_strut((-0.85, 19.75, 0.55), (-1.45, 20.18, 0.02), 0.04, 8))
    # Main central comms mast & secondary whip mast
    titanium.append(build_frustum(0.35, 18.65, 20.45, -0.25, 0.22, 0.10, sides=12, bevel=0.01))
    trim.append(build_strut((0.35, 20.45, -0.25), (0.35, 21.55, -0.25), 0.045, 10))
    for cy in (19.6, 20.3, 21.0):
        bronze.append(build_ring_tube(0.35, cy, -0.25, 0.14, 0.34, 0.025, sides=12, bevel=0.005, bevel_segs=1))
    trim.append(build_strut((1.25, 18.45, 0.75), (1.25, 20.65, 0.75), 0.032, 8))
    # Subtle, crisp aviation strobe tips (small, never blinding)
    cyan.append(build_frustum(0.35, 21.55, 21.82, -0.25, 0.085, 0.03, sides=10, bevel=0.006))
    amber.append(build_frustum(1.25, 20.65, 20.80, 0.75, 0.055, 0.025, sides=8, bevel=0.004))

    emit_groups({
        "basalt": (basalt, 2.4, 0.44, 0.90, -1.5, 1.0, 34.0),
        "ceramic": (ceramic, 2.6, 0.54, 0.96, 5.6, 0.85, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.58, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 28.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "watchtower")


# =============================================================================
# 7. HERO MODEL 3: LANDING PAD (id 8, 32 x 32 x 1 m, top flush at y=1.0)
# =============================================================================
def build_landingpad(mats):
    """id 8 LandingPad: Heavy octagonal reinforced concrete & steel-grate deck
    (top flush at y=1.0), recessed blast-deflector trench, bolted tie-down cleats,
    chamfered approach ramps, inlaid H + rings + chevron markings, and 4 low-profile
    armored perimeter guidance bollards."""
    basalt, concrete, asphalt, titanium, trim, bronze, paint_white, paint_amber, cyan, amber = (
        [], [], [], [], [], [], [], [], [], []
    )

    # 1. Deep octagonal dark-basalt foundation plinth (y=-2.0..0.72)
    basalt.append(build_chamfer_rect_prism(0, -2.0, 0.72, 0, 16.0, 16.0, 15.65, 15.65, 4.4, 4.2, bevel=0.06, bevel_segs=2))

    # 2. 4 chamfered approach ramps on cardinal sides + angled blast-deflector aprons
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        # Main concrete ramp apron
        concrete.append(build_chamfer_box((ca * 15.55, 0.46, sa * 15.55), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                          (0.65, 0.42, 4.40), 0.03, 2))
        # Structural blast-deflector buttress ribs along each edge
        for off in (-8.5, -5.5, -2.5, 0.0, 2.5, 5.5, 8.5):
            px = ca * 15.65 - sa * off
            pz = sa * 15.65 + ca * off
            titanium.append(build_chamfer_box((px, 0.35, pz), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                              (0.32, 0.58, 0.16), 0.016, 2))

    # 3. Reinforced composite asphalt & concrete octagonal landing deck (top flush at y=1.00)
    concrete.append(build_chamfer_rect_prism(0, 0.72, 0.96, 0, 15.45, 15.45, 15.30, 15.30, 4.15, 4.10, bevel=0.03))
    asphalt.append(build_chamfer_rect_prism(0, 0.88, 1.00, 0, 13.80, 13.80, 13.75, 13.75, 3.60, 3.58, bevel=0.025))

    # 4. Recessed blast-deflector trench ring (r=11.4..12.1) with bolted steel-grate louvers
    titanium.append(build_ring_tube(0, 0.96, 0, 11.35, 12.15, 0.045, sides=32, bevel=0.01))
    for k in range(32):
        a = k * math.pi / 16.0
        ca, sa = math.cos(a), math.sin(a)
        trim.append(build_chamfer_box((ca * 11.75, 0.995, sa * 11.75), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                      (0.36, 0.015, 0.14), 0.005, 1))

    # 5. Perimeter bolted tie-down cleats & anchor rings (16 around deck)
    for k in range(16):
        a = k * math.pi / 8.0 + math.pi / 16.0
        ca, sa = math.cos(a), math.sin(a)
        rx, rz = ca * 13.10, sa * 13.10
        titanium.append(build_chamfer_box((rx, 1.01, rz), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                          (0.32, 0.035, 0.24), 0.01, 2))
        bronze.append(build_ring_tube(rx, 1.055, rz, 0.08, 0.14, 0.025, sides=10, bevel=0.005, bevel_segs=1))

    # 6. Crisp inlaid landing markings (H + dual concentric rings + cardinal approach chevrons)
    paint_amber.append(build_ring_tube(0, 1.006, 0, 8.65, 9.15, 0.008, sides=48, bevel=0.002, bevel_segs=1))
    paint_white.append(build_ring_tube(0, 1.006, 0, 10.65, 10.95, 0.008, sides=48, bevel=0.002, bevel_segs=1))
    # Crisp central H
    paint_white.append(build_box(-2.45, 1.006, 0.0, 0.55, 0.008, 4.10, bevel=0.002, segs=1))
    paint_white.append(build_box(2.45, 1.006, 0.0, 0.55, 0.008, 4.10, bevel=0.002, segs=1))
    paint_white.append(build_box(0.0, 1.006, 0.0, 2.45, 0.008, 0.55, bevel=0.002, segs=1))
    # Approach chevrons on 4 cardinal directions
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        for step_r in (12.65, 13.35):
            for wing in (-1, 1):
                px = ca * step_r - sa * (wing * 0.55)
                pz = sa * step_r + ca * (wing * 0.55)
                wa = a + wing * 0.55
                paint_amber.append(build_chamfer_box((px, 1.006, pz), (math.cos(wa), 0, math.sin(wa)),
                                                     (0, 1, 0), (-math.sin(wa), 0, math.cos(wa)),
                                                     (0.18, 0.008, 0.65), 0.002, 1))

    # 7. 8 low-profile recessed perimeter guidance lamps + 4 armored corner guide bollards
    for k in range(8):
        a = k * math.pi * 0.25 + math.pi / 8.0
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_frustum(ca * 14.35, 0.96, 1.12, sa * 14.35, 0.28, 0.22, sides=10, bevel=0.01))
        amber.append(build_frustum(ca * 14.35, 1.10, 1.16, sa * 14.35, 0.14, 0.10, sides=10, bevel=0.005))

    for sx in (-1, 1):
        for sz in (-1, 1):
            bx, bz = sx * 14.2, sz * 14.2
            basalt.append(build_frustum(bx, 0.92, 1.24, bz, 0.66, 0.54, sides=8, phase=math.pi / 8.0, bevel=0.02))
            titanium.append(build_frustum(bx, 1.24, 1.62, bz, 0.44, 0.34, sides=8, phase=math.pi / 8.0, bevel=0.018))
            # Armored protective louver cage around subtle cyan/amber guidance lens
            for ck in range(4):
                ca = math.cos(ck * math.pi * 0.5)
                sa = math.sin(ck * math.pi * 0.5)
                trim.append(build_strut((bx + ca * 0.30, 1.56, bz + sa * 0.30),
                                        (bx + ca * 0.22, 1.88, bz + sa * 0.22), 0.028, 8))
            titanium.append(build_frustum(bx, 1.84, 1.94, bz, 0.28, 0.20, sides=8, bevel=0.01))
            cyan.append(build_frustum(bx, 1.62, 1.82, bz, 0.16, 0.14, sides=12, bevel=0.006))

    emit_groups({
        "basalt": (basalt, 3.2, 0.44, 0.90, -2.0, 0.95, 34.0),
        "concrete": (concrete, 3.0, 0.52, 0.94, 0.72, 0.85, 34.0),
        "asphalt": (asphalt, 2.8, 0.48, 0.94, 0.88, 0.80, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.58, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "paint_white": (paint_white, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "paint_amber": (paint_amber, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "landingpad")


# =============================================================================
# 8. HERO MODEL 4: BEACON PYLON (id 9, 2 x 2 x 12.2 m)
# =============================================================================
def build_beacon_pylon(mats):
    """id 9 BeaconPylon: Sculpted dark-basalt & brushed-titanium subspace relay pylon
    with stacked cooling fins, insulated cable conduits, armored service panel,
    bronze-framed micro-slits, and a tri-prong emitter crown around a faceted
    crystalline energy core (matching prismatic_arch / wormhole_relay aesthetic)."""
    basalt, titanium, trim, bronze, crystal, cyan, amber = (
        [], [], [], [], [], [], []
    )

    # 1. Stepped octagonal dark-basalt anchor plinth (y=-1.0..1.05) + 4 hydraulic anchor struts
    basalt.append(build_frustum(0, -1.0, 0.48, 0, 1.45, 1.32, sides=8, phase=math.pi / 8.0, bevel=0.03))
    basalt.append(build_frustum(0, 0.48, 1.05, 0, 1.24, 1.02, sides=8, phase=math.pi / 8.0, bevel=0.025))
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_chamfer_box((ca * 1.10, 0.72, sa * 1.10), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                          (0.28, 0.44, 0.16), 0.018, 2))
        titanium.append(build_strut((ca * 1.18, 0.95, sa * 1.18), (ca * 0.68, 3.10, sa * 0.68), 0.095, 10))
        bronze.append(build_ring_tube(ca * 0.95, 1.95, sa * 0.95, 0.08, 0.13, 0.04, sides=10, bevel=0.008))

    # 2. Tapered sculpted dark-basalt & titanium relay shaft (y=1.05..9.15)
    basalt.append(build_frustum(0, 1.05, 9.15, 0, 0.84, 0.52, sides=8, phase=math.pi / 8.0, bevel=0.022))

    # 4 vertical titanium armor spines & insulated bronze cable conduits
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_strut((ca * 0.82, 1.15, sa * 0.82), (ca * 0.52, 9.10, sa * 0.52), 0.085, 10))
        # Twin insulated conduits offset along diagonal
        ad = a + math.pi * 0.25
        cd, sd = math.cos(ad), math.sin(ad)
        bronze.append(build_strut((cd * 0.78, 1.20, sd * 0.78), (cd * 0.50, 8.90, sd * 0.50), 0.042, 10))

    # 14 stacked horizontal titanium cooling fins along shaft (y=2.2..8.6) + bolted collar clamps
    for i in range(14):
        t = i / 13.0
        fy = 2.25 + t * 6.35
        r_shaft = 0.80 - t * 0.26
        titanium.append(build_ring_tube(0, fy, 0, r_shaft - 0.05, r_shaft + 0.14, 0.032, sides=16, bevel=0.008))
        if i % 3 == 0:
            for ck in range(8):
                ca, sa = math.cos(ck * math.pi * 0.25), math.sin(ck * math.pi * 0.25)
                build_bolt_row(bronze, (ca * (r_shaft + 0.13), fy - 0.015, sa * (r_shaft + 0.13)),
                               (ca * (r_shaft + 0.13), fy + 0.015, sa * (r_shaft + 0.13)), 1, 0.022, 0.016, (ca, 0, sa))

    # Armored bolted service access panel on -Z face (y=1.2..2.5)
    titanium.append(build_box(0.0, 1.85, -0.84, 0.34, 0.56, 0.08, bevel=0.016))
    build_bolt_row(bronze, (-0.28, 1.38, -0.92), (-0.28, 2.32, -0.92), 4, 0.016, 0.012, (0, 0, -1))
    build_bolt_row(bronze, (0.28, 1.38, -0.92), (0.28, 2.32, -0.92), 4, 0.016, 0.012, (0, 0, -1))
    amber.append(build_box(0.16, 2.22, -0.92, 0.05, 0.02, 0.01, bevel=0.003, segs=1))

    # Razor-thin bronze-framed vertical status slits (matching prismatic_arch aesthetic!)
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        for sy in (3.6, 5.8, 7.6):
            t = (sy - 1.05) / 8.10
            r_s = 0.84 - t * 0.30
            bronze.append(build_chamfer_box((ca * (r_s + 0.03), sy, sa * (r_s + 0.03)),
                                            (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                            (0.03, 0.42, 0.055), 0.008, 1))
            cyan.append(build_chamfer_box((ca * (r_s + 0.055), sy, sa * (r_s + 0.055)),
                                          (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                          (0.012, 0.36, 0.018), 0.003, 1))

    # 3. Emitter collar & tri-prong brushed-titanium crown (y=9.10..12.20)
    titanium.append(build_frustum(0, 9.05, 9.48, 0, 0.66, 0.88, sides=12, bevel=0.02))
    bronze.append(build_ring_tube(0, 9.52, 0, 0.52, 0.90, 0.06, sides=18, bevel=0.012))
    # 3 sculpted curved emitter prongs cradling the crystal core
    for k in range(3):
        a = k * (2.0 * math.pi / 3.0) + math.pi / 6.0
        ca, sa = math.cos(a), math.sin(a)
        pts = [
            (ca * 0.72, 9.45, sa * 0.72),
            (ca * 1.06, 10.15, sa * 1.06),
            (ca * 1.04, 11.15, sa * 1.04),
            (ca * 0.68, 12.15, sa * 0.68),
        ]
        # Build articulated titanium prong segments + bronze harmonic inductors
        for idx in range(len(pts) - 1):
            p0, p1 = Vector(pts[idx]), Vector(pts[idx + 1])
            mid = (p0 + p1) * 0.5
            ax_y = (p1 - p0).normalized()
            ax_z = Vector((-sa, 0, ca))
            ax_x = ax_y.cross(ax_z).normalized()
            titanium.append(build_chamfer_box(mid, ax_x, ax_y, ax_z,
                                              (0.13 - idx * 0.015, (p1 - p0).length * 0.52, 0.16 - idx * 0.02),
                                              0.02, 2))
            trim.append(build_chamfer_box(mid - Vector((ca, 0, sa)) * 0.09, ax_x, ax_y, ax_z,
                                          (0.05, (p1 - p0).length * 0.44, 0.08), 0.01, 1))
            # Sculpted bronze induction coil ribs on each emitter prong
            for rib_t in (0.25, 0.50, 0.75):
                rp = p0.lerp(p1, rib_t)
                bronze.append(build_chamfer_box(rp, ax_x, ax_y, ax_z, (0.16, 0.03, 0.19), 0.008, 1))

    # 3 harmonic containment rings around crystal core
    for ry, rr in ((9.88, 0.56), (10.72, 0.64), (11.56, 0.52)):
        bronze.append(build_ring_tube(0, ry, 0, rr - 0.06, rr, 0.032, sides=24, bevel=0.008))

    # 4. Faceted translucent crystalline subspace energy core (y=9.65..11.85, role 7 crystal!)
    # Sculpted double-ended hexagonal prism crystal (never a flat neon cylinder!)
    crystal.append(build_frustum(0, 9.65, 10.12, 0, 0.04, 0.28, sides=6, bevel=0.012))
    crystal.append(build_frustum(0, 10.12, 11.38, 0, 0.28, 0.26, sides=6, bevel=0.015))
    crystal.append(build_frustum(0, 11.38, 11.88, 0, 0.26, 0.03, sides=6, bevel=0.012))

    emit_groups({
        "basalt": (basalt, 2.0, 0.44, 0.90, -1.0, 1.0, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.58, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "crystal": (crystal, 1.2, 0.5, 1.0, None, 0.0, 18.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "beacon")


# =============================================================================
# 9. UTILITY: SIGNBOARD — HOLOGRAPHIC INFO KIOSK (id 10, 6 x 0.5 x 3 m)
# =============================================================================
def build_signboard(mats):
    """id 10 SignBoard: Sleek dark-basalt & machined-titanium holographic colony
    info kiosk with a thin translucent cyan-tinted glass holo-pane (matching
    prismatic_arch.glb's console — ZERO blinding flat cyan rectangle!)."""
    basalt, titanium, trim, bronze, holo, amber = [], [], [], [], [], []

    # 1. Stepped dark-basalt architectural plinth base (y=0..0.28)
    basalt.append(build_chamfer_rect_prism(0, 0.0, 0.14, 0, 2.95, 0.48, 2.86, 0.42, 0.22, 0.20, bevel=0.02))
    basalt.append(build_chamfer_rect_prism(0, 0.14, 0.28, 0, 2.74, 0.36, 2.66, 0.32, 0.18, 0.16, bevel=0.018))

    # 2. Central dark-basalt & titanium projector console cabinet (y=0.28..1.06)
    basalt.append(build_chamfer_rect_prism(0, 0.28, 1.04, 0, 2.15, 0.26, 2.02, 0.22, 0.14, 0.12, bevel=0.02))
    # Rear & front cooling louver fins on cabinet
    for side in (-1, 1):
        for ly in (0.48, 0.62, 0.76):
            titanium.append(build_box(0.0, ly, side * 0.24, 1.48, 0.025, 0.03, bevel=0.006, segs=1))
    # Machined titanium emitter trough lip at y=1.04..1.14
    titanium.append(build_box(0.0, 1.08, 0.0, 2.48, 0.065, 0.24, bevel=0.016))
    bronze.append(build_box(0.0, 1.135, 0.0, 2.34, 0.022, 0.10, bevel=0.006, segs=1))

    # 3. Twin sculpted machined-titanium side stanchion pylons (x = +/-2.46, y=0.26..2.98)
    for sx in (-1, 1):
        titanium.append(build_chamfer_rect_prism(sx * 2.48, 0.26, 2.96, 0, 0.20, 0.26, 0.16, 0.20, 0.06, 0.05, bevel=0.018))
        # Bolted anchor flanges & side armor ribs
        trim.append(build_box(sx * 2.48, 0.34, 0.0, 0.26, 0.06, 0.30, bevel=0.012))
        trim.append(build_box(sx * 2.48, 2.92, 0.0, 0.22, 0.06, 0.24, bevel=0.012))
        bronze.append(build_box(sx * 2.62, 1.98, 0.0, 0.035, 0.85, 0.12, bevel=0.008))
        for side in (-1, 1):
            build_bolt_row(bronze, (sx * 2.48, 0.55, side * 0.22), (sx * 2.48, 2.75, side * 0.22), 5, 0.018, 0.012, (0, 0, side))
        # Small warm amber status indicator on top corner
        amber.append(build_box(sx * 2.48, 2.99, 0.0, 0.06, 0.02, 0.06, bevel=0.004, segs=1))

    # 4. Sleek cantilevered top canopy visor bar (y=2.86..2.98)
    titanium.append(build_box(0.0, 2.91, 0.0, 2.52, 0.06, 0.20, bevel=0.016))
    bronze.append(build_box(0.0, 2.845, 0.0, 2.34, 0.022, 0.09, bevel=0.006, segs=1))

    # Corner machined glass-clamping brackets
    for sx in (-1, 1):
        for cy in (1.22, 2.76):
            trim.append(build_box(sx * 2.28, cy, 0.0, 0.12, 0.08, 0.09, bevel=0.01))

    # 5. Thin translucent cyan-tinted glass holographic display pane (single planar quad, zero double-alpha!)
    bm_holo = bmesh.new()
    v0 = bm_holo.verts.new(S(-2.32, 1.16, 0.0))
    v1 = bm_holo.verts.new(S(2.32, 1.16, 0.0))
    v2 = bm_holo.verts.new(S(2.32, 2.82, 0.0))
    v3 = bm_holo.verts.new(S(-2.32, 2.82, 0.0))
    bm_holo.faces.new([v0, v1, v2, v3])
    bmesh.ops.recalc_face_normals(bm_holo, faces=bm_holo.faces)
    holo.append(bm_holo)

    emit_groups({
        "basalt": (basalt, 2.0, 0.44, 0.90, 0.0, 1.0, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "trim": (trim, 1.6, 0.58, 0.96, None, 1.0, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "holo": (holo, 1.0, 0.5, 1.0, None, 0.0, 0.0, {"planar_uv_xy": (-2.32, 2.32, 1.16, 2.82)}),
    }, mats, "signboard")


# =============================================================================
# 10. DECOR: PARK PLANTER + SCULPTED MULTI-BRANCH TREE (id 11, r=3 m, h=5.6 m)
# =============================================================================
def build_leaf_cluster(bm_list, center, radius, count, rng):
    """Add a cluster of individual sculpted curved diamond/lanceolate leaf blades (ZERO spheres!)."""
    c = Vector(center)
    for _ in range(count):
        # Random point in oblate cluster around branch tip
        u_ang = rng.uniform(0.0, 2.0 * math.pi)
        v_rad = radius * (rng.uniform(0.15, 1.0) ** 0.55)
        h_off = rng.uniform(-radius * 0.45, radius * 0.52)
        p = c + Vector((math.cos(u_ang) * v_rad, h_off, math.sin(u_ang) * v_rad))

        # Leaf orientation: radiates outward & slightly drooping
        out_dir = (p - c)
        if out_dir.length < 1e-4:
            out_dir = Vector((math.cos(u_ang), 0.3, math.sin(u_ang)))
        out_dir.normalize()
        fwd = (out_dir + Vector((rng.uniform(-0.4, 0.4), rng.uniform(-0.25, 0.45), rng.uniform(-0.4, 0.4)))).normalized()
        ref = Vector((0, 1, 0)) if abs(fwd.y) < 0.85 else Vector((1, 0, 0))
        side = fwd.cross(ref).normalized()
        up = side.cross(fwd).normalized()

        L = rng.uniform(0.28, 0.46)
        W = L * rng.uniform(0.36, 0.52)
        arch = L * 0.14

        # 6-vertex slightly curved lanceolate leaf blade (4 triangles)
        p0 = p
        p1 = p + fwd * (L * 0.35) + side * (W * 0.5) + up * (arch * 0.6)
        p2 = p + fwd * (L * 0.35) - side * (W * 0.5) + up * (arch * 0.6)
        p3 = p + fwd * (L * 0.72) + side * (W * 0.36) + up * (arch * 0.25)
        p4 = p + fwd * (L * 0.72) - side * (W * 0.36) + up * (arch * 0.25)
        p5 = p + fwd * L - up * (arch * 0.35)

        bm = bmesh.new()
        vs = [bm.verts.new(S(q.x, q.y, q.z)) for q in (p0, p1, p2, p3, p4, p5)]
        bm.faces.new([vs[0], vs[1], vs[2]])
        bm.faces.new([vs[1], vs[3], vs[4], vs[2]])
        bm.faces.new([vs[3], vs[5], vs[4]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        bm_list.append(bm)


def build_park_planter(mats):
    """id 11 ParkPlanter: Architectural chamfered octagonal basalt/concrete raised planter
    with recessed trim, dark soil/mulch bed & stones, and a realistic sculpted multi-branch
    ornamental tree with layered leaf clusters (ZERO sphere-blob trees!)."""
    basalt, concrete, titanium, bronze, soil, bark, foliage, amber = (
        [], [], [], [], [], [], [], []
    )

    # 1. Architectural octagonal raised planter wall (y=-0.5..0.88, r=3.02 m)
    # Outer dark basalt foundation skirt
    basalt.append(build_frustum(0, -0.50, 0.22, 0, 3.06, 3.00, sides=12, phase=math.pi / 12.0, bevel=0.03))
    # Main architectural concrete planter ring wall
    concrete.append(build_ring_tube(0, 0.52, 0, 2.52, 2.98, 0.32, sides=12, phase=math.pi / 12.0, bevel=0.025))
    # Recessed dark titanium reveal groove + coping lip cap (y=0.80..0.90)
    titanium.append(build_ring_tube(0, 0.24, 0, 2.86, 2.96, 0.04, sides=12, phase=math.pi / 12.0, bevel=0.01))
    basalt.append(build_ring_tube(0, 0.86, 0, 2.48, 3.04, 0.05, sides=12, phase=math.pi / 12.0, bevel=0.018))

    # 12 bolted bronze corner trim plates + 6 subtle warm-amber under-lip accent lights
    for k in range(12):
        a = k * math.pi / 6.0 + math.pi / 12.0
        ca, sa = math.cos(a), math.sin(a)
        bronze.append(build_chamfer_box((ca * 2.97, 0.54, sa * 2.97), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                        (0.035, 0.26, 0.08), 0.01, 1))
        if k % 2 == 0:
            amber.append(build_chamfer_box((ca * 2.95, 0.78, sa * 2.95), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                           (0.02, 0.018, 0.16), 0.004, 1))

    # 2. Dark organic soil/mulch mound bed (y=0.66..0.86) + decorative basalt river stones
    soil.append(build_frustum(0, 0.40, 0.76, 0, 2.56, 2.52, sides=16, bevel=0.02))
    soil.append(build_frustum(0, 0.74, 0.88, 0, 2.15, 0.85, sides=16, bevel=0.04))
    rng = random.Random(4207)
    for _ in range(14):
        ra = rng.uniform(0.0, 2.0 * math.pi)
        rr = rng.uniform(0.85, 2.25)
        sx = rng.uniform(0.14, 0.28)
        sy = rng.uniform(0.07, 0.14)
        sz = rng.uniform(0.12, 0.24)
        basalt.append(build_chamfer_box((math.cos(ra) * rr, 0.79, math.sin(ra) * rr),
                                        (math.cos(ra), 0, math.sin(ra)), (0, 1, 0), (-math.sin(ra), 0, math.cos(ra)),
                                        (sx, sy, sz), 0.045, 2))

    # 3. Sculpted multi-branch ornamental tree (flared roots, organic curved trunk, 5 primary limbs, 15 sub-branches)
    trunk_pts = [
        (0.00, 0.72, 0.00),
        (0.04, 1.15, -0.02),
        (0.08, 1.68, 0.03),
        (0.03, 2.22, 0.06),
        (-0.02, 2.75, 0.02),
    ]
    trunk_rads = [0.34, 0.25, 0.21, 0.18, 0.15]
    bark.append(build_tapered_tube(trunk_pts, trunk_rads, sides=12, cap_end=True))

    # 5 flared root buttresses gripping the soil mound
    for k in range(5):
        a = k * (2.0 * math.pi / 5.0) + 0.3
        ca, sa = math.cos(a), math.sin(a)
        r_pts = [
            (ca * 0.16, 1.12, sa * 0.16),
            (ca * 0.42, 0.88, sa * 0.42),
            (ca * 0.78, 0.72, sa * 0.78),
        ]
        bark.append(build_tapered_tube(r_pts, [0.12, 0.085, 0.04], sides=8))

    # Central leader branch continuing upward to crown
    leader_pts = [
        (-0.02, 2.68, 0.02),
        (-0.08, 3.45, -0.05),
        (0.04, 4.25, 0.06),
        (0.08, 4.95, 0.02),
    ]
    bark.append(build_tapered_tube(leader_pts, [0.14, 0.10, 0.065, 0.03], sides=10))
    build_leaf_cluster(foliage, (0.06, 5.12, 0.02), 1.02, 68, rng)
    build_leaf_cluster(foliage, (-0.22, 4.45, -0.18), 0.88, 52, rng)
    build_leaf_cluster(foliage, (0.28, 4.55, 0.22), 0.84, 48, rng)

    # 5 primary limbs + 3 secondary sub-branches each + layered airy leaf clusters
    limb_specs = [
        (0.15, 2.45, 0.48, 1.85),
        (1.42, 2.62, 0.56, 1.95),
        (2.68, 2.52, 0.50, 1.80),
        (3.95, 2.70, 0.62, 1.90),
        (5.18, 2.58, 0.54, 1.75),
    ]
    for az, y_start, elev, length_m in limb_specs:
        ca, sa = math.cos(az), math.sin(az)
        ce, se = math.cos(elev), math.sin(elev)
        p0 = Vector((0.0, y_start, 0.0))
        p1 = p0 + Vector((ca * ce, se, sa * ce)) * (length_m * 0.48) + Vector((0, 0.10, 0))
        p2 = p0 + Vector((ca * ce, se, sa * ce)) * length_m + Vector((rng.uniform(-0.12, 0.12), 0.06, rng.uniform(-0.12, 0.12)))
        bark.append(build_tapered_tube([p0, p1, p2], [0.12, 0.075, 0.036], sides=8))
        # Leaf cluster at primary limb tip
        build_leaf_cluster(foliage, p2 + Vector((0, 0.18, 0)), 0.92, 56, rng)

        # 3 secondary sub-branches off each primary limb
        for sub_i, (s_frac, d_az, d_el, s_len) in enumerate(((0.45, 0.58, 0.35, 0.95), (0.68, -0.55, 0.42, 0.88), (0.82, 0.18, 0.68, 0.78))):
            base = p0.lerp(p2, s_frac)
            saz = az + d_az
            sel = elev + d_el
            tip = base + Vector((math.cos(saz) * math.cos(sel), math.sin(sel), math.sin(saz) * math.cos(sel))) * s_len
            mid = base.lerp(tip, 0.52) + Vector((0, 0.08, 0))
            bark.append(build_tapered_tube([base, mid, tip], [0.055, 0.036, 0.018], sides=6))
            build_leaf_cluster(foliage, tip + Vector((0, 0.12, 0)), 0.76 + 0.06 * sub_i, 44, rng)

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, -0.5, 1.0, 34.0),
        "concrete": (concrete, 2.2, 0.54, 0.94, 0.22, 0.85, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.1, 34.0),
        "bronze": (bronze, 1.4, 0.50, 0.92, None, 1.0, 32.0),
        "soil": (soil, 1.8, 0.46, 0.88, None, 0.4, 34.0),
        "bark": (bark, 1.2, 0.48, 0.90, 0.75, 0.6, 42.0),
        "foliage": (foliage, 0.55, 0.52, 0.95, None, 0.0, 0.0, {"canopy_ao_center": (0.0, 4.15, 0.0, 2.45)}),
        "amber": (amber, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "planter")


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
    print(f"Building all 12 AAA outpost prefabs -> {out_dir}")

    with tempfile.TemporaryDirectory(prefix="outpost_aaa_tex_") as tex_dir:
        generate_outpost_textures(tex_dir)

        targets = [
            ("outpost_foundation.glb", build_foundation_slab),
            ("outpost_wall.glb", build_wall_solid),
            ("outpost_wall_window.glb", build_wall_window),
            ("outpost_pillar.glb", build_pillar),
            ("outpost_roof.glb", build_roof_deck),
            ("outpost_ramp.glb", build_ramp),
            ("outpost_habitat.glb", build_habitat_pod),
            ("outpost_watchtower.glb", build_watchtower),
            ("outpost_landingpad.glb", build_landingpad),
            ("outpost_beacon.glb", build_beacon_pylon),
            ("outpost_signboard.glb", build_signboard),
            ("outpost_planter.glb", build_park_planter),
        ]

        total_tris = 0
        for fname, builder_fn in targets:
            reset_scene()
            mats = create_materials(tex_dir)
            builder_fn(mats)
            total_tris += export_glb(os.path.join(out_dir, fname))

    print(f"Done: exported 12 AAA outpost GLB prefabs ({total_tris:,} total tris).")


if __name__ == "__main__":
    main()
