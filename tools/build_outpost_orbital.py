"""Build AAA HD PBR Outpost Prefab Models — Concept 1: "Orbital Clean (Ceramique & Titane)".

Generates all 12 modular outpost prefabs matching data/prefabs/build.wxprefab footprints and pivots,
faithfully translating the approved Concept 1 ("Orbital Clean") visual language:
  - Crisp bright pearl-white / light-ivory ceramic composite armor panels (`outpost_ceramic`)
  - Brushed dark-gunmetal titanium exo-ribs & structural frames (`outpost_titanium`)
  - Satin brushed aluminum/titanium hardware & handrails (`outpost_trim`)
  - Dark-tinted reflective architectural glass (`outpost_glass`)
  - Hairline cyan accent seams (`outpost_cyan_seam`, role 2) & pale-gold guidance rings (`outpost_amber_gold`, role 3)
  - Translucent cyan holographic glass pane (`outpost_holo`, role 5)
  - Luminous faceted cyan crystal (`outpost_crystal`, role 7)
  - Botanical olive/emerald foliage (`outpost_foliage`, role 6)

Prefabs exported (`outpost_orbital_<name>.glb`):
  Structural modules (ids 0..5):
    0. outpost_orbital_foundation.glb   (FoundationSlab, 8 x 8 x 0.5 m, plinth -1.5..0.5)
    1. outpost_orbital_wall.glb         (WallSolid, 8 x 0.5 x 4 m)
    2. outpost_orbital_wall_window.glb  (WallWindow, 8 x 0.5 x 4 m)
    3. outpost_orbital_pillar.glb       (Pillar, 1 x 1 x 4 m)
    4. outpost_orbital_roof.glb         (RoofDeck, 8 x 8 x 0.4 m)
    5. outpost_orbital_ramp.glb         (Ramp, 4 x 8 x 4 m)

  Hero structures (ids 6..9, ~20k-38k tris each):
    6. outpost_orbital_habitat.glb      (HabitatPod, 10 x 10 x 4.5 m octagonal aerodynamic pod)
    7. outpost_orbital_watchtower.glb   (WatchTower, 6 x 6 x 22 m diagonal-buttressed spire)
    8. outpost_orbital_landingpad.glb   (LandingPad, 32 x 32 x 1 m octagonal heavy deck)
    9. outpost_orbital_beacon.glb       (BeaconPylon, 3-bladed curved ceramic/titanium induction spire)

  Utility & Decor (ids 10..11):
   10. outpost_orbital_signboard.glb    (SignBoard, sloped touch console + floating holo pane)
   11. outpost_orbital_planter.glb      (ParkPlanter, stepped octagonal bench planter + bonsai tree)

Usage:
  blender --background --python tools/build_outpost_orbital.py -- [out_dir]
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
# 1. CC0 POLY HAVEN 2K PHOTOGRAPHIC PBR TEXTURES (ORBITAL CLEAN PALETTE)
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
            headers={"User-Agent": "wormhole-xtrem-orbital-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-orbital-builder"})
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


def generate_orbital_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures tuned for Orbital Clean (Ceramic & Titanium)."""
    n = 1024
    micro = fnoise(n, 0.55, 901, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 902)
    grit = fnoise(n, 0.35, 921, kmax=n * 0.45)

    # 1. Crisp bright pearl-white / light-ivory aerospace ceramic composite (concrete_floor_painted)
    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.65, 1.0)
        # Bright pearl-white / light warm-ivory ceramic matching Concept 1
        col = mix((0.80, 0.815, 0.835), (0.94, 0.945, 0.955),
                  sstep(ln * 0.55 + 0.45 * (0.5 + 0.20 * subtle), 0.12, 0.88))
        col *= (0.90 + 0.10 * ao)[..., None] * (1.0 + 0.018 * micro)[..., None]
        rough = np.clip(0.24 + 0.18 * arm[..., 1] + 0.04 * (1.0 - ao), 0.20, 0.44)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.30, 0.30, 1.0], dtype=np.float32),
                                       height_to_normal_f32(0.045 * micro, 0.85), 0.35) * 0.5 + 0.5)
    else:
        col = mix((0.81, 0.825, 0.845), (0.94, 0.945, 0.955), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.30 + 0.06 * np.tanh(-subtle), 0.22, 0.42)
        nrm_u8 = to8(height_to_normal_f32(0.06 * micro, 0.9) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "ceramic_normal.jpg"))

    # 2. Dark brushed gunmetal titanium exo-ribs & satin brushed silver-titanium trim (metal_plate_02)
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 911, ax=0.18, ay=3.6)
    brush_n = height_to_normal_f32(brush * 0.09, 1.4)
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ti_col = mix((0.12, 0.135, 0.155), (0.27, 0.29, 0.32), ln)
        ti_rough = np.clip(0.22 + 0.22 * arm[..., 1], 0.18, 0.46)
        al_col = mix((0.58, 0.61, 0.65), (0.78, 0.81, 0.85), ln)
        al_rough = np.clip(0.20 + 0.16 * arm[..., 1], 0.16, 0.38)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.68, 0.68, 1.0], dtype=np.float32), brush_n, 0.38) * 0.5 + 0.5)
    else:
        t = sstep(brush, -1.0, 1.0)
        ti_col = mix((0.13, 0.145, 0.165), (0.26, 0.28, 0.31), t)
        ti_rough = np.clip(0.26 + 0.08 * np.tanh(brush), 0.18, 0.44)
        al_col = mix((0.58, 0.61, 0.65), (0.78, 0.81, 0.85), t)
        al_rough = np.clip(0.22 + 0.07 * np.tanh(brush), 0.16, 0.36)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
    for prefix, c, r in (("titanium", ti_col, ti_rough), ("trim", al_col, al_rough)):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.jpg"))

    # 3. Clean light-grey architectural concrete deck paving (concrete_floor_02)
    ph_con = fetch_polyhaven_maps("concrete_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_con is not None:
        diff = load_img_f32(ph_con["Diffuse"], n)
        arm = load_img_f32(ph_con["arm"], n)
        nrm = load_img_f32(ph_con["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.50, 1.0)
        con_col = mix((0.56, 0.58, 0.61), (0.74, 0.76, 0.785), sstep(ln, 0.10, 0.90))
        con_col *= (0.84 + 0.16 * ao)[..., None]
        con_rough = np.clip(0.46 + 0.24 * arm[..., 1] + 0.06 * (1.0 - ao), 0.40, 0.78)
        con_nrm = to8(nrm * 0.5 + 0.5)
    else:
        con_col = mix((0.56, 0.58, 0.61), (0.73, 0.75, 0.78), sstep(subtle, -1.1, 1.1))
        con_rough = np.clip(0.56 + 0.10 * np.tanh(-subtle), 0.42, 0.76)
        con_nrm = to8(height_to_normal_f32(0.14 * subtle + 0.08 * grit, 1.5) * 0.5 + 0.5)
    save_rgb(to8(np.clip(con_col, 0.0, 1.0)), os.path.join(tex_dir, "concrete_albedo.jpg"))
    save_gray(con_rough, os.path.join(tex_dir, "concrete_rough.png"))
    save_rgb(con_nrm, os.path.join(tex_dir, "concrete_normal.jpg"))

    # 4. Dark composite landing deck asphalt (slate_floor_02 / dark_rock fallback)
    ph_asp = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_asp is None:
        ph_asp = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_asp is not None:
        diff = load_img_f32(ph_asp["Diffuse"], n)
        arm = load_img_f32(ph_asp["arm"], n)
        nrm = load_img_f32(ph_asp["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.42, 1.0)
        asp_col = mix((0.15, 0.165, 0.19), (0.27, 0.29, 0.325), sstep(ln, 0.08, 0.92))
        asp_col *= (0.78 + 0.22 * ao)[..., None] * (0.96 + 0.04 * np.tanh(grit))[..., None]
        asp_rough = np.clip(0.48 + 0.28 * arm[..., 1] + 0.08 * (1.0 - ao), 0.42, 0.86)
        asp_nrm = to8(blend_normals_rnm(nrm * np.array([0.70, 0.70, 1.0], dtype=np.float32),
                                        height_to_normal_f32(0.09 * grit, 1.4), 0.32) * 0.5 + 0.5)
    else:
        asp_col = mix((0.15, 0.165, 0.19), (0.26, 0.28, 0.31), sstep(grit, -1.2, 1.2))
        asp_rough = np.clip(0.64 + 0.10 * np.tanh(-grit), 0.48, 0.84)
        asp_nrm = to8(height_to_normal_f32(0.14 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(asp_col, 0.0, 1.0)), os.path.join(tex_dir, "asphalt_albedo.jpg"))
    save_gray(asp_rough, os.path.join(tex_dir, "asphalt_rough.png"))
    save_rgb(asp_nrm, os.path.join(tex_dir, "asphalt_normal.jpg"))

    # 5. Dark architectural basalt/slate footing plinth (dark_rock)
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is not None:
        diff = load_img_f32(ph_bas["Diffuse"], n)
        arm = load_img_f32(ph_bas["arm"], n)
        nrm = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao = np.clip(arm[..., 0], 0.40, 1.0)
        bas_col = mix((0.14, 0.155, 0.175), (0.26, 0.28, 0.31), sstep(ln, 0.08, 0.92))
        bas_col *= (0.78 + 0.22 * ao)[..., None]
        bas_rough = np.clip(0.50 + 0.28 * arm[..., 1], 0.44, 0.88)
        bas_nrm = to8(nrm * 0.5 + 0.5)
    else:
        bas_col = mix((0.14, 0.155, 0.175), (0.25, 0.27, 0.30), sstep(subtle, -1.2, 1.2))
        bas_rough = np.clip(0.66 + 0.10 * np.tanh(-grit), 0.48, 0.86)
        bas_nrm = to8(height_to_normal_f32(0.14 * subtle + 0.09 * grit, 1.7) * 0.5 + 0.5)
    save_rgb(to8(np.clip(bas_col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(bas_rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(bas_nrm, os.path.join(tex_dir, "basalt_normal.jpg"))

    # 6. Recessed industrial louver / deck grate pattern (512x512)
    sn = 512
    yy, xx = np.mgrid[0:sn, 0:sn].astype(np.float32) / sn
    slat = sstep(np.abs(np.mod(yy * 24.0, 1.0) - 0.5), 0.22, 0.32)
    bar = sstep(np.abs(np.mod(xx * 6.0, 1.0) - 0.5), 0.42, 0.47)
    grate_mask = np.clip(slat * 0.75 + bar * 0.45, 0.0, 1.0)
    gr_col = mix((0.05, 0.06, 0.075), (0.24, 0.26, 0.29), grate_mask)
    gr_rough = mix(0.65, 0.28, grate_mask)
    gr_nrm = to8(height_to_normal_f32(0.24 * grate_mask, 2.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(gr_col, 0.0, 1.0)), os.path.join(tex_dir, "grate_albedo.jpg"))
    save_gray(gr_rough, os.path.join(tex_dir, "grate_rough.png"))
    save_rgb(gr_nrm, os.path.join(tex_dir, "grate_normal.jpg"))

    # 7. Organic furrowed bonsai tree bark (rock_face_03 + directional fissures)
    ph_rk = fetch_polyhaven_maps("rock_face_03", ("Diffuse", "nor_gl", "arm"), "2k")
    furrow = fnoise(sn, 1.15, 931, ax=3.8, ay=0.32)
    bark_micro = fnoise(sn, 0.55, 932, ax=1.5, ay=0.8)
    if ph_rk is not None:
        rk_d = load_img_f32(ph_rk["Diffuse"], sn)
        rk_n = load_img_f32(ph_rk["nor_gl"], sn) * 2.0 - 1.0
        ln = luma_norm(rk_d)
        t_b = sstep(0.55 * ln + 0.45 * (0.5 + 0.28 * furrow), 0.12, 0.88)
        bark_col = mix((0.14, 0.105, 0.078), (0.33, 0.26, 0.19), t_b)
        bark_nrm = to8(blend_normals_rnm(rk_n * np.array([0.65, 0.65, 1.0], dtype=np.float32),
                                         height_to_normal_f32(0.24 * furrow + 0.08 * bark_micro, 2.4), 0.75) * 0.5 + 0.5)
    else:
        t_b = sstep(furrow, -1.2, 1.2)
        bark_col = mix((0.14, 0.105, 0.078), (0.32, 0.25, 0.185), t_b)
        bark_nrm = to8(height_to_normal_f32(0.28 * furrow + 0.10 * bark_micro, 2.6) * 0.5 + 0.5)
    bark_rough = np.clip(0.80 + 0.12 * np.tanh(-furrow), 0.68, 0.96)
    save_rgb(to8(np.clip(bark_col, 0.0, 1.0)), os.path.join(tex_dir, "bark_albedo.jpg"))
    save_gray(bark_rough, os.path.join(tex_dir, "bark_rough.png"))
    save_rgb(bark_nrm, os.path.join(tex_dir, "bark_normal.jpg"))

    # 8. Dark garden soil / mulch bed
    soil_n = fnoise(sn, 0.42, 941, kmax=sn * 0.42)
    soil_m = fnoise(sn, 1.25, 942)
    soil_col = mix((0.08, 0.062, 0.046), (0.18, 0.14, 0.10), sstep(0.55 * soil_n + 0.45 * soil_m, -1.2, 1.2))
    soil_rough = np.clip(0.88 + 0.08 * np.tanh(-soil_n), 0.78, 0.97)
    soil_nrm = to8(height_to_normal_f32(0.22 * soil_n + 0.14 * soil_m, 2.4) * 0.5 + 0.5)
    save_rgb(to8(np.clip(soil_col, 0.0, 1.0)), os.path.join(tex_dir, "soil_albedo.jpg"))
    save_gray(soil_rough, os.path.join(tex_dir, "soil_rough.png"))
    save_rgb(soil_nrm, os.path.join(tex_dir, "soil_normal.jpg"))

    # 9. Lush sunlit olive/emerald bonsai foliage texture
    lf_m = fnoise(sn, 1.30, 951)
    lf_f = fnoise(sn, 0.55, 952, ax=2.2, ay=0.8)
    vein = np.exp(-((xx - 0.5) * 18.0) ** 2) * 0.35
    lf_col = mix((0.14, 0.27, 0.08), (0.34, 0.48, 0.15), sstep(0.65 * lf_m + 0.35 * lf_f + vein, -1.0, 1.15))
    lf_rough = np.clip(0.56 + 0.14 * np.tanh(-lf_f), 0.42, 0.76)
    lf_nrm = to8(height_to_normal_f32(0.14 * lf_f + 0.10 * vein, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(lf_col, 0.0, 1.0)), os.path.join(tex_dir, "foliage_albedo.jpg"))
    save_gray(lf_rough, os.path.join(tex_dir, "foliage_rough.png"))
    save_rgb(lf_nrm, os.path.join(tex_dir, "foliage_normal.jpg"))

    print("  generated Orbital Clean (Ceramic & Titanium) CC0 PBR texture set")


# =============================================================================
# 2. BLENDER MATERIALS (matched to src/render/build_renderer.cpp heroRoleFromName)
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
        "ceramic": make_pbr_mat("outpost_ceramic", tex_dir, "ceramic", metallic=0.06, normal_strength=0.55),
        "titanium": make_pbr_mat("outpost_titanium", tex_dir, "titanium", metallic=0.86, normal_strength=0.78),
        "trim": make_pbr_mat("outpost_trim", tex_dir, "trim", metallic=0.84, normal_strength=0.58),
        "concrete": make_pbr_mat("outpost_concrete", tex_dir, "concrete", metallic=0.03, normal_strength=0.78),
        "asphalt": make_pbr_mat("outpost_asphalt", tex_dir, "asphalt", metallic=0.04, normal_strength=0.85),
        "basalt": make_pbr_mat("outpost_basalt", tex_dir, "basalt", metallic=0.05, normal_strength=0.90),
        "grate": make_pbr_mat("outpost_grate", tex_dir, "grate", metallic=0.72, normal_strength=0.92),
        "bark": make_pbr_mat("outpost_bark", tex_dir, "bark", metallic=0.0, normal_strength=0.95),
        "soil": make_pbr_mat("outpost_soil", tex_dir, "soil", metallic=0.0, normal_strength=0.90),
        "foliage": make_pbr_mat("outpost_foliage", tex_dir, "foliage", metallic=0.0, normal_strength=0.60),
        # Role 1: dark-tinted reflective architectural glass
        "glass": make_simple_mat("outpost_glass", (0.10, 0.22, 0.34), metallic=0.14, roughness=0.05),
        # Role 2: hairline cyan accent seams (matches "outpost_cyan" in build_renderer.cpp)
        "cyan": make_simple_mat("outpost_cyan_seam", (0.20, 0.84, 0.96), metallic=0.12, roughness=0.14,
                                emission=(0.24, 0.88, 1.00), emission_strength=1.30),
        # Role 3: pale-gold inlaid guidance rings (matches "outpost_amber" in build_renderer.cpp)
        "gold": make_simple_mat("outpost_amber_gold", (0.94, 0.78, 0.36), metallic=0.22, roughness=0.20,
                                emission=(0.96, 0.78, 0.36), emission_strength=1.12),
        # Role 5: translucent cyan holographic glass pane
        "holo": make_simple_mat("outpost_holo", (0.16, 0.76, 0.92), metallic=0.05, roughness=0.08,
                                emission=(0.24, 0.86, 0.98), emission_strength=1.15),
        # Role 7: luminous faceted cyan crystal
        "crystal": make_simple_mat("outpost_crystal", (0.20, 0.80, 0.96), metallic=0.10, roughness=0.06,
                                   emission=(0.28, 0.88, 1.00), emission_strength=1.35),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & SCULPTURAL AAA BMESH PRIMITIVES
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


def build_bolt_row(bm_list, p0, p1, count, radius=0.024, height=0.018, normal=(0, 1, 0)):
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
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.78]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def oct_pts(hx, hz, cut):
    c = min(cut, hx * 0.65, hz * 0.65)
    return [
        (hx - c, hz), (hx, hz - c), (hx, -hz + c), (hx - c, -hz),
        (-hx + c, -hz), (-hx, -hz + c), (-hx, hz - c), (-hx + c, hz),
    ]


def build_chamfer_rect_prism(cx, y0, y1, cz, hx0, hz0, hx1, hz1, cut0, cut1, bevel=0.02, bevel_segs=2):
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


def build_oct_ring(cx, y0, y1, cz, hx_in, hz_in, cut_in, hx_out, hz_out, cut_out, bevel=0.02, bevel_segs=2):
    """Hollow chamfered octagonal ring prism (for planters, pad rims, decks)."""
    bm = bmesh.new()
    pi = oct_pts(hx_in, hz_in, cut_in)
    po = oct_pts(hx_out, hz_out, cut_out)
    in0 = [bm.verts.new(S(cx + x, y0, cz + z)) for (x, z) in pi]
    in1 = [bm.verts.new(S(cx + x, y1, cz + z)) for (x, z) in pi]
    out0 = [bm.verts.new(S(cx + x, y0, cz + z)) for (x, z) in po]
    out1 = [bm.verts.new(S(cx + x, y1, cz + z)) for (x, z) in po]
    n = len(pi)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new([out0[i], out0[j], out1[j], out1[i]])
        bm.faces.new([in0[j], in0[i], in1[i], in1[j]])
        bm.faces.new([out1[i], out1[j], in1[j], in1[i]])
        bm.faces.new([in0[i], in0[j], out0[j], out0[i]])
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


def build_swept_profile(rings_pts, bevel=0.018, bevel_segs=2, cap_start=True, cap_end=True):
    """Loft a sequence of 3D site-coord polygon rings (equal vertex count per ring) into a beveled solid."""
    bm = bmesh.new()
    v_rings = [[bm.verts.new(S(p[0], p[1], p[2])) for p in ring] for ring in rings_pts]
    n_rings = len(v_rings)
    n_pts = len(v_rings[0])
    if cap_start:
        bm.faces.new(list(reversed(v_rings[0])))
    for k in range(n_rings - 1):
        for i in range(n_pts):
            j = (i + 1) % n_pts
            bm.faces.new([v_rings[k][i], v_rings[k][j], v_rings[k + 1][j], v_rings[k + 1][i]])
    if cap_end:
        bm.faces.new(v_rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.84]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=bevel_segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def radial_blade_ring(angle, r_in, r_out, y, w_in, w_out, chamfer=0.0):
    """6-point or 4-point cross-section ring at azimuth `angle` and height `y`."""
    ca, sa = math.cos(angle), math.sin(angle)
    tx, tz = -sa, ca  # tangent
    if chamfer > 0.0:
        pts_2d = [
            (r_in, -w_in + chamfer),
            (r_in + chamfer, -w_in),
            (r_out - chamfer, -w_out),
            (r_out, -w_out + chamfer),
            (r_out, w_out - chamfer),
            (r_out - chamfer, w_out),
            (r_in + chamfer, w_in),
            (r_in, w_in - chamfer),
        ]
    else:
        pts_2d = [
            (r_in, -w_in),
            (r_out, -w_out),
            (r_out, w_out),
            (r_in, w_in),
        ]
    return [(ca * r + tx * w, y, sa * r + tz * w) for (r, w) in pts_2d]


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


def build_dish(center_site, aim_dir, radius, depth, rings=6, segs=24):
    bm = bmesh.new()
    c = Vector(center_site)
    ax = Vector(aim_dir).normalized()
    ref = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
    u = ax.cross(ref).normalized()
    v = ax.cross(u).normalized()
    thick = 0.042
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


def build_faceted_crystal(cx, cy, cz, rx, ry, rz, sides=8, mid_band=0.22, twist=0.0):
    """Sculpted multi-faceted elongated diamond crystal (beacon centerpiece)."""
    bm = bmesh.new()
    v_bot = bm.verts.new(S(cx, cy - ry, cz))
    v_top = bm.verts.new(S(cx, cy + ry, cz))
    r_lo, r_mid, r_hi = [], [], []
    for i in range(sides):
        a0 = 2.0 * math.pi * i / sides
        a1 = a0 + twist
        a2 = a0 + twist * 2.0
        r_lo.append(bm.verts.new(S(cx + math.cos(a0) * rx * 0.72, cy - ry * (0.42 + mid_band * 0.5),
                                   cz + math.sin(a0) * rz * 0.72)))
        r_mid.append(bm.verts.new(S(cx + math.cos(a1) * rx, cy, cz + math.sin(a1) * rz)))
        r_hi.append(bm.verts.new(S(cx + math.cos(a2) * rx * 0.72, cy + ry * (0.42 + mid_band * 0.5),
                                   cz + math.sin(a2) * rz * 0.72)))
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([v_bot, r_lo[j], r_lo[i]])
        bm.faces.new([r_lo[i], r_lo[j], r_mid[j], r_mid[i]])
        bm.faces.new([r_mid[i], r_mid[j], r_hi[j], r_hi[i]])
        bm.faces.new([r_hi[i], r_hi[j], v_top])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.bevel(bm, geom=list(bm.edges), offset=min(rx, rz) * 0.055, offset_type="OFFSET",
                    segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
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


def emit_groups(groups, mats, prefix="orbital"):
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
# 4. STRUCTURAL MODULES (ids 0..5) — Crisp Ceramic & Titanium + Glass Railings
# =============================================================================
def build_foundation_slab(mats):
    """id 0 FoundationSlab: 8 x 8 m (halfW=4, halfD=4), plinth y=-1.5..0.14, flush deck at y=0.50."""
    basalt, ceramic, concrete, titanium, trim, cyan = [], [], [], [], [], []

    # Subterranean chamfered dark-gunmetal foundation plinth
    basalt.append(build_chamfer_rect_prism(0, -1.50, 0.14, 0, 4.02, 4.02, 3.98, 3.98, 0.24, 0.22, bevel=0.03))
    for side in (-1, 1):
        for off in (-2.7, -0.9, 0.9, 2.7):
            titanium.append(build_box(off, -0.45, side * 3.99, 0.18, 0.54, 0.08, bevel=0.02))
            titanium.append(build_box(side * 3.99, -0.45, off, 0.08, 0.54, 0.18, bevel=0.02))

    # Recessed dark titanium reveal groove between plinth and ceramic fascia
    titanium.append(build_box(0, 0.18, 0, 3.90, 0.06, 3.90, bevel=0.015))

    # Clean 4x4 interlocking beveled light-architectural-concrete & pearl-white ceramic deck slabs (top y=0.50)
    tile_w = 1.92
    for ix in range(4):
        for iz in range(4):
            tx = -2.97 + ix * 1.98
            tz = -2.97 + iz * 1.98
            is_border = ix in (0, 3) or iz in (0, 3)
            target = ceramic if is_border else concrete
            target.append(build_box(tx, 0.36, tz, tile_w * 0.49, 0.14, tile_w * 0.49, bevel=0.022, segs=2))

    # Crisp pearl-white ceramic perimeter fascia skirt + dark titanium lower lip
    for s in (-1, 1):
        ceramic.append(build_box(0, 0.34, s * 3.93, 3.92, 0.15, 0.08, bevel=0.02))
        ceramic.append(build_box(s * 3.93, 0.34, 0, 0.08, 0.15, 3.92, bevel=0.02))
        titanium.append(build_box(0, 0.19, s * 3.96, 3.96, 0.045, 0.055, bevel=0.01))
        titanium.append(build_box(s * 3.96, 0.19, 0, 0.055, 0.045, 3.96, bevel=0.01))

    # Corner satin-titanium tie-down plates with hex bolts + recessed floor utility hatch
    for sx in (-1, 1):
        for sz in (-1, 1):
            trim.append(build_box(sx * 3.66, 0.486, sz * 3.66, 0.24, 0.018, 0.24, bevel=0.008))
            build_bolt_row(titanium, (sx * 3.55, 0.505, sz * 3.55), (sx * 3.77, 0.505, sz * 3.77), 2, 0.024, 0.014)
            # Subtle hairline cyan corner accent dot on fascia
            cyan.append(build_box(sx * 3.25, 0.34, sz * 4.00, 0.18, 0.018, 0.012, bevel=0.004, segs=1))
            cyan.append(build_box(sx * 4.00, 0.34, sz * 3.25, 0.012, 0.018, 0.18, bevel=0.004, segs=1))

    # Subtle recessed center floor utility hatch frame
    titanium.append(build_box(0, 0.488, 0, 0.52, 0.015, 0.52, bevel=0.008))
    trim.append(build_box(0, 0.494, 0, 0.44, 0.012, 0.44, bevel=0.008))

    emit_groups({
        "basalt": (basalt, 2.4, 0.46, 0.92, -1.5, 0.8, 36.0),
        "ceramic": (ceramic, 2.6, 0.54, 0.96, 0.14, 0.65, 34.0),
        "concrete": (concrete, 2.4, 0.52, 0.95, 0.14, 0.70, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, None, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_foundation")


def build_wall_solid(mats):
    """id 1 WallSolid: 8 x 0.5 x 4 m — pearl-white ceramic composite armor panels + dark titanium exo-ribs."""
    ceramic, titanium, trim, grate, cyan = [], [], [], [], []

    # Heavy dark-titanium base plinth (y=0..0.44) & top cornice beam (y=3.66..4.0)
    titanium.append(build_box(0, 0.22, 0, 4.0, 0.22, 0.27, bevel=0.025))
    titanium.append(build_box(0, 3.83, 0, 4.0, 0.17, 0.27, bevel=0.022))

    # 3 sculpted pearl-white ceramic armored bay panels with angled recessed shadow reveals
    for bx in (-2.62, 0.0, 2.62):
        # Lower angled ceramic skirt panel
        ceramic.append(build_box(bx, 1.18, 0, 1.18, 0.70, 0.23, bevel=0.032))
        # Upper tall ceramic armor plate
        ceramic.append(build_box(bx, 2.74, 0, 1.18, 0.84, 0.23, bevel=0.032))
        # Recessed dark titanium horizontal belt reveal
        titanium.append(build_box(bx, 1.90, 0, 1.24, 0.07, 0.19, bevel=0.012))
        # Recessed side intake louvers near lower panel on both faces
        for fz in (-1, 1):
            grate.append(build_box(bx, 0.82, fz * 0.225, 0.52, 0.18, 0.02, bevel=0.008, segs=1))
            titanium.append(build_box(bx, 0.82, fz * 0.235, 0.56, 0.025, 0.022, bevel=0.006, segs=1))

    # 4 vertical sweeping dark-gunmetal titanium structural exo-ribs
    for rx in (-3.86, -1.31, 1.31, 3.86):
        titanium.append(build_box(rx, 2.02, 0, 0.13, 1.82, 0.30, bevel=0.024))
        # Satin trim shoulder cap & bolted flange brackets
        trim.append(build_box(rx, 3.55, 0, 0.15, 0.12, 0.32, bevel=0.015))
        trim.append(build_box(rx, 0.52, 0, 0.15, 0.12, 0.32, bevel=0.015))
        for fz in (-1, 1):
            build_bolt_row(trim, (rx, 0.85, fz * 0.30), (rx, 3.25, fz * 0.30), 4, 0.018, 0.014, (0, 0, fz))
            # Hairline cyan telemetry indicator strip at upper rib shoulder
            cyan.append(build_box(rx, 3.22, fz * 0.305, 0.045, 0.09, 0.01, bevel=0.003, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.4, 0.55, 0.96, 0.0, 0.65, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "grate": (grate, 1.2, 0.44, 0.86, None, 0.5, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_wall")


def build_wall_window(mats):
    """id 2 WallWindow: 8 x 0.5 x 4 m — panoramic recessed glass bay with angled titanium frame & cyan sill."""
    ceramic, titanium, trim, glass, cyan = [], [], [], [], []

    # Flank pearl-white ceramic armored pilasters (x = -4..-2.25 and +2.25..+4)
    for sx in (-1, 1):
        ceramic.append(build_box(sx * 3.12, 2.02, 0, 0.86, 1.72, 0.24, bevel=0.03))
        titanium.append(build_box(sx * 3.88, 2.02, 0, 0.12, 1.82, 0.29, bevel=0.02))
        titanium.append(build_box(sx * 2.26, 2.02, 0, 0.11, 1.78, 0.28, bevel=0.02))
        for fz in (-1, 1):
            build_bolt_row(trim, (sx * 2.26, 0.70, fz * 0.28), (sx * 2.26, 3.30, fz * 0.28), 4, 0.016, 0.012, (0, 0, fz))

    # Sloped dark-titanium base plinth & lower spandrel (y=0..0.98)
    titanium.append(build_box(0, 0.22, 0, 4.0, 0.22, 0.27, bevel=0.022))
    ceramic.append(build_box(0, 0.64, 0, 2.22, 0.26, 0.23, bevel=0.025))
    titanium.append(build_box(0, 0.95, 0, 2.24, 0.06, 0.28, bevel=0.016))

    # Aerodynamic brow hood above window (y=3.14..4.0)
    titanium.append(build_box(0, 3.20, 0, 2.24, 0.07, 0.29, bevel=0.016))
    ceramic.append(build_box(0, 3.55, 0, 2.22, 0.28, 0.25, bevel=0.025))
    titanium.append(build_box(0, 3.86, 0, 4.0, 0.14, 0.27, bevel=0.022))

    # Deeply recessed panoramic dark-tinted reflective glass pane (y=0.98..3.16)
    glass.append(build_box(0, 2.07, 0, 2.14, 1.07, 0.05, bevel=0.008, segs=1))

    # 3 vertical sleek titanium mullions + horizontal transom bar
    for mx in (-1.10, 0.0, 1.10):
        titanium.append(build_box(mx, 2.07, 0, 0.055, 1.08, 0.14, bevel=0.012))
    trim.append(build_box(0, 2.74, 0, 2.16, 0.032, 0.11, bevel=0.008))

    # Signature Concept 1 hairline cyan accent strip directly beneath window sill
    for fz in (-1, 1):
        cyan.append(build_box(0, 0.91, fz * 0.285, 1.65, 0.022, 0.012, bevel=0.004, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.4, 0.55, 0.96, 0.0, 0.65, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_wall_window")


def build_pillar(mats):
    """id 3 Pillar: 1 x 1 x 4 m — octagonal pearl-white ceramic column with 4 dark titanium exo-ribs."""
    ceramic, titanium, trim, cyan = [], [], [], []

    # Flared octagonal dark-titanium base plinth (y=0..0.46)
    titanium.append(build_chamfer_rect_prism(0, 0.0, 0.26, 0, 0.60, 0.60, 0.54, 0.54, 0.18, 0.16, bevel=0.022))
    ceramic.append(build_chamfer_rect_prism(0, 0.26, 0.52, 0, 0.52, 0.52, 0.45, 0.45, 0.15, 0.13, bevel=0.02))

    # Octagonal pearl-white ceramic main shaft (y=0.52..3.50)
    ceramic.append(build_chamfer_rect_prism(0, 0.52, 3.50, 0, 0.44, 0.44, 0.44, 0.44, 0.13, 0.13, bevel=0.022))

    # 4 vertical sweeping dark-titanium exo-ribs & diagonal base gusset feet
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        ax = (ca, 0, sa)
        az = (-sa, 0, ca)
        titanium.append(build_chamfer_box((ca * 0.42, 2.00, sa * 0.42), ax, (0, 1, 0), az,
                                          (0.065, 1.56, 0.075), 0.015, 2))
        # Diagonal base gusset foot
        titanium.append(build_chamfer_box((ca * 0.50, 0.42, sa * 0.50), ax, (0, 1, 0), az,
                                          (0.11, 0.24, 0.06), 0.015, 2))
        build_bolt_row(trim, (ca * 0.52, 0.28, sa * 0.52), (ca * 0.52, 0.52, sa * 0.52), 2, 0.016, 0.012, ax)
        # Hairline cyan telemetry dot at collar
        cyan.append(build_chamfer_box((ca * 0.485, 2.02, sa * 0.485), ax, (0, 1, 0), az,
                                      (0.012, 0.08, 0.024), 0.003, 1))

    # Mid-height structural clamp collar & top flared capital
    trim.append(build_chamfer_rect_prism(0, 1.92, 2.12, 0, 0.48, 0.48, 0.48, 0.48, 0.15, 0.15, bevel=0.016))
    ceramic.append(build_chamfer_rect_prism(0, 3.50, 3.78, 0, 0.45, 0.45, 0.54, 0.54, 0.13, 0.16, bevel=0.02))
    titanium.append(build_chamfer_rect_prism(0, 3.78, 4.00, 0, 0.56, 0.56, 0.58, 0.58, 0.16, 0.17, bevel=0.02))

    emit_groups({
        "ceramic": (ceramic, 2.2, 0.55, 0.96, 0.0, 0.65, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.6, 0.56, 0.95, None, 0.95, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_pillar")


def build_roof_deck(mats):
    """id 4 RoofDeck: 8 x 8 x 0.4 m — chamfered ceramic composite roof panels with recessed louver bays."""
    ceramic, titanium, trim, grate, cyan = [], [], [], [], []

    # Dark-titanium structural chassis perimeter (y=0..0.32)
    titanium.append(build_chamfer_rect_prism(0, 0.0, 0.30, 0, 4.00, 4.00, 3.96, 3.96, 0.22, 0.22, bevel=0.024))

    # 4 quadrant pearl-white ceramic composite roof plates (top flush at y=0.40)
    for sx in (-1, 1):
        for sz in (-1, 1):
            ceramic.append(build_box(sx * 1.92, 0.33, sz * 1.92, 1.84, 0.07, 1.84, bevel=0.022, segs=2))
            # Corner tie-down bracket + bolts
            trim.append(build_box(sx * 3.68, 0.38, sz * 3.68, 0.24, 0.022, 0.24, bevel=0.008))
            build_bolt_row(titanium, (sx * 3.58, 0.402, sz * 3.58), (sx * 3.78, 0.402, sz * 3.78), 2, 0.02, 0.012)

    # Recessed dark titanium cross-channels & perimeter ceramic lip
    titanium.append(build_box(0, 0.31, 0, 3.84, 0.05, 0.14, bevel=0.012))
    titanium.append(build_box(0, 0.31, 0, 0.14, 0.05, 3.84, bevel=0.012))

    # Central recessed mechanical hatch + twin low-profile ventilation louver grates
    titanium.append(build_chamfer_rect_prism(0, 0.30, 0.39, 0, 0.92, 0.92, 0.86, 0.86, 0.18, 0.16, bevel=0.016))
    trim.append(build_chamfer_rect_prism(0, 0.36, 0.41, 0, 0.72, 0.72, 0.68, 0.68, 0.14, 0.12, bevel=0.012))
    for sx in (-1, 1):
        grate.append(build_box(sx * 2.15, 0.395, 0, 0.65, 0.015, 0.42, bevel=0.006, segs=1))
        cyan.append(build_box(sx * 3.97, 0.22, 0, 0.014, 0.02, 0.55, bevel=0.004, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.6, 0.55, 0.96, None, 0.65, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, None, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "grate": (grate, 1.2, 0.44, 0.86, None, 0.5, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_roof")


def build_ramp(mats):
    """id 5 Ramp: 4 x 8 x 4 m — clean ceramic/concrete steps + Concept 1 glass-and-titanium railings."""
    ceramic, concrete, titanium, trim, glass, cyan = [], [], [], [], [], []

    # 8 stepped architectural stair treads (z=-4..+4, y=0..4) matching build.wxprefab steps
    for i in range(8):
        z_c = -3.5 + i * 1.0
        y_top = (i + 1) * 0.5
        # Solid dark-titanium structural under-riser
        titanium.append(build_box(0, y_top * 0.5 - 0.04, z_c, 1.84, y_top * 0.5 - 0.04, 0.48, bevel=0.018))
        # Crisp beveled light-concrete / ceramic tread slab
        concrete.append(build_box(0, y_top - 0.06, z_c, 1.82, 0.06, 0.50, bevel=0.018))
        # Satin brushed aluminum anti-slip step nosing bar
        trim.append(build_box(0, y_top - 0.015, z_c - 0.46, 1.78, 0.02, 0.04, bevel=0.006, segs=1))

    # Swept angled side stringer beams (pearl-white ceramic outer + dark titanium inner)
    slope_dir = Vector((0, 4.0, 8.0)).normalized()
    slope_up = Vector((0, 8.0, -4.0)).normalized()
    slope_len = math.hypot(4.0, 8.0)
    for sx in (-1, 1):
        # Ceramic side stringer cheek
        ceramic.append(build_chamfer_box((sx * 1.92, 2.04, 0.0), (1, 0, 0), slope_up, slope_dir,
                                         (0.11, 0.24, slope_len * 0.5), 0.022, 2))
        # Dark titanium lower stringer rail
        titanium.append(build_chamfer_box((sx * 1.94, 1.76, 0.0), (1, 0, 0), slope_up, slope_dir,
                                          (0.08, 0.09, slope_len * 0.5), 0.014, 2))
        # Sleek Concept 1 glass-and-titanium railing along both edges
        # Top dark-titanium handrail
        titanium.append(build_chamfer_box((sx * 1.92, 2.98, 0.0), (1, 0, 0), slope_up, slope_dir,
                                          (0.045, 0.036, slope_len * 0.5), 0.012, 2))
        # Lower glass clamp shoe
        trim.append(build_chamfer_box((sx * 1.92, 2.34, 0.0), (1, 0, 0), slope_up, slope_dir,
                                      (0.038, 0.028, slope_len * 0.49), 0.008, 1))
        # Recessed tinted architectural glass balustrade panel
        glass.append(build_chamfer_box((sx * 1.92, 2.66, 0.0), (1, 0, 0), slope_up, slope_dir,
                                       (0.016, 0.29, slope_len * 0.47), 0.004, 1))
        # 5 vertical dark-titanium railing stanchion posts
        for k in range(5):
            t = k / 4.0
            pz = -3.8 + t * 7.6
            py = t * 3.8 + 0.10
            titanium.append(build_box(sx * 1.92, py + 0.48, pz, 0.042, 0.48, 0.042, bevel=0.01))
            if k in (0, 2, 4):
                cyan.append(build_box(sx * 1.97, py + 0.14, pz, 0.012, 0.024, 0.08, bevel=0.003, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.4, 0.55, 0.96, 0.0, 0.65, 34.0),
        "concrete": (concrete, 2.2, 0.52, 0.95, 0.0, 0.70, 34.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_ramp")


# =============================================================================
# 5. HERO 1: HABITAT POD (id 6, ~28k-38k tris) — Octagonal Aerodynamic Ceramic Pod
# =============================================================================
def build_habitat_pod(mats):
    """id 6 HabitatPod (10 x 10 x 4.5 m):
    Concept 1 octagonal chamfered aerodynamic ceramic pod with:
      - Heavy dark-titanium sweeping exo-ribs arching over the roof
      - Angled wrap-around recessed glass bay windows with mullions & interior depth
      - Protruding chamfered airlock porch (+Z) with steps & cyan door seam
      - Hairline cyan light strips directly beneath window bays
      - Roof HVAC vents, skylight hatch & slender twin whip comms antennas
    """
    basalt, ceramic, titanium, trim, grate, glass, cyan = [], [], [], [], [], [], []

    # 1. Subterranean octagonal foundation skirt (y=-1.0..0.38)
    basalt.append(build_chamfer_rect_prism(0, -1.00, 0.36, 0, 4.95, 4.95, 4.75, 4.75, 1.55, 1.50, bevel=0.04))
    titanium.append(build_chamfer_rect_prism(0, 0.24, 0.46, 0, 4.78, 4.78, 4.55, 4.55, 1.52, 1.44, bevel=0.03))

    # 2. Main aerodynamic octagonal hull (lower chamfered skirt + main body + sloped roof shoulder + crown)
    # Lower outward-flaring ceramic hull apron (y=0.42..1.12)
    ceramic.append(build_chamfer_rect_prism(0, 0.42, 1.12, 0, 4.46, 4.46, 4.86, 4.86, 1.42, 1.58, bevel=0.04, bevel_segs=3))
    # Main recessed dark-titanium window-band core (y=1.10..2.98) — sits inside so window bays have real depth
    titanium.append(build_chamfer_rect_prism(0, 1.10, 2.98, 0, 4.42, 4.42, 4.42, 4.42, 1.42, 1.42, bevel=0.03))
    # Outer vertical ceramic corner piers between the 8 faces (y=1.08..3.02)
    oct_r = 4.84
    oct_cut = 1.58
    pts_outer = oct_pts(oct_r, oct_r, oct_cut)
    for i in range(8):
        pA = Vector((pts_outer[i][0], 0.0, pts_outer[i][1]))
        pB = Vector((pts_outer[(i + 1) % 8][0], 0.0, pts_outer[(i + 1) % 8][1]))
        # Corner ceramic bumper pier at each vertex
        rad_v = pA.normalized()
        tan_v = Vector((-rad_v.z, 0.0, rad_v.x))
        ceramic.append(build_chamfer_box((pA.x * 0.96, 2.04, pA.z * 0.96), rad_v, (0, 1, 0), tan_v,
                                         (0.24, 0.98, 0.34), 0.03, 2))
        # Face normal & tangent for each of the 8 octagonal sides
        mid = (pA + pB) * 0.5
        edge_v = pB - pA
        face_len = edge_v.length
        t_dir = edge_v.normalized()
        n_dir = Vector((t_dir.z, 0.0, -t_dir.x)).normalized()
        if n_dir.dot(mid) < 0:
            n_dir = -n_dir

        # Upper & lower ceramic window surround lips on every face
        ceramic.append(build_chamfer_box(Vector((mid.x, 1.16, mid.z)) - n_dir * 0.06, n_dir, (0, 1, 0), t_dir,
                                         (0.26, 0.14, face_len * 0.46), 0.025, 2))
        ceramic.append(build_chamfer_box(Vector((mid.x, 2.94, mid.z)) - n_dir * 0.06, n_dir, (0, 1, 0), t_dir,
                                         (0.26, 0.14, face_len * 0.46), 0.025, 2))

        # Front +Z face is the airlock porch; the other 7 faces get panoramic recessed glass bay windows!
        is_front_airlock = (n_dir.z > 0.85 and abs(n_dir.x) < 0.25)
        if not is_front_airlock:
            # Recessed dark-tinted panoramic glass pane
            win_w = face_len * 0.42
            glass_c = Vector((mid.x, 2.04, mid.z)) - n_dir * 0.20
            glass.append(build_chamfer_box(glass_c, n_dir, (0, 1, 0), t_dir,
                                           (0.04, 0.76, win_w), 0.008, 1))
            # Dark titanium recessed window frame surround (top, bottom, sides)
            frame_c = Vector((mid.x, 2.04, mid.z)) - n_dir * 0.14
            titanium.append(build_chamfer_box(frame_c + Vector((0, 0.78, 0)), n_dir, (0, 1, 0), t_dir,
                                              (0.14, 0.055, win_w + 0.06), 0.014, 2))
            titanium.append(build_chamfer_box(frame_c - Vector((0, 0.78, 0)), n_dir, (0, 1, 0), t_dir,
                                              (0.14, 0.055, win_w + 0.06), 0.014, 2))
            for st in (-1, 1):
                titanium.append(build_chamfer_box(frame_c + t_dir * (st * (win_w + 0.04)), n_dir, (0, 1, 0), t_dir,
                                                  (0.15, 0.80, 0.065), 0.014, 2))
            # 2 angled heavy vertical titanium mullions splitting each bay into 3 panoramic panes
            for mf in (-0.34, 0.34):
                m_c = frame_c + t_dir * (win_w * mf)
                titanium.append(build_chamfer_box(m_c, n_dir, (0, 1, 0), t_dir,
                                                  (0.11, 0.77, 0.055), 0.012, 2))
            # Interior horizontal sill bar behind glass for visual depth
            trim.append(build_chamfer_box(glass_c - n_dir * 0.06 - Vector((0, 0.56, 0)), n_dir, (0, 1, 0), t_dir,
                                          (0.06, 0.03, win_w * 0.96), 0.006, 1))
            # Concept 1 signature hairline cyan strip directly beneath each window sill!
            cyan_c = Vector((mid.x, 1.09, mid.z)) + n_dir * 0.06
            cyan.append(build_chamfer_box(cyan_c, n_dir, (0, 1, 0), t_dir,
                                          (0.018, 0.024, win_w * 0.62), 0.005, 1))
            # Lower ceramic hull panel seam detail & bolt rows
            build_bolt_row(trim, mid - t_dir * (win_w * 0.72) + Vector((0, 0.74, 0)) - n_dir * 0.08,
                           mid + t_dir * (win_w * 0.72) + Vector((0, 0.74, 0)) - n_dir * 0.08,
                           6, 0.022, 0.015, n_dir)
            # Upper sloped roof panel recessed louver vent + bolt row on each non-airlock face
            roof_m = mid * 0.84 + Vector((0, 3.56, 0))
            roof_n = (n_dir * 0.72 + Vector((0, 0.69, 0))).normalized()
            roof_u = t_dir.cross(roof_n).normalized()
            titanium.append(build_chamfer_box(roof_m, roof_n, roof_u, t_dir, (0.04, 0.24, win_w * 0.56), 0.012, 2))
            for sl_i in range(4):
                sl_off = -0.15 + sl_i * 0.10
                trim.append(build_chamfer_box(roof_m + roof_u * sl_off + roof_n * 0.03, roof_n, roof_u, t_dir,
                                              (0.018, 0.022, win_w * 0.50), 0.005, 1))
            # Lower hull armored maintenance hatch + intake slats
            lo_m = Vector((mid.x, 0.68, mid.z)) - n_dir * 0.18
            titanium.append(build_chamfer_box(lo_m, n_dir, (0, 1, 0), t_dir, (0.04, 0.16, win_w * 0.48), 0.012, 2))
            for sl_i in range(3):
                trim.append(build_chamfer_box(lo_m + Vector((0, -0.08 + sl_i * 0.08, 0)) + n_dir * 0.03,
                                              n_dir, (0, 1, 0), t_dir, (0.018, 0.018, win_w * 0.42), 0.005, 1))

    # 3. Upper chamfered aerodynamic sloped ceramic roof shoulder (y=2.98..4.12)
    ceramic.append(build_chamfer_rect_prism(0, 2.98, 4.10, 0, 4.84, 4.84, 3.42, 3.42, 1.56, 1.12, bevel=0.05, bevel_segs=3))
    # Crown roof armor deck (y=4.08..4.42)
    ceramic.append(build_chamfer_rect_prism(0, 4.06, 4.38, 0, 3.44, 3.44, 3.26, 3.26, 1.12, 1.06, bevel=0.035, bevel_segs=2))
    # Recessed dark titanium roof shadow ring
    titanium.append(build_chamfer_rect_prism(0, 4.32, 4.44, 0, 2.86, 2.86, 2.78, 2.78, 0.94, 0.90, bevel=0.02))
    ceramic.append(build_chamfer_rect_prism(0, 4.36, 4.50, 0, 2.66, 2.66, 2.58, 2.58, 0.88, 0.84, bevel=0.025))

    # 4. HEAVY SWEEPING DARK-GUNMETAL TITANIUM EXO-RIBS arching over the entire pod!
    # 4 pairs of continuous sculptural ribs framing the cardinal/diagonal facets
    rib_angles = [math.radians(a) for a in (22.5, 67.5, 112.5, 157.5, 202.5, 247.5, 292.5, 337.5)]
    for ang in rib_angles:
        ca, sa = math.cos(ang), math.sin(ang)
        # Skip cutting straight across the front airlock doorway (around +Z = 90 deg)
        # Every corner vertex of an axis-aligned octagon sits at +-22.5, +-67.5, +-112.5, +-157.5 deg!
        # Let's sweep a continuous heavy beveled titanium arch rib from stabilizer foot up wall & across roof!
        profile_stations = [
            # (r_in, r_out, y, w_in, w_out)
            (4.55, 5.22, 0.04, 0.24, 0.20),
            (4.42, 5.12, 0.56, 0.22, 0.18),
            (4.70, 5.14, 1.14, 0.21, 0.17),
            (4.70, 5.14, 2.98, 0.21, 0.17),
            (3.40, 3.74, 4.18, 0.20, 0.16),
            (2.58, 2.84, 4.52, 0.18, 0.14),
            (1.18, 1.36, 4.54, 0.16, 0.12),
        ]
        rings = [radial_blade_ring(ang, ri, ro, yy, wi, wo, chamfer=0.035)
                 for (ri, ro, yy, wi, wo) in profile_stations]
        titanium.append(build_swept_profile(rings, bevel=0.018, bevel_segs=3))

        # Satin-titanium central spine inlay strip along each exo-rib
        spine_rings = [radial_blade_ring(ang, ro - 0.02, ro + 0.035, yy, 0.055, 0.045)
                       for (ri, ro, yy, wi, wo) in profile_stations[1:6]]
        trim.append(build_swept_profile(spine_rings, bevel=0.008, bevel_segs=2))

        # Heavy ground stabilizer outrigger clamp foot + hydraulic piston at base of each rib
        ax_r = (ca, 0, sa)
        ax_t = (-sa, 0, ca)
        titanium.append(build_chamfer_box((ca * 5.05, 0.22, sa * 5.05), ax_r, (0, 1, 0), ax_t,
                                          (0.38, 0.22, 0.28), 0.025, 2))
        trim.append(build_chamfer_box((ca * 5.26, 0.14, sa * 5.26), ax_r, (0, 1, 0), ax_t,
                                      (0.16, 0.12, 0.24), 0.015, 2))
        titanium.append(build_strut((ca * 4.82, 0.92, sa * 4.82), (ca * 5.22, 0.24, sa * 5.22), 0.065, sides=10))
        trim.append(build_strut((ca * 4.92, 0.72, sa * 4.92), (ca * 5.14, 0.34, sa * 5.14), 0.045, sides=10))
        build_bolt_row(trim, (ca * 5.24 - sa * 0.14, 0.27, sa * 5.24 + ca * 0.14),
                       (ca * 5.24 + sa * 0.14, 0.27, sa * 5.24 - ca * 0.14), 4, 0.026, 0.016)
        # Bolted shoulder flange clamp on the upper exo-rib knee
        build_bolt_row(trim, (ca * 4.35 - sa * 0.12, 3.65, sa * 4.35 + ca * 0.12),
                       (ca * 4.35 + sa * 0.12, 3.65, sa * 4.35 - ca * 0.12), 3, 0.022, 0.014, (ca * 0.7, 0.7, sa * 0.7))

    # 5. Protruding Chamfered Airlock Porch (+Z front face) with steps & cyan door seam!
    # Outer white-ceramic protruding airlock vestibule hood
    ceramic.append(build_chamfer_rect_prism(0, 0.34, 3.16, 4.78, 1.42, 0.62, 1.32, 0.56, 0.34, 0.30, bevel=0.04, bevel_segs=3))
    # Dark-titanium inner airlock portal frame
    titanium.append(build_chamfer_rect_prism(0, 0.42, 2.94, 5.04, 1.12, 0.40, 1.06, 0.38, 0.24, 0.22, bevel=0.025, bevel_segs=2))
    # Recessed armored sliding blast door (split left/right leaves with vertical center seam)
    for sx in (-1, 1):
        ceramic.append(build_box(sx * 0.46, 1.66, 5.26, 0.43, 1.12, 0.08, bevel=0.02))
        # Door panel recessed trim & small door viewport
        titanium.append(build_box(sx * 0.46, 1.66, 5.33, 0.32, 0.88, 0.025, bevel=0.01))
        glass.append(build_box(sx * 0.46, 2.08, 5.35, 0.16, 0.28, 0.018, bevel=0.006, segs=1))
    # Center vertical hairline cyan airlock seal seam + overhead cyan status bar
    cyan.append(build_box(0.0, 1.66, 5.355, 0.018, 1.06, 0.015, bevel=0.004, segs=1))
    cyan.append(build_box(0.0, 2.96, 5.42, 0.72, 0.032, 0.018, bevel=0.005, segs=1))
    # Compact airlock keypad panel on right jamb
    titanium.append(build_box(1.18, 1.48, 5.36, 0.11, 0.18, 0.04, bevel=0.01))
    cyan.append(build_box(1.18, 1.52, 5.405, 0.06, 0.08, 0.008, bevel=0.002, segs=1))
    # 3-step metal grating airlock entry ramp/stairs leading down to ground (y=0.0..0.44)
    for st in range(3):
        sy = 0.38 - st * 0.13
        sz = 5.56 + st * 0.26
        titanium.append(build_box(0, sy * 0.5, sz, 1.08, sy * 0.5, 0.13, bevel=0.012))
        grate.append(build_box(0, sy + 0.012, sz, 1.00, 0.016, 0.11, bevel=0.006, segs=1))
    for sx in (-1, 1):
        titanium.append(build_chamfer_box((sx * 1.12, 0.24, 5.82), (1, 0, 0), (0, 0.92, 0.38), (0, -0.38, 0.92),
                                          (0.055, 0.12, 0.48), 0.012, 2))

    # 6. Roof HVAC/environmental housings, central circular service hatch, and twin whip comms antennas
    # Central circular skylight / service hatch
    titanium.append(build_ring_tube(0, 4.54, 0, 0.72, 1.04, 0.08, sides=24, bevel=0.016))
    glass.append(build_frustum(0, 4.50, 4.58, 0, 0.74, 0.68, sides=24, bevel=0.01))
    # Twin low-profile aerodynamic HVAC/environmental modules on rear roof
    for sx in (-1, 1):
        ceramic.append(build_chamfer_rect_prism(sx * 1.65, 4.46, 4.78, -1.25, 0.68, 0.54, 0.58, 0.44, 0.16, 0.14, bevel=0.02))
        grate.append(build_box(sx * 1.65, 4.62, -1.75, 0.46, 0.10, 0.04, bevel=0.008, segs=1))
        titanium.append(build_box(sx * 1.65, 4.62, -0.74, 0.46, 0.10, 0.04, bevel=0.008, segs=1))
    # Twin slender white/titanium whip comms antennas on rear-left roof (Concept 1 silhouette!)
    titanium.append(build_frustum(-2.05, 4.38, 4.82, -1.85, 0.16, 0.11, sides=12, bevel=0.012))
    trim.append(build_strut((-2.05, 4.80, -1.85), (-2.05, 6.25, -1.85), 0.028, sides=8))
    trim.append(build_strut((-1.78, 4.68, -1.96), (-1.78, 5.72, -1.96), 0.022, sides=8))
    cyan.append(build_frustum(-2.05, 6.24, 6.36, -1.85, 0.036, 0.016, sides=8, bevel=0.004))

    emit_groups({
        "basalt": (basalt, 2.6, 0.46, 0.90, -1.0, 0.8, 36.0),
        "ceramic": (ceramic, 2.8, 0.56, 0.96, 0.38, 0.65, 36.0),
        "titanium": (titanium, 2.2, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "grate": (grate, 1.2, 0.44, 0.86, None, 0.5, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_habitat")


# =============================================================================
# 6. HERO 2: WATCHTOWER (id 7, ~22k-32k tris) — Diagonal-Buttressed Observation Spire
# =============================================================================
def build_watchtower(mats):
    """id 7 WatchTower (6 x 6 x 22 m):
    Concept 1 sculptural diagonal-buttressed sci-fi observation spire:
      - Flared ceramic/titanium base bunker with louver vents & access hatch
      - Open internal diagonal X-truss core surrounding central elevator shaft
      - 4 sweeping angled white-ceramic & dark-titanium exterior buttress legs
      - Cantilevered sleek rounded-polygonal panoramic glass command deck
      - Twin tall asymmetric vertical dorsal telemetry fins + compact side dish antennas
    """
    basalt, ceramic, titanium, trim, grate, glass, cyan = [], [], [], [], [], [], []

    # 1. Subterranean foundation plinth (y=-1.5..0.35) & flared ceramic/titanium base bunker (y=0.35..3.15)
    basalt.append(build_chamfer_rect_prism(0, -1.50, 0.36, 0, 3.45, 3.45, 3.30, 3.30, 0.95, 0.90, bevel=0.04))
    titanium.append(build_chamfer_rect_prism(0, 0.32, 0.72, 0, 3.26, 3.26, 3.08, 3.08, 0.90, 0.86, bevel=0.03))
    ceramic.append(build_chamfer_rect_prism(0, 0.70, 2.38, 0, 3.06, 3.06, 2.66, 2.66, 0.86, 0.76, bevel=0.045, bevel_segs=3))
    titanium.append(build_chamfer_rect_prism(0, 2.34, 2.68, 0, 2.68, 2.68, 2.48, 2.48, 0.76, 0.72, bevel=0.03))
    ceramic.append(build_chamfer_rect_prism(0, 2.66, 3.18, 0, 2.46, 2.46, 2.18, 2.18, 0.70, 0.64, bevel=0.035, bevel_segs=2))

    # Base bunker louver vents (3 sides) & armored access hatch (+Z front)
    for ang_deg in (0, 180, 270):
        a = math.radians(ang_deg)
        ca, sa = math.cos(a), math.sin(a)
        n_d = (ca, 0, sa)
        t_d = (-sa, 0, ca)
        grate.append(build_chamfer_box((ca * 2.86, 1.50, sa * 2.86), n_d, (0, 1, 0), t_d, (0.06, 0.42, 0.82), 0.012, 1))
        titanium.append(build_chamfer_box((ca * 2.84, 1.98, sa * 2.84), n_d, (0, 1, 0), t_d, (0.10, 0.06, 0.90), 0.015, 2))
        titanium.append(build_chamfer_box((ca * 2.84, 1.02, sa * 2.84), n_d, (0, 1, 0), t_d, (0.10, 0.06, 0.90), 0.015, 2))
    # Armored base access hatch on +Z
    titanium.append(build_box(0, 1.42, 2.94, 0.78, 0.96, 0.16, bevel=0.025))
    ceramic.append(build_box(0, 1.42, 3.06, 0.60, 0.82, 0.06, bevel=0.018))
    cyan.append(build_box(0, 2.28, 3.09, 0.48, 0.028, 0.016, bevel=0.005, segs=1))

    # 2. Central structural elevator/utility core & OPEN INTERNAL X-TRUSS TOWER (y=3.1..13.9)
    # Central dark-titanium fluted core cylinder
    titanium.append(build_frustum(0, 3.10, 14.00, 0, 1.12, 1.02, sides=16, bevel=0.02))
    # 4 vertical utility conduit pipes running up the core
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        trim.append(build_strut((ca * 1.14, 3.15, sa * 1.14), (ca * 1.06, 13.85, sa * 1.06), 0.065, sides=10))

    # Open internal X-truss space-frame across 4 vertical structural bays (y=3.2..13.8)
    bay_ys = [3.20, 5.85, 8.50, 11.15, 13.80]
    bay_rs = [2.02, 1.88, 1.76, 1.70, 1.82]
    for bi in range(len(bay_ys)):
        yy = bay_ys[bi]
        rr = bay_rs[bi]
        # Horizontal octagonal truss ring collar
        titanium.append(build_ring_tube(0, yy, 0, rr - 0.16, rr + 0.06, 0.13, sides=8, phase=math.pi / 8.0, bevel=0.016))
        if bi < len(bay_ys) - 1:
            y0, y1 = bay_ys[bi], bay_ys[bi + 1]
            r0, r1 = bay_rs[bi], bay_rs[bi + 1]
            for k in range(4):
                a0 = k * math.pi * 0.5 + math.pi * 0.25
                a1 = (k + 1) * math.pi * 0.5 + math.pi * 0.25
                p00 = (math.cos(a0) * r0, y0, math.sin(a0) * r0)
                p10 = (math.cos(a1) * r0, y0, math.sin(a1) * r0)
                p01 = (math.cos(a0) * r1, y1, math.sin(a0) * r1)
                p11 = (math.cos(a1) * r1, y1, math.sin(a1) * r1)
                # Diagonal X-brace heavy struts
                titanium.append(build_strut(p00, p11, 0.085, sides=10))
                titanium.append(build_strut(p10, p01, 0.085, sides=10))
                # Vertical corner chord
                trim.append(build_strut(p00, p01, 0.065, sides=10))
                # Center X-node bolted gusset plate
                mid_x = ((p00[0] + p11[0]) * 0.5, (y0 + y1) * 0.5, (p00[2] + p11[2]) * 0.5)
                a_mid = (a0 + a1) * 0.5
                trim.append(build_chamfer_box(mid_x, (math.cos(a_mid), 0, math.sin(a_mid)), (0, 1, 0),
                                              (-math.sin(a_mid), 0, math.cos(a_mid)), (0.09, 0.16, 0.16), 0.015, 1))

    # 3. 4 SWEEPING ANGLED EXTERIOR STRUCTURAL BUTTRESS LEGS (Concept 1 signature silhouette!)
    # Sweeping diagonally inward from flared base corners up along the truss, flaring outward under command deck
    buttress_stations = [
        # (r_in, r_out, y, w_in, w_out)
        (2.85, 3.62, 0.15, 0.42, 0.34),
        (2.75, 3.55, 1.35, 0.40, 0.32),
        (2.38, 3.16, 2.75, 0.38, 0.30),
        (1.88, 2.66, 5.40, 0.36, 0.28),
        (1.66, 2.40, 8.60, 0.34, 0.26),
        (1.64, 2.38, 11.40, 0.34, 0.26),
        (2.15, 2.98, 13.70, 0.38, 0.30),
        (2.48, 3.22, 14.35, 0.42, 0.34),
    ]
    for k in range(4):
        ang = k * math.pi * 0.5 + math.pi * 0.25
        # Outer white-ceramic sculptural cladding
        cer_rings = [radial_blade_ring(ang, ri + 0.12, ro, yy, wi * 0.88, wo * 0.86, chamfer=0.05)
                     for (ri, ro, yy, wi, wo) in buttress_stations]
        ceramic.append(build_swept_profile(cer_rings, bevel=0.024, bevel_segs=3))
        # Inner dark-gunmetal titanium structural spine & side flange reveal
        ti_rings = [radial_blade_ring(ang, ri, ro - 0.18, yy, wi, wo * 0.96, chamfer=0.04)
                    for (ri, ro, yy, wi, wo) in buttress_stations]
        titanium.append(build_swept_profile(ti_rings, bevel=0.018, bevel_segs=3))
        # Recessed dark-titanium central channel running up the outer face of each buttress
        ch_rings = [radial_blade_ring(ang, ro - 0.04, ro + 0.04, yy, 0.09, 0.07)
                    for (ri, ro, yy, wi, wo) in buttress_stations[1:-1]]
        titanium.append(build_swept_profile(ch_rings, bevel=0.01, bevel_segs=2))
        # Bolted tie-back struts & clamp collars locking each buttress to the internal X-truss bays
        ca, sa = math.cos(ang), math.sin(ang)
        for by_t, br_in, br_out in ((5.40, 1.88, 2.66), (8.55, 1.66, 2.40), (11.20, 1.64, 2.38)):
            trim.append(build_chamfer_box((ca * (br_out + 0.02), by_t, sa * (br_out + 0.02)),
                                          (ca, 0, sa), (0, 1, 0), (-sa, 0, ca), (0.06, 0.16, 0.30), 0.015, 2))
            build_bolt_row(titanium, (ca * (br_out + 0.08) - sa * 0.18, by_t, sa * (br_out + 0.08) + ca * 0.18),
                           (ca * (br_out + 0.08) + sa * 0.18, by_t, sa * (br_out + 0.08) - ca * 0.18),
                           3, 0.024, 0.016, (ca, 0, sa))
        # Subtle cyan vertical marker strip near upper buttress flare
        cyan.append(build_chamfer_box((ca * 2.74, 13.05, sa * 2.74), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                      (0.025, 0.42, 0.035), 0.005, 1))

    # Exterior maintenance catwalk collar & low glass/titanium perimeter rail around command deck base (y=14.1..14.8)
    titanium.append(build_ring_tube(0, 14.32, 0, 3.22, 3.68, 0.055, sides=24, bevel=0.014, bevel_segs=2))
    trim.append(build_ring_tube(0, 14.88, 0, 3.62, 3.69, 0.028, sides=24, bevel=0.008, bevel_segs=1))
    for k in range(12):
        a = k * (math.pi / 6.0)
        ca, sa = math.cos(a), math.sin(a)
        titanium.append(build_strut((ca * 3.65, 14.32, sa * 3.65), (ca * 3.65, 14.88, sa * 3.65), 0.032, sides=8))
        titanium.append(build_strut((ca * 3.00, 13.92, sa * 3.00), (ca * 3.62, 14.32, sa * 3.62), 0.042, sides=8))

    # 4. CANTILEVERED SLEEK ROUNDED-POLYGONAL GLASS COMMAND DECK (y=13.7..17.65)
    # Lower aerodynamic outward-flaring ceramic & dark-titanium hull cradle (y=13.70..14.85)
    titanium.append(build_frustum(0, 13.70, 14.22, 0, 2.35, 3.05, sides=12, phase=math.pi / 12.0, bevel=0.035, bevel_segs=2))
    ceramic.append(build_frustum(0, 14.18, 14.86, 0, 3.04, 3.42, sides=12, phase=math.pi / 12.0, bevel=0.04, bevel_segs=3))
    # Hairline cyan ring seam under command deck window brow
    cyan.append(build_ring_tube(0, 14.84, 0, 3.38, 3.44, 0.022, sides=24, bevel=0.004, bevel_segs=1))

    # Panoramic 360-degree outward-angled recessed glass observation deck (y=14.86..16.58)
    # Inner dark interior command core & wrap-around console ring visible behind glass
    titanium.append(build_frustum(0, 14.84, 16.56, 0, 2.30, 2.35, sides=12, phase=math.pi / 12.0, bevel=0.02))
    trim.append(build_ring_tube(0, 15.22, 0, 2.36, 2.72, 0.16, sides=12, phase=math.pi / 12.0, bevel=0.018))
    # Outward-sloped panoramic reflective glass shell (r=3.18 at bottom -> r=3.48 at top, ATC/sci-fi tilt!)
    glass.append(build_frustum(0, 14.86, 16.56, 0, 3.16, 3.46, sides=12, phase=math.pi / 12.0, bevel=0.01, bevel_segs=1))

    # 12 angled dark-titanium structural window mullions + upper/lower perimeter frames
    for i in range(12):
        a = i * (2.0 * math.pi / 12.0) + math.pi / 12.0
        ca, sa = math.cos(a), math.sin(a)
        p_lo = (ca * 3.24, 14.84, sa * 3.24)
        p_hi = (ca * 3.54, 16.60, sa * 3.54)
        titanium.append(build_strut(p_lo, p_hi, 0.075, sides=8))
        # Heavier aerodynamic ceramic pilaster ribs on the 4 diagonal corners
        if i % 3 == 1:
            p_m = ((p_lo[0] + p_hi[0]) * 0.5, (p_lo[1] + p_hi[1]) * 0.5, (p_lo[2] + p_hi[2]) * 0.5)
            d_v = (Vector(p_hi) - Vector(p_lo)).normalized()
            t_v = Vector((-sa, 0, ca))
            n_v = t_v.cross(d_v).normalized()
            ceramic.append(build_chamfer_box(p_m, n_v, d_v, t_v, (0.14, 0.90, 0.15), 0.02, 2))

    # Sleek beveled pearl-white ceramic command deck roof cap (y=16.54..17.68)
    titanium.append(build_frustum(0, 16.52, 16.82, 0, 3.58, 3.64, sides=12, phase=math.pi / 12.0, bevel=0.03, bevel_segs=2))
    ceramic.append(build_frustum(0, 16.78, 17.34, 0, 3.62, 3.02, sides=12, phase=math.pi / 12.0, bevel=0.045, bevel_segs=3))
    ceramic.append(build_frustum(0, 17.30, 17.66, 0, 2.96, 2.48, sides=12, phase=math.pi / 12.0, bevel=0.035, bevel_segs=2))
    titanium.append(build_ring_tube(0, 17.64, 0, 1.95, 2.38, 0.08, sides=12, phase=math.pi / 12.0, bevel=0.015))

    # 5. TWIN TALL ASYMMETRIC VERTICAL DORSAL TELEMETRY FINS + COMPACT SIDE DISH ANTENNAS (y=17.4..22.4)!
    # Concept 1 hero silhouette: two sleek swept-back white-ceramic & dark-titanium dorsal fins!
    fin_specs = [
        # (x_off, z_base, height, depth_z, width_x, mast_h)
        (-0.78, -0.15, 3.85, 1.48, 0.24, 1.45),  # Left taller dorsal fin
        (0.72, -0.35, 3.15, 1.26, 0.22, 1.25),   # Right slightly shorter asymmetric fin
    ]
    for fx, fz, fh, fdz, fwx, mast_h in fin_specs:
        # Swept tapered aerodynamic fin profile
        y0 = 17.40
        fin_rings = []
        for s_t, dz_f, z_shift, wx_f in (
            (0.00, 1.00, 0.00, 1.00),
            (0.28, 0.86, -0.10, 0.92),
            (0.65, 0.62, -0.24, 0.78),
            (0.92, 0.40, -0.36, 0.62),
            (1.00, 0.28, -0.40, 0.50),
        ):
            yy = y0 + fh * s_t
            hz = fdz * 0.5 * dz_f
            hx = fwx * 0.5 * wx_f
            zc = fz + z_shift
            fin_rings.append([
                (fx - hx, yy, zc - hz),
                (fx + hx, yy, zc - hz),
                (fx + hx * 0.72, yy, zc + hz),
                (fx - hx * 0.72, yy, zc + hz),
            ])
        ceramic.append(build_swept_profile(fin_rings, bevel=0.022, bevel_segs=2))

        # Dark-titanium leading-edge sensor spine & side telemetry louver slots on each fin
        titanium.append(build_chamfer_box((fx, y0 + fh * 0.46, fz + fdz * 0.36 - 0.16),
                                          (1, 0, 0), (0, 0.98, -0.18), (0, 0.18, 0.98),
                                          (fwx * 0.54, fh * 0.42, 0.11), 0.015, 2))
        for sy_f in (0.32, 0.56, 0.76):
            grate.append(build_box(fx, y0 + fh * sy_f, fz - 0.18, fwx * 0.52, 0.10, 0.24, bevel=0.006, segs=1))
        # Hairline cyan aviation beacon strip along leading edge
        cyan.append(build_box(fx, y0 + fh * 0.82, fz + fdz * 0.12 - 0.26, fwx * 0.56, 0.16, 0.03, bevel=0.004, segs=1))
        # Slender telemetry whip mast rising from top of fin
        mast_base = (fx, y0 + fh - 0.04, fz - 0.38)
        mast_top = (fx, y0 + fh + mast_h, fz - 0.38)
        trim.append(build_strut(mast_base, mast_top, 0.028, sides=8))
        cyan.append(build_frustum(fx, y0 + fh + mast_h - 0.02, y0 + fh + mast_h + 0.12, fz - 0.38, 0.04, 0.015, sides=8, bevel=0.004))

    # Compact parabolic side dish antennas flanking the dorsal fins (Concept 1 detail!)
    dish_specs = [
        ((-1.95, 17.55, 0.75), (-1.95, 18.28, 0.75), (0.55, 0.35, 0.75), 0.52),
        ((1.88, 17.55, 0.62), (1.88, 18.18, 0.62), (0.65, 0.42, 0.62), 0.46),
    ]
    for base_p, mount_p, aim_v, d_rad in dish_specs:
        titanium.append(build_strut(base_p, mount_p, 0.065, sides=10))
        titanium.append(build_frustum(base_p[0], base_p[1] - 0.10, base_p[1] + 0.12, base_p[2], 0.18, 0.14, sides=12, bevel=0.012))
        ceramic.append(build_dish(mount_p, aim_v, d_rad, d_rad * 0.36, rings=5, segs=20))
        aim_n = Vector(aim_v).normalized()
        feed_tip = Vector(mount_p) + aim_n * (d_rad * 0.62)
        trim.append(build_strut(mount_p, feed_tip, 0.022, sides=8))
        titanium.append(build_frustum(feed_tip.x, feed_tip.y - 0.04, feed_tip.y + 0.05, feed_tip.z, 0.05, 0.03, sides=8, bevel=0.005))

    emit_groups({
        "basalt": (basalt, 2.6, 0.46, 0.90, -1.5, 0.8, 36.0),
        "ceramic": (ceramic, 2.8, 0.56, 0.96, 0.35, 0.65, 36.0),
        "titanium": (titanium, 2.2, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "grate": (grate, 1.2, 0.44, 0.86, None, 0.5, 32.0),
        "glass": (glass, 2.0, 0.5, 1.0, None, 0.0, 0.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_watchtower")


# =============================================================================
# 7. HERO 3: BEACON PYLON (id 9, ~20k-30k tris) — 3-Bladed Ceramic/Titanium Spire
# =============================================================================
def build_beacon_pylon(mats):
    """id 9 BeaconPylon (height ~12.2 m):
    Concept 1 iconic 3-bladed curved white-ceramic & gunmetal-titanium induction spire:
      - Circular stepped induction ring base with glowing cyan emitter aperture
      - 3 tall sweeping sculptural curved/angled blades (120 deg apart) with knee elbow & tapered tip
      - Inlaid hairline cyan energy channels along the inner spines & emitter fins
      - Floating faceted luminous cyan crystal (outpost_crystal) + orbiting shards & harmonic rings
    """
    basalt, ceramic, titanium, trim, cyan, crystal = [], [], [], [], [], []

    # 1. Circular stepped induction ring base (y=-1.0..1.35)
    basalt.append(build_frustum(0, -1.00, 0.22, 0, 2.28, 2.18, sides=24, bevel=0.035))
    titanium.append(build_frustum(0, 0.18, 0.54, 0, 2.08, 1.88, sides=24, bevel=0.03, bevel_segs=2))
    ceramic.append(build_frustum(0, 0.50, 0.86, 0, 1.82, 1.56, sides=24, bevel=0.03, bevel_segs=2))
    titanium.append(build_ring_tube(0, 0.94, 0, 1.12, 1.50, 0.12, sides=24, bevel=0.018))
    ceramic.append(build_ring_tube(0, 1.12, 0, 1.00, 1.34, 0.09, sides=24, bevel=0.016))
    # Concentric glowing cyan induction emitter ring & central crystal emitter well
    cyan.append(build_ring_tube(0, 1.22, 0, 0.88, 1.02, 0.03, sides=32, bevel=0.006, bevel_segs=1))
    crystal.append(build_frustum(0, 0.86, 1.18, 0, 0.78, 0.62, sides=16, bevel=0.02))
    # 12 radial cooling fins around the stepped pedestal rim
    for k in range(12):
        a = k * (2.0 * math.pi / 12.0)
        ca, sa = math.cos(a), math.sin(a)
        trim.append(build_chamfer_box((ca * 1.68, 0.68, sa * 1.68), (ca, 0, sa), (0, 1, 0), (-sa, 0, ca),
                                      (0.16, 0.16, 0.045), 0.01, 1))

    # 2. THREE TALL SWEEPING SCULPTURAL CURVED/ANGLED BLADES (120 deg apart, y=0.18..12.20)!
    # Finer 13-station sculptural profile for silky-smooth Concept 1 silhouette
    blade_profile = [
        # (r_in, r_out, y, w_in, w_out)
        (1.62, 2.52, 0.18, 0.34, 0.42),
        (1.52, 2.40, 0.78, 0.32, 0.40),
        (1.40, 2.26, 1.48, 0.30, 0.38),
        (1.22, 1.98, 2.65, 0.27, 0.34),  # sleek inward waist
        (1.36, 2.14, 3.42, 0.29, 0.37),
        (1.52, 2.34, 4.15, 0.32, 0.40),  # bold angular outward knee/elbow
        (1.58, 2.40, 5.20, 0.32, 0.39),
        (1.54, 2.34, 6.25, 0.30, 0.36),
        (1.46, 2.22, 7.35, 0.28, 0.33),
        (1.36, 2.06, 8.45, 0.25, 0.30),
        (1.22, 1.84, 9.65, 0.21, 0.25),
        (1.04, 1.52, 10.95, 0.16, 0.19),
        (0.84, 1.12, 12.15, 0.10, 0.11), # razor-sleek tapered tip
    ]

    for b_idx in range(3):
        ang = b_idx * (2.0 * math.pi / 3.0) + math.pi / 6.0
        ca, sa = math.cos(ang), math.sin(ang)
        ax_r = (ca, 0, sa)
        ax_t = (-sa, 0, ca)

        # Outer bright pearl-white ceramic composite armor carapace
        cer_rings = [radial_blade_ring(ang, ri + 0.20, ro, yy, wi * 0.92, wo, chamfer=0.055)
                     for (ri, ro, yy, wi, wo) in blade_profile]
        ceramic.append(build_swept_profile(cer_rings, bevel=0.024, bevel_segs=3))

        # Inner dark-gunmetal titanium structural spine facing the central crystal
        ti_rings = [radial_blade_ring(ang, ri, ri + 0.46, yy, wi * 0.84, wi * 0.96, chamfer=0.035)
                    for (ri, ro, yy, wi, wo) in blade_profile]
        titanium.append(build_swept_profile(ti_rings, bevel=0.018, bevel_segs=3))

        # Recessed dark-titanium side armor reveal stripe on outer carapace
        stripe_rings = [radial_blade_ring(ang, ro - 0.05, ro + 0.035, yy, 0.065, 0.055)
                        for (ri, ro, yy, wi, wo) in blade_profile[1:-1]]
        titanium.append(build_swept_profile(stripe_rings, bevel=0.008, bevel_segs=2))

        # Inlaid hairline cyan energy channel running up the inner crystal-facing spine!
        cyan_rings = [radial_blade_ring(ang, ri - 0.025, ri + 0.03, yy, 0.042, 0.042)
                      for (ri, ro, yy, wi, wo) in blade_profile[2:-1]]
        cyan.append(build_swept_profile(cyan_rings, bevel=0.005, bevel_segs=2))

        # Outer angular knee accent cyan inlay + bolted titanium armor collar at knee & waist
        cyan.append(build_chamfer_box((ca * 2.38, 4.78, sa * 2.38), ax_r, (0, 1, 0), ax_t,
                                      (0.02, 0.48, 0.035), 0.005, 1))
        for ky, kr, kw in ((2.65, 1.98, 0.36), (4.15, 2.34, 0.42), (7.35, 2.22, 0.34)):
            trim.append(build_chamfer_box((ca * (kr - 0.02), ky, sa * (kr - 0.02)), ax_r, (0, 1, 0), ax_t,
                                          (0.08, 0.14, kw), 0.016, 2))
            build_bolt_row(titanium, (ca * (kr + 0.06) - sa * (kw * 0.6), ky, sa * (kr + 0.06) + ca * (kw * 0.6)),
                           (ca * (kr + 0.06) + sa * (kw * 0.6), ky, sa * (kr + 0.06) - ca * (kw * 0.6)),
                           3, 0.024, 0.015, ax_r)

        # 11 horizontal brushed-titanium induction emitter fins lining the inner spine
        for fi in range(11):
            ft = fi / 10.0
            fy = 2.85 + ft * 7.60
            fr_in = 1.44 + 0.14 * math.sin(ft * math.pi) - 0.28 * ft
            trim.append(build_chamfer_box((ca * (fr_in - 0.06), fy, sa * (fr_in - 0.06)), ax_r, (0, 1, 0), ax_t,
                                          (0.14, 0.042, 0.23 - 0.07 * ft), 0.01, 2))
            if fi % 2 == 1:
                cyan.append(build_chamfer_box((ca * (fr_in - 0.19), fy, sa * (fr_in - 0.19)), ax_r, (0, 1, 0), ax_t,
                                              (0.018, 0.020, 0.15), 0.004, 1))

        # Heavy bolted titanium anchor clamp housing at blade foot
        titanium.append(build_chamfer_box((ca * 2.32, 0.48, sa * 2.32), ax_r, (0, 1, 0), ax_t,
                                          (0.46, 0.34, 0.48), 0.03, 2))
        trim.append(build_chamfer_box((ca * 2.70, 0.30, sa * 2.70), ax_r, (0, 1, 0), ax_t,
                                      (0.18, 0.18, 0.42), 0.02, 2))
        build_bolt_row(trim, (ca * 2.74 - sa * 0.24, 0.49, sa * 2.74 + ca * 0.24),
                       (ca * 2.74 + sa * 0.24, 0.49, sa * 2.74 - ca * 0.24), 4, 0.028, 0.018)

    # 3. FLOATING FACETED LUMINOUS CYAN CRYSTAL + INNER HARMONIC EMITTER RINGS (y=4.2..9.4)!
    # Hero central elongated faceted diamond crystal floating cleanly in the cavity
    crystal.append(build_faceted_crystal(0, 6.85, 0, 0.48, 2.05, 0.48, sides=12, mid_band=0.22, twist=0.14))
    # 12 smaller orbiting faceted crystal shards suspended around the main crystal
    for si in range(12):
        sa_ang = si * (math.pi / 6.0) + 0.20
        sr = 0.72 + 0.10 * (si % 3)
        sy = 5.15 + (si % 4) * 1.10
        crystal.append(build_faceted_crystal(math.cos(sa_ang) * sr, sy, math.sin(sa_ang) * sr,
                                             0.10, 0.34, 0.10, sides=8, mid_band=0.18, twist=0.1))

    # 3 Inner harmonic containment rings with radial emitter nodes suspended around the crystal core
    for ry, rr_in, rr_out in ((3.95, 0.74, 0.88), (6.85, 0.96, 1.06), (9.45, 0.62, 0.74)):
        titanium.append(build_ring_tube(0, ry, 0, rr_in, rr_out, 0.062, sides=32, bevel=0.014, bevel_segs=2))
        cyan.append(build_ring_tube(0, ry, 0, rr_in - 0.02, rr_in + 0.02, 0.024, sides=32, bevel=0.004, bevel_segs=1))
        for nk in range(6):
            na = nk * (math.pi / 3.0)
            trim.append(build_chamfer_box((math.cos(na) * rr_out, ry, math.sin(na) * rr_out),
                                          (math.cos(na), 0, math.sin(na)), (0, 1, 0), (-math.sin(na), 0, math.cos(na)),
                                          (0.06, 0.08, 0.08), 0.012, 2))

    emit_groups({
        "basalt": (basalt, 2.4, 0.46, 0.90, -1.0, 0.8, 36.0),
        "ceramic": (ceramic, 2.6, 0.56, 0.96, 0.20, 0.65, 36.0),
        "titanium": (titanium, 2.0, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.8, 0.56, 0.95, None, 0.95, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "crystal": (crystal, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_beacon")


# =============================================================================
# 8. HERO 4: LANDING PAD (id 8, ~18k-25k tris) — Octagonal Heavy Deck + Guidance Rings
# =============================================================================
def build_landingpad(mats):
    """id 8 LandingPad (32 x 32 m, halfW=16, halfD=16, flush top deck at y=1.0):
    Concept 1 heavy chamfered octagonal pearl-white & gunmetal landing deck:
      - Deep foundation plinth (-2.0..0.28) + sloped white-ceramic perimeter armor apron
      - Recessed side louver vents & curved external dark-titanium hydraulic conduit pipes
      - Flush octagonal pearl-white ceramic outer collar with 4 recessed dark exhaust louver grates
      - Dark asphalt/composite center pad with inlaid pale-gold & cyan concentric guidance rings
    """
    basalt, ceramic, titanium, trim, asphalt, grate, cyan, gold = [], [], [], [], [], [], [], []

    # 1. Deep dark-basalt foundation plinth (y=-2.0..0.28)
    basalt.append(build_chamfer_rect_prism(0, -2.00, 0.28, 0, 16.05, 16.05, 15.85, 15.85, 4.95, 4.90, bevel=0.08))

    # 2. Heavy chamfered octagonal pearl-white ceramic sloped armor apron (y=0.26..1.00)
    ceramic.append(build_oct_ring(0, 0.26, 0.995, 0, 11.75, 11.75, 3.60, 15.80, 15.80, 4.88, bevel=0.05, bevel_segs=3))
    # Recessed dark-titanium shadow trim collar around outer rim
    titanium.append(build_oct_ring(0, 0.16, 0.42, 0, 15.40, 15.40, 4.75, 15.96, 15.96, 4.92, bevel=0.03, bevel_segs=2))

    # 3. Dark asphalt/composite center landing deck (flush at y=1.00)
    asphalt.append(build_chamfer_rect_prism(0, 0.20, 1.00, 0, 11.82, 11.82, 11.82, 11.82, 3.62, 3.62, bevel=0.025))
    # Recessed dark titanium framing ring separating ceramic collar & center asphalt pad
    titanium.append(build_oct_ring(0, 0.96, 1.008, 0, 11.68, 11.68, 3.58, 12.02, 12.02, 3.68, bevel=0.012, bevel_segs=1))

    # 4. Inlaid Concentric Guidance Rings (Concept 1 iconic cyan outer + pale-gold inner rings!)
    # Outer luminous cyan guidance ring (r=9.85..10.18, flush at y=1.008)
    cyan.append(build_ring_tube(0, 1.006, 0, 9.88, 10.16, 0.010, sides=96, bevel=0.003, bevel_segs=2))
    # Dark titanium inner bezel channel hugging the cyan ring
    titanium.append(build_ring_tube(0, 1.004, 0, 10.16, 10.34, 0.008, sides=96, bevel=0.002, bevel_segs=2))
    # Inner warm pale-gold concentric touchdown ring (r=7.65..8.05)
    gold.append(build_ring_tube(0, 1.006, 0, 7.68, 8.04, 0.010, sides=96, bevel=0.003, bevel_segs=2))
    # Inner subtle dark-titanium alignment ring (r=4.2..4.4)
    trim.append(build_ring_tube(0, 1.004, 0, 4.20, 4.38, 0.008, sides=72, bevel=0.002, bevel_segs=2))
    # 16 flush recessed tie-down anchor cleats around outer deck perimeter
    for k in range(16):
        a = k * (math.pi / 8.0) + math.pi / 16.0
        ca, sa = math.cos(a), math.sin(a)
        ax_r = (ca, 0, sa)
        ax_t = (-sa, 0, ca)
        titanium.append(build_chamfer_box((ca * 10.95, 1.002, sa * 10.95), ax_r, (0, 1, 0), ax_t,
                                          (0.24, 0.016, 0.24), 0.008, 2))
        trim.append(build_chamfer_box((ca * 10.95, 1.012, sa * 10.95), ax_r, (0, 1, 0), ax_t,
                                      (0.06, 0.014, 0.18), 0.005, 1))
    # 8 radial guidance tick dashes & center H/crosshair alignment bars
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        ax_r = (ca, 0, sa)
        ax_t = (-sa, 0, ca)
        gold.append(build_chamfer_box((ca * 8.95, 1.006, sa * 8.95), ax_r, (0, 1, 0), ax_t,
                                      (0.68, 0.010, 0.14), 0.003, 1))
        if k % 2 == 0:
            cyan.append(build_chamfer_box((ca * 10.82, 1.006, sa * 10.82), ax_r, (0, 1, 0), ax_t,
                                          (0.42, 0.010, 0.18), 0.003, 1))
    # Center inlaid pale-gold crosshair target
    gold.append(build_box(0, 1.006, 0, 2.20, 0.010, 0.12, bevel=0.003, segs=1))
    gold.append(build_box(0, 1.006, 0, 0.12, 0.010, 2.20, bevel=0.003, segs=1))

    # 5. Flush Perimeter Deck Exhaust Grates, Side Louver Vents, Bolted Armor Clamps & External Conduit Pipes!
    pad_pts = oct_pts(15.80, 15.80, 4.88)
    for i in range(8):
        pA = Vector((pad_pts[i][0], 0.0, pad_pts[i][1]))
        pB = Vector((pad_pts[(i + 1) % 8][0], 0.0, pad_pts[(i + 1) % 8][1]))
        mid = (pA + pB) * 0.5
        edge_v = pB - pA
        elen = edge_v.length
        t_dir = edge_v.normalized()
        n_dir = Vector((t_dir.z, 0.0, -t_dir.x)).normalized()
        if n_dir.dot(mid) < 0:
            n_dir = -n_dir

        # Heavy dark-titanium expansion joint / armor clamp rib at each octagonal vertex
        rad_v = pA.normalized()
        tan_v = Vector((-rad_v.z, 0.0, rad_v.x))
        titanium.append(build_chamfer_box((pA.x * 0.97, 0.64, pA.z * 0.97), rad_v, (0, 1, 0), tan_v,
                                          (0.55, 0.36, 0.34), 0.03, 2))
        trim.append(build_chamfer_box((pA.x * 0.93, 1.005, pA.z * 0.93), rad_v, (0, 1, 0), tan_v,
                                      (0.48, 0.016, 0.30), 0.01, 1))
        # Low-profile flush corner approach light pod (y=1.00..1.16 so ships never snag)
        titanium.append(build_chamfer_box((pA.x * 0.89, 1.06, pA.z * 0.89), rad_v, (0, 1, 0), tan_v,
                                          (0.28, 0.06, 0.28), 0.018, 2))
        cyan.append(build_chamfer_box((pA.x * 0.89, 1.13, pA.z * 0.89), rad_v, (0, 1, 0), tan_v,
                                      (0.16, 0.018, 0.16), 0.005, 1))

        # Recessed side louver vent bay with individual 3D beveled slats along every face
        vent_c = Vector((mid.x, 0.62, mid.z)) + n_dir * 0.02
        titanium.append(build_chamfer_box(vent_c, n_dir, (0, 1, 0), t_dir,
                                          (0.14, 0.24, elen * 0.26), 0.02, 2))
        grate.append(build_chamfer_box(vent_c + n_dir * 0.06, n_dir, (0, 1, 0), t_dir,
                                       (0.04, 0.17, elen * 0.23), 0.008, 1))
        for sl_i in range(4):
            trim.append(build_chamfer_box(vent_c + Vector((0, -0.11 + sl_i * 0.072, 0)) + n_dir * 0.11,
                                          n_dir, (0, 1, 0), t_dir, (0.028, 0.016, elen * 0.22), 0.006, 1))
        # Bolted tie-down strips & tie-down cleats on ceramic rim
        build_bolt_row(trim, mid - n_dir * 1.4 - t_dir * (elen * 0.28) + Vector((0, 1.005, 0)),
                       mid - n_dir * 1.4 + t_dir * (elen * 0.28) + Vector((0, 1.005, 0)), 7, 0.045, 0.022)

        # Flush perimeter deck exhaust/drainage louver grate bays with 3D cross-bars on cardinal sides
        if i % 2 == 0:
            grate_c = Vector((mid.x, 1.002, mid.z)) - n_dir * 2.15
            titanium.append(build_chamfer_box(grate_c, n_dir, (0, 1, 0), t_dir,
                                              (1.12, 0.018, 3.20), 0.012, 2))
            grate.append(build_chamfer_box(grate_c + Vector((0, 0.006, 0)), n_dir, (0, 1, 0), t_dir,
                                           (0.96, 0.012, 3.00), 0.006, 1))
            for bar_i in range(7):
                bo = -2.55 + bar_i * 0.85
                trim.append(build_chamfer_box(grate_c + t_dir * bo + Vector((0, 0.012, 0)), n_dir, (0, 1, 0), t_dir,
                                              (0.98, 0.010, 0.042), 0.005, 1))
            for sl_r in (-0.65, 0.0, 0.65):
                titanium.append(build_chamfer_box(grate_c + n_dir * sl_r + Vector((0, 0.012, 0)), n_dir, (0, 1, 0), t_dir,
                                                  (0.035, 0.010, 3.02), 0.004, 1))
        else:
            # Diagonal faces: twin curved external dark-titanium hydraulic/fuel conduit pipes (Concept 1 signature!)
            for p_off in (-0.42, 0.42):
                base_c = Vector((mid.x, 0.0, mid.z)) + t_dir * p_off
                pipe_pts = [
                    base_c - n_dir * 0.18 + Vector((0, 0.72, 0)),
                    base_c + n_dir * 0.36 + Vector((0, 0.72, 0)),
                    base_c + n_dir * 0.56 + Vector((0, 0.56, 0)),
                    base_c + n_dir * 0.56 + Vector((0, -0.35, 0)),
                ]
                titanium.append(build_tapered_tube(pipe_pts, [0.11, 0.11, 0.11, 0.11], sides=10, cap_end=True))
                # Pipe flange collar
                trim.append(build_chamfer_box(base_c + n_dir * 0.12 + Vector((0, 0.72, 0)), n_dir, (0, 1, 0), t_dir,
                                              (0.08, 0.16, 0.16), 0.015, 1))

    emit_groups({
        "basalt": (basalt, 3.2, 0.46, 0.90, -2.0, 0.75, 36.0),
        "ceramic": (ceramic, 3.2, 0.56, 0.96, 0.26, 0.60, 36.0),
        "titanium": (titanium, 2.4, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 2.0, 0.56, 0.95, None, 0.95, 32.0),
        "asphalt": (asphalt, 3.0, 0.48, 0.92, None, 0.55, 36.0),
        "grate": (grate, 1.4, 0.44, 0.86, None, 0.50, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "gold": (gold, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_landingpad")


# =============================================================================
# 9. UTILITY: SIGNBOARD (id 10, ~4k-6k tris) — Sloped Touch Console + Floating Holo
# =============================================================================
def build_signboard(mats):
    """id 10 SignBoard: Concept 1 sleek angled dark-gunmetal & white-ceramic sloped touch console pedestal
    with a floating translucent cyan holographic glass pane (outpost_holo) rising cleanly above it."""
    ceramic, titanium, trim, grate, cyan, holo = [], [], [], [], [], []

    # 1. Heavy chamfered dark-titanium floor plinth (y=0..0.16)
    titanium.append(build_chamfer_rect_prism(0, 0.0, 0.16, 0, 1.38, 0.56, 1.30, 0.50, 0.16, 0.14, bevel=0.022))
    for sx in (-1, 1):
        trim.append(build_box(sx * 1.16, 0.15, 0, 0.14, 0.025, 0.42, bevel=0.008))
        build_bolt_row(titanium, (sx * 1.16, 0.175, -0.26), (sx * 1.16, 0.175, 0.26), 2, 0.022, 0.014)

    # 2. Sleek tapered pearl-white ceramic & dark-titanium pedestal body (y=0.16..1.08)
    ceramic.append(build_chamfer_rect_prism(0, 0.16, 1.06, 0.06, 1.18, 0.42, 1.08, 0.34, 0.14, 0.12, bevel=0.03, bevel_segs=3))
    # Recessed dark-titanium front & side accent panels + 3D louver slats
    titanium.append(build_box(0, 0.62, -0.34, 0.86, 0.34, 0.06, bevel=0.018, segs=2))
    grate.append(build_box(0, 0.52, -0.38, 0.72, 0.16, 0.02, bevel=0.006, segs=1))
    for sl_i in range(5):
        trim.append(build_box(0, 0.40 + sl_i * 0.06, -0.395, 0.70, 0.012, 0.016, bevel=0.004, segs=1))
    for sx in (-1, 1):
        titanium.append(build_box(sx * 1.14, 0.62, 0.06, 0.06, 0.38, 0.26, bevel=0.015, segs=2))
        cyan.append(build_box(sx * 1.19, 0.62, -0.14, 0.014, 0.28, 0.022, bevel=0.004, segs=1))
        build_bolt_row(trim, (sx * 1.19, 0.32, 0.20), (sx * 1.19, 0.92, 0.20), 4, 0.016, 0.012, (sx, 0, 0))

    # 3. Sloped Touch Console Desk (y=1.04..1.38, tilted ~30 deg toward -Z viewer)
    tilt = math.radians(30.0)
    desk_up = Vector((0.0, math.cos(tilt), -math.sin(tilt)))
    desk_fwd = Vector((0.0, math.sin(tilt), math.cos(tilt)))
    # Dark-gunmetal console bezel housing
    titanium.append(build_chamfer_box((0.0, 1.18, -0.02), (1, 0, 0), desk_up, desk_fwd,
                                      (1.36, 0.09, 0.52), 0.028, 3))
    # Pearl-white ceramic side bumper cheeks flanking the touch desk
    for sx in (-1, 1):
        ceramic.append(build_chamfer_box((sx * 1.38, 1.18, -0.02), (1, 0, 0), desk_up, desk_fwd,
                                         (0.11, 0.11, 0.54), 0.024, 3))
        trim.append(build_chamfer_box((sx * 1.24, 1.24, -0.04), (1, 0, 0), desk_up, desk_fwd,
                                      (0.035, 0.045, 0.44), 0.01, 2))
    # Recessed glowing touch interface surface on the sloped desk + physical tactile key cluster
    cyan.append(build_chamfer_box((0.0, 1.262, -0.068), (1, 0, 0), desk_up, desk_fwd,
                                  (1.12, 0.012, 0.36), 0.006, 1))
    for kx in range(-4, 5):
        kp = Vector((kx * 0.18, 1.262, -0.068)) - desk_fwd * 0.42 + desk_up * 0.018
        trim.append(build_chamfer_box(kp, (1, 0, 0), desk_up, desk_fwd, (0.055, 0.012, 0.028), 0.004, 1))

    # 4. Twin compact holographic emitter projectors with beveled lens rings on upper lip
    for sx in (-1, 1):
        titanium.append(build_chamfer_box((sx * 0.72, 1.44, 0.32), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                          (0.18, 0.075, 0.11), 0.016, 2))
        trim.append(build_ring_tube(sx * 0.72, 1.52, 0.32, 0.055, 0.095, 0.016, sides=16, bevel=0.004, bevel_segs=1))
        cyan.append(build_frustum(sx * 0.72, 1.51, 1.54, 0.32, 0.055, 0.045, sides=16, bevel=0.003))

    # 5. FLOATING TRANSLUCENT CYAN HOLOGRAPHIC GLASS PANE (outpost_holo, y=1.58..2.84)!
    # Planar UV mapped 0..1 across x=-1.32..1.32, y=1.58..2.82 so build_renderer role-5 renders crisp telemetry UI!
    holo.append(build_box(0.0, 2.20, 0.30, 1.30, 0.62, 0.014, bevel=0.006, segs=1))
    # Secondary floating accent side holo card slightly forward-right for extra sci-fi depth
    holo.append(build_box(1.18, 2.52, 0.18, 0.34, 0.24, 0.010, bevel=0.004, segs=1))

    emit_groups({
        "ceramic": (ceramic, 2.2, 0.56, 0.96, 0.0, 0.65, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.92, 0.0, 1.05, 34.0),
        "trim": (trim, 1.6, 0.56, 0.95, None, 0.95, 32.0),
        "grate": (grate, 1.0, 0.44, 0.86, None, 0.50, 32.0),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
        "holo": (holo, 1.0, 0.5, 1.0, None, 0.0, 0.0, {"planar_uv_xy": (-1.30, 1.30, 1.58, 2.82)}),
    }, mats, "orbital_signboard")


# =============================================================================
# 10. DECOR: PARK PLANTER (id 11, ~10k-14k tris) — Stepped Octagonal Planter + Bonsai Tree
# =============================================================================
def build_leaf_cluster(bm_list, center, radius, count, rng):
    """Add a dense cluster of individual sculpted curved botanical leaf blades (ZERO spheres!)."""
    c = Vector(center)
    for _ in range(count):
        u_ang = rng.uniform(0.0, 2.0 * math.pi)
        v_rad = radius * (rng.uniform(0.12, 1.0) ** 0.55)
        h_off = rng.uniform(-radius * 0.40, radius * 0.48)
        p = c + Vector((math.cos(u_ang) * v_rad, h_off, math.sin(u_ang) * v_rad))

        out_dir = p - c
        if out_dir.length < 1e-4:
            out_dir = Vector((math.cos(u_ang), 0.3, math.sin(u_ang)))
        out_dir.normalize()
        fwd = (out_dir + Vector((rng.uniform(-0.4, 0.4), rng.uniform(-0.22, 0.45), rng.uniform(-0.4, 0.4)))).normalized()
        ref = Vector((0, 1, 0)) if abs(fwd.y) < 0.85 else Vector((1, 0, 0))
        side = fwd.cross(ref).normalized()
        up = side.cross(fwd).normalized()

        L = rng.uniform(0.24, 0.40)
        W = L * rng.uniform(0.40, 0.56)
        arch = L * 0.14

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
    """id 11 ParkPlanter: Concept 1 sculpted stepped octagonal white-ceramic & dark-trim planter
    with integrated recessed bench ledges, dark soil bed, and a lush multi-branch bonsai/ornamental tree."""
    basalt, ceramic, titanium, trim, soil, bark, foliage, cyan = [], [], [], [], [], [], [], []

    # 1. Sculpted stepped octagonal white-ceramic & dark-trim architectural planter (y=-0.5..0.92)
    # Subterranean dark footing
    basalt.append(build_chamfer_rect_prism(0, -0.50, 0.08, 0, 3.08, 3.08, 3.04, 3.04, 0.96, 0.94, bevel=0.03))
    # Lower stepped ceramic bench base (y=0.06..0.44, wide footprint with integrated bench ledges)
    ceramic.append(build_oct_ring(0, 0.06, 0.44, 0, 2.25, 2.25, 0.70, 3.02, 3.02, 0.94, bevel=0.03, bevel_segs=2))
    # Upper stepped pearl-white ceramic planter wall (y=0.40..0.86)
    ceramic.append(build_oct_ring(0, 0.40, 0.86, 0, 2.02, 2.02, 0.64, 2.52, 2.52, 0.80, bevel=0.03, bevel_segs=2))
    # Crisp dark-gunmetal coping rim around upper soil opening (y=0.84..0.93)
    titanium.append(build_oct_ring(0, 0.84, 0.93, 0, 1.98, 1.98, 0.62, 2.58, 2.58, 0.82, bevel=0.018, bevel_segs=2))

    # Integrated dark-gunmetal slatted bench seat pads on the 4 cardinal sides + subtle under-bench cyan light
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        n_d = (ca, 0, sa)
        t_d = (-sa, 0, ca)
        # Slatted bench seat resting on the lower step ledge (r=2.56..2.98, y=0.44..0.50)
        for slat_i in range(3):
            sr = 2.62 + slat_i * 0.14
            titanium.append(build_chamfer_box((ca * sr, 0.47, sa * sr), n_d, (0, 1, 0), t_d,
                                              (0.055, 0.025, 1.48), 0.008, 1))
        # Bench support brackets
        for bo in (-1.15, 0.0, 1.15):
            bc = Vector((ca * 2.76, 0.42, sa * 2.76)) + Vector(t_d) * bo
            trim.append(build_chamfer_box(bc, n_d, (0, 1, 0), t_d, (0.20, 0.03, 0.05), 0.008, 1))
        # Subtle under-lip cyan accent bar
        cyan.append(build_chamfer_box((ca * 2.98, 0.36, sa * 2.98), n_d, (0, 1, 0), t_d,
                                      (0.015, 0.018, 0.92), 0.004, 1))

    # 2. Dark soil bed mound (y=0.38..0.84) + smooth river/basalt accent stones + low shrub tufts
    soil.append(build_chamfer_rect_prism(0, 0.38, 0.76, 0, 2.04, 2.04, 2.02, 2.02, 0.64, 0.64, bevel=0.02))
    soil.append(build_frustum(0, 0.72, 0.86, 0, 1.85, 0.78, sides=16, bevel=0.04))
    rng = random.Random(5109)
    for _ in range(14):
        ra = rng.uniform(0.0, 2.0 * math.pi)
        rr = rng.uniform(0.65, 1.75)
        sx = rng.uniform(0.12, 0.24)
        sy = rng.uniform(0.06, 0.12)
        sz = rng.uniform(0.10, 0.22)
        basalt.append(build_chamfer_box((math.cos(ra) * rr, 0.78, math.sin(ra) * rr),
                                        (math.cos(ra), 0, math.sin(ra)), (0, 1, 0), (-math.sin(ra), 0, math.cos(ra)),
                                        (sx, sy, sz), 0.04, 2))
    # Low ground-cover foliage tufts nestled around the tree base (Concept 1 lush planter bed!)
    for k in range(6):
        ga = k * (math.pi / 3.0) + 0.4
        build_leaf_cluster(foliage, (math.cos(ga) * 1.15, 0.96, math.sin(ga) * 1.15), 0.48, 22, rng)

    # 3. LUSH SCULPTED MULTI-BRANCH BONSAI / ORNAMENTAL TREE (y=0.72..5.45)
    # Organic curved gnarled trunk
    trunk_pts = [
        (0.00, 0.72, 0.00),
        (0.06, 1.18, -0.04),
        (0.14, 1.68, 0.05),
        (0.06, 2.22, 0.10),
        (-0.04, 2.75, 0.04),
    ]
    trunk_rads = [0.32, 0.24, 0.20, 0.17, 0.14]
    bark.append(build_tapered_tube(trunk_pts, trunk_rads, sides=12, cap_end=True))

    # 5 flared root buttresses gripping the soil bed
    for k in range(5):
        a = k * (2.0 * math.pi / 5.0) + 0.25
        ca, sa = math.cos(a), math.sin(a)
        r_pts = [
            (ca * 0.15, 1.10, sa * 0.15),
            (ca * 0.42, 0.86, sa * 0.42),
            (ca * 0.78, 0.72, sa * 0.78),
        ]
        bark.append(build_tapered_tube(r_pts, [0.11, 0.08, 0.036], sides=8))

    # Central sculpted crown leader
    leader_pts = [
        (-0.04, 2.68, 0.04),
        (-0.10, 3.40, -0.06),
        (0.04, 4.18, 0.06),
        (0.08, 4.82, 0.02),
    ]
    bark.append(build_tapered_tube(leader_pts, [0.13, 0.095, 0.062, 0.028], sides=10))
    build_leaf_cluster(foliage, (0.06, 4.98, 0.02), 1.05, 86, rng)
    build_leaf_cluster(foliage, (-0.30, 4.42, -0.22), 0.92, 68, rng)
    build_leaf_cluster(foliage, (0.34, 4.50, 0.24), 0.88, 64, rng)

    # 6 spreading primary bonsai limbs + 3 secondary sub-branches each + dense layered leaf pads
    limb_specs = [
        (0.10, 2.25, 0.42, 1.95),
        (1.15, 2.42, 0.50, 2.02),
        (2.20, 2.32, 0.46, 1.88),
        (3.25, 2.52, 0.55, 1.98),
        (4.30, 2.38, 0.48, 1.85),
        (5.32, 2.48, 0.52, 1.92),
    ]
    for az, y_start, elev, length_m in limb_specs:
        ca, sa = math.cos(az), math.sin(az)
        ce, se = math.cos(elev), math.sin(elev)
        p0 = Vector((0.0, y_start, 0.0))
        p1 = p0 + Vector((ca * ce, se, sa * ce)) * (length_m * 0.48) + Vector((0, 0.12, 0))
        p2 = p0 + Vector((ca * ce, se, sa * ce)) * length_m + Vector((rng.uniform(-0.10, 0.10), 0.04, rng.uniform(-0.10, 0.10)))
        bark.append(build_tapered_tube([p0, p1, p2], [0.115, 0.072, 0.034], sides=8))
        build_leaf_cluster(foliage, p2 + Vector((0, 0.16, 0)), 0.92, 68, rng)

        for sub_i, (s_frac, d_az, d_el, s_len) in enumerate((
            (0.45, 0.56, 0.34, 0.92),
            (0.68, -0.52, 0.40, 0.86),
            (0.84, 0.18, 0.64, 0.76),
        )):
            base = p0.lerp(p2, s_frac)
            saz = az + d_az
            sel = elev + d_el
            tip = base + Vector((math.cos(saz) * math.cos(sel), math.sin(sel), math.sin(saz) * math.cos(sel))) * s_len
            mid = base.lerp(tip, 0.52) + Vector((0, 0.08, 0))
            bark.append(build_tapered_tube([base, mid, tip], [0.052, 0.034, 0.016], sides=6))
            build_leaf_cluster(foliage, tip + Vector((0, 0.12, 0)), 0.76 + 0.05 * sub_i, 54, rng)

    emit_groups({
        "basalt": (basalt, 2.2, 0.44, 0.90, -0.5, 0.85, 34.0),
        "ceramic": (ceramic, 2.4, 0.56, 0.96, 0.06, 0.65, 34.0),
        "titanium": (titanium, 1.8, 0.48, 0.94, None, 1.05, 34.0),
        "trim": (trim, 1.6, 0.56, 0.95, None, 0.95, 32.0),
        "soil": (soil, 1.8, 0.46, 0.88, None, 0.4, 34.0),
        "bark": (bark, 1.2, 0.48, 0.90, 0.72, 0.6, 42.0),
        "foliage": (foliage, 0.55, 0.52, 0.95, None, 0.0, 0.0, {"canopy_ao_center": (0.0, 3.85, 0.0, 2.55)}),
        "cyan": (cyan, 1.0, 0.5, 1.0, None, 0.0, 0.0),
    }, mats, "orbital_planter")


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
        out_dir = "/home/kolymine/claude-projects/wormhole-xtrem/assets/models"

    os.makedirs(out_dir, exist_ok=True)
    print(f"Building all 12 Orbital Clean (Concept 1) AAA outpost prefabs -> {out_dir}")

    with tempfile.TemporaryDirectory(prefix="outpost_orbital_tex_") as tex_dir:
        generate_orbital_textures(tex_dir)

        targets = [
            ("outpost_orbital_foundation.glb", build_foundation_slab),
            ("outpost_orbital_wall.glb", build_wall_solid),
            ("outpost_orbital_wall_window.glb", build_wall_window),
            ("outpost_orbital_pillar.glb", build_pillar),
            ("outpost_orbital_roof.glb", build_roof_deck),
            ("outpost_orbital_ramp.glb", build_ramp),
            ("outpost_orbital_habitat.glb", build_habitat_pod),
            ("outpost_orbital_watchtower.glb", build_watchtower),
            ("outpost_orbital_landingpad.glb", build_landingpad),
            ("outpost_orbital_beacon.glb", build_beacon_pylon),
            ("outpost_orbital_signboard.glb", build_signboard),
            ("outpost_orbital_planter.glb", build_park_planter),
        ]

        total_tris = 0
        for fname, builder_fn in targets:
            reset_scene()
            mats = create_materials(tex_dir)
            builder_fn(mats)
            total_tris += export_glb(os.path.join(out_dir, fname))

    print(f"Done: exported 12 Orbital Clean AAA outpost GLB prefabs ({total_tris:,} total tris).")


if __name__ == "__main__":
    main()
