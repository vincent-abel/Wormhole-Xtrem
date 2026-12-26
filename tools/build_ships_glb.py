"""Build AAA Hard-Surface PBR GLB Models for all 3 Player Ship Designs.

Generates:
  - ship_modern.glb  : Orbital Clean white-pearl ceramic & brushed-gunmetal titanium interceptor/explorer
  - ship_classic.glb : Frontier Composite NASA-punk / Starfield heavy frontier explorer
  - ship_runic.glb   : Neo-Monolithic dark-basalt & brushed-bronze gravitic starcraft

Coordinate convention (matches src/render/ship_design.h):
  - Ship frame (glTF Y-up): X = right, Y = up, -Z = forward (bow), +Z = aft (stern)
  - Blender Z-up mapping: to_bl(x, y, z) = (x, -z, y) so export_yup=True emits exact (x, y, z)
  - Ground contact plane (landing gear soles at rest): Y = -1.75 m
  - Cockpit eye position: (0.0, 3.30, -15.2) m

Material naming convention (mapped to roles in src/render/ship_renderer.cpp):
  - ship_hull_*         : Role 0 (full PBR + normal map + COLOR_0 wear/AO/tone)
  - ship_canopy_glass   : Role 1 (reflective dark-tinted glass, hidden when cockpitOpen)
  - ship_canopy_interior: Role 2 (pilot seat & HUD console silhouette, hidden when cockpitOpen)
  - ship_seam_cyan      : Role 3 (crisp cyan emissive accent strips)
  - ship_seam_gold      : Role 4 (warm gold inlaid energy conduits)
  - ship_seam_amber     : Role 5 (burnt-orange / amber hazard glow)
  - ship_engine_core    : Role 6 (dynamic thrust-driven engine throat / gravitic core glow)
  - ship_gear           : Role 7 (articulated landing gear, retracts with uGear & adapts to uLegs)
  - ship_nav_red/green/white : Role 8 (nav light lenses)

Usage:
  blender --background --python tools/build_ships_glb.py -- [out_dir]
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
GROUND_Y = -1.75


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
            headers={"User-Agent": "wormhole-xtrem-ship-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-ship-builder"})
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


def make_panel_seam_map(n, grid_x=4, grid_y=4, seam_px=3, rivet=True):
    """Crisp aerospace hull panel seams + corner fasteners."""
    h = np.ones((n, n), dtype=np.float32)
    ao = np.ones((n, n), dtype=np.float32)
    step_x = n // grid_x
    step_y = n // grid_y
    for i in range(grid_x):
        x0 = i * step_x
        for dx in range(-seam_px, seam_px + 1):
            w = 1.0 - abs(dx) / (seam_px + 1.0)
            xx = (x0 + dx) % n
            h[:, xx] = np.minimum(h[:, xx], 1.0 - 0.55 * w)
            ao[:, xx] = np.minimum(ao[:, xx], 1.0 - 0.34 * w)
    for j in range(grid_y):
        y0 = j * step_y
        for dy in range(-seam_px, seam_px + 1):
            w = 1.0 - abs(dy) / (seam_px + 1.0)
            yy = (y0 + dy) % n
            h[yy, :] = np.minimum(h[yy, :], 1.0 - 0.55 * w)
            ao[yy, :] = np.minimum(ao[yy, :], 1.0 - 0.34 * w)
    if rivet:
        yy, xx = np.mgrid[0:n, 0:n]
        rx = np.minimum(xx % step_x, step_x - (xx % step_x))
        ry = np.minimum(yy % step_y, step_y - (yy % step_y))
        off = 14
        d = np.sqrt((rx - off) ** 2 + (ry - off) ** 2)
        riv = sstep(d, 4.5, 1.5)
        h -= 0.16 * riv
        ao *= 1.0 - 0.20 * riv
    return h, ao


def generate_ship_textures(tex_dir):
    """Generate 1K CC0 photographic PBR textures for all 3 ship styles."""
    n = 1024
    micro = fnoise(n, 0.55, 701, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 702)
    brush = fnoise(n, 0.65, 711, ax=0.18, ay=3.6)
    brush_n = height_to_normal_f32(brush * 0.08, 1.35)
    panel_h, panel_ao = make_panel_seam_map(n, grid_x=4, grid_y=4, seam_px=2, rivet=True)
    panel_n = height_to_normal_f32(panel_h, 2.2)

    # 1. White-pearl aerospace ceramic (Modern) + Off-white frontier armor (Classic)
    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao_m = np.clip(arm[..., 0], 0.65, 1.0)
        # Modern pearl ceramic
        cer_col = mix((0.80, 0.82, 0.85), (0.95, 0.96, 0.97), sstep(ln * 0.5 + 0.5 * (0.5 + 0.2 * subtle), 0.12, 0.88))
        cer_col *= (0.90 + 0.10 * ao_m)[..., None] * panel_ao[..., None]
        cer_rough = np.clip(0.22 + 0.16 * arm[..., 1] + 0.08 * (1.0 - panel_ao), 0.18, 0.44)
        cer_nrm = to8(blend_normals_rnm(nrm * np.array([0.25, 0.25, 1.0], np.float32), panel_n, 0.72) * 0.5 + 0.5)
        # Classic frontier composite (warmer off-white, slightly more weathered)
        fro_col = mix((0.68, 0.69, 0.67), (0.85, 0.84, 0.80), sstep(ln * 0.65 + 0.35 * (0.5 + 0.22 * subtle), 0.12, 0.88))
        fro_col *= (0.84 + 0.16 * ao_m)[..., None] * panel_ao[..., None]
        fro_rough = np.clip(0.32 + 0.22 * arm[..., 1] + 0.10 * (1.0 - panel_ao), 0.26, 0.58)
        fro_nrm = to8(blend_normals_rnm(nrm * np.array([0.45, 0.45, 1.0], np.float32), panel_n, 0.85) * 0.5 + 0.5)
    else:
        cer_col = mix((0.82, 0.84, 0.86), (0.95, 0.96, 0.97), sstep(subtle, -1.2, 1.2)) * panel_ao[..., None]
        cer_rough = np.clip(0.26 + 0.06 * np.tanh(-subtle), 0.18, 0.42)
        cer_nrm = to8(panel_n * 0.5 + 0.5)
        fro_col = mix((0.69, 0.70, 0.67), (0.84, 0.83, 0.79), sstep(subtle, -1.2, 1.2)) * panel_ao[..., None]
        fro_rough = np.clip(0.38 + 0.08 * np.tanh(-subtle), 0.28, 0.56)
        fro_nrm = cer_nrm

    for name, c, r, nm in (
        ("ceramic", cer_col, cer_rough, cer_nrm),
        ("frontier", fro_col, fro_rough, fro_nrm),
    ):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{name}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{name}_rough.png"))
        save_rgb(nm, os.path.join(tex_dir, f"{name}_normal.jpg"))

    # 2. Brushed Gunmetal Titanium, Slate Armor, Brushed Bronze, Burnt-Orange Accent, Chrome/Steel Gear
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        met_nrm = to8(blend_normals_rnm(nrm * np.array([0.55, 0.55, 1.0], np.float32), brush_n, 0.45) * 0.5 + 0.5)
        met_panel_nrm = to8(blend_normals_rnm(blend_normals_rnm(nrm * np.array([0.45, 0.45, 1.0], np.float32), brush_n, 0.35), panel_n, 0.65) * 0.5 + 0.5)
        r_base = arm[..., 1]
    else:
        ln = sstep(brush, -1.2, 1.2)
        met_nrm = to8(brush_n * 0.5 + 0.5)
        met_panel_nrm = to8(blend_normals_rnm(brush_n, panel_n, 0.65) * 0.5 + 0.5)
        r_base = np.full((n, n), 0.45, dtype=np.float32)

    metal_specs = {
        "titanium": (
            mix((0.14, 0.16, 0.19), (0.30, 0.33, 0.37), ln) * (0.88 + 0.12 * panel_ao)[..., None],
            np.clip(0.22 + 0.20 * r_base, 0.18, 0.46),
            met_panel_nrm,
        ),
        "slate": (
            mix((0.23, 0.25, 0.28), (0.38, 0.41, 0.44), ln) * panel_ao[..., None],
            np.clip(0.32 + 0.22 * r_base, 0.26, 0.56),
            met_panel_nrm,
        ),
        "orange": (
            mix((0.72, 0.26, 0.05), (0.90, 0.38, 0.08), ln) * panel_ao[..., None],
            np.clip(0.28 + 0.18 * r_base, 0.22, 0.48),
            met_panel_nrm,
        ),
        "bronze": (
            mix((0.46, 0.33, 0.16), (0.76, 0.58, 0.30), ln) * (0.90 + 0.10 * panel_ao)[..., None],
            np.clip(0.20 + 0.18 * r_base, 0.16, 0.40),
            met_nrm,
        ),
        "nozzle": (
            mix((0.18, 0.17, 0.20), (0.38, 0.31, 0.26), ln),
            np.clip(0.26 + 0.22 * r_base, 0.20, 0.50),
            met_nrm,
        ),
        "gear": (
            mix((0.36, 0.38, 0.41), (0.64, 0.67, 0.70), ln),
            np.clip(0.20 + 0.18 * r_base, 0.14, 0.42),
            met_nrm,
        ),
    }
    for name, (c, r, nm) in metal_specs.items():
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{name}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{name}_rough.png"))
        save_rgb(nm, os.path.join(tex_dir, f"{name}_normal.jpg"))

    # 3. Dark Sculpted Basalt (Runic) + Thermal Tiles (Underside)
    ph_bas = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is None:
        ph_bas = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_bas is not None:
        diff = load_img_f32(ph_bas["Diffuse"], n)
        arm = load_img_f32(ph_bas["arm"], n)
        nrm = load_img_f32(ph_bas["nor_gl"], n) * 2.0 - 1.0
        ln = luma_norm(diff)
        ao_b = np.clip(arm[..., 0], 0.55, 1.0)
        bas_col = mix((0.09, 0.10, 0.125), (0.22, 0.235, 0.27), sstep(ln, 0.08, 0.92)) * (0.86 + 0.14 * ao_b)[..., None] * (0.90 + 0.10 * panel_ao)[..., None]
        bas_rough = np.clip(0.32 + 0.24 * arm[..., 1] + 0.06 * (1.0 - ao_b), 0.26, 0.60)
        bas_nrm = to8(blend_normals_rnm(nrm * np.array([0.48, 0.48, 1.0], np.float32), panel_n, 0.55) * 0.5 + 0.5)
    else:
        bas_col = mix((0.09, 0.10, 0.125), (0.21, 0.22, 0.25), sstep(subtle, -1.2, 1.2))
        bas_rough = np.clip(0.42 + 0.10 * np.tanh(-subtle), 0.28, 0.58)
        bas_nrm = to8(panel_n * 0.5 + 0.5)
    save_rgb(to8(np.clip(bas_col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.jpg"))
    save_gray(bas_rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(bas_nrm, os.path.join(tex_dir, "basalt_normal.jpg"))

    # Thermal tiles (dark carbon-carbon hexagonal/grid belly armor)
    th_h, th_ao = make_panel_seam_map(n, grid_x=8, grid_y=8, seam_px=2, rivet=False)
    th_n = height_to_normal_f32(th_h + 0.08 * micro, 2.0)
    th_col = mix((0.065, 0.070, 0.078), (0.125, 0.130, 0.142), sstep(subtle, -1.0, 1.0)) * th_ao[..., None]
    th_rough = np.clip(0.48 + 0.12 * np.tanh(micro) + 0.10 * (1.0 - th_ao), 0.36, 0.72)
    save_rgb(to8(np.clip(th_col, 0.0, 1.0)), os.path.join(tex_dir, "thermal_albedo.jpg"))
    save_gray(th_rough, os.path.join(tex_dir, "thermal_rough.png"))
    save_rgb(to8(th_n * 0.5 + 0.5), os.path.join(tex_dir, "thermal_normal.jpg"))


# =============================================================================
# 2. BLENDER MATERIAL & GEOMETRY PRIMITIVES
# =============================================================================
def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_pbr_mat(name, tex_dir, prefix=None, base_color=(1, 1, 1, 1), metallic=0.0,
                 roughness=0.5, normal_strength=0.75, emissive=None, emissive_strength=1.0):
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


def make_all_materials(tex_dir):
    return {
        "ceramic": make_pbr_mat("ship_hull_ceramic", tex_dir, "ceramic", metallic=0.12, roughness=0.32, normal_strength=0.65),
        "frontier": make_pbr_mat("ship_hull_frontier", tex_dir, "frontier", metallic=0.16, roughness=0.44, normal_strength=0.80),
        "titanium": make_pbr_mat("ship_hull_titanium", tex_dir, "titanium", metallic=0.86, roughness=0.32, normal_strength=0.75),
        "slate": make_pbr_mat("ship_hull_slate", tex_dir, "slate", metallic=0.52, roughness=0.42, normal_strength=0.78),
        "orange": make_pbr_mat("ship_hull_accent", tex_dir, "orange", metallic=0.22, roughness=0.36, normal_strength=0.65),
        "basalt": make_pbr_mat("ship_hull_basalt", tex_dir, "basalt", metallic=0.22, roughness=0.44, normal_strength=0.85),
        "bronze": make_pbr_mat("ship_hull_bronze", tex_dir, "bronze", metallic=0.90, roughness=0.28, normal_strength=0.70),
        "thermal": make_pbr_mat("ship_hull_thermal", tex_dir, "thermal", metallic=0.18, roughness=0.62, normal_strength=0.85),
        "nozzle": make_pbr_mat("ship_hull_nozzle", tex_dir, "nozzle", metallic=0.94, roughness=0.34, normal_strength=0.75),
        "gear": make_pbr_mat("ship_gear", tex_dir, "gear", metallic=0.88, roughness=0.28, normal_strength=0.65),
        "glass": make_pbr_mat("ship_canopy_glass", tex_dir, None, base_color=(0.03, 0.06, 0.10, 1.0), metallic=0.05, roughness=0.04),
        "interior": make_pbr_mat("ship_canopy_interior", tex_dir, None, base_color=(0.07, 0.08, 0.10, 1.0), metallic=0.30, roughness=0.65),
        "cyan": make_pbr_mat("ship_seam_cyan", tex_dir, None, base_color=(0.18, 0.86, 1.0, 1.0), emissive=(0.18, 0.86, 1.0), emissive_strength=1.5),
        "gold": make_pbr_mat("ship_seam_gold", tex_dir, None, base_color=(1.0, 0.78, 0.28, 1.0), emissive=(1.0, 0.78, 0.28), emissive_strength=1.5),
        "amber": make_pbr_mat("ship_seam_amber", tex_dir, None, base_color=(1.0, 0.50, 0.12, 1.0), emissive=(1.0, 0.50, 0.12), emissive_strength=1.4),
        "engine_core": make_pbr_mat("ship_engine_core", tex_dir, None, base_color=(0.35, 0.75, 1.0, 1.0), emissive=(0.35, 0.75, 1.0), emissive_strength=2.2),
        "nav_red": make_pbr_mat("ship_nav_red", tex_dir, None, base_color=(1.0, 0.10, 0.06, 1.0), emissive=(1.0, 0.10, 0.06), emissive_strength=2.0),
        "nav_green": make_pbr_mat("ship_nav_green", tex_dir, None, base_color=(0.08, 1.0, 0.28, 1.0), emissive=(0.08, 1.0, 0.28), emissive_strength=2.0),
        "nav_white": make_pbr_mat("ship_nav_white", tex_dir, None, base_color=(0.95, 0.98, 1.0, 1.0), emissive=(0.95, 0.98, 1.0), emissive_strength=1.8),
    }


def to_bl(x, y, z):
    """Map ship frame (x right, y up, -z bow, +z stern) -> Blender Z-up (x, -z, y)."""
    return Vector((float(x), float(-z), float(y)))


def add_loft(bm, rings, cap_start=True, cap_end=True, bevel=0.0):
    """Loft a closed bmesh tube through a list of rings (each ring = list of ship-frame (x, y, z) tuples)."""
    b_rings = []
    for ring in rings:
        b_rings.append([bm.verts.new(to_bl(*pt)) for pt in ring])
    n_seg = len(b_rings[0])
    new_faces = []
    for r in range(len(b_rings) - 1):
        r0, r1 = b_rings[r], b_rings[r + 1]
        for i in range(n_seg):
            j = (i + 1) % n_seg
            try:
                f = bm.faces.new((r0[i], r0[j], r1[j], r1[i]))
                new_faces.append(f)
            except ValueError:
                pass
    if cap_start and len(b_rings[0]) >= 3:
        try:
            new_faces.append(bm.faces.new(list(reversed(b_rings[0]))))
        except ValueError:
            pass
    if cap_end and len(b_rings[-1]) >= 3:
        try:
            new_faces.append(bm.faces.new(b_rings[-1]))
        except ValueError:
            pass
    if bevel > 0.0 and new_faces:
        edges = list({e for f in new_faces for e in f.edges})
        bmesh.ops.bevel(bm, geom=edges, offset=bevel, segments=2, affect="EDGES", clamp_overlap=True)


def add_box(bm, cx, cy, cz, hx, hy, hz, bevel=0.0, rot_euler=(0.0, 0.0, 0.0)):
    """Add a chamfered box in ship coordinates (rot_euler = (rx, ry, rz) in ship frame)."""
    sub = bmesh.new()
    bmesh.ops.create_cube(sub, size=1.0)
    bmesh.ops.scale(sub, vec=(hx * 2.0, hz * 2.0, hy * 2.0), verts=sub.verts)
    if bevel > 0.0:
        b = min(bevel, min(hx, hy, hz) * 0.42)
        bmesh.ops.bevel(sub, geom=list(sub.edges), offset=b, segments=2, affect="EDGES", clamp_overlap=True)
    rx, ry, rz = rot_euler
    # Ship (x, y, z) -> Blender (x, -z, y): pitch around X, yaw around Z(ship Y), roll around -Y(ship Z)
    mat = Euler((rx, -rz, ry), "XYZ").to_matrix().to_4x4()
    bmesh.ops.transform(sub, matrix=mat, verts=sub.verts)
    bmesh.ops.translate(sub, vec=to_bl(cx, cy, cz), verts=sub.verts)
    merge_into(bm, sub)


def add_cyl(bm, p0, p1, r0, r1=None, segs=24, cap0=True, cap1=True, bevel=0.0):
    """Add a cylinder/frustum between two ship-frame points p0 and p1."""
    if r1 is None:
        r1 = r0
    v0 = to_bl(*p0)
    v1 = to_bl(*p1)
    d = v1 - v0
    length = d.length
    if length < 1e-6:
        return
    az = d.normalized()
    ref = Vector((0, 0, 1)) if abs(az.z) < 0.92 else Vector((1, 0, 0))
    ax = ref.cross(az).normalized()
    ay = az.cross(ax).normalized()
    rings = []
    for t, r in ((0.0, r0), (1.0, r1)):
        c = v0.lerp(v1, t)
        ring = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            p = c + (ax * math.cos(a) + ay * math.sin(a)) * r
            ring.append(bm.verts.new(p))
        rings.append(ring)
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


def add_revolve_z(bm, cx, cy, profile_zr, segs=32, cap_start=False, cap_end=False):
    """Revolve a [(z, r), ...] profile around the ship Z axis centered at (cx, cy)."""
    rings = []
    for z, r in profile_zr:
        ring = []
        for i in range(segs):
            a = 2.0 * math.pi * i / segs
            ring.append((cx + r * math.cos(a), cy + r * math.sin(a), z))
        rings.append(ring)
    add_loft(bm, rings, cap_start=cap_start, cap_end=cap_end)


def add_torus_z(bm, cx, cy, cz, major_r, minor_r, major_segs=48, minor_segs=16, scale_xy=(1.0, 1.0)):
    """Add a torus lying in the ship X-Y plane (axis along Z)."""
    rings = []
    for i in range(major_segs):
        a = 2.0 * math.pi * i / major_segs
        ca, sa = math.cos(a), math.sin(a)
        ring = []
        for j in range(minor_segs):
            b = 2.0 * math.pi * j / minor_segs
            r = major_r + minor_r * math.cos(b)
            z = cz + minor_r * math.sin(b)
            ring.append(bm.verts.new(to_bl(cx + r * ca * scale_xy[0], cy + r * sa * scale_xy[1], z)))
        rings.append(ring)
    for i in range(major_segs):
        i2 = (i + 1) % major_segs
        for j in range(minor_segs):
            j2 = (j + 1) % minor_segs
            bm.faces.new((rings[i][j], rings[i2][j], rings[i2][j2], rings[i][j2]))


def merge_into(dst, src):
    """Merge src bmesh into dst and free src."""
    vmap = {}
    for v in src.verts:
        vmap[v.index] = dst.verts.new(v.co)
    for f in src.faces:
        try:
            dst.faces.new([vmap[v.index] for v in f.verts])
        except ValueError:
            pass
    src.free()


def make_superellipse_ring(z, cy, half_w, top_h, bot_h, exp_top=2.4, exp_bot=3.0, segs=36, chine_bias=0.0):
    """Generate a smooth aerodynamic fuselage cross-section ring at station z."""
    ring = []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        ca, sa = math.cos(a), math.sin(a)
        if sa >= 0:
            p = 2.0 / exp_top
            x = math.copysign(abs(ca) ** p, ca) * half_w
            y = cy + (abs(sa) ** p) * top_h + chine_bias * (1.0 - abs(sa)) * abs(ca)
        else:
            p = 2.0 / exp_bot
            x = math.copysign(abs(ca) ** p, ca) * half_w
            y = cy - (abs(sa) ** p) * bot_h + chine_bias * (1.0 - abs(sa)) * abs(ca)
        ring.append((x, y, z))
    return ring


def add_wing_panel(bm, root_x, tip_x, root_le, root_te, tip_le, tip_te,
                   root_y, tip_y, root_thick, tip_thick, span_segs=8, chord_segs=12, side=1):
    """Build a crisp faceted/aerofoil wing loft on one side (side = +1 right, -1 left)."""
    rings = []
    for s in range(span_segs + 1):
        u = s / span_segs
        x = (root_x + (tip_x - root_x) * u) * side
        le = root_le + (tip_le - root_le) * u
        te = root_te + (tip_te - root_te) * u
        cy = root_y + (tip_y - root_y) * u
        th = (root_thick + (tip_thick - root_thick) * u) * (1.0 - 0.15 * u * u)
        ring = []
        # Airfoil loop: LE -> upper surface -> TE -> lower surface
        for i in range(chord_segs):
            c = i / chord_segs
            z = le + (te - le) * c
            # NACA-like thickness envelope
            prof = math.sin(math.pi * (c ** 0.72)) * (1.0 - 0.25 * c)
            ring.append((x, cy + th * 0.62 * prof, z))
        for i in range(chord_segs, 0, -1):
            c = i / chord_segs
            z = le + (te - le) * c
            prof = math.sin(math.pi * (c ** 0.72)) * (1.0 - 0.25 * c)
            ring.append((x, cy - th * 0.38 * prof, z))
        if side < 0:
            ring.reverse()
        rings.append(ring)
    add_loft(bm, rings, cap_start=True, cap_end=True)


def add_canopy_interior(bm_int, bm_glow, eye_y=3.30, eye_z=-15.2, accent_style="cyan"):
    """Build a detailed pilot seat, headrest, side consoles & glowing HUD dash visible through canopy glass."""
    # Cockpit tub floor & bulkhead
    add_box(bm_int, 0.0, eye_y - 0.78, eye_z - 0.45, 0.96, 0.08, 1.55, bevel=0.03)
    add_box(bm_int, 0.0, eye_y - 0.12, eye_z + 0.68, 0.98, 0.68, 0.10, bevel=0.03)
    # Pilot seat base, backrest, winged headrest, side bolsters
    add_box(bm_int, 0.0, eye_y - 0.56, eye_z + 0.06, 0.34, 0.10, 0.34, bevel=0.03)
    add_box(bm_int, 0.0, eye_y - 0.16, eye_z + 0.36, 0.32, 0.42, 0.09, bevel=0.03, rot_euler=(0.24, 0.0, 0.0))
    add_box(bm_int, 0.0, eye_y + 0.26, eye_z + 0.44, 0.22, 0.15, 0.08, bevel=0.03, rot_euler=(0.15, 0.0, 0.0))
    for s in (-1, 1):
        add_box(bm_int, s * 0.36, eye_y - 0.36, eye_z + 0.08, 0.07, 0.18, 0.38, bevel=0.02)
        add_box(bm_int, s * 0.72, eye_y - 0.46, eye_z - 0.55, 0.20, 0.16, 0.95, bevel=0.03, rot_euler=(0.0, 0.0, -s * 0.18))
    # Forward glare-shield & multi-panel console
    add_box(bm_int, 0.0, eye_y - 0.42, eye_z - 1.55, 0.88, 0.22, 0.48, bevel=0.04, rot_euler=(-0.22, 0.0, 0.0))
    add_box(bm_int, 0.0, eye_y - 0.26, eye_z - 1.38, 0.72, 0.06, 0.26, bevel=0.02, rot_euler=(-0.38, 0.0, 0.0))
    # Subtle glowing cockpit displays (visible from outside through dark glass)
    for sx in (-0.36, 0.0, 0.36):
        add_box(bm_glow, sx, eye_y - 0.30, eye_z - 1.24, 0.14, 0.08, 0.02, bevel=0.005, rot_euler=(-0.45, 0.0, 0.0))


def add_landing_leg(bm_gear, x, z, top_y=0.55, pad_w=0.68, pad_l=0.92, style="modern"):
    """Build a detailed articulated landing gear leg resting squarely at GROUND_Y (-1.75)."""
    sole_y = GROUND_Y
    pad_h = 0.14
    ankle_y = sole_y + pad_h + 0.08
    mid_y = sole_y + (top_y - sole_y) * 0.52

    # Wide chamfered armored footpad (bottom exactly at GROUND_Y)
    add_box(bm_gear, x, sole_y + pad_h * 0.5, z, pad_w * 0.5, pad_h * 0.5, pad_l * 0.5, bevel=0.035)
    # Toe & heel traction cleats
    for dz in (-pad_l * 0.32, pad_l * 0.32):
        add_box(bm_gear, x, sole_y + pad_h * 0.35, z + dz, pad_w * 0.46, pad_h * 0.35, 0.10, bevel=0.02)
    # Ankle gimbal yoke
    add_box(bm_gear, x, ankle_y + 0.06, z, 0.22, 0.12, 0.24, bevel=0.025)
    add_cyl(bm_gear, (x - 0.24, ankle_y + 0.04, z), (x + 0.24, ankle_y + 0.04, z), 0.075, 0.075, segs=14)
    # Lower chrome-steel hydraulic piston
    add_cyl(bm_gear, (x, ankle_y + 0.08, z), (x, mid_y + 0.18, z), 0.11, 0.11, segs=18)
    # Upper oleo shock sleeve & collar
    add_cyl(bm_gear, (x, mid_y - 0.06, z), (x, top_y + 0.18, z), 0.18, 0.20, segs=20)
    add_cyl(bm_gear, (x, mid_y - 0.08, z), (x, mid_y + 0.06, z), 0.22, 0.22, segs=20)
    # Scissor torque links (aft side)
    knee_z = z + 0.34
    add_cyl(bm_gear, (x, ankle_y + 0.18, z + 0.10), (x, mid_y - 0.10, knee_z), 0.045, 0.045, segs=10)
    add_cyl(bm_gear, (x, mid_y - 0.10, knee_z), (x, mid_y + 0.28, z + 0.14), 0.045, 0.045, segs=10)
    # Diagonal drag brace struts
    brace_z = z - 0.72 if z < 0 else z + 0.72
    add_cyl(bm_gear, (x, mid_y + 0.05, z), (x, top_y + 0.10, brace_z), 0.07, 0.07, segs=12)
    for sx in (-1, 1):
        add_cyl(bm_gear, (x + sx * 0.14, mid_y + 0.12, z), (x + sx * 0.42, top_y + 0.12, z), 0.055, 0.055, segs=10)
    if style == "runic":
        # Sculpted angular fairing shroud around upper pylon
        add_box(bm_gear, x, (mid_y + top_y) * 0.5 + 0.05, z, 0.28, (top_y - mid_y) * 0.48, 0.42, bevel=0.05)
    # Open chamfered landing-gear bay doors flanking the gear well
    for sx in (-1, 1):
        add_box(bm_gear, x + sx * (pad_w * 0.62), top_y - 0.24, z, 0.045, 0.34, pad_l * 0.56,
                bevel=0.015, rot_euler=(0.0, 0.0, sx * 0.16))
        add_cyl(bm_gear, (x + sx * 0.22, top_y - 0.06, z), (x + sx * (pad_w * 0.58), top_y - 0.26, z), 0.028, 0.028, segs=8)


def add_petaled_nozzle(bm_noz, bm_core, cx, cy, z_mouth, r_mouth, length=2.4, petals=16):
    """Build an articulated vectoring petaled thruster nozzle (Modern) ending at z_mouth."""
    z0 = z_mouth - length
    # Outer shroud collar
    add_revolve_z(bm_noz, cx, cy, [
        (z0 - 0.2, r_mouth * 1.24),
        (z0 + 0.3, r_mouth * 1.22),
        (z0 + 0.85, r_mouth * 1.15),
        (z_mouth - 0.65, r_mouth * 1.07),
        (z_mouth, r_mouth * 1.01),
        (z_mouth, r_mouth * 0.88),
        (z0 + 0.55, r_mouth * 0.78),
    ], segs=36)
    # Individual overlapping actuator petals around the circumference
    for i in range(petals):
        a = 2.0 * math.pi * i / petals
        ca, sa = math.cos(a), math.sin(a)
        r_mid = r_mouth * 1.10
        px = cx + r_mid * ca
        py = cy + r_mid * sa
        sub = bmesh.new()
        bmesh.ops.create_cube(sub, size=1.0)
        petal_w = (2.0 * math.pi * r_mouth / petals) * 0.84
        bmesh.ops.scale(sub, vec=(petal_w, length * 0.68, 0.09), verts=sub.verts)
        bmesh.ops.bevel(sub, geom=list(sub.edges), offset=0.018, segments=2, affect="EDGES", clamp_overlap=True)
        # Rotate petal radially around Blender Y axis (ship Z)
        rot = Matrix.Rotation(a - math.pi * 0.5, 4, "Y")
        tilt = Matrix.Rotation(-0.08, 4, "X")
        bmesh.ops.transform(sub, matrix=rot @ tilt, verts=sub.verts)
        bmesh.ops.translate(sub, vec=to_bl(px, py, z_mouth - length * 0.36), verts=sub.verts)
        merge_into(bm_noz, sub)
    # Inner glowing engine core disc & central injector cone
    add_revolve_z(bm_core, cx, cy, [
        (z0 + 0.50, 0.02),
        (z0 + 0.55, r_mouth * 0.76),
        (z0 + 0.85, r_mouth * 0.74),
        (z0 + 1.15, r_mouth * 0.32),
        (z0 + 1.55, 0.04),
    ], segs=28)


def add_bell_nozzle(bm_noz, bm_core, cx, cy, z_mouth, r_mouth, length=2.6, ribs=24):
    """Build a heavy corrugated NASA-punk regenerative-cooled rocket bell ending at z_mouth."""
    z0 = z_mouth - length
    # Parabolic bell profile (outer + inner wall)
    prof = []
    steps = 10
    for s in range(steps + 1):
        t = s / steps
        z = z0 + length * t
        r = r_mouth * (0.48 + 0.52 * (t ** 0.58))
        prof.append((z, r))
    for s in range(steps, -1, -1):
        t = s / steps
        z = z0 + length * t
        r = r_mouth * (0.42 + 0.52 * (t ** 0.58))
        prof.append((z, r))
    add_revolve_z(bm_noz, cx, cy, prof, segs=36)
    # External regenerative cooling manifold rings
    for t_ring in (0.22, 0.54, 0.84):
        z_r = z0 + length * t_ring
        r_r = r_mouth * (0.50 + 0.52 * (t_ring ** 0.58))
        add_torus_z(bm_noz, cx, cy, z_r, r_r + 0.05, 0.055, major_segs=32, minor_segs=10)
    # Gimbal actuator struts around throat
    for i in range(4):
        a = math.pi * 0.25 + i * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        add_cyl(bm_noz,
                (cx + r_mouth * 0.75 * ca, cy + r_mouth * 0.75 * sa, z0 - 0.35),
                (cx + r_mouth * 0.86 * ca, cy + r_mouth * 0.86 * sa, z0 + length * 0.52),
                0.065, 0.055, segs=10)
    # Glowing injector plate & throat core
    add_revolve_z(bm_core, cx, cy, [
        (z0 + 0.25, 0.02),
        (z0 + 0.30, r_mouth * 0.44),
        (z0 + 0.85, r_mouth * 0.52),
        (z0 + 1.15, 0.04),
    ], segs=24)


# =============================================================================
# 3. VERTEX COLOR CURVATURE / CAVITY AO BAKING & EXPORT
# =============================================================================
def finalize_mesh_obj(name, bm, mat, tile_m=3.2, block_tone=0.5, base_ao=1.0,
                      edge_wear_boost=1.0, smooth_angle_deg=34.0):
    if len(bm.verts) == 0 or len(bm.faces) == 0:
        bm.free()
        return None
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
        ridge_wear = max(0.0, min(1.0, curv * 18.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.65) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.45, -curv * 16.0))

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        # Subtle deterministic panel-tone variation per face cluster
        fc = f.calc_center_median()
        panel_hash = math.sin(math.floor(fc.x * 0.55) * 12.9898 + math.floor(fc.y * 0.45) * 78.233 + math.floor(fc.z * 0.65) * 37.719) * 43758.5453
        panel_var = (panel_hash - math.floor(panel_hash)) - 0.5
        for loop in f.loops:
            p = loop.vert.co  # Blender coords: x=ship.x, y=-ship.z, z=ship.y
            if ax >= ay and ax >= az:
                u, v_coord = p.y / tile_m, p.z / tile_m
            elif ay >= ax and ay >= az:
                u, v_coord = p.x / tile_m, p.z / tile_m
            else:
                u, v_coord = p.x / tile_m, p.y / tile_m
            loop[uv_layer].uv = (u, v_coord)
            wear = vert_wear.get(loop.vert.index, 0.0)
            ao = base_ao * vert_cav.get(loop.vert.index, 1.0)
            # Subtle underside darkening for realistic aerospace shading
            if n.z < -0.35:
                ao *= 0.78
            tone = block_tone + 0.16 * panel_var
            loop[col_layer] = (wear, max(0.28, min(1.0, ao)), max(0.08, min(0.92, tone)), 1.0)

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


# =============================================================================
# 4. SHIP 1: MODERN — "ORBITAL CLEAN" CERAMIC & TITANIUM INTERCEPTOR/EXPLORER
# =============================================================================
def build_modern_ship(tex_dir, out_path):
    reset_scene()
    mats = make_all_materials(tex_dir)
    g = {k: bmesh.new() for k in (
        "ceramic", "titanium", "thermal", "nozzle", "glass", "interior",
        "cyan", "engine_core", "gear", "nav_red", "nav_green", "nav_white"
    )}

    # 1. Sculpted faceted aerodynamic fuselage (z = -23.4 .. +17.5)
    stations = [
        (-23.40, 0.96, 0.14, 0.09, 0.07),
        (-23.00, 0.98, 0.56, 0.28, 0.20),
        (-22.10, 1.00, 1.05, 0.50, 0.34),
        (-20.40, 1.04, 1.58, 0.78, 0.48),
        (-18.20, 1.08, 2.08, 1.12, 0.60),
        (-15.20, 1.14, 2.48, 1.48, 0.68),
        (-11.20, 1.22, 2.78, 1.82, 0.76),
        (-6.00,  1.30, 2.98, 2.04, 0.80),
        (0.00,   1.34, 3.04, 2.14, 0.82),
        (6.00,   1.36, 2.88, 2.12, 0.84),
        (11.00,  1.38, 2.48, 1.98, 0.82),
        (14.80,  1.40, 1.98, 1.76, 0.76),
        (17.50,  1.40, 1.56, 1.46, 0.68),
    ]
    rings = [make_superellipse_ring(z, cy, hw, th, bh, exp_top=2.4, exp_bot=3.2, segs=40, chine_bias=0.06)
             for (z, cy, hw, th, bh) in stations]
    add_loft(g["ceramic"], rings, cap_start=True, cap_end=True)

    # Dark thermal belly keel armor strip
    belly_rings = [make_superellipse_ring(z, cy - bh * 0.55, hw * 0.74, 0.14, bh * 0.52, exp_top=2.0, exp_bot=3.4, segs=24)
                   for (z, cy, hw, th, bh) in stations[1:-1]]
    add_loft(g["thermal"], belly_rings, cap_start=True, cap_end=True)

    # Nose sensor radome tip & recessed LIDAR aperture
    add_revolve_z(g["titanium"], 0.0, 0.96, [
        (-23.58, 0.03), (-23.42, 0.15), (-22.95, 0.46), (-22.60, 0.54)
    ], segs=24, cap_start=True, cap_end=True)
    for s in (-1, 1):
        add_box(g["titanium"], s * 0.75, 1.05, -21.2, 0.24, 0.12, 1.15, bevel=0.03, rot_euler=(0.0, s * 0.24, 0.0))
        # Lateral chine armor strakes & recessed cyan accent strip
        for z_seg in (-15.5, -10.0, -4.5, 1.5, 7.5):
            hw_s = 2.45 if z_seg < -12 else (2.92 if z_seg < 4 else 2.60)
            add_box(g["titanium"], s * (hw_s + 0.04), 1.24, z_seg, 0.16, 0.16, 2.35, bevel=0.03)
            add_box(g["cyan"], s * (hw_s + 0.18), 1.24, z_seg, 0.035, 0.045, 2.15, bevel=0.008)

    # 2. Sleek Dorsal Sensor Spine (aft of canopy z = -14.2 .. +14.8)
    spine_stations = [
        (-14.2, 3.20, 1.10, 0.84, 0.18),
        (-11.0, 3.22, 1.02, 0.80, 0.18),
        (-6.0,  3.28, 0.92, 0.72, 0.16),
        (0.0,   3.32, 0.84, 0.64, 0.16),
        (6.0,   3.30, 0.76, 0.56, 0.16),
        (11.5,  3.18, 0.64, 0.46, 0.15),
        (15.2,  2.90, 0.44, 0.28, 0.12),
    ]
    spine_rings = [make_superellipse_ring(z, cy, hw, th, bh, exp_top=3.2, exp_bot=2.2, segs=24)
                   for (z, cy, hw, th, bh) in spine_stations]
    add_loft(g["ceramic"], spine_rings, cap_start=True, cap_end=True)
    # Recessed titanium dorsal cooling louvers & sensor spine rail
    for z_vent in (-9.5, -6.5, -3.5, -0.5, 2.5, 5.5, 8.5):
        add_box(g["titanium"], 0.0, 3.92 if z_vent < 4 else 3.74, z_vent, 0.42, 0.10, 1.05, bevel=0.025)
        for s in (-1, 1):
            add_box(g["cyan"], s * 0.46, 3.88 if z_vent < 4 else 3.70, z_vent, 0.025, 0.03, 0.92, bevel=0.005)
    # Flush dorsal comms blade & sensor dome
    add_box(g["titanium"], 0.0, 4.18, -3.2, 0.06, 0.34, 1.35, bevel=0.02, rot_euler=(-0.18, 0.0, 0.0))
    add_cyl(g["titanium"], (0.0, 3.86, 4.2), (0.0, 4.14, 4.2), 0.52, 0.40, segs=24)
    add_torus_z(g["cyan"], 0.0, 4.04, 4.2, 0.46, 0.025, major_segs=24, minor_segs=8)

    # Raised chamfered ceramic armor plates (flush with mid/aft hull contour), recessed louver vents & RCS vernier blocks
    for z_p, hw_p, y_p in ((-11.2, 2.30, 2.62), (-6.2, 2.55, 2.92), (-0.8, 2.65, 3.04), (4.6, 2.50, 3.00), (9.8, 2.15, 2.86)):
        for s in (-1, 1):
            add_box(g["ceramic"], s * (hw_p * 0.48), y_p, z_p, hw_p * 0.24, 0.09, 2.10,
                    bevel=0.035, rot_euler=(0.0, 0.0, -s * 0.36))
            # Recessed titanium intake louver vanes tucked along upper flank
            for lv in range(4):
                add_box(g["titanium"], s * (hw_p * 0.88), 1.92, z_p - 0.65 + lv * 0.44,
                        0.10, 0.14, 0.10, bevel=0.015, rot_euler=(0.0, 0.0, -s * 0.22))
    # Forward & aft precision RCS attitude vernier blocks (tucked flush into hull chine)
    for s in (-1, 1):
        for rcs_z, rcs_x in ((-19.6, 1.48), (14.4, 3.65)):
            add_box(g["titanium"], s * rcs_x, 1.18, rcs_z, 0.18, 0.14, 0.44, bevel=0.03)
            for dz in (-0.15, 0.15):
                add_cyl(g["nozzle"], (s * (rcs_x + 0.12), 1.18, rcs_z + dz),
                        (s * (rcs_x + 0.24), 1.18, rcs_z + dz), 0.04, 0.068, segs=12)
    # Recessed nacelle radiator intake louvers
    for s in (-1, 1):
        for lv in range(7):
            add_box(g["titanium"], s * 2.55, 2.74, -1.5 + lv * 0.55, 0.52, 0.08, 0.14, bevel=0.018)
            add_box(g["titanium"], s * 3.96, 1.35, 1.0 + lv * 1.45, 0.08, 0.38, 0.42, bevel=0.018)

    # 3. Panoramic Teardrop Bubble Canopy (aligned to kModernCanopy, eye at 0, 3.30, -15.2)
    eye_y, eye_z = 3.30, -15.2
    canopy_sec = [
        (-2.85, 1.00, -0.86, 0.94),
        (-2.55, 1.07, -0.58, 0.84),
        (-2.10, 1.17, -0.12, 0.74),
        (-1.60, 1.26,  0.40, 0.68),
        (-1.10, 1.33,  0.74, 0.68),
        (-0.40, 1.36,  0.80, 0.72),
        ( 0.62, 1.36,  0.78, 0.72),
    ]
    c_rings = []
    for dz, hw, top, ht in canopy_sec:
        z = eye_z + dz
        sill_y = eye_y + (-0.89 if dz < -2.75 else (-0.42 if dz > -0.55 else -0.89 + 0.47 * (dz + 2.75) / 2.20))
        top_y = eye_y + top
        ring = []
        n_arc = 18
        for i in range(n_arc + 1):
            a = math.pi * i / n_arc  # 0 (right sill) -> pi/2 (top) -> pi (left sill)
            ca, sa = math.cos(a), math.sin(a)
            x = ca * (hw * (1.0 - 0.35 * sa) + ht * 0.35 * sa)
            y = sill_y + (top_y - sill_y) * (sa ** 0.85)
            ring.append((x, y, z))
        # Close bottom under sill
        ring.append((-hw * 0.85, sill_y - 0.14, z))
        ring.append((hw * 0.85, sill_y - 0.14, z))
        c_rings.append(ring)
    add_loft(g["glass"], c_rings, cap_start=True, cap_end=True)

    # Slim titanium canopy frame arches (bow windscreen frame, shoulder hoop, rear hoop)
    for idx in (1, 4, 6):
        dz, hw, top, ht = canopy_sec[idx]
        z = eye_z + dz
        sill_y = eye_y + (-0.89 if dz < -2.75 else (-0.42 if dz > -0.55 else -0.89 + 0.47 * (dz + 2.75) / 2.20))
        top_y = eye_y + top + 0.03
        pts = []
        for i in range(15):
            a = math.pi * i / 14
            ca, sa = math.cos(a), math.sin(a)
            x = ca * (hw * (1.0 - 0.35 * sa) + ht * 0.35 * sa) * 1.02
            y = sill_y + (top_y - sill_y) * (sa ** 0.85)
            pts.append((x, y, z))
        for i in range(len(pts) - 1):
            add_cyl(g["titanium"], pts[i], pts[i + 1], 0.048, 0.048, segs=10)
    # Sleek cockpit sill rail hugging the exact canopy sill curve (no protruding horns!)
    for s in (-1, 1):
        sill_pts = []
        for dz, hw, _, _ in canopy_sec:
            z = eye_z + dz
            sy = eye_y + (-0.89 if dz < -2.75 else (-0.42 if dz > -0.55 else -0.89 + 0.47 * (dz + 2.75) / 2.20))
            sill_pts.append((s * hw * 1.01, sy - 0.02, z))
        for i in range(len(sill_pts) - 1):
            add_cyl(g["titanium"], sill_pts[i], sill_pts[i + 1], 0.075, 0.075, segs=12)
    # Sculpted ceramic canopy base fairing blending smoothly into nose & dorsal spine
    add_loft(g["ceramic"], [
        make_superellipse_ring(eye_z - 3.35, eye_y - 1.15, 1.05, 0.25, 0.25, 2.4, 2.4, 20),
        make_superellipse_ring(eye_z - 2.65, eye_y - 0.96, 1.24, 0.30, 0.35, 2.6, 2.4, 20),
        make_superellipse_ring(eye_z - 1.20, eye_y - 0.68, 1.48, 0.34, 0.42, 2.8, 2.4, 20),
        make_superellipse_ring(eye_z + 0.72, eye_y - 0.62, 1.46, 0.38, 0.45, 2.8, 2.4, 20),
        make_superellipse_ring(eye_z + 2.20, eye_y - 0.40, 1.24, 0.95, 0.45, 2.8, 2.4, 20),
    ], cap_start=True, cap_end=True)
    add_canopy_interior(g["interior"], g["cyan"], eye_y=eye_y, eye_z=eye_z)

    # 4. Swept Delta Wings, Winglets, Flap Tracks & Nav Lights (x = ±2.8 .. ±9.7)
    for s in (-1, 1):
        add_wing_panel(g["ceramic"], 2.7, 9.55, -2.5, 14.8, 10.6, 15.8, 1.18, 1.02, 0.92, 0.24,
                       span_segs=10, chord_segs=14, side=s)
        # Titanium leading-edge thermal cuff
        add_wing_panel(g["titanium"], 2.8, 9.58, -2.85, -1.6, 10.25, 11.15, 1.18, 1.02, 0.96, 0.26,
                       span_segs=8, chord_segs=8, side=s)
        # Wing surface armor ribs & flap track fairings
        for x_rib in (4.6, 6.4, 8.1):
            u = (x_rib - 2.7) / (9.55 - 2.7)
            le_z = -2.5 + 13.1 * u
            te_z = 14.8 + 1.0 * u
            mid_z = 0.5 * (le_z + te_z)
            add_box(g["titanium"], s * x_rib, 1.15 - 0.16 * u, te_z - 0.65, 0.14, 0.18, 1.35, bevel=0.03)
            add_box(g["cyan"], s * x_rib, 1.48 - 0.28 * u, mid_z + 0.4, 0.035, 0.025, (te_z - le_z) * 0.42, bevel=0.005)
        # Sculpted swept-down / canted wingtip winglets
        wl_rings = []
        for t in (0.0, 0.35, 0.72, 1.0):
            wx = s * (9.52 + 0.18 * t)
            wy = 1.02 - 0.82 * t
            le = 10.6 + 2.4 * t
            te = 15.8 + 0.9 * t
            th = 0.14 * (1.0 - 0.45 * t)
            ring = [(wx - s * th, wy, le), (wx + s * th, wy, le + 0.8),
                    (wx + s * th * 0.7, wy, te), (wx - s * th * 0.7, wy, te)]
            if s < 0:
                ring.reverse()
            wl_rings.append(ring)
        add_loft(g["titanium"], wl_rings, cap_start=True, cap_end=True)
        # Wingtip nav light lens
        nav_key = "nav_red" if s < 0 else "nav_green"
        add_box(g[nav_key], s * 9.66, 0.98, 11.4, 0.08, 0.09, 0.32, bevel=0.02)

    # 5. Twin Blended Engine Nacelles + Canted V-Tail Stabilizers + 3 Articulated Nozzles
    for s in (-1, 1):
        nx = s * 2.60
        ny = 1.35
        nac_stations = [
            (-7.5, 0.55, 2.05),
            (-4.0, 1.05, 2.38),
            (0.0,  1.42, 2.58),
            (5.0,  1.48, 2.60),
            (11.0, 1.48, 2.60),
            (15.5, 1.44, 2.60),
            (17.2, 1.32, 2.60),
        ]
        n_rings = []
        for z, r, x_abs in nac_stations:
            ring = []
            for i in range(32):
                a = 2.0 * math.pi * i / 32
                ring.append((s * x_abs + r * math.cos(a), ny + r * math.sin(a), z))
            n_rings.append(ring)
        add_loft(g["ceramic"], n_rings, cap_start=True, cap_end=True)
        # Nacelle intake scoop & titanium rib rings
        add_box(g["titanium"], s * 2.45, ny + 0.55, -2.2, 0.55, 0.42, 1.45, bevel=0.05)
        for z_ring in (2.0, 8.0, 13.8):
            add_torus_z(g["titanium"], nx, ny, z_ring, 1.49, 0.065, major_segs=32, minor_segs=10)
        # Canted twin tail stabilizers on nacelles
        fin_rings = []
        for t in (0.0, 0.45, 1.0):
            fx = s * (2.85 + 2.15 * t)
            fy = 2.45 + 2.75 * t
            le = 10.2 + 4.4 * t
            te = 16.4 + 1.8 * t
            th = 0.22 * (1.0 - 0.55 * t)
            ring = [(fx - th, fy, le), (fx + th, fy, le + 0.9),
                    (fx + th * 0.7, fy, te), (fx - th * 0.7, fy, te)]
            fin_rings.append(ring)
        add_loft(g["ceramic"], fin_rings, cap_start=True, cap_end=True)
        add_box(g["titanium"], s * 4.88, 5.12, 16.4, 0.10, 0.14, 1.85, bevel=0.025)
        add_box(g["nav_white"], s * 4.92, 5.22, 17.8, 0.06, 0.08, 0.18, bevel=0.015)

        # Articulated petaled main nozzle (exact engine mouth at x=±2.60, y=1.35, z=19.0, r=1.02)
        add_petaled_nozzle(g["nozzle"], g["engine_core"], nx, ny, 19.0, 1.02, length=2.3, petals=16)

    # Center tail auxiliary thruster (exact mouth at 0.0, 1.35, 19.0, r=0.62)
    add_petaled_nozzle(g["nozzle"], g["engine_core"], 0.0, 1.35, 19.0, 0.62, length=1.8, petals=12)

    # 6. Landing Gear (exact kModernFeet: (0, -14.2), (-2.60, 9.5), (2.60, 9.5))
    add_landing_leg(g["gear"], 0.0, -14.2, top_y=0.52, pad_w=0.62, pad_l=0.86, style="modern")
    add_landing_leg(g["gear"], -2.60, 9.5, top_y=0.45, pad_w=0.76, pad_l=1.02, style="modern")
    add_landing_leg(g["gear"], 2.60, 9.5, top_y=0.45, pad_w=0.76, pad_l=1.02, style="modern")

    # Finalize and export
    specs = [
        ("ceramic", 3.6, 0.52, 1.0, 0.9, 34.0),
        ("titanium", 2.4, 0.48, 0.96, 1.2, 30.0),
        ("thermal", 2.2, 0.45, 0.88, 0.8, 28.0),
        ("nozzle", 1.8, 0.48, 0.92, 1.3, 30.0),
        ("glass", 2.0, 0.50, 1.0, 0.2, 42.0),
        ("interior", 1.6, 0.45, 0.80, 0.4, 28.0),
        ("cyan", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("engine_core", 1.0, 0.50, 1.0, 0.0, 35.0),
        ("gear", 1.6, 0.50, 0.94, 1.1, 30.0),
        ("nav_red", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_green", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_white", 1.0, 0.50, 1.0, 0.0, 0.0),
    ]
    for key, tile_m, tone, ao, wear, sm in specs:
        finalize_mesh_obj(f"modern_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear, smooth_angle_deg=sm)
    return export_glb(out_path)


# =============================================================================
# 5. SHIP 2: CLASSIC — "FRONTIER COMPOSITE" NASA-PUNK HEAVY EXPLORER
# =============================================================================
def build_classic_ship(tex_dir, out_path):
    reset_scene()
    mats = make_all_materials(tex_dir)
    g = {k: bmesh.new() for k in (
        "frontier", "slate", "titanium", "orange", "thermal", "nozzle", "glass",
        "interior", "amber", "cyan", "engine_core", "gear", "nav_red", "nav_green", "nav_white"
    )}

    # 1. Broad muscular chamfered lifting-body hull (z = -23.4 .. +16.9)
    stations = [
        (-23.40, 0.96, 0.28, 0.16, 0.12),
        (-22.80, 0.96, 0.82, 0.42, 0.32),
        (-21.40, 0.98, 1.48, 0.78, 0.52),
        (-19.00, 1.06, 2.18, 1.18, 0.68),
        (-15.20, 1.16, 2.86, 1.62, 0.78),
        (-10.00, 1.26, 3.44, 2.02, 0.82),
        (-4.50,  1.34, 3.94, 2.26, 0.84),
        (1.50,   1.36, 4.32, 2.38, 0.86),
        (8.00,   1.36, 4.56, 2.44, 0.90),
        (13.20,  1.36, 4.58, 2.34, 0.98),
        (16.60,  1.36, 4.24, 1.92, 0.96),
    ]
    rings = [make_superellipse_ring(z, cy, hw, th, bh, exp_top=3.0, exp_bot=3.6, segs=36, chine_bias=0.08)
             for (z, cy, hw, th, bh) in stations]
    add_loft(g["frontier"], rings, cap_start=True, cap_end=True)

    # Dark heatshield underside tiles
    belly_rings = [make_superellipse_ring(z, cy - bh * 0.56, hw * 0.84, 0.16, bh * 0.54, exp_top=2.2, exp_bot=4.0, segs=24)
                   for (z, cy, hw, th, bh) in stations[1:]]
    add_loft(g["thermal"], belly_rings, cap_start=True, cap_end=True)

    # Rugged nose docking/sensor bulkhead & dual RCS thruster pods
    add_box(g["slate"], 0.0, 0.98, -22.9, 0.68, 0.34, 0.72, bevel=0.08)
    add_cyl(g["titanium"], (0.0, 0.98, -23.58), (0.0, 0.98, -23.22), 0.30, 0.36, segs=20)
    for s in (-1, 1):
        # Forward RCS attitude blocks
        add_box(g["titanium"], s * 1.92, 1.15, -19.2, 0.34, 0.24, 0.68, bevel=0.05)
        for dy in (-0.10, 0.10):
            add_cyl(g["nozzle"], (s * 2.18, 1.15 + dy, -19.2), (s * 2.38, 1.15 + dy, -19.2), 0.07, 0.11, segs=12)
        # Burnt-orange hazard trim bands hugged flush along forward & mid fuselage flanks with titanium clamps
        add_box(g["orange"], s * 2.95, 1.56, -11.4, 0.14, 0.24, 2.75, bevel=0.04, rot_euler=(0.0, s * 0.11, -s * 0.18))
        add_box(g["orange"], s * 4.08, 1.66, 2.2, 0.16, 0.26, 3.25, bevel=0.04, rot_euler=(0.0, 0.0, -s * 0.14))
        for z_cl in (-12.5, -10.3, 0.9, 3.5):
            cx_cl = 2.98 if z_cl < -5 else 4.12
            add_box(g["titanium"], s * cx_cl, 1.60, z_cl, 0.18, 0.30, 0.22, bevel=0.03)
        # Slate armored shoulder carapace modules
        for z_mod in (-8.5, -2.5, 3.5, 9.5):
            add_box(g["slate"], s * 2.15, 3.25 if z_mod > -5 else 2.85, z_mod, 0.98, 0.34, 2.45, bevel=0.08)
            add_box(g["titanium"], s * 2.15, 3.58 if z_mod > -5 else 3.18, z_mod, 0.62, 0.08, 1.95, bevel=0.02)

    # Dorsal utility spine, propellant tank fairings, cooling louvers & radar dish
    add_box(g["slate"], 0.0, 3.68, 1.5, 1.18, 0.42, 11.2, bevel=0.10)
    for z_rib in range(-9, 13, 3):
        add_box(g["titanium"], 0.0, 4.08, float(z_rib), 1.24, 0.12, 0.36, bevel=0.03)
    for s in (-1, 1):
        add_cyl(g["orange"], (s * 1.38, 3.62, -2.0), (s * 1.38, 3.62, 9.8), 0.34, 0.34, segs=20)
        add_box(g["amber"], s * 1.18, 3.92, -6.5, 0.04, 0.05, 1.45, bevel=0.008)
    # Articulated dorsal sensor dish
    add_cyl(g["titanium"], (0.0, 4.08, -5.8), (0.0, 4.65, -5.8), 0.16, 0.12, segs=14)
    add_revolve_z(g["frontier"], 0.0, 4.92, [
        (-5.70, 0.05), (-5.82, 0.45), (-6.02, 0.78), (-6.08, 0.80), (-5.88, 0.44), (-5.78, 0.05)
    ], segs=24)
    # NASA-punk handrail stanchions, heat-exchanger radiator fins & armored inspection hatches
    for s in (-1, 1):
        add_cyl(g["titanium"], (s * 1.12, 4.24, -8.5), (s * 1.12, 4.24, 11.5), 0.032, 0.032, segs=10)
        for z_post in range(-8, 12, 4):
            add_cyl(g["titanium"], (s * 1.12, 4.02, float(z_post)), (s * 1.12, 4.24, float(z_post)), 0.028, 0.028, segs=8)
        for z_fin in range(-6, 12, 2):
            add_box(g["titanium"], s * 0.62, 4.14, float(z_fin), 0.36, 0.06, 0.14, bevel=0.012)
        for z_hat in (-12.5, -5.5, 1.5, 8.5):
            add_box(g["slate"], s * 3.15, 2.38 if z_hat > -7 else 2.05, z_hat, 0.48, 0.10, 0.82, bevel=0.025)
            add_box(g["titanium"], s * 3.15, 2.46 if z_hat > -7 else 2.13, z_hat, 0.36, 0.04, 0.64, bevel=0.012)

    # 2. Armored Strutted Canopy (aligned to canopy:: in ship_design.h, eye at 0, 3.30, -15.2)
    eye_y, eye_z = 3.30, -15.2
    c_secs = [
        (-2.75, 0.95, -0.89, -0.89),
        (-1.25, 1.18, -0.58,  0.64),
        (-0.40, 1.30, -0.42,  0.64),
        ( 0.55, 1.30, -0.42,  0.64),
    ]
    c_rings = []
    for dz, hw, sill, top in c_secs:
        z = eye_z + dz
        ht = hw * 0.46 if dz > -2.0 else hw * 0.90
        ring = [
            (hw, eye_y + sill, z),
            (ht, eye_y + top, z),
            (-ht, eye_y + top, z),
            (-hw, eye_y + sill, z),
            (-hw * 0.9, eye_y + sill - 0.14, z),
            (hw * 0.9, eye_y + sill - 0.14, z),
        ]
        c_rings.append(ring)
    add_loft(g["glass"], c_rings, cap_start=True, cap_end=True)

    # Heavy chamfered dark-slate cockpit window struts & armored brow
    strut_pairs = [
        ((0.95, -0.89, -2.75), (0.42, 0.64, -1.25)),
        ((-0.95, -0.89, -2.75), (-0.42, 0.64, -1.25)),
        ((1.30, -0.42, -0.55), (0.67, 0.64, -0.40)),
        ((-1.30, -0.42, -0.55), (-0.67, 0.64, -0.40)),
        ((1.30, -0.42, 0.55), (0.67, 0.64, 0.55)),
        ((-1.30, -0.42, 0.55), (-0.67, 0.64, 0.55)),
        ((-0.42, 0.64, -1.25), (0.42, 0.64, -1.25)),
        ((-0.67, 0.64, -0.40), (0.67, 0.64, -0.40)),
        ((0.42, 0.64, -1.25), (0.67, 0.64, 0.55)),
        ((-0.42, 0.64, -1.25), (-0.67, 0.64, 0.55)),
        ((0.95, -0.89, -2.75), (1.30, -0.42, 0.55)),
        ((-0.95, -0.89, -2.75), (-1.30, -0.42, 0.55)),
    ]
    for a, b in strut_pairs:
        pa = (a[0], eye_y + a[1], eye_z + a[2])
        pb = (b[0], eye_y + b[1], eye_z + b[2])
        add_cyl(g["slate"], pa, pb, 0.072, 0.072, segs=10)
    # Armored cockpit roof fairing aft of windscreen + sloped armored nose coaming
    add_box(g["slate"], 0.0, eye_y + 0.68, eye_z + 0.12, 0.68, 0.10, 0.62, bevel=0.03)
    add_loft(g["slate"], [
        make_superellipse_ring(eye_z - 3.30, eye_y - 1.16, 1.02, 0.24, 0.24, 3.0, 2.4, 16),
        make_superellipse_ring(eye_z - 2.65, eye_y - 0.96, 1.18, 0.28, 0.34, 3.2, 2.4, 16),
        make_superellipse_ring(eye_z - 0.50, eye_y - 0.64, 1.44, 0.34, 0.42, 3.2, 2.4, 16),
        make_superellipse_ring(eye_z + 0.72, eye_y - 0.60, 1.44, 0.36, 0.44, 3.2, 2.4, 16),
    ], cap_start=True, cap_end=True)
    add_canopy_interior(g["interior"], g["amber"], eye_y=eye_y, eye_z=eye_z)

    # 3. Heavy Delta Wings, Wing Nacelles (x=±5.55, y=1.30, z=15.3) & Twin Canted Tail Fins
    for s in (-1, 1):
        add_wing_panel(g["frontier"], 4.0, 9.45, 0.6, 15.4, 8.6, 13.8, 1.24, 1.48, 1.04, 0.34,
                       span_segs=8, chord_segs=12, side=s)
        # Burnt-orange leading edge & wingtip hazard caps
        add_wing_panel(g["orange"], 4.2, 9.50, 0.25, 1.5, 8.25, 9.35, 1.24, 1.48, 1.06, 0.36,
                       span_segs=6, chord_segs=8, side=s)
        add_box(g["orange"], s * 9.32, 1.48, 11.2, 0.28, 0.22, 2.55, bevel=0.05)
        add_box(g["nav_red" if s < 0 else "nav_green"], s * 9.56, 1.50, 10.6, 0.08, 0.10, 0.30, bevel=0.02)

        # Wing engine nacelle (exact engine mouth at x=±5.55, y=1.30, z=15.3, r=0.82)
        wx = s * 5.55
        wy = 1.30
        add_revolve_z(g["slate"], wx, wy, [
            (4.6, 0.55), (5.2, 1.04), (6.8, 1.16), (12.8, 1.14), (13.9, 1.02), (14.2, 0.92)
        ], segs=28, cap_start=True, cap_end=True)
        add_torus_z(g["orange"], wx, wy, 6.2, 1.17, 0.07, major_segs=28, minor_segs=10)
        add_torus_z(g["titanium"], wx, wy, 11.6, 1.16, 0.065, major_segs=28, minor_segs=10)
        add_bell_nozzle(g["nozzle"], g["engine_core"], wx, wy, 15.3, 0.82, length=1.8, ribs=18)

        # Tall canted twin vertical tail fins
        fin_rings = []
        for t in (0.0, 0.5, 1.0):
            fx = s * (4.10 + 1.35 * t)
            fy = 2.35 + 3.45 * t
            le = 9.8 + 3.8 * t
            te = 16.0 + 1.4 * t
            th = 0.24 * (1.0 - 0.50 * t)
            ring = [(fx - th, fy, le), (fx + th, fy, le + 0.8),
                    (fx + th * 0.7, fy, te), (fx - th * 0.7, fy, te)]
            fin_rings.append(ring)
        add_loft(g["frontier"], fin_rings, cap_start=True, cap_end=True)
        add_box(g["orange"], s * 5.38, 5.72, 15.6, 0.14, 0.22, 1.85, bevel=0.03)
        add_box(g["nav_white"], s * 5.44, 5.88, 16.8, 0.07, 0.09, 0.20, bevel=0.015)

    # 4. Twin Massive Gimbaled Main Bell Nozzles (exact mouths at x=±2.20, y=1.35, z=19.0, r=1.18)
    add_box(g["titanium"], 0.0, 1.38, 16.4, 3.85, 1.35, 0.55, bevel=0.08)
    for s in (-1, 1):
        add_bell_nozzle(g["nozzle"], g["engine_core"], s * 2.20, 1.35, 19.0, 1.18, length=2.6, ribs=24)

    # 5. Rugged Wide-Stance Landing Gear (exact kClassicFeet: (0, -14.2), (-5.55, 9.0), (5.55, 9.0))
    add_landing_leg(g["gear"], 0.0, -14.2, top_y=0.45, pad_w=0.72, pad_l=0.96, style="classic")
    add_landing_leg(g["gear"], -5.55, 9.0, top_y=0.35, pad_w=0.88, pad_l=1.18, style="classic")
    add_landing_leg(g["gear"], 5.55, 9.0, top_y=0.35, pad_w=0.88, pad_l=1.18, style="classic")

    specs = [
        ("frontier", 3.4, 0.52, 1.0, 1.1, 30.0),
        ("slate", 2.8, 0.48, 0.96, 1.2, 28.0),
        ("titanium", 2.2, 0.48, 0.94, 1.3, 28.0),
        ("orange", 2.6, 0.52, 0.98, 1.0, 28.0),
        ("thermal", 2.0, 0.44, 0.86, 0.9, 26.0),
        ("nozzle", 1.8, 0.48, 0.92, 1.3, 30.0),
        ("glass", 2.0, 0.50, 1.0, 0.2, 32.0),
        ("interior", 1.6, 0.45, 0.80, 0.4, 28.0),
        ("amber", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("cyan", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("engine_core", 1.0, 0.50, 1.0, 0.0, 35.0),
        ("gear", 1.6, 0.50, 0.94, 1.2, 28.0),
        ("nav_red", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_green", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_white", 1.0, 0.50, 1.0, 0.0, 0.0),
    ]
    for key, tile_m, tone, ao, wear, sm in specs:
        finalize_mesh_obj(f"classic_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear, smooth_angle_deg=sm)
    return export_glb(out_path)


# =============================================================================
# 6. SHIP 3: RUNIC — "NEO-MONOLITHIC BASALT & BRONZE" GRAVITIC STARCRAFT
# =============================================================================
def build_runic_ship(tex_dir, out_path):
    reset_scene()
    mats = make_all_materials(tex_dir)
    g = {k: bmesh.new() for k in (
        "basalt", "bronze", "titanium", "glass", "interior",
        "gold", "cyan", "engine_core", "gear", "nav_red", "nav_green", "nav_white"
    )}

    # 1. Sculpted Hammerhead Forward Wings (swept crescent monolith, z = -23.15 .. -11.4, x = ±9.45)
    for s in (-1, 1):
        head_rings = []
        span_pts = [
            (0.00, -23.15, -11.60, 1.32, 1.06, 1.12),
            (1.60, -22.95, -12.15, 1.28, 1.08, 1.06),
            (3.40, -22.35, -13.10, 1.22, 1.02, 0.96),
            (5.20, -21.45, -13.35, 1.14, 0.94, 0.88),
            (7.20, -20.45, -12.45, 1.06, 0.88, 0.82),
            (8.75, -19.85, -11.80, 1.00, 0.78, 0.72),
            (9.45, -19.45, -12.25, 0.96, 0.46, 0.42),
        ]
        for ax, le, te, cy, abv, blw in span_pts:
            x = s * ax
            # Octagonal faceted monolithic airfoil section
            mid_f = le + (te - le) * 0.24
            mid_a = le + (te - le) * 0.72
            ring = [
                (x, cy, le),
                (x, cy + abv * 0.68, mid_f),
                (x, cy + abv * 1.00, 0.5 * (mid_f + mid_a)),
                (x, cy + abv * 0.62, mid_a),
                (x, cy, te),
                (x, cy - blw * 0.58, mid_a),
                (x, cy - blw * 0.96, 0.5 * (mid_f + mid_a)),
                (x, cy - blw * 0.62, mid_f),
            ]
            if s < 0:
                ring.reverse()
            head_rings.append(ring)
        add_loft(g["basalt"], head_rings, cap_start=True, cap_end=True)

        # Sculpted tapered brushed-bronze monolith tip cap & glowing gold edge inlay (sleek airfoil profile!)
        tip_rings = []
        for t_cap, dx_cap, sc in ((0.0, 0.0, 1.0), (0.55, 0.26, 0.74), (1.0, 0.46, 0.36)):
            tx = s * (9.35 + dx_cap)
            ty = 0.96
            le, te = -19.45 + 0.55 * t_cap, -12.25 - 0.65 * t_cap
            mid_f = le + (te - le) * 0.25
            mid_a = le + (te - le) * 0.75
            abv, blw = 0.48 * sc, 0.44 * sc
            ring = [
                (tx, ty, le),
                (tx, ty + abv * 0.70, mid_f),
                (tx, ty + abv, 0.5 * (mid_f + mid_a)),
                (tx, ty + abv * 0.65, mid_a),
                (tx, ty, te),
                (tx, ty - blw * 0.60, mid_a),
                (tx, ty - blw, 0.5 * (mid_f + mid_a)),
                (tx, ty - blw * 0.65, mid_f),
            ]
            if s < 0:
                ring.reverse()
            tip_rings.append(ring)
        add_loft(g["bronze"], tip_rings, cap_start=True, cap_end=True)
        add_box(g["gold"], s * 9.76, 0.96, -15.85, 0.06, 0.09, 2.75, bevel=0.015)
        add_box(g["nav_red" if s < 0 else "nav_green"], s * 9.80, 1.06, -18.55, 0.08, 0.10, 0.32, bevel=0.02)
        # Swept inlaid gold conduit channels & bronze ribs on upper hammerhead surface
        for i in range(len(span_pts) - 1):
            ax0, le0, te0, cy0, abv0, _ = span_pts[i]
            ax1, le1, te1, cy1, abv1, _ = span_pts[i + 1]
            p0 = (s * ax0, cy0 + abv0 * 0.96, 0.5 * (le0 + te0))
            p1 = (s * ax1, cy1 + abv1 * 0.96, 0.5 * (le1 + te1))
            add_cyl(g["bronze"], p0, p1, 0.16, 0.16, segs=8)
            add_cyl(g["gold"], (p0[0], p0[1] + 0.11, p0[2]), (p1[0], p1[1] + 0.11, p1[2]), 0.055, 0.055, segs=8)
            # Forward leading-edge bronze chevron trim
            q0 = (s * ax0, cy0 + abv0 * 0.42, le0 + 0.75)
            q1 = (s * ax1, cy1 + abv1 * 0.42, le1 + 0.75)
            add_cyl(g["bronze"], q0, q1, 0.11, 0.11, segs=8)
            add_cyl(g["cyan"], (q0[0], q0[1] + 0.07, q0[2]), (q1[0], q1[1] + 0.07, q1[2]), 0.035, 0.035, segs=8)

    # 2. Slender Sculpted Neck & Monumental Faceted Aft Body (z = -15.0 .. +19.5)
    body_stations = [
        (-15.0, 1.35, 2.25, 1.25, 1.15),
        (-11.0, 1.55, 1.85, 1.18, 1.02),
        (-7.0,  1.65, 1.55, 1.12, 0.96),
        (-3.0,  1.72, 2.05, 1.38, 1.05),
        (1.5,   1.82, 2.78, 1.78, 1.24),
        (6.5,   1.92, 3.38, 2.18, 1.38),
        (11.5,  2.02, 3.72, 2.48, 1.44),
        (16.0,  2.12, 3.82, 2.58, 1.40),
        (19.4,  2.15, 3.45, 2.28, 1.26),
    ]
    b_rings = [make_superellipse_ring(z, cy, hw, th, bh, exp_top=1.85, exp_bot=2.6, segs=32, chine_bias=0.12)
               for (z, cy, hw, th, bh) in body_stations]
    add_loft(g["basalt"], b_rings, cap_start=True, cap_end=True)

    # Sculpted Dorsal Monolith Crest rising from neck to stern post (y up to 5.45m at z=19.8)
    crest_stations = [
        (-10.0, 2.65, 0.58, 0.45, 0.25),
        (-4.0,  2.95, 0.68, 0.72, 0.30),
        (2.5,   3.45, 0.82, 1.08, 0.35),
        (9.5,   3.92, 0.88, 1.32, 0.40),
        (15.5,  4.25, 0.76, 1.36, 0.40),
        (19.8,  4.55, 0.48, 0.95, 0.35),
    ]
    cr_rings = [make_superellipse_ring(z, cy, hw, th, bh, exp_top=1.55, exp_bot=2.2, segs=16)
                for (z, cy, hw, th, bh) in crest_stations]
    add_loft(g["basalt"], cr_rings, cap_start=True, cap_end=True)

    # Bronze armor ribs & inlaid gold conduits along the body flanks & dorsal crest
    for z_rib in (-6.0, -1.0, 4.0, 9.0, 14.0, 18.0):
        hw_r = 1.65 if z_rib < -2 else (2.95 if z_rib < 6 else 3.68)
        cy_r = 1.75 if z_rib < 0 else 2.02
        for s in (-1, 1):
            add_box(g["bronze"], s * (hw_r + 0.04), cy_r + 0.25, z_rib, 0.16, 0.55, 0.42, bevel=0.04)
            add_box(g["gold"], s * (hw_r + 0.16), cy_r + 0.25, z_rib, 0.035, 0.42, 0.10, bevel=0.008)
    # Continuous gold spine conduit along dorsal crest
    for i in range(len(crest_stations) - 1):
        z0, cy0, _, th0, _ = crest_stations[i]
        z1, cy1, _, th1, _ = crest_stations[i + 1]
        add_cyl(g["bronze"], (0.0, cy0 + th0, z0), (0.0, cy1 + th1, z1), 0.14, 0.14, segs=8)
        add_cyl(g["gold"], (0.0, cy0 + th0 + 0.09, z0), (0.0, cy1 + th1 + 0.09, z1), 0.055, 0.055, segs=8)
    add_box(g["nav_white"], 0.0, 5.56, 19.7, 0.10, 0.12, 0.22, bevel=0.02)

    # Stepped monolithic basalt scale plates, carved bronze chevrons & inlaid gold runes along flanks
    for idx_s, z_sc in enumerate((-9.5, -5.5, -1.5, 2.5, 6.5, 10.5, 14.5, 17.5)):
        hw_s = 1.65 if z_sc < -3 else (2.75 if z_sc < 5 else 3.55)
        cy_s = 1.70 if z_sc < 0 else 2.02
        for s in (-1, 1):
            add_box(g["basalt"], s * (hw_s * 0.76), cy_s + 1.05 + 0.12 * idx_s, z_sc,
                    0.56, 0.18, 1.55, bevel=0.05, rot_euler=(0.08, 0.0, -s * 0.42))
            add_box(g["bronze"], s * (hw_s * 0.92), cy_s + 0.65 + 0.08 * idx_s, z_sc,
                    0.18, 0.14, 1.25, bevel=0.03, rot_euler=(0.06, 0.0, -s * 0.35))
            add_box(g["gold"], s * (hw_s * 0.98), cy_s + 0.68 + 0.08 * idx_s, z_sc,
                    0.04, 0.05, 0.95, bevel=0.008)
    # Hammerhead carved monolithic scale fins & glowing cyan-gold rune glyphs (flush on upper surface)
    for s in (-1, 1):
        for ax_r, z_r, y_r in ((2.6, -17.5, 2.24), (4.6, -17.4, 2.08), (6.6, -16.6, 1.92), (8.1, -15.8, 1.78)):
            add_box(g["bronze"], s * ax_r, y_r, z_r, 0.38, 0.08, 1.55, bevel=0.025, rot_euler=(0.0, s * 0.30, -s * 0.08))
            add_box(g["gold"], s * ax_r, y_r + 0.07, z_r, 0.09, 0.035, 1.15, bevel=0.008, rot_euler=(0.0, s * 0.30, -s * 0.08))
            add_box(g["cyan"], s * (ax_r + 0.22), y_r + 0.05, z_r - 0.58, 0.055, 0.035, 0.42, bevel=0.008)

    # 3. Bronze-Framed Panoramic Canopy (aligned to kRunicCanopy, eye at 0, 3.30, -15.2)
    eye_y, eye_z = 3.30, -15.2
    runic_canopy = [
        (-2.85, 1.00, -0.86, 0.92),
        (-2.55, 1.08, -0.60, 0.80),
        (-2.10, 1.19, -0.17, 0.66),
        (-1.60, 1.28,  0.31, 0.56),
        (-1.10, 1.34,  0.64, 0.52),
        (-0.40, 1.37,  0.78, 0.52),
        ( 0.62, 1.37,  0.74, 0.50),
    ]
    c_rings = []
    for dz, hw, top, ht in runic_canopy:
        z = eye_z + dz
        sill_y = eye_y + (-0.89 if dz < -2.75 else (-0.42 if dz > -0.55 else -0.89 + 0.47 * (dz + 2.75) / 2.20))
        top_y = eye_y + top
        ring = []
        for i in range(19):
            a = math.pi * i / 18
            ca, sa = math.cos(a), math.sin(a)
            x = ca * (hw * (1.0 - 0.42 * sa) + ht * 0.42 * sa)
            y = sill_y + (top_y - sill_y) * (sa ** 0.82)
            ring.append((x, y, z))
        ring.append((-hw * 0.85, sill_y - 0.14, z))
        ring.append((hw * 0.85, sill_y - 0.14, z))
        c_rings.append(ring)
    add_loft(g["glass"], c_rings, cap_start=True, cap_end=True)

    # Sculptural brushed-bronze canopy ribs & collar
    for idx in (1, 3, 5, 6):
        dz, hw, top, ht = runic_canopy[idx]
        z = eye_z + dz
        sill_y = eye_y + (-0.89 if dz < -2.75 else (-0.42 if dz > -0.55 else -0.89 + 0.47 * (dz + 2.75) / 2.20))
        top_y = eye_y + top + 0.035
        pts = []
        for i in range(15):
            a = math.pi * i / 14
            ca, sa = math.cos(a), math.sin(a)
            x = ca * (hw * (1.0 - 0.42 * sa) + ht * 0.42 * sa) * 1.03
            y = sill_y + (top_y - sill_y) * (sa ** 0.82)
            pts.append((x, y, z))
        for i in range(len(pts) - 1):
            add_cyl(g["bronze"], pts[i], pts[i + 1], 0.062, 0.062, segs=10)
    add_canopy_interior(g["interior"], g["gold"], eye_y=eye_y, eye_z=eye_z)

    # 4. Stern Gravitic Ring Drives & Floating Cyan-Gold Gravitic Core Ring
    # Two lower ring drives in the haunches: (±2.35, 1.45, 20.7, r=1.12)
    for s in (-1, 1):
        ex, ey, ez, er = s * 2.35, 1.45, 20.7, 1.12
        add_torus_z(g["basalt"], ex, ey, ez - 0.55, er * 1.18, 0.24, major_segs=36, minor_segs=14)
        add_torus_z(g["bronze"], ex, ey, ez - 0.08, er * 1.08, 0.14, major_segs=36, minor_segs=12)
        add_torus_z(g["gold"], ex, ey, ez + 0.02, er * 0.96, 0.045, major_segs=36, minor_segs=10)
        # Glowing gravitic emitter ring & recessed core disc
        add_torus_z(g["engine_core"], ex, ey, ez - 0.12, er * 0.82, 0.10, major_segs=32, minor_segs=10)
        add_revolve_z(g["engine_core"], ex, ey, [
            (ez - 0.65, 0.02), (ez - 0.60, er * 0.72), (ez - 0.45, er * 0.55), (ez - 0.35, 0.02)
        ], segs=24)
        # 6 radial bronze stator vanes
        for k in range(6):
            a = 2.0 * math.pi * k / 6
            add_cyl(g["bronze"],
                    (ex + er * 0.35 * math.cos(a), ey + er * 0.35 * math.sin(a), ez - 0.50),
                    (ex + er * 1.12 * math.cos(a), ey + er * 1.12 * math.sin(a), ez - 0.20),
                    0.055, 0.055, segs=8)

    # Upper Floating Cyan-Gold Gravitic Core Ring centered at (0.0, 3.55, 20.2, r=0.62)
    ux, uy, uz = 0.0, 3.55, 20.2
    # Outer suspended basalt & bronze halo ring
    add_torus_z(g["basalt"], ux, uy, uz, 1.38, 0.16, major_segs=48, minor_segs=14)
    add_torus_z(g["bronze"], ux, uy, uz, 1.18, 0.09, major_segs=48, minor_segs=12)
    add_torus_z(g["gold"], ux, uy, uz + 0.06, 1.06, 0.042, major_segs=48, minor_segs=10)
    add_torus_z(g["cyan"], ux, uy, uz - 0.06, 1.06, 0.038, major_segs=48, minor_segs=10)
    # Floating inner gravitic core ring & glowing octahedral crystal core
    add_torus_z(g["engine_core"], ux, uy, uz, 0.62, 0.11, major_segs=36, minor_segs=12)
    add_revolve_z(g["engine_core"], ux, uy, [
        (uz - 0.42, 0.02), (uz, 0.36), (uz + 0.42, 0.02)
    ], segs=8)
    # Twin sculpted bronze stern cradle arms framing the floating ring
    for s in (-1, 1):
        add_cyl(g["bronze"], (s * 1.95, 2.55, 19.2), (s * 1.48, 3.45, 20.1), 0.16, 0.10, segs=12)

    # 5. Four Monolithic Landing Pylons (exact kRunicFeet: (-5.1,-17.2), (5.1,-17.2), (-2.1,9.6), (2.1,9.6))
    for fx, fz in ((-5.1, -17.2), (5.1, -17.2), (-2.1, 9.6), (2.1, 9.6)):
        add_landing_leg(g["gear"], fx, fz, top_y=0.38, pad_w=0.74, pad_l=0.98, style="runic")

    specs = [
        ("basalt", 3.2, 0.48, 0.98, 1.0, 28.0),
        ("bronze", 2.2, 0.52, 0.96, 1.3, 30.0),
        ("titanium", 2.2, 0.48, 0.94, 1.1, 30.0),
        ("glass", 2.0, 0.50, 1.0, 0.2, 42.0),
        ("interior", 1.6, 0.45, 0.80, 0.4, 28.0),
        ("gold", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("cyan", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("engine_core", 1.0, 0.50, 1.0, 0.0, 35.0),
        ("gear", 1.6, 0.50, 0.94, 1.1, 28.0),
        ("nav_red", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_green", 1.0, 0.50, 1.0, 0.0, 0.0),
        ("nav_white", 1.0, 0.50, 1.0, 0.0, 0.0),
    ]
    for key, tile_m, tone, ao, wear, sm in specs:
        finalize_mesh_obj(f"runic_{key}", g[key], mats[key], tile_m=tile_m,
                          block_tone=tone, base_ao=ao, edge_wear_boost=wear, smooth_angle_deg=sm)
    return export_glb(out_path)


def main():
    argv = sys.argv
    out_dir = argv[argv.index("--") + 1] if "--" in argv and argv.index("--") + 1 < len(argv) else "assets/models"
    out_dir = os.path.abspath(out_dir)
    os.makedirs(out_dir, exist_ok=True)
    print(f"Building AAA PBR player ships into {out_dir} ...")
    with tempfile.TemporaryDirectory(prefix="wx_ships_tex_") as tex_dir:
        generate_ship_textures(tex_dir)
        t_mod = build_modern_ship(tex_dir, os.path.join(out_dir, "ship_modern.glb"))
        t_cls = build_classic_ship(tex_dir, os.path.join(out_dir, "ship_classic.glb"))
        t_run = build_runic_ship(tex_dir, os.path.join(out_dir, "ship_runic.glb"))
    print(f"Done! Triangles: modern={t_mod:,d}, classic={t_cls:,d}, runic={t_run:,d}")


if __name__ == "__main__":
    main()
