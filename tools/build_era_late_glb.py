"""Build AAA Blender PBR GLB Building Packs for Industrial & Sci-Fi Metropolis Cities.

Generates 12 high-detail PBR GLB city buildings with baked per-vertex COLOR_0
(curvature edge-wear & cavity AO, formatted as linear RGB multipliers for ModelRenderer),
1K CC0 Poly Haven PBR textures (albedo, normal, roughness/metallic/AO), clearcoat
glazing for sky reflections + night-lit rooms, and emissive architectural accents.

Industrial Pack (~18k-35k tris per hero structure) -> assets/models/era-buildings/industrial/:
  1. industrial_factory.glb    (40 x 34 x 46 m: brick foundry, sawtooth skylights, banded smokestack, water tower, crane, fire escape)
  2. industrial_warehouse.glb  (38 x 32 x 30 m: brick dockside warehouse, gantry hoist, clerestory monitor, arched freight bays)
  3. industrial_office.glb     (30 x 28 x 62 m: grand brick & stone guild tower, rusticated podium, copper clocktower cupola)
  4. industrial_apartment.glb  (36 x 26 x 30 m: 5-story brick tenement, storefront arcade, zig-zag iron fire escapes, rooftop water tank)
  5. industrial_station.glb    (42 x 32 x 32 m: brick headhouse + sweeping barrel-vaulted iron & glass train shed)
  6. industrial_gasometer.glb  (34 x 34 x 32 m: telescoping riveted iron gas bell inside 12-column lattice guide frame + valve house)

Sci-Fi Metropolis Pack (~20k-40k tris per hero tower) -> assets/models/scifi-building/:
  1. scifi_tower.glb           (38 x 30 x 78 m: tapered pearl-ceramic & titanium arcology spire, diagrid trusses, sky-gardens, helipad)
  2. scifi_organic_ribbon.glb  (40 x 30 x 70 m: sweeping lofted ceramic ribbon tower, exo-ribs, terraced sky-gardens, halo crown)
  3. scifi_twin_skybridge.glb  (50 x 26 x 64 m: twin tapered towers linked by dual glass-and-truss skybridges & sky-garden terrace)
  4. scifi_stepped_garden.glb  (36 x 32 x 48 m: 5-tier biophilic stepped arcology with deep cantilevered sky-gardens & buttress ribs)
  5. scifi_wide_pavilion.glb   (46 x 28 x 22 m: cantilevered ceramic wing civic pavilion, Y-shaped titanium ribs, glass atrium)
  6. scifi_organic_dome.glb    (42 x 34 x 18 m: ribbed ceramic & clearcoat-glass geodesic biodome civic hall with interior foliage)

Usage:
  blender --background --python tools/build_era_late_glb.py -- [--industrial-dir DIR] [--scifi-dir DIR] [--only NAME]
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
DEFAULT_INDUSTRIAL_DIR = "/home/kolymine/claude-projects/wormhole-xtrem/assets/models/era-buildings/industrial"
DEFAULT_SCIFI_DIR = "/home/kolymine/claude-projects/wormhole-xtrem/assets/models/scifi-building"
LEGACY_BRICK_ALBEDO = os.path.join(DEFAULT_INDUSTRIAL_DIR, "_textures", "brick_albedo.png")


# =============================================================================
# 1. COORDINATE & NOISE / PBR TEXTURE UTILITIES
# =============================================================================
def S(x, y, z):
    """Site coords (x=east, y=up, z=south) -> Blender coords (x, -z, y)."""
    return Vector((float(x), float(-z), float(y)))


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


def to8(a):
    return np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)


def height_to_normal_f32(h, strength):
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    inv = 1.0 / (np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9)
    return np.stack([nx * inv, ny * inv, nz * inv], axis=-1)


def blend_normals_rnm(n1, n2, w2=1.0):
    nx = n1[..., 0] + n2[..., 0] * w2
    ny = n1[..., 1] + n2[..., 1] * w2
    nz = np.maximum(0.15, n1[..., 2] * n2[..., 2])
    inv = 1.0 / (np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9)
    return np.stack([nx * inv, ny * inv, nz * inv], axis=-1)


def save_rgb(arr_f32, path, quality=90):
    arr = to8(np.clip(arr_f32, 0.0, 1.0))
    img = Image.fromarray(arr, mode="RGB")
    if path.lower().endswith(".jpg"):
        img.save(path, format="JPEG", quality=quality, subsampling=0)
    else:
        img.save(path, optimize=True)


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
            headers={"User-Agent": "wormhole-xtrem-era-late-builder"},
        )
        with urllib.request.urlopen(req, timeout=12) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-era-late-builder"})
            with urllib.request.urlopen(dreq, timeout=20) as r:
                data = r.read()
            with open(paths[m], "wb") as f:
                f.write(data)
        return paths
    except Exception as exc:
        print(f"    info: Poly Haven fetch skipped for {slug}: {exc}")
        return None


def load_img_f32(path, size):
    img = Image.open(path).convert("RGB")
    if img.size != (size, size):
        img = img.resize((size, size), Image.Resampling.LANCZOS)
    return np.asarray(img, dtype=np.float32) / 255.0


def load_polyhaven_or_noise(slug, size, seed):
    paths = fetch_polyhaven_maps(slug)
    if paths and all(os.path.isfile(paths[k]) for k in ("Diffuse", "nor_gl", "arm")):
        diff = load_img_f32(paths["Diffuse"], size)
        nor = load_img_f32(paths["nor_gl"], size) * 2.0 - 1.0
        arm = load_img_f32(paths["arm"], size)
        return diff, nor, arm
    h = fnoise(size, 1.35, seed) * 0.14 + fnoise(size, 0.85, seed + 17) * 0.06
    g = np.clip(0.55 + h, 0.1, 0.95)
    diff = np.stack([g, g, g], axis=-1)
    nor = height_to_normal_f32(h, 4.0)
    arm = np.stack([np.clip(0.88 + h * 0.5, 0.4, 1.0), np.clip(0.55 - h * 0.4, 0.15, 0.95), np.zeros_like(g)], axis=-1)
    return diff, nor, arm


def generate_textures(tex_dir, size=1024):
    """Synthesize / adapt 1K PBR texture sets from the CC0 Poly Haven cache."""
    os.makedirs(tex_dir, exist_ok=True)
    keys = (
        "brick", "ind_stone", "ind_iron", "ind_steel", "ind_slate", "ind_copper", "ind_wood",
        "scifi_ceramic", "scifi_titanium", "scifi_trim", "scifi_pad", "scifi_foliage",
    )
    out = {}
    if all(os.path.isfile(os.path.join(tex_dir, f"{k}_{s}.jpg")) for k in keys for s in ("alb", "nor", "arm")):
        for k in keys:
            out[k] = tuple(os.path.join(tex_dir, f"{k}_{s}.jpg") for s in ("alb", "nor", "arm"))
        return out

    def save_set(key, alb, nor, ao, rough, metal):
        p_alb = os.path.join(tex_dir, f"{key}_alb.jpg")
        p_nor = os.path.join(tex_dir, f"{key}_nor.jpg")
        p_arm = os.path.join(tex_dir, f"{key}_arm.jpg")
        save_rgb(alb, p_alb, quality=88)
        save_rgb(nor * 0.5 + 0.5, p_nor, quality=92)
        arm = np.stack([np.clip(ao, 0.0, 1.0), np.clip(rough, 0.04, 1.0), np.clip(metal, 0.0, 1.0)], axis=-1)
        save_rgb(arm, p_arm, quality=90)
        out[key] = (p_alb, p_nor, p_arm)

    # Load cached Poly Haven 2K maps downsampled cleanly to 1K
    conc_d, conc_n, conc_a = load_polyhaven_or_noise("concrete_floor_02", size, 101)
    cpnt_d, cpnt_n, cpnt_a = load_polyhaven_or_noise("concrete_floor_painted", size, 102)
    met_d, met_n, met_a = load_polyhaven_or_noise("metal_plate_02", size, 103)
    slat_d, slat_n, slat_a = load_polyhaven_or_noise("slate_floor_02", size, 104)
    marb_d, marb_n, marb_a = load_polyhaven_or_noise("marble_01", size, 105)
    rock_d, rock_n, rock_a = load_polyhaven_or_noise("rock_face_03", size, 106)
    drk_d, drk_n, drk_a = load_polyhaven_or_noise("dark_rock", size, 107)

    # --- 1. Weathered Red Brick (tint_brick) ---
    brick_ph = fetch_polyhaven_maps("red_brick_03")
    if brick_ph and all(os.path.isfile(brick_ph[k]) for k in ("Diffuse", "nor_gl", "arm")):
        bd = load_img_f32(brick_ph["Diffuse"], size)
        bn = load_img_f32(brick_ph["nor_gl"], size) * 2.0 - 1.0
        ba = load_img_f32(brick_ph["arm"], size)
        save_set("brick", np.clip(bd * 1.08, 0.0, 1.0), bn, ba[..., 0], np.clip(ba[..., 1], 0.55, 0.95), np.zeros((size, size), np.float32))
    else:
        # Procedural running-bond weathered brick enhanced with cached concrete micro-detail
        yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size
        rows, cols = 16.0, 8.0
        ry = yy * rows
        row_i = np.floor(ry)
        rx = xx * cols + (row_i % 2.0) * 0.5
        col_i = np.floor(rx)
        fy = ry - row_i
        fx = rx - col_i
        mortar_y = sstep(fy, 0.0, 0.07) * sstep(1.0 - fy, 0.0, 0.07)
        mortar_x = sstep(fx, 0.0, 0.035) * sstep(1.0 - fx, 0.0, 0.035)
        brick_mask = mortar_x * mortar_y
        # Per-brick deterministic tone variation
        hval = np.sin(row_i * 12.9898 + col_i * 78.233) * 43758.5453
        hval = hval - np.floor(hval)
        n_fine = fnoise(size, 1.1, 201) * 0.08
        brick_col = np.stack([
            0.46 + 0.16 * hval + n_fine,
            0.21 + 0.08 * hval + n_fine * 0.6,
            0.14 + 0.05 * hval + n_fine * 0.4,
        ], axis=-1)
        mortar_col = np.array([0.48, 0.45, 0.41], dtype=np.float32) * (0.88 + 0.24 * conc_d[..., 0:1])
        if os.path.isfile(LEGACY_BRICK_ALBEDO):
            leg = load_img_f32(LEGACY_BRICK_ALBEDO, size)
            alb = leg * 0.72 + (brick_col * brick_mask[..., None] + mortar_col * (1.0 - brick_mask[..., None])) * 0.28
        else:
            alb = brick_col * brick_mask[..., None] + mortar_col * (1.0 - brick_mask[..., None])
        h_brick = brick_mask * 0.85 + n_fine * 0.35
        nor = blend_normals_rnm(height_to_normal_f32(h_brick, 7.5), conc_n, 0.35)
        ao = 0.68 + 0.32 * brick_mask
        rough = 0.72 + 0.20 * (1.0 - brick_mask) + 0.08 * conc_a[..., 1]
        save_set("brick", alb, nor, ao, rough, np.zeros((size, size), np.float32))

    # --- 2. Dressed Industrial Limestone / Ashlar Stone ---
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size
    ash_y = np.abs(np.sin(yy * math.pi * 6.0))
    ash_x = np.abs(np.sin((xx + np.floor(yy * 6.0) * 0.5) * math.pi * 3.0))
    seam = sstep(ash_y, 0.02, 0.06) * sstep(ash_x, 0.015, 0.045)
    stone_alb = (conc_d * 0.65 + rock_d * 0.35) * np.array([1.06, 1.02, 0.94], np.float32) * (0.80 + 0.20 * seam[..., None])
    stone_nor = blend_normals_rnm(blend_normals_rnm(conc_n, rock_n, 0.4), height_to_normal_f32(seam, 5.0), 0.7)
    save_set("ind_stone", stone_alb, stone_nor, 0.76 + 0.24 * seam, np.clip(conc_a[..., 1] * 0.85 + 0.12, 0.50, 0.92), np.zeros((size, size), np.float32))

    # --- 3. Dark Riveted Wrought Iron ---
    riv_y = np.abs(np.sin(yy * math.pi * 4.0))
    riv_x = np.abs(np.sin(xx * math.pi * 4.0))
    plate_seam = sstep(riv_y, 0.015, 0.045) * sstep(riv_x, 0.015, 0.045)
    iron_alb = (met_d * 0.55 + np.array([0.16, 0.17, 0.19], np.float32) * 0.45) * (0.82 + 0.18 * plate_seam[..., None])
    iron_nor = blend_normals_rnm(met_n, height_to_normal_f32(plate_seam, 4.5), 0.65)
    save_set("ind_iron", iron_alb, iron_nor, 0.82 + 0.18 * plate_seam, np.clip(0.36 + met_a[..., 1] * 0.28, 0.28, 0.68), np.full((size, size), 0.86, np.float32))

    # --- 4. Weathered Structural Steel / Corrugated Iron ---
    corrug = 0.5 + 0.5 * np.sin(xx * math.pi * 40.0)
    steel_alb = (met_d * 0.60 + cpnt_d * 0.40) * np.array([0.52, 0.55, 0.59], np.float32) * (0.90 + 0.10 * corrug[..., None])
    steel_nor = blend_normals_rnm(met_n, height_to_normal_f32(corrug, 3.2), 0.55)
    save_set("ind_steel", steel_alb, steel_nor, 0.86 + 0.14 * corrug, np.clip(0.40 + met_a[..., 1] * 0.26, 0.30, 0.70), np.full((size, size), 0.78, np.float32))

    # --- 5. Dark Slate Roof ---
    slate_alb = slat_d * np.array([0.62, 0.66, 0.74], np.float32)
    save_set("ind_slate", slate_alb, slat_n, slat_a[..., 0], np.clip(0.45 + slat_a[..., 1] * 0.35, 0.38, 0.85), np.full((size, size), 0.06, np.float32))

    # --- 6. Verdigris Copper ---
    pat = sstep(fnoise(size, 1.3, 303), -0.4, 0.8)
    cop_alb = met_d * 0.30 + (np.array([0.24, 0.52, 0.44], np.float32) * pat[..., None] + np.array([0.36, 0.44, 0.38], np.float32) * (1.0 - pat[..., None])) * 0.70
    save_set("ind_copper", cop_alb, met_n, met_a[..., 0], np.clip(0.34 + 0.22 * pat, 0.26, 0.62), np.clip(0.72 - 0.30 * pat, 0.35, 0.80))

    # --- 7. Weathered Wood ---
    wood_g = fnoise(size, 1.2, 404, ax=0.25, ay=3.0) * 0.12
    wood_alb = np.clip(np.array([0.38, 0.25, 0.16], np.float32) + wood_g[..., None], 0.08, 0.75) * (0.75 + 0.25 * conc_d)
    save_set("ind_wood", wood_alb, height_to_normal_f32(wood_g, 4.5), conc_a[..., 0], np.full((size, size), 0.74, np.float32), np.zeros((size, size), np.float32))

    # --- 8. Sci-Fi Pearl Ceramic (Orbital Clean) ---
    pan_y = np.abs(np.sin(yy * math.pi * 4.0))
    pan_x = np.abs(np.sin(xx * math.pi * 4.0))
    pan = sstep(pan_y, 0.008, 0.025) * sstep(pan_x, 0.008, 0.025)
    cer_alb = (marb_d * 0.22 + cpnt_d * 0.16 + np.array([0.92, 0.93, 0.95], np.float32) * 0.62) * (0.93 + 0.07 * pan[..., None])
    cer_nor = blend_normals_rnm(marb_n * 0.25, height_to_normal_f32(pan, 3.8), 0.85)
    save_set("scifi_ceramic", cer_alb, cer_nor, 0.90 + 0.10 * pan, np.clip(0.26 + cpnt_a[..., 1] * 0.14, 0.20, 0.44), np.full((size, size), 0.06, np.float32))

    # --- 9. Sci-Fi Brushed Dark-Gunmetal Titanium ---
    brush = fnoise(size, 1.0, 505, ax=0.2, ay=4.0) * 0.05
    tit_alb = (met_d * 0.38 + np.array([0.24, 0.27, 0.33], np.float32) * 0.62) + brush[..., None]
    tit_nor = blend_normals_rnm(met_n * 0.45, height_to_normal_f32(brush, 3.0), 0.5)
    save_set("scifi_titanium", tit_alb, tit_nor, met_a[..., 0], np.clip(0.26 + met_a[..., 1] * 0.16, 0.20, 0.46), np.full((size, size), 0.88, np.float32))

    # --- 10. Sci-Fi Satin Brushed Aluminum / Light Titanium Trim ---
    trm_alb = (met_d * 0.25 + np.array([0.78, 0.81, 0.86], np.float32) * 0.75) + brush[..., None] * 0.6
    save_set("scifi_trim", trm_alb, tit_nor, met_a[..., 0], np.clip(0.22 + met_a[..., 1] * 0.12, 0.18, 0.38), np.full((size, size), 0.86, np.float32))

    # --- 11. Sci-Fi Landing Pad Deck ---
    pad_alb = (conc_d * 0.55 + slat_d * 0.45) * np.array([0.42, 0.45, 0.50], np.float32)
    save_set("scifi_pad", pad_alb, blend_normals_rnm(conc_n, slat_n, 0.5), conc_a[..., 0], np.clip(0.46 + conc_a[..., 1] * 0.20, 0.38, 0.72), np.full((size, size), 0.18, np.float32))

    # --- 12. Sci-Fi Sky-Garden Foliage ---
    leaf = fnoise(size, 0.7, 606) * 0.14
    fol_alb = np.clip(np.array([0.22, 0.42, 0.20], np.float32) + leaf[..., None] * np.array([0.6, 1.0, 0.5], np.float32), 0.08, 0.65)
    save_set("scifi_foliage", fol_alb, blend_normals_rnm(drk_n, height_to_normal_f32(leaf, 5.0), 0.6), np.full((size, size), 0.85, np.float32), np.full((size, size), 0.68, np.float32), np.zeros((size, size), np.float32))

    return out


# =============================================================================
# 2. BLENDER PBR MATERIAL BUILDER
# =============================================================================
def make_pbr_mat(name, tex_paths=None, base_col=(0.8, 0.8, 0.8, 1.0), metallic=0.0, roughness=0.5,
                 coat=0.0, coat_rough=0.04, emissive=None, emissive_strength=0.0, normal_strength=1.0):
    mat = bpy.data.materials.new(name=name)
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()

    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    bsdf.inputs["Base Color"].default_value = base_col
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if "Coat Weight" in bsdf.inputs:
        bsdf.inputs["Coat Weight"].default_value = coat
        bsdf.inputs["Coat Roughness"].default_value = coat_rough
    if emissive is not None and emissive_strength > 0.0:
        bsdf.inputs["Emission Color"].default_value = (*emissive, 1.0)
        bsdf.inputs["Emission Strength"].default_value = emissive_strength

    if tex_paths is not None:
        p_alb, p_nor, p_arm = tex_paths
        # Albedo
        tex_a = nt.nodes.new("ShaderNodeTexImage")
        img_a = bpy.data.images.load(p_alb, check_existing=True)
        img_a.colorspace_settings.name = "sRGB"
        tex_a.image = img_a
        nt.links.new(tex_a.outputs["Color"], bsdf.inputs["Base Color"])

        # Normal
        tex_n = nt.nodes.new("ShaderNodeTexImage")
        img_n = bpy.data.images.load(p_nor, check_existing=True)
        img_n.colorspace_settings.name = "Non-Color"
        tex_n.image = img_n
        nmap = nt.nodes.new("ShaderNodeNormalMap")
        nmap.inputs["Strength"].default_value = normal_strength
        nt.links.new(tex_n.outputs["Color"], nmap.inputs["Color"])
        nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])

        # ARM (R=AO, G=Roughness, B=Metallic)
        tex_m = nt.nodes.new("ShaderNodeTexImage")
        img_m = bpy.data.images.load(p_arm, check_existing=True)
        img_m.colorspace_settings.name = "Non-Color"
        tex_m.image = img_m
        sep = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(tex_m.outputs["Color"], sep.inputs["Color"])
        nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
        nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])

        # glTF Occlusion node so glTF exporter packs R channel as occlusionTexture
        occ_grp = nt.nodes.new("ShaderNodeGroup")
        grp = bpy.data.node_groups.get("glTF Material Output")
        if grp is None:
            grp = bpy.data.node_groups.new("glTF Material Output", "ShaderNodeTree")
            grp.interface.new_socket(name="Occlusion", in_out="INPUT", socket_type="NodeSocketFloat")
        occ_grp.node_tree = grp
        nt.links.new(sep.outputs["Red"], occ_grp.inputs["Occlusion"])

    return mat


def make_industrial_mats(tex):
    return {
        "brick": make_pbr_mat("tint_brick", tex["brick"], normal_strength=1.15),
        "stone": make_pbr_mat("ind_stone", tex["ind_stone"], normal_strength=1.0),
        "iron": make_pbr_mat("ind_iron_dark", tex["ind_iron"], normal_strength=0.95),
        "steel": make_pbr_mat("ind_steel_weathered", tex["ind_steel"], normal_strength=0.90),
        "slate": make_pbr_mat("ind_slate", tex["ind_slate"], normal_strength=1.0),
        "copper": make_pbr_mat("ind_copper", tex["ind_copper"], normal_strength=0.85),
        "wood": make_pbr_mat("ind_wood", tex["ind_wood"], normal_strength=0.85),
        "glass": make_pbr_mat("ind_window_glass", None, base_col=(0.14, 0.16, 0.19, 1.0),
                              metallic=0.12, roughness=0.09, coat=1.0, coat_rough=0.04,
                              emissive=(1.0, 0.72, 0.34), emissive_strength=0.32),
        "skylight": make_pbr_mat("ind_skylight_glass", None, base_col=(0.24, 0.30, 0.34, 1.0),
                                 metallic=0.10, roughness=0.12, coat=1.0, coat_rough=0.05,
                                 emissive=(1.0, 0.78, 0.44), emissive_strength=0.22),
        "glow": make_pbr_mat("ind_furnace_glow", None, base_col=(1.0, 0.62, 0.22, 1.0),
                             metallic=0.0, roughness=0.25, emissive=(1.0, 0.56, 0.18), emissive_strength=1.8),
    }


def make_scifi_mats(tex):
    return {
        "ceramic": make_pbr_mat("scifi_ceramic", tex["scifi_ceramic"], normal_strength=0.75),
        "titanium": make_pbr_mat("scifi_titanium", tex["scifi_titanium"], normal_strength=0.85),
        "trim": make_pbr_mat("scifi_trim", tex["scifi_trim"], normal_strength=0.65),
        "glass": make_pbr_mat("scifi_glass_curtain", None, base_col=(0.10, 0.17, 0.26, 1.0),
                              metallic=0.16, roughness=0.07, coat=1.0, coat_rough=0.03),
        "lobby": make_pbr_mat("scifi_lobby_warm", None, base_col=(0.28, 0.25, 0.20, 1.0),
                              metallic=0.10, roughness=0.08, coat=1.0, coat_rough=0.04,
                              emissive=(1.0, 0.86, 0.64), emissive_strength=0.55),
        "cyan": make_pbr_mat("scifi_cyan_trim", None, base_col=(0.68, 0.94, 1.0, 1.0),
                             metallic=0.1, roughness=0.20, emissive=(0.45, 0.88, 1.0), emissive_strength=1.5),
        "pad": make_pbr_mat("scifi_pad_deck", tex["scifi_pad"], normal_strength=0.85),
        "foliage": make_pbr_mat("scifi_foliage", tex["scifi_foliage"], normal_strength=0.95),
    }


# =============================================================================
# 3. BMESH ARCHITECTURAL PRIMITIVES
# =============================================================================
def b_box(cx, cy, cz, hx, hy, hz, bevel=0.0, segs=2):
    bm = bmesh.new()
    verts = []
    for sx in (-1.0, 1.0):
        for sy in (-1.0, 1.0):
            for sz in (-1.0, 1.0):
                verts.append(bm.verts.new(S(cx + sx * hx, cy + sy * hy, cz + sz * hz)))
    for fi in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
        bm.faces.new([verts[k] for k in fi])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=min(bevel, hx * 0.45, hy * 0.45, hz * 0.45),
                        offset_type="OFFSET", segments=segs, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def b_box_y(cx, y0, y1, cz, hx, hz, bevel=0.0, segs=2):
    return b_box(cx, 0.5 * (y0 + y1), cz, hx, 0.5 * (y1 - y0), hz, bevel=bevel, segs=segs)


def b_cyl(cx, y0, y1, cz, r0, r1=None, sides=16, phase=0.0, bevel=0.0, cap_bot=True, cap_top=True):
    if r1 is None:
        r1 = r0
    bm = bmesh.new()
    v0, v1 = [], []
    for i in range(sides):
        a = phase + 2.0 * math.pi * i / sides
        ca, sa = math.cos(a), math.sin(a)
        v0.append(bm.verts.new(S(cx + ca * r0, y0, cz + sa * r0)))
        v1.append(bm.verts.new(S(cx + ca * r1, y1, cz + sa * r1)))
    if cap_bot:
        bm.faces.new(list(reversed(v0)))
    if cap_top:
        bm.faces.new(v1)
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([v0[i], v0[j], v1[j], v1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0 and (cap_bot or cap_top):
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.72]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=2, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def b_ring(cx, y0, y1, cz, r_in, r_out, sides=24, phase=0.0):
    bm = bmesh.new()
    i0, i1, o0, o1 = [], [], [], []
    for k in range(sides):
        a = phase + 2.0 * math.pi * k / sides
        ca, sa = math.cos(a), math.sin(a)
        i0.append(bm.verts.new(S(cx + ca * r_in, y0, cz + sa * r_in)))
        i1.append(bm.verts.new(S(cx + ca * r_in, y1, cz + sa * r_in)))
        o0.append(bm.verts.new(S(cx + ca * r_out, y0, cz + sa * r_out)))
        o1.append(bm.verts.new(S(cx + ca * r_out, y1, cz + sa * r_out)))
    for k in range(sides):
        j = (k + 1) % sides
        bm.faces.new([o0[k], o0[j], o1[j], o1[k]])
        bm.faces.new([i0[j], i0[k], i1[k], i1[j]])
        bm.faces.new([o1[k], o1[j], i1[j], i1[k]])
        bm.faces.new([i0[k], i0[j], o0[j], o0[k]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def b_strut(p0, p1, radius, sides=12):
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    if d.length < 1e-4:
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


def b_beam(p0, p1, w, h):
    """Rectangular beam between 3D site points p0 and p1."""
    v0, v1 = Vector(p0), Vector(p1)
    d = v1 - v0
    if d.length < 1e-4:
        return bmesh.new()
    ax = d.normalized()
    ref = Vector((0, 1, 0)) if abs(ax.y) < 0.92 else Vector((1, 0, 0))
    u = ax.cross(ref).normalized() * (w * 0.5)
    v = u.normalized().cross(ax).normalized() * (h * 0.5)
    bm = bmesh.new()
    pts = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    r0 = [bm.verts.new(S(*(v0 + u * sx + v * sy))) for sx, sy in pts]
    r1 = [bm.verts.new(S(*(v1 + u * sx + v * sy))) for sx, sy in pts]
    bm.faces.new(list(reversed(r0)))
    bm.faces.new(r1)
    for i in range(4):
        j = (i + 1) % 4
        bm.faces.new([r0[i], r0[j], r1[j], r1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def oct_pts(hx, hz, cut):
    c = min(cut, hx * 0.62, hz * 0.62)
    return [
        (hx - c, hz), (hx, hz - c), (hx, -hz + c), (hx - c, -hz),
        (-hx + c, -hz), (-hx, -hz + c), (-hx, hz - c), (-hx + c, hz),
    ]


def b_loft(rings_pts, bevel=0.0, cap_bot=True, cap_top=True):
    bm = bmesh.new()
    v_rings = [[bm.verts.new(S(p[0], p[1], p[2])) for p in ring] for ring in rings_pts]
    n_r = len(v_rings)
    n_p = len(v_rings[0])
    if cap_bot:
        bm.faces.new(list(reversed(v_rings[0])))
    for k in range(n_r - 1):
        for i in range(n_p):
            j = (i + 1) % n_p
            bm.faces.new([v_rings[k][i], v_rings[k][j], v_rings[k + 1][j], v_rings[k + 1][i]])
    if cap_top:
        bm.faces.new(v_rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.80]
        if sharp:
            bmesh.ops.bevel(bm, geom=sharp, offset=bevel, offset_type="OFFSET",
                            segments=2, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def b_oct_prism(cx, y0, y1, cz, hx0, hz0, cut0, hx1=None, hz1=None, cut1=None, bevel=0.0):
    if hx1 is None:
        hx1, hz1, cut1 = hx0, hz0, cut0
    r0 = [(cx + x, y0, cz + z) for x, z in oct_pts(hx0, hz0, cut0)]
    r1 = [(cx + x, y1, cz + z) for x, z in oct_pts(hx1, hz1, cut1)]
    return b_loft([r0, r1], bevel=bevel)


def b_prism_extrude(pts_2d, z0, z1, axis="z"):
    """Extrude a 2D polygon along site Z (axis='z', pts=(x,y)) or site X (axis='x', pts=(z,y))."""
    bm = bmesh.new()
    if axis == "z":
        r0 = [bm.verts.new(S(x, y, z0)) for x, y in pts_2d]
        r1 = [bm.verts.new(S(x, y, z1)) for x, y in pts_2d]
    else:
        r0 = [bm.verts.new(S(z0, y, x)) for x, y in pts_2d]
        r1 = [bm.verts.new(S(z1, y, x)) for x, y in pts_2d]
    bm.faces.new(list(reversed(r0)))
    bm.faces.new(r1)
    n = len(pts_2d)
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new([r0[i], r0[j], r1[j], r1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def b_foliage_cluster(cx, cy, cz, rx, ry, rz, seed=1):
    """Organic multi-lobed sculpted botanical shrub/tree canopy."""
    rng = random.Random(seed)
    bm = bmesh.new()
    lobes = [(0.0, 0.0, 0.0, 1.0)]
    for _ in range(5):
        a = rng.uniform(0, 2.0 * math.pi)
        d = rng.uniform(0.32, 0.65)
        lobes.append((math.cos(a) * rx * d, rng.uniform(-0.15, 0.35) * ry, math.sin(a) * rz * d, rng.uniform(0.55, 0.82)))
    for lx, ly, lz, sc in lobes:
        sub = bmesh.new()
        bmesh.ops.create_icosphere(sub, subdivisions=2, radius=1.0)
        for v in sub.verts:
            p = v.co
            wob = 0.86 + 0.24 * math.sin(p.x * 3.7 + seed) * math.cos(p.y * 4.1 - seed)
            sx = cx + lx + p.x * rx * sc * wob
            sy = cy + ly + p.z * ry * sc * wob
            sz = cz + lz + p.y * rz * sc * wob
            v.co = S(sx, sy, sz)
        vmap = {v.index: bm.verts.new(v.co) for v in sub.verts}
        for f in sub.faces:
            try:
                bm.faces.new([vmap[v.index] for v in f.verts])
            except ValueError:
                pass
        sub.free()
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def merge_bms(bm_list):
    out = bmesh.new()
    for src in bm_list:
        vmap = {v.index: out.verts.new(v.co) for v in src.verts}
        for f in src.faces:
            try:
                out.faces.new([vmap[v.index] for v in f.verts])
            except ValueError:
                pass
        src.free()
    return out


# =============================================================================
# 4. FINALIZATION: BOX UV + COLOR_0 CURVATURE EDGE-WEAR & CAVITY AO + EXPORT
# =============================================================================
def finalize_obj(name, bm, mat, tile_m=4.0, smooth_deg=34.0, ground_ao_h=3.0,
                 wear_lift=0.10, soot_base=False, canopy_ao=False):
    """Triangulate, project world-scale box UVs, bake COLOR_0 curvature edge-wear + cavity AO."""
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    if smooth_deg > 0.0:
        cos_t = math.cos(math.radians(smooth_deg))
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < cos_t]
        if sharp:
            bmesh.ops.split_edges(bm, edges=sharp)
        bm.normal_update()

    uv_layer = bm.loops.layers.uv.verify()
    col_layer = bm.loops.layers.color.verify()

    # Per-vertex curvature edge-wear & cavity AO
    v_wear = {}
    v_cav = {}
    for v in bm.verts:
        faces = v.link_faces
        if not faces:
            v_wear[v.index] = 0.0
            v_cav[v.index] = 1.0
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
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.15)) if curv > 0.0005 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 10.0))
        v_wear[v.index] = max(angle_wear * 0.8, ridge_wear * 0.6)
        v_cav[v.index] = 1.0 - max(0.0, min(0.32, -curv * 12.0))

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            p = loop.vert.co  # Blender coords: p.z == site.y (height)
            if ax >= ay and ax >= az:
                u, vc = p.y / tile_m, p.z / tile_m
            elif ay >= ax and ay >= az:
                u, vc = p.x / tile_m, p.z / tile_m
            else:
                u, vc = p.x / tile_m, p.y / tile_m
            loop[uv_layer].uv = (u, vc)

            wear = v_wear.get(loop.vert.index, 0.0)
            ao = v_cav.get(loop.vert.index, 1.0)
            if ground_ao_h > 0.0 and p.z < ground_ao_h:
                ao *= 0.72 + 0.28 * max(0.0, min(1.0, p.z / ground_ao_h))
            if n.z < -0.45:
                ao *= 0.78

            if canopy_ao:
                # Subtle organic foliage brightness variation
                shade = max(0.62, min(1.0, 0.78 + 0.14 * n.z + 0.08 * math.sin(p.x * 1.7 + p.y * 2.1)))
                loop[col_layer] = (shade * 0.96, shade, shade * 0.92, 1.0)
            else:
                val = max(0.56, min(1.0, ao + wear * wear_lift))
                if soot_base and p.z < 5.0:
                    sf = 1.0 - 0.12 * max(0.0, 1.0 - p.z / 5.0)
                    loop[col_layer] = (val * sf, val * sf * 0.98, val * sf * 0.96, 1.0)
                else:
                    loop[col_layer] = (val, val, val, 1.0)

    bmesh.ops.triangulate(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(mat)
    use_smooth = smooth_deg > 0.0
    for poly in mesh.polygons:
        poly.use_smooth = use_smooth
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def emit_all(groups, specs, mats, root_name, soot_base=False):
    root = bpy.data.objects.new(root_name, None)
    bpy.context.collection.objects.link(root)
    objs = []
    for key, bms in groups.items():
        if not bms:
            continue
        tile_m, smooth_deg, wear_lift = specs[key]
        obj = finalize_obj(
            f"{root_name}_{key}", merge_bms(bms), mats[key],
            tile_m=tile_m, smooth_deg=smooth_deg,
            wear_lift=wear_lift,
            soot_base=(soot_base and key in ("brick", "stone", "iron", "steel")),
            canopy_ao=(key == "foliage"),
        )
        obj.parent = root
        objs.append(obj)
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
    tris = sum(len(o.data.polygons) for o in bpy.data.objects if o.type == "MESH")
    mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
    print(f"  -> {os.path.basename(out_path):30s} {tris:6d} tris  {mb:5.2f} MB")
    return tris


# =============================================================================
# 5. REUSABLE INDUSTRIAL ARCHITECTURAL DETAILS
# =============================================================================
def add_arched_window(g, cx, y0, z_face, w, h, normal_z=1, mullions_x=3, mullions_y=3):
    """Recessed arched multi-pane industrial window on a Z-facing wall (normal_z = +1 or -1)."""
    d = 0.28 * normal_z
    # Stone sill & keystone
    g["stone"].append(b_box_y(cx, y0 - 0.16, y0 + 0.04, z_face + d * 0.5, w * 0.56, 0.24, bevel=0.03))
    # Side jambs & brick arch segments
    r = w * 0.48
    y_spring = y0 + h - r
    g["stone"].append(b_box_y(cx - w * 0.50, y0, y_spring, z_face + d * 0.25, 0.12, 0.16))
    g["stone"].append(b_box_y(cx + w * 0.50, y0, y_spring, z_face + d * 0.25, 0.12, 0.16))
    # Segmented stone/brick arch ring
    segs = 7
    for i in range(segs):
        a0 = math.pi * i / segs
        a1 = math.pi * (i + 1) / segs
        p0 = (cx + math.cos(a0) * r, y_spring + math.sin(a0) * r, z_face + d * 0.35)
        p1 = (cx + math.cos(a1) * r, y_spring + math.sin(a1) * r, z_face + d * 0.35)
        g["stone"].append(b_beam(p0, p1, 0.22, 0.24))
    # Glass pane (rect + fanlight)
    g["glass"].append(b_box_y(cx, y0 + 0.04, y0 + h - 0.10, z_face + d * 0.10, w * 0.46, 0.06))
    # Iron mullions
    for ix in range(1, mullions_x):
        mx = cx - w * 0.46 + (w * 0.92) * ix / mullions_x
        g["iron"].append(b_box_y(mx, y0 + 0.04, y0 + h - 0.08, z_face + d * 0.22, 0.035, 0.05))
    for iy in range(1, mullions_y):
        my = y0 + (h - 0.15) * iy / mullions_y
        g["iron"].append(b_box_y(cx, my - 0.035, my + 0.035, z_face + d * 0.22, w * 0.46, 0.05))


def add_arched_window_x(g, x_face, y0, cz, w, h, normal_x=1, mullions_z=3, mullions_y=3):
    """Recessed arched multi-pane industrial window on an X-facing wall."""
    d = 0.28 * normal_x
    g["stone"].append(b_box_y(x_face + d * 0.5, y0 - 0.16, y0 + 0.04, cz, 0.24, w * 0.56, bevel=0.03))
    r = w * 0.48
    y_spring = y0 + h - r
    g["stone"].append(b_box_y(x_face + d * 0.25, y0, y_spring, cz - w * 0.50, 0.16, 0.12))
    g["stone"].append(b_box_y(x_face + d * 0.25, y0, y_spring, cz + w * 0.50, 0.16, 0.12))
    segs = 7
    for i in range(segs):
        a0 = math.pi * i / segs
        a1 = math.pi * (i + 1) / segs
        p0 = (x_face + d * 0.35, y_spring + math.sin(a0) * r, cz + math.cos(a0) * r)
        p1 = (x_face + d * 0.35, y_spring + math.sin(a1) * r, cz + math.cos(a1) * r)
        g["stone"].append(b_beam(p0, p1, 0.22, 0.24))
    g["glass"].append(b_box_y(x_face + d * 0.10, y0 + 0.04, y0 + h - 0.10, cz, 0.06, w * 0.46))
    for iz in range(1, mullions_z):
        mz = cz - w * 0.46 + (w * 0.92) * iz / mullions_z
        g["iron"].append(b_box_y(x_face + d * 0.22, y0 + 0.04, y0 + h - 0.08, mz, 0.05, 0.035))
    for iy in range(1, mullions_y):
        my = y0 + (h - 0.15) * iy / mullions_y
        g["iron"].append(b_box_y(x_face + d * 0.22, my - 0.035, my + 0.035, cz, 0.05, w * 0.46))


def add_fire_escape(g, x0, z_face, y_levels, width=5.6, normal_z=1):
    """External steel zig-zag fire escape with slatted balconies, brackets, railings & diagonal stairs."""
    d = normal_z
    depth = 1.45
    z_out = z_face + d * depth
    z_mid = z_face + d * (depth * 0.5)
    for idx, yl in enumerate(y_levels):
        # Platform deck & rim
        g["iron"].append(b_box_y(x0, yl - 0.08, yl + 0.04, z_mid, width * 0.5, depth * 0.5))
        # Diagonal wall support brackets
        for sx in (-1.0, 0.0, 1.0):
            bx = x0 + sx * (width * 0.44)
            g["iron"].append(b_strut((bx, yl - 1.15, z_face), (bx, yl - 0.06, z_out - d * 0.12), 0.065, sides=10))
        # Handrail top & mid bar + balusters
        g["iron"].append(b_box_y(x0, yl + 1.02, yl + 1.09, z_out, width * 0.5, 0.045))
        g["iron"].append(b_box_y(x0, yl + 0.52, yl + 0.57, z_out, width * 0.5, 0.035))
        for k in range(7):
            px = x0 - width * 0.48 + width * 0.96 * k / 6.0
            g["iron"].append(b_box_y(px, yl, yl + 1.08, z_out, 0.035, 0.035))
        # Side end rails
        for sx in (-1.0, 1.0):
            ex = x0 + sx * (width * 0.5)
            g["iron"].append(b_box_y(ex, yl + 1.02, yl + 1.09, z_mid, 0.045, depth * 0.5))
        # Diagonal stair flight to next level
        if idx + 1 < len(y_levels):
            yn = y_levels[idx + 1]
            sx0 = x0 - width * 0.36 if idx % 2 == 0 else x0 + width * 0.36
            sx1 = x0 + width * 0.36 if idx % 2 == 0 else x0 - width * 0.36
            for dz in (-0.30, 0.30):
                g["iron"].append(b_beam((sx0, yl + 0.05, z_mid + dz), (sx1, yn + 0.05, z_mid + dz), 0.08, 0.16))
                g["iron"].append(b_strut((sx0, yl + 1.05, z_mid + dz), (sx1, yn + 1.05, z_mid + dz), 0.04, sides=10))
            steps = 7
            for st in range(1, steps):
                t = st / steps
                g["iron"].append(b_box_y(sx0 + (sx1 - sx0) * t, yl + (yn - yl) * t, yl + (yn - yl) * t + 0.06, z_mid, 0.16, 0.32))


def add_smokestack(g, cx, cz, y_base, y_top, r_bot=3.1, r_top=1.55):
    """Tall banded octagonal brick smokestack with stone pedestal, iron hoops & corbelled crown."""
    # Square brick/stone pedestal
    ped_h = min(7.5, (y_top - y_base) * 0.18)
    g["stone"].append(b_box_y(cx, y_base, y_base + 1.6, cz, r_bot * 1.32, r_bot * 1.32, bevel=0.10))
    g["brick"].append(b_box_y(cx, y_base + 1.6, y_base + ped_h, cz, r_bot * 1.18, r_bot * 1.18, bevel=0.08))
    g["stone"].append(b_box_y(cx, y_base + ped_h - 0.45, y_base + ped_h + 0.25, cz, r_bot * 1.28, r_bot * 1.28, bevel=0.06))
    # Recessed firebox glow at pedestal base
    g["iron"].append(b_box_y(cx, y_base + 1.6, y_base + 4.0, cz + r_bot * 1.18, 1.35, 0.22))
    g["glow"].append(b_box_y(cx, y_base + 1.9, y_base + 3.5, cz + r_bot * 1.22, 0.95, 0.12))
    # Tapered 12-sided brick shaft
    g["brick"].append(b_cyl(cx, y_base + ped_h, y_top - 2.2, cz, r_bot, r_top, sides=12, bevel=0.04))
    # Iron tension bands up the shaft
    n_bands = 7
    for i in range(1, n_bands + 1):
        t = i / (n_bands + 1)
        yb = y_base + ped_h + (y_top - 2.2 - y_base - ped_h) * t
        rb = r_bot + (r_top - r_bot) * t
        g["iron"].append(b_cyl(cx, yb - 0.18, yb + 0.18, cz, rb + 0.11, rb + 0.11, sides=12))
    # Corbelled brick & stone crown cap
    g["brick"].append(b_cyl(cx, y_top - 2.2, y_top - 0.8, cz, r_top * 1.04, r_top * 1.26, sides=12))
    g["stone"].append(b_cyl(cx, y_top - 0.8, y_top, cz, r_top * 1.32, r_top * 1.28, sides=12, bevel=0.05))
    g["iron"].append(b_ring(cx, y_top - 0.1, y_top + 0.55, cz, r_top * 0.72, r_top * 0.96, sides=12))


def add_water_tower(g, cx, cz, y_base, leg_h=11.0, tank_r=3.2, tank_h=5.2):
    """Riveted iron water tower on a 4-legged cross-braced steel lattice trestle."""
    s_bot = tank_r * 1.05
    s_top = tank_r * 0.78
    legs_bot = [(cx + sx * s_bot, y_base, cz + sz * s_bot) for sx in (-1, 1) for sz in (-1, 1)]
    legs_top = [(cx + sx * s_top, y_base + leg_h, cz + sz * s_top) for sx in (-1, 1) for sz in (-1, 1)]
    # Concrete footings + 4 sloped legs
    for i in range(4):
        g["stone"].append(b_box_y(legs_bot[i][0], y_base, y_base + 0.8, legs_bot[i][2], 0.55, 0.55, bevel=0.04))
        g["iron"].append(b_strut(legs_bot[i], legs_top[i], 0.22, sides=14))
    # 2 tiers of horizontal + X-brace struts
    pairs = [(0, 1), (1, 3), (3, 2), (2, 0)]
    for tier in range(2):
        t0, t1 = tier * 0.5, (tier + 1) * 0.5
        for a, b in pairs:
            pa0 = Vector(legs_bot[a]).lerp(Vector(legs_top[a]), t0)
            pb0 = Vector(legs_bot[b]).lerp(Vector(legs_top[b]), t0)
            pa1 = Vector(legs_bot[a]).lerp(Vector(legs_top[a]), t1)
            pb1 = Vector(legs_bot[b]).lerp(Vector(legs_top[b]), t1)
            g["iron"].append(b_strut(pa1, pb1, 0.13, sides=10))
            g["iron"].append(b_strut(pa0, pb1, 0.09, sides=10))
            g["iron"].append(b_strut(pb0, pa1, 0.09, sides=10))
    # Central riser pipe
    g["iron"].append(b_cyl(cx, y_base, y_base + leg_h + 0.5, cz, 0.42, 0.42, sides=10))
    # Catwalk ring + riveted cylindrical tank + conical cap
    yt = y_base + leg_h
    g["iron"].append(b_ring(cx, yt - 0.15, yt + 0.12, cz, tank_r * 0.92, tank_r * 1.24, sides=16))
    g["iron"].append(b_ring(cx, yt + 0.95, yt + 1.05, cz, tank_r * 1.20, tank_r * 1.25, sides=16))
    for k in range(12):
        a = 2.0 * math.pi * k / 12
        g["iron"].append(b_strut((cx + math.cos(a) * tank_r * 1.22, yt, cz + math.sin(a) * tank_r * 1.22),
                                 (cx + math.cos(a) * tank_r * 1.22, yt + 1.05, cz + math.sin(a) * tank_r * 1.22), 0.04, sides=10))
    g["steel"].append(b_cyl(cx, yt, yt + tank_h, cz, tank_r, tank_r, sides=18, bevel=0.05))
    for band in (0.25, 0.50, 0.75):
        g["iron"].append(b_cyl(cx, yt + tank_h * band - 0.08, yt + tank_h * band + 0.08, cz, tank_r + 0.08, tank_r + 0.08, sides=18))
    g["slate"].append(b_cyl(cx, yt + tank_h, yt + tank_h + 2.4, cz, tank_r * 1.08, 0.12, sides=18))
    g["iron"].append(b_cyl(cx, yt + tank_h + 2.3, yt + tank_h + 3.6, cz, 0.09, 0.03, sides=14))


def add_sawtooth_roof(g, x0, x1, z0, z1, y_base, bays=3, bay_h=4.2):
    """Classic industrial north-light sawtooth roof with glass skylight bays & iron mullions."""
    dz = (z1 - z0) / bays
    for b in range(bays):
        zb0 = z0 + b * dz
        zb1 = zb0 + dz
        # Triangular brick gable end walls on X0 and X1
        tri = [(zb0, y_base), (zb1, y_base), (zb0 + dz * 0.22, y_base + bay_h)]
        g["brick"].append(b_prism_extrude(tri, x0, x0 + 0.65, axis="x"))
        g["brick"].append(b_prism_extrude(tri, x1 - 0.65, x1, axis="x"))
        # Sloped dark slate back roof
        p_ridge = (zb0 + dz * 0.22, y_base + bay_h)
        p_back = (zb1, y_base)
        roof_quad = [
            (p_ridge[0], p_ridge[1] + 0.22),
            (p_back[0], p_back[1] + 0.22),
            (p_back[0], p_back[1] - 0.15),
            (p_ridge[0], p_ridge[1] - 0.15),
        ]
        g["slate"].append(b_prism_extrude(roof_quad, x0 - 0.35, x1 + 0.35, axis="x"))
        # Steep glazed skylight face
        p_front = (zb0, y_base)
        glass_quad = [
            (p_front[0] + 0.10, p_front[1]),
            (p_ridge[0] + 0.10, p_ridge[1]),
            (p_ridge[0] - 0.08, p_ridge[1]),
            (p_front[0] - 0.08, p_front[1]),
        ]
        g["skylight"].append(b_prism_extrude(glass_quad, x0 + 0.65, x1 - 0.65, axis="x"))
        # Iron skylight mullions across the span
        for m in range(7):
            mx = x0 + 0.8 + (x1 - x0 - 1.6) * m / 6.0
            g["iron"].append(b_beam((mx, y_base, zb0), (mx, y_base + bay_h, zb0 + dz * 0.22), 0.14, 0.22))


def add_gantry_crane(g, x0, x1, cz, y_base, height=12.5, span_z=6.0):
    """External steel overhead gantry crane with A-frame legs, box girder & hoist trolley."""
    for ex in (x0, x1):
        g["steel"].append(b_strut((ex, y_base, cz - span_z * 0.48), (ex, y_base + height, cz - span_z * 0.12), 0.28, sides=14))
        g["steel"].append(b_strut((ex, y_base, cz + span_z * 0.48), (ex, y_base + height, cz + span_z * 0.12), 0.28, sides=14))
        g["iron"].append(b_strut((ex, y_base + height * 0.48, cz - span_z * 0.32), (ex, y_base + height * 0.48, cz + span_z * 0.32), 0.16, sides=10))
        g["iron"].append(b_strut((ex, y_base + height * 0.88, cz - span_z * 0.18), (ex, y_base + height * 0.88, cz + span_z * 0.18), 0.16, sides=10))
    # Twin overhead I-beam bridge girders
    for sz in (-0.42, 0.42):
        g["steel"].append(b_box_y(0.5 * (x0 + x1), y_base + height - 0.55, y_base + height + 0.55, cz + sz, abs(x1 - x0) * 0.54, 0.18, bevel=0.03))
    # Trolley carriage + hook cables
    tx = x0 + (x1 - x0) * 0.38
    g["iron"].append(b_box_y(tx, y_base + height + 0.45, y_base + height + 1.45, cz, 1.4, 0.85, bevel=0.05))
    g["iron"].append(b_strut((tx - 0.35, y_base + height + 0.4, cz), (tx - 0.35, y_base + height * 0.42, cz), 0.05, sides=10))
    g["iron"].append(b_strut((tx + 0.35, y_base + height + 0.4, cz), (tx + 0.35, y_base + height * 0.42, cz), 0.05, sides=10))
    g["iron"].append(b_box_y(tx, y_base + height * 0.36, y_base + height * 0.44, cz, 0.65, 0.35, bevel=0.04))


def add_coal_hopper(g, cx, cz, y_base, w=4.8, d=4.2, h=7.8):
    """Elevated riveted steel coal/ore hopper bin on 4 steel legs."""
    leg_h = h * 0.46
    for sx in (-1, 1):
        for sz in (-1, 1):
            g["iron"].append(b_box_y(cx + sx * w * 0.42, y_base, y_base + leg_h + 0.4, cz + sz * d * 0.42, 0.22, 0.22))
    # Tapered funnel + upper bin
    r0 = [(cx + sx * w * 0.16, y_base + leg_h * 0.65, cz + sz * d * 0.16) for sx, sz in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    r1 = [(cx + sx * w * 0.50, y_base + leg_h + 1.2, cz + sz * d * 0.50) for sx, sz in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    r2 = [(cx + sx * w * 0.50, y_base + h, cz + sz * d * 0.50) for sx, sz in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    g["steel"].append(b_loft([r0, r1, r2], bevel=0.04))
    g["iron"].append(b_box_y(cx, y_base + h - 0.18, y_base + h + 0.18, cz, w * 0.54, d * 0.54))


# =============================================================================
# 6. INDUSTRIAL PACK (6 HERO BUILDINGS)
# =============================================================================
IND_SPECS = {
    "brick": (4.2, 0.0, 0.10),
    "stone": (3.8, 28.0, 0.12),
    "iron": (2.8, 36.0, 0.14),
    "steel": (3.2, 34.0, 0.12),
    "slate": (3.6, 26.0, 0.08),
    "copper": (3.0, 40.0, 0.12),
    "wood": (2.4, 24.0, 0.08),
    "glass": (3.0, 0.0, 0.04),
    "skylight": (3.0, 0.0, 0.04),
    "glow": (2.0, 0.0, 0.0),
}



def add_cornice_corbels(g, cx, cz, y_top, hx, hz, count_x=10, count_z=8):
    for i in range(count_x):
        x = cx - hx + 2.0 * hx * (i + 0.5) / count_x
        for sz in (-1.0, 1.0):
            g["stone"].append(b_box_y(x, y_top - 0.65, y_top, cz + sz * (hz + 0.28), 0.22, 0.30, bevel=0.03))
    for i in range(count_z):
        z = cz - hz + 2.0 * hz * (i + 0.5) / count_z
        for sx in (-1.0, 1.0):
            g["stone"].append(b_box_y(cx + sx * (hx + 0.28), y_top - 0.65, y_top, z, 0.30, 0.22, bevel=0.03))


def add_roof_vent(g, cx, cz, y_base, r=0.85, h=2.4):
    g["steel"].append(b_cyl(cx, y_base, y_base + h * 0.65, cz, r * 0.62, r * 0.56, sides=16, bevel=0.03))
    g["iron"].append(b_ring(cx, y_base + h * 0.62, y_base + h * 0.72, cz, r * 0.55, r * 0.92, sides=16))
    g["steel"].append(b_cyl(cx, y_base + h * 0.70, y_base + h, cz, r * 1.02, 0.12, sides=16))

def new_ind_groups():
    return {k: [] for k in IND_SPECS}


def build_industrial_factory(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Main foundry hall (-17..11, z=-14..10, y=0..16)
    g["stone"].append(b_box_y(-3.0, 0.0, 2.2, -2.0, 14.4, 12.4, bevel=0.08))
    g["brick"].append(b_box_y(-3.0, 2.2, 16.0, -2.0, 14.0, 12.0, bevel=0.06))
    g["stone"].append(b_box_y(-3.0, 15.6, 16.4, -2.0, 14.5, 12.5, bevel=0.06))
    # Brick pilasters along front & back
    for i in range(6):
        px = -16.2 + i * 5.28
        for sz in (-14.1, 10.1):
            g["brick"].append(b_box_y(px, 2.0, 16.1, sz, 0.55, 0.42, bevel=0.04))
            g["stone"].append(b_box_y(px, 15.5, 16.3, sz, 0.68, 0.52, bevel=0.04))
    # Arched multi-pane factory windows (2 stories on front & back)
    for i in range(5):
        wx = -13.56 + i * 5.28
        for sz, nz in ((10.0, 1), (-14.0, -1)):
            add_arched_window(g, wx, 3.2, sz, 3.1, 4.8, normal_z=nz, mullions_x=3, mullions_y=3)
            add_arched_window(g, wx, 9.4, sz, 3.1, 4.8, normal_z=nz, mullions_x=3, mullions_y=3)
    # West gable windows
    for wz in (-9.5, -2.0, 5.5):
        add_arched_window_x(g, -17.0, 3.2, wz, 3.2, 5.2, normal_x=-1, mullions_z=3, mullions_y=3)
        add_arched_window_x(g, -17.0, 9.6, wz, 3.2, 4.6, normal_x=-1, mullions_z=3, mullions_y=3)
    # 3-bay sawtooth north-light glass skylights
    add_sawtooth_roof(g, -17.0, 11.0, -14.0, 10.0, 16.3, bays=3, bay_h=4.6)
    # Attached boiler house on east side (11..19, z=-6..8, y=0..11)
    g["stone"].append(b_box_y(15.0, 0.0, 1.8, 1.0, 4.3, 7.3, bevel=0.06))
    g["brick"].append(b_box_y(15.0, 1.8, 11.0, 1.0, 4.0, 7.0, bevel=0.05))
    g["slate"].append(b_box_y(15.0, 11.0, 11.6, 1.0, 4.3, 7.3, bevel=0.05))
    add_arched_window_x(g, 19.0, 3.0, -2.5, 2.8, 5.2, normal_x=1, mullions_z=3, mullions_y=3)
    add_arched_window_x(g, 19.0, 3.0, 4.5, 2.8, 5.2, normal_x=1, mullions_z=3, mullions_y=3)
    # Tall banded brick smokestack (height 46m)
    add_smokestack(g, 15.2, -11.5, 0.0, 46.5, r_bot=3.1, r_top=1.55)
    # Riveted iron water tower on steel trestle (south-east corner)
    add_water_tower(g, 14.5, 13.0, 0.0, leg_h=12.5, tank_r=3.0, tank_h=5.0)
    # Overhead gantry crane in south loading yard
    add_gantry_crane(g, -15.5, 4.5, 13.8, 0.0, height=11.5, span_z=5.2)
    # Coal hopper & external steam pipes
    add_coal_hopper(g, 7.8, 13.5, 0.0, w=4.4, d=3.8, h=7.5)
    for py in (6.5, 8.2):
        g["iron"].append(b_strut((11.0, py, -11.5), (15.0, py, -11.5), 0.42, sides=10))
        g["iron"].append(b_strut((11.0, py, -3.5), (15.0, py, -3.5), 0.34, sides=10))
    # External steel fire escape on front-west bay
    add_fire_escape(g, -11.0, 10.0, [4.0, 9.5, 14.5], width=5.2, normal_z=1)

    add_cornice_corbels(g, -3.0, -2.0, 15.6, 14.0, 12.0, count_x=14, count_z=12)
    for vx in (-12.0, -4.0, 4.0):
        add_roof_vent(g, vx, 7.2, 16.3, r=0.85, h=2.6)
    add_roof_vent(g, 15.0, -2.5, 11.6, r=0.95, h=2.8)
    add_roof_vent(g, 15.0, 4.5, 11.6, r=0.95, h=2.8)
    # Bolted steam pipe flanges & vertical collector pipes
    for px in (-14.5, -7.5, -0.5, 6.5):
        g["iron"].append(b_cyl(px, 2.2, 16.2, -14.35, 0.16, 0.16, sides=10))
        for fy in (5.0, 9.0, 13.0):
            g["iron"].append(b_cyl(px, fy - 0.1, fy + 0.1, -14.35, 0.26, 0.26, sides=10))
    emit_all(g, IND_SPECS, mats, "industrial_factory", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_factory.glb"))


def build_industrial_warehouse(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Heavy granite loading dock plinth (38 x 30 m)
    g["stone"].append(b_box_y(0.0, 0.0, 2.0, 0.0, 19.2, 15.2, bevel=0.08))
    # Main 4-story brick warehouse block (36 x 26 x 22 m)
    g["brick"].append(b_box_y(0.0, 2.0, 22.0, 0.0, 18.0, 13.0, bevel=0.06))
    # Stone belt courses & corbelled cornice
    for yb in (7.0, 12.2, 17.4, 21.8):
        g["stone"].append(b_box_y(0.0, yb - 0.25, yb + 0.25, 0.0, 18.4, 13.4, bevel=0.04))
    # Brick pilasters
    for i in range(7):
        px = -17.4 + i * 5.8
        for sz in (-13.1, 13.1):
            g["brick"].append(b_box_y(px, 2.0, 22.2, sz, 0.52, 0.38, bevel=0.04))
    # Ground-floor arched freight bays + corrugated iron canopies + wooden crates
    for i in range(5):
        fx = -14.5 + i * 7.25
        g["iron"].append(b_box_y(fx, 2.0, 6.2, 13.05, 1.85, 0.22))
        g["wood"].append(b_box_y(fx, 2.1, 5.8, 12.95, 1.65, 0.16))
        # Corrugated awning canopy
        g["steel"].append(b_beam((fx - 2.2, 6.6, 13.0), (fx - 2.2, 5.8, 15.3), 0.18, 0.18))
        g["steel"].append(b_beam((fx + 2.2, 6.6, 13.0), (fx + 2.2, 5.8, 15.3), 0.18, 0.18))
        g["steel"].append(b_prism_extrude([(13.0, 6.65), (15.4, 5.85), (15.4, 5.68), (13.0, 6.48)], fx - 2.35, fx + 2.35, axis="x"))
        if i % 2 == 0:
            g["wood"].append(b_box_y(fx - 0.8, 2.0, 3.3, 14.2, 0.72, 0.65, bevel=0.03))
            g["wood"].append(b_box_y(fx + 0.7, 2.0, 3.0, 14.3, 0.55, 0.55, bevel=0.03))
    # Upper-floor multi-pane arched windows
    for fl in (8.0, 13.2, 18.2):
        for i in range(6):
            wx = -14.5 + i * 5.8
            for sz, nz in ((13.0, 1), (-13.0, -1)):
                add_arched_window(g, wx, fl, sz, 2.8, 3.4, normal_z=nz, mullions_x=3, mullions_y=2)
        for wz in (-8.5, -2.8, 2.8, 8.5):
            for sx, nx in ((-18.0, -1), (18.0, 1)):
                add_arched_window_x(g, sx, fl, wz, 2.6, 3.4, normal_x=nx, mullions_z=3, mullions_y=2)
    # Pitched slate roof + brick gable parapets + clerestory monitor
    gable = [(-13.2, 22.0), (13.2, 22.0), (0.0, 28.0)]
    g["brick"].append(b_prism_extrude(gable, -18.2, -17.3, axis="x"))
    g["brick"].append(b_prism_extrude(gable, 17.3, 18.2, axis="x"))
    for sgn in (-1.0, 1.0):
        q = [(0.0, 28.25), (sgn * 13.7, 22.0), (sgn * 13.7, 21.6), (0.0, 27.85)]
        g["slate"].append(b_prism_extrude(q, -18.4, 18.4, axis="x"))
    # Clerestory roof monitor
    g["iron"].append(b_box_y(0.0, 27.0, 29.8, 0.0, 12.5, 2.8))
    g["skylight"].append(b_box_y(0.0, 27.4, 29.4, 2.85, 12.2, 0.08))
    g["skylight"].append(b_box_y(0.0, 27.4, 29.4, -2.85, 12.2, 0.08))
    g["slate"].append(b_box_y(0.0, 29.8, 30.5, 0.0, 13.0, 3.3, bevel=0.06))
    # Projecting gable hoist beam + crane pulley on east facade
    g["iron"].append(b_box_y(19.6, 25.4, 26.0, 0.0, 2.8, 0.28, bevel=0.04))
    g["iron"].append(b_strut((18.0, 22.6, 0.0), (21.6, 25.5, 0.0), 0.16, sides=10))
    g["iron"].append(b_strut((21.4, 25.5, 0.0), (21.4, 16.0, 0.0), 0.05, sides=10))
    g["iron"].append(b_box_y(21.4, 15.2, 16.1, 0.0, 0.55, 0.55, bevel=0.04))
    # External fire escape on rear facade
    add_fire_escape(g, 8.7, -13.0, [7.2, 12.4, 17.6], width=5.6, normal_z=-1)

    add_cornice_corbels(g, 0.0, 0.0, 21.8, 18.0, 13.0, count_x=16, count_z=12)
    for vx in (-9.0, -3.0, 3.0, 9.0):
        add_roof_vent(g, vx, 0.0, 30.5, r=0.75, h=2.2)
    emit_all(g, IND_SPECS, mats, "industrial_warehouse", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_warehouse.glb"))


def build_industrial_office(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Grand rusticated stone podium (30 x 28 x 11 m)
    g["stone"].append(b_box_y(0.0, 0.0, 11.0, 0.0, 15.0, 14.0, bevel=0.10))
    g["stone"].append(b_box_y(0.0, 10.6, 11.8, 0.0, 15.6, 14.6, bevel=0.08))
    # Grand arched entrance portico on south facade
    g["stone"].append(b_box_y(0.0, 0.0, 10.8, 14.5, 5.2, 1.2, bevel=0.08))
    g["glass"].append(b_box_y(0.0, 0.8, 7.6, 15.5, 3.2, 0.15))
    g["iron"].append(b_box_y(0.0, 7.6, 8.2, 15.8, 4.4, 1.4, bevel=0.05))
    # Main red-brick & stone guild tower shaft (26 x 24 x 42 m, y=11..44)
    g["brick"].append(b_box_y(0.0, 11.4, 44.0, 0.0, 13.0, 12.0, bevel=0.08))
    # Corner stone quoins & belt courses
    for sx in (-13.0, 13.0):
        for sz in (-12.0, 12.0):
            g["stone"].append(b_box_y(sx, 11.4, 44.2, sz, 0.85, 0.85, bevel=0.05))
    for yb in (18.0, 26.0, 34.0, 42.6, 44.0):
        g["stone"].append(b_box_y(0.0, yb - 0.35, yb + 0.35, 0.0, 13.6, 12.6, bevel=0.06))
    # 5 stories of arched windows on all 4 faces
    for fl in (12.8, 19.2, 27.2, 35.2):
        for wx in (-8.2, -2.75, 2.75, 8.2):
            for sz, nz in ((12.0, 1), (-12.0, -1)):
                add_arched_window(g, wx, fl, sz, 2.8, 4.2, normal_z=nz, mullions_x=2, mullions_y=3)
        for wz in (-7.5, -2.5, 2.5, 7.5):
            for sx, nx in ((-13.0, -1), (13.0, 1)):
                add_arched_window_x(g, sx, fl, wz, 2.6, 4.2, normal_x=nx, mullions_z=2, mullions_y=3)
    # Stepped slate mansard roof (y=44..50)
    g["slate"].append(b_oct_prism(0.0, 44.0, 50.0, 0.0, 13.2, 12.2, 1.8, 9.2, 8.6, 1.4, bevel=0.08))
    # Verdigris-copper & stone clocktower cupola (y=50..62)
    g["stone"].append(b_box_y(0.0, 50.0, 56.5, 0.0, 5.2, 5.2, bevel=0.08))
    g["stone"].append(b_box_y(0.0, 56.2, 57.0, 0.0, 5.8, 5.8, bevel=0.06))
    # 4 illuminated clock faces
    for sz in (-5.28, 5.28):
        g["iron"].append(b_box_y(0.0, 51.4, 55.2, sz, 1.9, 0.14))
        g["glow"].append(b_box_y(0.0, 51.7, 54.9, sz * 1.015, 1.55, 0.08))
    for sx in (-5.28, 5.28):
        g["iron"].append(b_box_y(sx, 51.4, 55.2, 0.0, 0.14, 1.9))
        g["glow"].append(b_box_y(sx * 1.015, 51.7, 54.9, 0.0, 0.08, 1.55))
    # Copper dome + lantern + spire finial (y=57..64)
    g["copper"].append(b_cyl(0.0, 57.0, 60.4, 0.0, 4.6, 2.4, sides=16, bevel=0.06))
    g["copper"].append(b_cyl(0.0, 60.4, 62.6, 0.0, 2.4, 0.35, sides=16))
    g["iron"].append(b_cyl(0.0, 62.5, 65.5, 0.0, 0.14, 0.04, sides=14))

    add_cornice_corbels(g, 0.0, 0.0, 44.0, 13.0, 12.0, count_x=14, count_z=12)
    add_cornice_corbels(g, 0.0, 0.0, 11.4, 15.0, 14.0, count_x=14, count_z=12)
    # Rooftop balustrade around cupola gallery
    for k in range(20):
        a = 2.0 * math.pi * k / 20
        bx, bz = math.cos(a) * 7.8, math.sin(a) * 7.4
        g["iron"].append(b_cyl(bx, 50.0, 51.3, bz, 0.08, 0.08, sides=8))
    g["iron"].append(b_ring(0.0, 51.2, 51.4, 0.0, 7.5, 7.9, sides=24))
    emit_all(g, IND_SPECS, mats, "industrial_office", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_office.glb"))


def build_industrial_apartment(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Ground-floor stone storefront arcade (36 x 24 x 5.2 m)
    g["stone"].append(b_box_y(0.0, 0.0, 5.2, 0.0, 18.0, 12.0, bevel=0.08))
    g["stone"].append(b_box_y(0.0, 5.0, 5.6, 0.0, 18.4, 12.4, bevel=0.05))
    # Storefront windows & iron awnings on front
    for i in range(5):
        sx = -13.6 + i * 6.8
        g["glass"].append(b_box_y(sx, 0.8, 4.2, 12.05, 2.3, 0.12))
        g["iron"].append(b_box_y(sx, 4.2, 4.5, 12.2, 2.5, 0.3))
        g["wood"].append(b_prism_extrude([(12.0, 4.5), (13.6, 3.7), (13.6, 3.55), (12.0, 4.35)], sx - 2.4, sx + 2.4, axis="x"))
    # 4 upper stories of weathered red-brick tenement (y=5.4..25.4)
    g["brick"].append(b_box_y(0.0, 5.4, 25.4, 0.0, 17.8, 11.8, bevel=0.06))
    # Corbelled brick & stone roofline cornice
    g["stone"].append(b_box_y(0.0, 24.8, 25.8, 0.0, 18.5, 12.5, bevel=0.06))
    g["brick"].append(b_box_y(0.0, 25.8, 26.9, 0.0, 18.1, 12.1, bevel=0.04))
    # Multi-pane windows across 4 upper floors
    for fl in (6.6, 11.4, 16.2, 21.0):
        for i in range(6):
            wx = -14.0 + i * 5.6
            for sz, nz in ((11.8, 1), (-11.8, -1)):
                add_arched_window(g, wx, fl, sz, 2.3, 3.2, normal_z=nz, mullions_x=2, mullions_y=2)
        for wz in (-7.2, -2.4, 2.4, 7.2):
            for sx, nx in ((-17.8, -1), (17.8, 1)):
                add_arched_window_x(g, sx, fl, wz, 2.2, 3.2, normal_x=nx, mullions_z=2, mullions_y=2)
    # Twin zig-zag external iron fire escapes on front & rear
    add_fire_escape(g, -8.4, 11.8, [6.2, 11.0, 15.8, 20.6], width=5.2, normal_z=1)
    add_fire_escape(g, 8.4, 11.8, [6.2, 11.0, 15.8, 20.6], width=5.2, normal_z=1)
    add_fire_escape(g, 0.0, -11.8, [6.2, 11.0, 15.8, 20.6], width=5.6, normal_z=-1)
    # Sloped slate mansard crown + rooftop brick chimneys + rooftop wooden water tank
    g["slate"].append(b_oct_prism(0.0, 26.6, 29.4, 0.0, 17.6, 11.6, 0.8, 15.2, 9.6, 0.6, bevel=0.05))
    for cx in (-11.5, 0.0, 11.5):
        g["brick"].append(b_box_y(cx, 28.5, 31.4, -5.5, 1.1, 0.85, bevel=0.04))
        g["stone"].append(b_box_y(cx, 31.2, 31.6, -5.5, 1.25, 1.0))
    # Rooftop timber water barrel on steel frame
    for sx in (-1.2, 1.2):
        for sz in (-1.2, 1.2):
            g["iron"].append(b_box_y(9.5 + sx, 28.8, 30.8, 4.0 + sz, 0.14, 0.14))
    g["wood"].append(b_cyl(9.5, 30.8, 33.8, 4.0, 1.85, 1.80, sides=14))
    g["iron"].append(b_cyl(9.5, 31.6, 31.72, 4.0, 1.90, 1.90, sides=14))
    g["iron"].append(b_cyl(9.5, 32.9, 33.02, 4.0, 1.88, 1.88, sides=14))
    g["slate"].append(b_cyl(9.5, 33.8, 35.1, 4.0, 2.0, 0.12, sides=14))

    emit_all(g, IND_SPECS, mats, "industrial_apartment", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_apartment.glb"))


def build_industrial_station(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Brick headhouse on south side (42 x 10 x 19 m, z=7..17)
    g["stone"].append(b_box_y(0.0, 0.0, 2.2, 12.0, 21.4, 5.4, bevel=0.08))
    g["brick"].append(b_box_y(0.0, 2.2, 18.5, 12.0, 21.0, 5.0, bevel=0.06))
    g["stone"].append(b_box_y(0.0, 18.2, 19.0, 12.0, 21.5, 5.5, bevel=0.06))
    # Central pediment clock gable + flanking corner turrets
    ped = [(-8.0, 18.8), (8.0, 18.8), (0.0, 26.5)]
    g["brick"].append(b_prism_extrude(ped, 11.2, 17.2, axis="z"))
    g["iron"].append(b_cyl(0.0, 21.4, 21.6, 17.3, 1.8, 1.8, sides=14))
    g["glow"].append(b_box_y(0.0, 20.6, 23.0, 17.35, 1.2, 0.10))
    for sx in (-19.2, 19.2):
        g["brick"].append(b_box_y(sx, 2.0, 25.5, 12.0, 2.8, 3.2, bevel=0.06))
        g["copper"].append(b_cyl(sx, 25.5, 32.5, 12.0, 2.9, 0.2, sides=14))
    # Grand arched entrance + headhouse windows
    add_arched_window(g, 0.0, 2.2, 17.0, 7.2, 11.0, normal_z=1, mullions_x=5, mullions_y=4)
    for wx in (-12.5, -7.2, 7.2, 12.5):
        add_arched_window(g, wx, 3.0, 17.0, 3.2, 5.4, normal_z=1, mullions_x=3, mullions_y=3)
        add_arched_window(g, wx, 10.6, 17.0, 3.2, 5.0, normal_z=1, mullions_x=3, mullions_y=3)
    # Sweeping barrel-vaulted riveted iron & glass train shed (z=-15..7, x=-19..19)
    # Side brick arcade walls
    for sx in (-19.0, 19.0):
        g["stone"].append(b_box_y(sx, 0.0, 2.0, -4.0, 1.2, 11.2, bevel=0.05))
        g["brick"].append(b_box_y(sx, 2.0, 13.5, -4.0, 1.0, 11.0, bevel=0.05))
        for wz in (-11.5, -6.5, -1.5, 3.5):
            add_arched_window_x(g, sx + (1.0 if sx > 0 else -1.0), 3.4, wz, 3.2, 7.2, normal_x=(1 if sx > 0 else -1), mullions_z=3, mullions_y=3)
    # Arched steel ribs & glazed barrel vault (8 arch ribs)
    arch_segs = 14
    r_arch = 19.0
    y_spring = 13.0
    z_ribs = [-14.5 + k * (21.5 / 7.0) for k in range(8)]
    for zr in z_ribs:
        for i in range(arch_segs):
            a0 = math.pi * i / arch_segs
            a1 = math.pi * (i + 1) / arch_segs
            p0 = (math.cos(a0) * r_arch, y_spring + math.sin(a0) * 14.5, zr)
            p1 = (math.cos(a1) * r_arch, y_spring + math.sin(a1) * 14.5, zr)
            g["iron"].append(b_beam(p0, p1, 0.48, 0.82))
    # Glazed vault skin + longitudinal purlins
    for i in range(arch_segs):
        a0 = math.pi * i / arch_segs
        a1 = math.pi * (i + 1) / arch_segs
        x0, y0 = math.cos(a0) * r_arch, y_spring + math.sin(a0) * 14.5
        x1, y1 = math.cos(a1) * r_arch, y_spring + math.sin(a1) * 14.5
        mat_k = "skylight" if 3 <= i <= arch_segs - 4 else "slate"
        q = [(x0, y0 + 0.16), (x1, y1 + 0.16), (x1, y1 - 0.12), (x0, y0 - 0.12)]
        g[mat_k].append(b_prism_extrude(q, -14.8, 7.2, axis="z"))
        if i % 2 == 0:
            g["iron"].append(b_beam((x0, y0, -14.8), (x0, y0, 7.2), 0.24, 0.24))
    # Clerestory ridge lantern
    g["iron"].append(b_box_y(0.0, 27.4, 29.6, -3.8, 3.0, 11.0))
    g["skylight"].append(b_box_y(0.0, 27.8, 29.2, -3.8, 3.12, 10.6))
    g["slate"].append(b_box_y(0.0, 29.6, 30.2, -3.8, 3.6, 11.4, bevel=0.05))
    # Rear glazed arch screen + platform curbs & warm station lamps
    g["stone"].append(b_box_y(-11.0, 0.0, 1.1, -4.0, 4.2, 11.5))
    g["stone"].append(b_box_y(11.0, 0.0, 1.1, -4.0, 4.2, 11.5))
    for lx in (-10.0, 10.0):
        for lz in (-10.0, -3.0, 4.0):
            g["iron"].append(b_cyl(lx, 1.1, 5.2, lz, 0.12, 0.09, sides=14))
            g["glow"].append(b_cyl(lx, 5.2, 5.8, lz, 0.28, 0.22, sides=14))

    add_cornice_corbels(g, 0.0, 12.0, 18.5, 21.0, 5.0, count_x=18, count_z=6)
    # Cross-bracing tension tie rods & radial spandrel rings across the 8 vaulted train shed ribs
    for zr in z_ribs:
        g["iron"].append(b_strut((-18.2, 13.4, zr), (18.2, 13.4, zr), 0.14, sides=10))
        for kx in (-12.0, -6.0, 0.0, 6.0, 12.0):
            yh = 13.0 + math.sqrt(max(0.0, 1.0 - (kx / 19.0) ** 2)) * 14.5
            g["iron"].append(b_strut((kx, 13.4, zr), (kx, yh - 0.3, zr), 0.11, sides=8))
    for vx in (-10.0, 0.0, 10.0):
        add_roof_vent(g, vx, -3.8, 30.2, r=0.85, h=2.4)
    emit_all(g, IND_SPECS, mats, "industrial_station", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_station.glb"))


def build_industrial_gasometer(tex, out_dir):
    reset_scene()
    mats = make_industrial_mats(tex)
    g = new_ind_groups()
    # Heavy circular brick & stone masonry foundation ring (r=16.5, y=0..4.5)
    g["stone"].append(b_cyl(0.0, 0.0, 1.4, 0.0, 17.2, 17.0, sides=24, bevel=0.06))
    g["brick"].append(b_cyl(0.0, 1.4, 4.6, 0.0, 16.6, 16.6, sides=24, bevel=0.05))
    g["stone"].append(b_cyl(0.0, 4.4, 5.0, 0.0, 17.0, 17.0, sides=24, bevel=0.05))
    # Telescoping riveted iron gas bell (3 stepped lifts + shallow domed crown)
    g["steel"].append(b_cyl(0.0, 4.8, 12.2, 0.0, 14.4, 14.4, sides=28, bevel=0.05))
    g["steel"].append(b_cyl(0.0, 12.0, 19.6, 0.0, 13.7, 13.7, sides=28, bevel=0.05))
    g["steel"].append(b_cyl(0.0, 19.4, 26.8, 0.0, 13.0, 13.0, sides=28, bevel=0.05))
    # Horizontal riveted seam hoops
    for yh, rh in ((8.5, 14.52), (12.2, 14.55), (15.8, 13.82), (19.6, 13.85), (23.2, 13.12), (26.8, 13.15)):
        g["iron"].append(b_cyl(0.0, yh - 0.14, yh + 0.14, 0.0, rh, rh, sides=28))
    # Domed top crown + relief cupola
    g["steel"].append(b_cyl(0.0, 26.8, 29.2, 0.0, 13.0, 8.2, sides=28))
    g["steel"].append(b_cyl(0.0, 29.2, 30.6, 0.0, 8.2, 2.2, sides=28))
    g["iron"].append(b_cyl(0.0, 30.4, 32.4, 0.0, 2.2, 1.8, sides=14, bevel=0.04))
    # Encircling 12-column riveted iron lattice guide frame (r=16.0, y=4.6..31.5)
    n_cols = 12
    r_frame = 15.9
    tiers = [4.8, 13.6, 22.4, 31.2]
    for k in range(n_cols):
        a = 2.0 * math.pi * k / n_cols
        an = 2.0 * math.pi * ((k + 1) % n_cols) / n_cols
        x0, z0 = math.cos(a) * r_frame, math.sin(a) * r_frame
        x1, z1 = math.cos(an) * r_frame, math.sin(an) * r_frame
        # Twin vertical lattice column chords
        dx, dz = -math.sin(a) * 0.35, math.cos(a) * 0.35
        g["iron"].append(b_strut((x0 - dx, 4.6, z0 - dz), (x0 - dx, 31.6, z0 - dz), 0.18, sides=10))
        g["iron"].append(b_strut((x0 + dx, 4.6, z0 + dz), (x0 + dx, 31.6, z0 + dz), 0.18, sides=10))
        g["iron"].append(b_cyl(x0, 31.4, 32.5, z0, 0.42, 0.25, sides=14))
        # Horizontal girders & X-bracing between adjacent columns on all 3 tiers
        for ti in range(len(tiers) - 1):
            ya, yb = tiers[ti], tiers[ti + 1]
            g["iron"].append(b_beam((x0, yb, z0), (x1, yb, z1), 0.28, 0.48))
            g["iron"].append(b_strut((x0, ya, z0), (x1, yb, z1), 0.11, sides=10))
            g["iron"].append(b_strut((x1, ya, z1), (x0, yb, z0), 0.11, sides=10))
    # Circular catwalk ring at mid-height
    g["iron"].append(b_ring(0.0, 13.4, 13.65, 0.0, r_frame - 0.85, r_frame + 0.85, sides=24))
    g["iron"].append(b_ring(0.0, 22.2, 22.45, 0.0, r_frame - 0.85, r_frame + 0.85, sides=24))
    # Adjoining brick valve-house & pressure pipes on +Z side
    g["brick"].append(b_box_y(0.0, 0.0, 6.2, 16.5, 4.2, 2.4, bevel=0.05))
    g["slate"].append(b_box_y(0.0, 6.2, 6.8, 16.5, 4.5, 2.7, bevel=0.04))
    add_arched_window(g, -2.0, 1.8, 18.9, 1.8, 2.8, normal_z=1, mullions_x=2, mullions_y=2)
    add_arched_window(g, 2.0, 1.8, 18.9, 1.8, 2.8, normal_z=1, mullions_x=2, mullions_y=2)

    # Lattice web rungs inside each of the 12 twin-chord vertical guide columns + spiral catwalk railings
    for k in range(n_cols):
        a = 2.0 * math.pi * k / n_cols
        x0, z0 = math.cos(a) * r_frame, math.sin(a) * r_frame
        dx, dz = -math.sin(a) * 0.35, math.cos(a) * 0.35
        for st in range(12):
            ya = 5.0 + st * 2.15
            yb = ya + 2.15
            g["iron"].append(b_strut((x0 - dx, ya, z0 - dz), (x0 + dx, yb, z0 + dz), 0.07, sides=8))
            g["iron"].append(b_strut((x0 + dx, ya, z0 + dz), (x0 - dx, yb, z0 - dz), 0.07, sides=8))
    for yc in (13.65, 22.45):
        g["iron"].append(b_ring(0.0, yc + 0.95, yc + 1.08, 0.0, r_frame + 0.72, r_frame + 0.85, sides=32))
        for k in range(36):
            a = 2.0 * math.pi * k / 36
            px, pz = math.cos(a) * (r_frame + 0.78), math.sin(a) * (r_frame + 0.78)
            g["iron"].append(b_cyl(px, yc, yc + 1.05, pz, 0.05, 0.05, sides=8))
    add_coal_hopper(g, -11.0, 14.5, 0.0, w=3.8, d=3.4, h=6.8)
    add_roof_vent(g, 0.0, 16.5, 6.8, r=0.72, h=2.0)
    emit_all(g, IND_SPECS, mats, "industrial_gasometer", soot_base=True)
    return export_glb(os.path.join(out_dir, "industrial_gasometer.glb"))


# =============================================================================
# 7. REUSABLE SCI-FI METROPOLIS ARCHITECTURAL DETAILS (ORBITAL CLEAN)
# =============================================================================
SCIFI_SPECS = {
    "ceramic": (5.0, 34.0, 0.10),
    "titanium": (3.8, 36.0, 0.14),
    "trim": (3.2, 36.0, 0.12),
    "glass": (4.0, 24.0, 0.04),
    "lobby": (4.0, 0.0, 0.04),
    "cyan": (2.0, 32.0, 0.0),
    "pad": (4.5, 24.0, 0.08),
    "foliage": (2.5, 48.0, 0.06),
}


def new_scifi_groups():
    return {k: [] for k in SCIFI_SPECS}


def add_scifi_sky_garden(g, cx, cz, y0, hx, hz, cut, seed=10):
    """Cantilevered ceramic balcony terrace with glass balustrade, cyan trim & lush botanical foliage."""
    # Cantilevered ceramic slab + titanium underside rib + cyan edge seam
    g["ceramic"].append(b_oct_prism(cx, y0, y0 + 0.65, cz, hx, hz, cut, hx + 0.35, hz + 0.35, cut, bevel=0.06))
    g["titanium"].append(b_oct_prism(cx, y0 - 0.35, y0, cz, hx * 0.88, hz * 0.88, cut * 0.9, hx, hz, cut))
    g["cyan"].append(b_oct_prism(cx, y0 + 0.22, y0 + 0.34, cz, hx + 0.22, hz + 0.22, cut, hx + 0.22, hz + 0.22, cut))
    # Glass perimeter balustrade
    pts = oct_pts(hx + 0.20, hz + 0.20, cut)
    for i in range(len(pts)):
        x0, z0 = pts[i]
        x1, z1 = pts[(i + 1) % len(pts)]
        g["trim"].append(b_beam((cx + x0, y0 + 1.65, cz + z0), (cx + x1, y0 + 1.65, cz + z1), 0.10, 0.10))
        g["trim"].append(b_strut((cx + x0, y0 + 0.65, cz + z0), (cx + x0, y0 + 1.65, cz + z0), 0.06, sides=10))
    # Sculpted botanical clusters around the terrace perimeter
    rng = random.Random(seed)
    n_trees = 14
    for k in range(n_trees):
        a = 2.0 * math.pi * k / n_trees + rng.uniform(-0.15, 0.15)
        tx = cx + math.cos(a) * (hx * 0.78)
        tz = cz + math.sin(a) * (hz * 0.78)
        r = rng.uniform(1.3, 2.2)
        g["foliage"].append(b_foliage_cluster(tx, y0 + 0.65 + r * 0.75, tz, r, r * 0.95, r, seed=seed + k * 7))


def add_scifi_landing_pad(g, cx, cz, y0, radius=7.5):
    """Elevated circular/octagonal rooftop VTOL landing pad with cyan ring & markings."""
    g["titanium"].append(b_cyl(cx, y0 - 0.8, y0, cz, radius * 0.85, radius * 1.04, sides=16))
    g["pad"].append(b_cyl(cx, y0, y0 + 0.38, cz, radius * 1.02, radius, sides=16, bevel=0.05))
    g["trim"].append(b_ring(cx, y0 + 0.38, y0 + 0.48, cz, radius * 0.72, radius * 0.80, sides=24))
    g["cyan"].append(b_ring(cx, y0 + 0.38, y0 + 0.50, cz, radius * 0.90, radius * 0.96, sides=24))
    # Central 'H' pad bars
    g["trim"].append(b_box_y(cx - radius * 0.24, y0 + 0.38, y0 + 0.46, cz, 0.28, radius * 0.36))
    g["trim"].append(b_box_y(cx + radius * 0.24, y0 + 0.38, y0 + 0.46, cz, 0.28, radius * 0.36))
    g["trim"].append(b_box_y(cx, y0 + 0.38, y0 + 0.46, cz, radius * 0.24, 0.28))


def add_scifi_diagrid(g, cx, cz, y0, y1, hx0, hz0, hx1, hz1, cut0, cut1, tiers=6, r_strut=0.30):
    """External diagonal titanium exo-skeleton diagrid wrapping an octagonal tapered shaft."""
    rings = []
    for t_i in range(tiers + 1):
        t = t_i / tiers
        y = y0 + (y1 - y0) * t
        hx = hx0 + (hx1 - hx0) * t + 0.42
        hz = hz0 + (hz1 - hz0) * t + 0.42
        cut = cut0 + (cut1 - cut0) * t
        rings.append([(cx + x, y, cz + z) for x, z in oct_pts(hx, hz, cut)])
    n = 8
    for ti in range(tiers):
        r_a = rings[ti]
        r_b = rings[ti + 1]
        for i in range(n):
            j = (i + 1) % n
            # Horizontal ring tie beam
            g["titanium"].append(b_strut(r_b[i], r_b[j], r_strut * 0.78, sides=14))
            # Diagonal X exo-trusses
            g["titanium"].append(b_strut(r_a[i], r_b[j], r_strut, sides=14))
            g["titanium"].append(b_strut(r_a[j], r_b[i], r_strut, sides=14))


def add_scifi_curtain_mullions(g, cx, cz, y0, y1, hx0, hz0, hx1, hz1, cut0, cut1, floors=12):
    """Horizontal brushed-titanium spandrel bands & vertical mullions on a tapered glass shaft."""
    for f in range(1, floors):
        t = f / floors
        y = y0 + (y1 - y0) * t
        hx = hx0 + (hx1 - hx0) * t + 0.12
        hz = hz0 + (hz1 - hz0) * t + 0.12
        cut = cut0 + (cut1 - cut0) * t
        g["trim"].append(b_oct_prism(cx, y - 0.16, y + 0.16, cz, hx, hz, cut))
    # Vertical fins along the 8 corners + mid-faces
    p0 = oct_pts(hx0 + 0.16, hz0 + 0.16, cut0)
    p1 = oct_pts(hx1 + 0.16, hz1 + 0.16, cut1)
    for i in range(8):
        j = (i + 1) % 8
        g["trim"].append(b_strut((cx + p0[i][0], y0, cz + p0[i][1]), (cx + p1[i][0], y1, cz + p1[i][1]), 0.18, sides=10))
        mx0, mz0 = 0.5 * (p0[i][0] + p0[j][0]), 0.5 * (p0[i][1] + p0[j][1])
        mx1, mz1 = 0.5 * (p1[i][0] + p1[j][0]), 0.5 * (p1[i][1] + p1[j][1])
        g["trim"].append(b_strut((cx + mx0, y0, cz + mz0), (cx + mx1, y1, cz + mz1), 0.12, sides=10))


# =============================================================================
# 8. SCI-FI METROPOLIS PACK (6 HERO TOWERS & CIVIC STRUCTURES)
# =============================================================================
def build_scifi_tower(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # Stepped Orbital Clean podium (38 x 30 x 10 m)
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.4, 0.0, 19.0, 15.0, 4.0, bevel=0.10))
    g["ceramic"].append(b_oct_prism(0.0, 1.4, 9.6, 0.0, 17.8, 14.0, 3.8, 16.8, 13.2, 3.6, bevel=0.10))
    g["lobby"].append(b_oct_prism(0.0, 1.6, 8.6, 0.0, 18.0, 14.1, 3.9, 17.0, 13.3, 3.7))
    g["cyan"].append(b_oct_prism(0.0, 9.4, 9.75, 0.0, 17.2, 13.6, 3.6))
    # Cantilevered entrance canopy on south (+Z)
    g["ceramic"].append(b_box_y(0.0, 5.8, 6.5, 16.0, 7.5, 2.8, bevel=0.08))
    g["cyan"].append(b_box_y(0.0, 5.7, 5.88, 18.7, 7.2, 0.12))
    # Main tapered glass curtain wall shaft (y=9.6..66.0)
    g["glass"].append(b_oct_prism(0.0, 9.6, 66.0, 0.0, 13.6, 11.2, 3.2, 8.6, 7.4, 2.4))
    add_scifi_curtain_mullions(g, 0.0, 0.0, 9.6, 66.0, 13.6, 11.2, 8.6, 7.4, 3.2, 2.4, floors=15)
    # Sculpted vertical pearl-ceramic corner armor blades (4 sweeping wings)
    for sx in (-1.0, 1.0):
        for sz in (-1.0, 1.0):
            rings = []
            for k in range(8):
                t = k / 7.0
                y = 9.6 + 58.0 * t
                hx = (13.6 - 5.0 * t)
                hz = (11.2 - 3.8 * t)
                cx_b = sx * (hx - 0.6)
                cz_b = sz * (hz - 0.6)
                w = 2.4 - 0.8 * t
                rings.append([
                    (cx_b - w * 0.5, y, cz_b - w * 0.5),
                    (cx_b + w * 0.5, y, cz_b - w * 0.5),
                    (cx_b + w * 0.5, y, cz_b + w * 0.5),
                    (cx_b - w * 0.5, y, cz_b + w * 0.5),
                ])
            g["ceramic"].append(b_loft(rings, bevel=0.08))
    # External diagonal titanium exo-skeleton diagrid
    add_scifi_diagrid(g, 0.0, 0.0, 9.6, 66.0, 13.6, 11.2, 8.6, 7.4, 3.2, 2.4, tiers=7, r_strut=0.28)
    # Two cantilevered sky-garden terraces (y=28m and y=48m)
    add_scifi_sky_garden(g, 0.0, 0.0, 28.0, 14.4, 12.0, 3.4, seed=101)
    add_scifi_sky_garden(g, 0.0, 0.0, 48.0, 11.8, 10.0, 2.8, seed=202)
    # Rooftop VTOL landing pad & split-blade ceramic crown spire (y=66..79m)
    add_scifi_landing_pad(g, 0.0, 0.0, 66.2, radius=7.6)
    for sgn in (-1.0, 1.0):
        blade = [
            [(sgn * 6.8, 64.0, -2.2), (sgn * 8.2, 64.0, -2.2), (sgn * 8.2, 64.0, 2.2), (sgn * 6.8, 64.0, 2.2)],
            [(sgn * 5.6, 72.0, -1.6), (sgn * 6.8, 72.0, -1.6), (sgn * 6.8, 72.0, 1.6), (sgn * 5.6, 72.0, 1.6)],
            [(sgn * 3.2, 78.5, -0.7), (sgn * 4.0, 78.5, -0.7), (sgn * 4.0, 78.5, 0.7), (sgn * 3.2, 78.5, 0.7)],
        ]
        g["ceramic"].append(b_loft(blade, bevel=0.06))
        g["cyan"].append(b_strut((sgn * 6.7, 65.0, 0.0), (sgn * 3.3, 78.2, 0.0), 0.14, sides=10))
    # Twin comms spire masts
    g["trim"].append(b_cyl(-1.4, 66.5, 79.5, -5.2, 0.22, 0.05, sides=14))
    g["trim"].append(b_cyl(1.4, 66.5, 76.0, -5.2, 0.18, 0.04, sides=14))

    # Plaza perimeter planters
    for k in range(8):
        a = 2.0 * math.pi * k / 8 + 0.39
        px, pz = math.cos(a) * 17.5, math.sin(a) * 13.8
        g["ceramic"].append(b_cyl(px, 1.4, 2.6, pz, 1.5, 1.7, sides=12, bevel=0.05))
        g["foliage"].append(b_foliage_cluster(px, 3.9, pz, 1.5, 1.6, 1.5, seed=150 + k * 13))
    emit_all(g, SCIFI_SPECS, mats, "scifi_tower")
    return export_glb(os.path.join(out_dir, "scifi_tower.glb"))


def build_scifi_organic_ribbon(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # Aerodynamic podium (40 x 30 x 9 m)
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.5, 0.0, 20.0, 15.0, 5.2, bevel=0.10))
    g["lobby"].append(b_oct_prism(0.0, 1.5, 8.6, 0.0, 18.6, 13.8, 4.8))
    g["ceramic"].append(b_oct_prism(0.0, 8.6, 9.8, 0.0, 19.6, 14.6, 5.0, bevel=0.08))
    g["cyan"].append(b_oct_prism(0.0, 9.1, 9.45, 0.0, 19.8, 14.8, 5.0))
    # Gently twisting lofted reflective glass core (y=9.6..63.0)
    core_rings = []
    steps = 12
    for k in range(steps + 1):
        t = k / steps
        y = 9.6 + 53.4 * t
        ang = t * 0.42  # subtle graceful 24-degree twist
        ca, sa = math.cos(ang), math.sin(ang)
        hx = 14.5 * (1.0 - 0.34 * t)
        hz = 10.6 * (1.0 - 0.28 * t)
        ring = []
        for x, z in oct_pts(hx, hz, 3.2 * (1.0 - 0.3 * t)):
            ring.append((x * ca - z * sa, y, x * sa + z * ca))
        core_rings.append(ring)
    g["glass"].append(b_loft(core_rings))
    # Sweeping pearl-ceramic ribbon fins wrapping the twisting shaft
    for fin_idx in range(4):
        base_ang = fin_idx * math.pi * 0.5
        rib_rings = []
        for k in range(steps + 1):
            t = k / steps
            y = 9.6 + 56.0 * t
            a = base_ang + t * 0.72
            ca, sa = math.cos(a), math.sin(a)
            tx, tz = -sa, ca
            r_in = (13.2 - 4.0 * t)
            r_out = r_in + 2.2 - 0.4 * t
            w = 1.65 - 0.35 * t
            rib_rings.append([
                (ca * r_in - tx * w, y, sa * r_in - tz * w),
                (ca * r_out - tx * w * 0.6, y, sa * r_out - tz * w * 0.6),
                (ca * r_out + tx * w * 0.6, y, sa * r_out + tz * w * 0.6),
                (ca * r_in + tx * w, y, sa * r_in + tz * w),
            ])
        g["ceramic"].append(b_loft(rib_rings, bevel=0.07))
        # Cyan accent seam along leading edge of each ribbon
        for k in range(steps):
            t0, t1 = k / steps, (k + 1) / steps
            a0, a1 = base_ang + t0 * 0.72, base_ang + t1 * 0.72
            r0, r1 = 15.4 - 4.4 * t0, 15.4 - 4.4 * t1
            g["cyan"].append(b_strut((math.cos(a0) * r0, 9.6 + 56.0 * t0, math.sin(a0) * r0),
                                     (math.cos(a1) * r1, 9.6 + 56.0 * t1, math.sin(a1) * r1), 0.14, sides=10))
    # Horizontal titanium floor rings & diagonal exo-ribs
    for k in range(1, steps):
        r_a = core_rings[k]
        r_b = core_rings[k + 1]
        for i in range(8):
            j = (i + 1) % 8
            g["trim"].append(b_strut(r_a[i], r_a[j], 0.22, sides=10))
            if k % 2 == 0:
                g["titanium"].append(b_strut(r_a[i], r_b[j], 0.24, sides=10))
    # Mid-height sky-garden terrace
    add_scifi_sky_garden(g, 0.0, 0.0, 34.0, 14.2, 11.4, 3.6, seed=303)
    # Sculpted ceramic halo ring crown + rooftop pad (y=63..70m)
    add_scifi_landing_pad(g, 0.0, 0.0, 63.0, radius=7.2)
    g["ceramic"].append(b_ring(0.0, 66.2, 68.4, 0.0, 7.8, 9.6, sides=24))
    g["cyan"].append(b_ring(0.0, 67.0, 67.4, 0.0, 9.5, 9.8, sides=24))
    for k in range(4):
        a = k * math.pi * 0.5 + 0.4
        g["titanium"].append(b_strut((math.cos(a) * 6.8, 63.0, math.sin(a) * 6.8),
                                     (math.cos(a) * 8.6, 67.2, math.sin(a) * 8.6), 0.42, sides=14))

    add_scifi_sky_garden(g, 0.0, 0.0, 19.0, 16.2, 12.8, 4.0, seed=315)
    add_scifi_sky_garden(g, 0.0, 0.0, 50.0, 11.8, 9.6, 3.0, seed=329)
    emit_all(g, SCIFI_SPECS, mats, "scifi_organic_ribbon")
    return export_glb(os.path.join(out_dir, "scifi_organic_ribbon.glb"))


def build_scifi_twin_skybridge(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # Shared civic podium (50 x 25 x 8 m)
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.4, 0.0, 25.0, 12.6, 3.2, bevel=0.10))
    g["lobby"].append(b_oct_prism(0.0, 1.4, 7.6, 0.0, 23.6, 11.4, 2.8))
    g["ceramic"].append(b_oct_prism(0.0, 7.6, 8.8, 0.0, 24.4, 12.0, 3.0, bevel=0.08))
    g["cyan"].append(b_oct_prism(0.0, 8.1, 8.4, 0.0, 24.6, 12.2, 3.0))
    # Twin tapered towers at x = -13.5 and x = +13.5
    for idx, (tx, top_y) in enumerate(((-13.5, 62.0), (13.5, 56.0))):
        g["glass"].append(b_oct_prism(tx, 8.8, top_y, 0.0, 9.2, 9.6, 2.2, 6.8, 7.2, 1.8))
        add_scifi_curtain_mullions(g, tx, 0.0, 8.8, top_y, 9.2, 9.6, 6.8, 7.2, 2.2, 1.8, floors=13)
        add_scifi_diagrid(g, tx, 0.0, 8.8, top_y, 9.2, 9.6, 6.8, 7.2, 2.2, 1.8, tiers=6, r_strut=0.25)
        # Ceramic outer spine fins
        out_s = -1.0 if tx < 0 else 1.0
        g["ceramic"].append(b_box_y(tx + out_s * 8.4, 8.8, top_y + 2.8, 0.0, 1.2, 4.6, bevel=0.08))
        g["cyan"].append(b_box_y(tx + out_s * 9.5, 10.0, top_y + 2.2, 0.0, 0.16, 0.35))
        # Crown landing pad on taller tower, spire crown on shorter
        if idx == 0:
            add_scifi_landing_pad(g, tx, 0.0, top_y, radius=6.4)
            g["trim"].append(b_cyl(tx - 4.0, top_y, top_y + 7.5, -3.5, 0.20, 0.05, sides=14))
        else:
            g["ceramic"].append(b_oct_prism(tx, top_y, top_y + 4.2, 0.0, 6.8, 7.2, 1.8, 4.2, 4.6, 1.2, bevel=0.06))
            g["cyan"].append(b_oct_prism(tx, top_y + 3.8, top_y + 4.15, 0.0, 4.5, 4.9, 1.2))
    # Dual enclosed glass-and-truss skybridges (y=26..30.5 and y=44..48.5)
    for yb in (26.0, 44.0):
        g["ceramic"].append(b_box_y(0.0, yb, yb + 0.9, 0.0, 11.5, 4.8, bevel=0.06))
        g["ceramic"].append(b_box_y(0.0, yb + 4.0, yb + 4.8, 0.0, 11.5, 4.8, bevel=0.06))
        g["glass"].append(b_box_y(0.0, yb + 0.9, yb + 4.0, 0.0, 11.0, 4.4))
        g["cyan"].append(b_box_y(0.0, yb + 0.35, yb + 0.55, 4.88, 11.2, 0.10))
        g["cyan"].append(b_box_y(0.0, yb + 0.35, yb + 0.55, -4.88, 11.2, 0.10))
        # Diagonal steel trusses on both sides of the skybridge
        for sz in (-4.6, 4.6):
            for k in range(5):
                x0 = -10.0 + k * 4.0
                x1 = x0 + 4.0
                g["titanium"].append(b_strut((x0, yb + 0.6, sz), (x1, yb + 4.2, sz), 0.22, sides=10))
                g["titanium"].append(b_strut((x1, yb + 0.6, sz), (x0, yb + 4.2, sz), 0.22, sides=10))
    # Sky-garden park atop upper skybridge (y=48.8)
    for k in range(5):
        fx = -7.2 + k * 3.6
        g["foliage"].append(b_foliage_cluster(fx, 50.4, 0.0, 1.5, 1.4, 1.5, seed=404 + k * 11))

    add_scifi_sky_garden(g, -13.5, 0.0, 35.0, 9.4, 9.8, 2.2, seed=420)
    add_scifi_sky_garden(g, 13.5, 0.0, 35.0, 9.4, 9.8, 2.2, seed=435)
    emit_all(g, SCIFI_SPECS, mats, "scifi_twin_skybridge")
    return export_glb(os.path.join(out_dir, "scifi_twin_skybridge.glb"))


def build_scifi_stepped_garden(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # 5 setback biophilic tiers (total height 48.5m)
    tiers = [
        (0.0, 9.5, 18.0, 16.0, 4.0),
        (9.5, 19.0, 15.2, 13.6, 3.5),
        (19.0, 28.5, 12.6, 11.4, 3.0),
        (28.5, 38.0, 10.0, 9.2, 2.5),
        (38.0, 46.5, 7.6, 7.0, 2.0),
    ]
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.2, 0.0, 18.4, 16.4, 4.2, bevel=0.08))
    for idx, (y0, y1, hx, hz, cut) in enumerate(tiers):
        mat_g = "lobby" if idx == 0 else "glass"
        g[mat_g].append(b_oct_prism(0.0, y0 + 0.6, y1 - 0.6, 0.0, hx - 0.4, hz - 0.4, cut))
        add_scifi_curtain_mullions(g, 0.0, 0.0, y0 + 0.6, y1 - 0.6, hx - 0.4, hz - 0.4, hx - 0.4, hz - 0.4, cut, cut, floors=3)
        # Cantilevered sky-garden deck at top of every tier
        add_scifi_sky_garden(g, 0.0, 0.0, y1 - 0.65, hx + 0.3, hz + 0.3, cut, seed=500 + idx * 31)
    # 4 sweeping external diagonal titanium buttress ribs tying all setbacks together
    for sx in (-1.0, 1.0):
        for sz in (-1.0, 1.0):
            p_bot = (sx * 17.6, 0.8, sz * 15.6)
            p_top = (sx * 7.2, 46.5, sz * 6.6)
            g["titanium"].append(b_beam(p_bot, p_top, 1.1, 1.3))
            g["ceramic"].append(b_beam((p_bot[0] * 1.03, p_bot[1], p_bot[2] * 1.03),
                                       (p_top[0] * 1.06, p_top[1], p_top[2] * 1.06), 0.72, 0.85))
    # Rooftop observation dome + spire (y=46.5..51.5)
    g["glass"].append(b_cyl(0.0, 46.5, 49.5, 0.0, 5.4, 3.2, sides=16))
    g["ceramic"].append(b_ring(0.0, 46.5, 47.4, 0.0, 5.2, 6.2, sides=16))
    g["trim"].append(b_cyl(0.0, 49.5, 53.5, 0.0, 0.18, 0.04, sides=14))

    emit_all(g, SCIFI_SPECS, mats, "scifi_stepped_garden")
    return export_glb(os.path.join(out_dir, "scifi_stepped_garden.glb"))


def build_scifi_wide_pavilion(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # Wide stepped civic plaza plinth (46 x 28 x 2.0 m)
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.0, 0.0, 23.0, 14.0, 3.6, bevel=0.08))
    g["ceramic"].append(b_oct_prism(0.0, 1.0, 2.0, 0.0, 21.8, 13.0, 3.4, bevel=0.08))
    # Expansive recessed reflective glass atrium hall (36 x 20 x 14 m)
    g["lobby"].append(b_oct_prism(0.0, 2.0, 14.2, 0.0, 17.6, 9.8, 2.8, 18.6, 10.4, 3.0))
    add_scifi_curtain_mullions(g, 0.0, 0.0, 2.0, 14.2, 17.6, 9.8, 18.6, 10.4, 2.8, 3.0, floors=4)
    # Sweeping cantilevered pearl-ceramic wing roof (46 x 27 m, y=14..18.5m)
    roof_r0 = [(x, 14.0, z) for x, z in oct_pts(20.5, 11.8, 4.2)]
    roof_r1 = [(x, 15.8, z) for x, z in oct_pts(23.4, 13.8, 5.0)]
    roof_r2 = [(x, 17.6, z) for x, z in oct_pts(20.0, 11.2, 4.0)]
    roof_r3 = [(x, 19.2, z) for x, z in oct_pts(13.5, 7.4, 2.8)]
    g["ceramic"].append(b_loft([roof_r0, roof_r1, roof_r2, roof_r3], bevel=0.08))
    g["cyan"].append(b_oct_prism(0.0, 15.5, 15.9, 0.0, 23.5, 13.9, 5.0))
    # Sculpted Y-shaped brushed-titanium external exo-ribs supporting the wing overhangs
    for ix in range(5):
        rx = -16.0 + ix * 8.0
        for sz in (-1.0, 1.0):
            base = (rx, 1.8, sz * 11.6)
            mid = (rx, 8.6, sz * 12.2)
            top_a = (rx - 2.2, 15.2, sz * 12.8)
            top_b = (rx + 2.2, 15.2, sz * 12.8)
            g["titanium"].append(b_strut(base, mid, 0.42, sides=14))
            g["titanium"].append(b_strut(mid, top_a, 0.30, sides=14))
            g["titanium"].append(b_strut(mid, top_b, 0.30, sides=14))
    # Rooftop skylight spine & fin array
    g["glass"].append(b_box_y(0.0, 19.0, 20.6, 0.0, 11.0, 3.2, bevel=0.06))
    for fx in range(-9, 10, 3):
        g["trim"].append(b_box_y(float(fx), 19.2, 21.0, 0.0, 0.18, 3.5))
    # Flanking plaza botanical planters
    for sx in (-20.4, 20.4):
        for sz in (-6.5, 6.5):
            g["ceramic"].append(b_cyl(sx, 1.0, 2.4, sz, 2.2, 2.4, sides=10, bevel=0.05))
            g["foliage"].append(b_foliage_cluster(sx, 3.9, sz, 1.8, 1.9, 1.8, seed=600 + int(sx + sz)))

    # Sculpted exterior brise-soleil sunshade louvers + extended civic plaza botanical gardens + diagonal roof trusses
    for ly in (4.5, 7.5, 10.5, 13.0):
        g["trim"].append(b_oct_prism(0.0, ly - 0.12, ly + 0.12, 0.0, 18.8, 10.6, 3.0))
    for ix in range(9):
        lx = -16.0 + ix * 4.0
        g["titanium"].append(b_strut((lx, 14.2, -11.2), (lx + 2.0, 15.8, -13.4), 0.18, sides=10))
        g["titanium"].append(b_strut((lx, 14.2, 11.2), (lx + 2.0, 15.8, 13.4), 0.18, sides=10))
    for k in range(12):
        a = 2.0 * math.pi * k / 12
        px, pz = math.cos(a) * 20.6, math.sin(a) * 12.2
        g["ceramic"].append(b_cyl(px, 1.0, 2.2, pz, 1.6, 1.8, sides=12, bevel=0.05))
        g["foliage"].append(b_foliage_cluster(px, 3.6, pz, 1.5, 1.6, 1.5, seed=810 + k * 17))
    emit_all(g, SCIFI_SPECS, mats, "scifi_wide_pavilion")
    return export_glb(os.path.join(out_dir, "scifi_wide_pavilion.glb"))


def build_scifi_organic_dome(tex, out_dir):
    reset_scene()
    mats = make_scifi_mats(tex)
    g = new_scifi_groups()
    # Stepped octagonal ceramic & titanium plinth (42 x 34 x 2.2 m)
    g["titanium"].append(b_oct_prism(0.0, 0.0, 1.1, 0.0, 21.2, 17.2, 6.0, bevel=0.08))
    g["ceramic"].append(b_oct_prism(0.0, 1.1, 2.2, 0.0, 20.0, 16.2, 5.6, bevel=0.08))
    g["cyan"].append(b_oct_prism(0.0, 1.9, 2.25, 0.0, 20.2, 16.4, 5.6))
    # Ribbed elliptical geodesic glass dome (rx=18.5, rz=14.8, h=14.5m)
    rings_n = 7
    segs = 28
    dome_rings = []
    for ri in range(rings_n + 1):
        phi = (math.pi * 0.48) * (ri / rings_n)
        cp, sp = math.cos(phi), math.sin(phi)
        y = 2.2 + 13.6 * sp
        rx = 18.2 * cp
        rz = 14.6 * cp
        ring = [(math.cos(2.0 * math.pi * s / segs) * rx, y, math.sin(2.0 * math.pi * s / segs) * rz) for s in range(segs)]
        dome_rings.append(ring)
    g["glass"].append(b_loft(dome_rings, cap_bot=False, cap_top=True))
    # Sculpted pearl-ceramic & titanium meridian ribs + horizontal latitude rings
    for s in range(segs):
        is_hero = (s % 2 == 0)
        for ri in range(rings_n):
            p0 = dome_rings[ri][s]
            p1 = dome_rings[ri + 1][s]
            if is_hero:
                g["ceramic"].append(b_beam(p0, p1, 0.65, 0.78))
            else:
                g["titanium"].append(b_strut(p0, p1, 0.18, sides=10))
            # Diagonal geodesic brace
            if ri < rings_n - 1:
                p_diag = dome_rings[ri + 1][(s + 1) % segs]
                g["trim"].append(b_strut(p0, p_diag, 0.11, sides=10))
    for ri in (1, 3, 5):
        for s in range(segs):
            g["titanium"].append(b_strut(dome_rings[ri][s], dome_rings[ri][(s + 1) % segs], 0.20, sides=10))
    # 4 cantilevered ceramic entry portals
    for px, pz, hx, hz in ((0.0, 16.0, 4.6, 2.4), (0.0, -16.0, 4.6, 2.4), (19.6, 0.0, 2.4, 4.2), (-19.6, 0.0, 2.4, 4.2)):
        g["ceramic"].append(b_box_y(px, 2.0, 6.8, pz, hx, hz, bevel=0.08))
        g["lobby"].append(b_box_y(px, 2.2, 5.8, pz, hx * 0.85, hz * 0.85))
        g["cyan"].append(b_box_y(px, 6.5, 6.8, pz, hx + 0.1, hz + 0.1))
    # Interior botanical park visible inside the biodome
    for k in range(7):
        a = 2.0 * math.pi * k / 7.0
        r_off = 6.5 if k > 0 else 0.0
        g["foliage"].append(b_foliage_cluster(math.cos(a) * r_off, 5.4, math.sin(a) * r_off * 0.8, 2.8, 3.0, 2.8, seed=700 + k * 13))
    # Rooftop oculus crown & cyan beacon ring
    g["ceramic"].append(b_ring(0.0, 15.2, 16.4, 0.0, 2.6, 4.2, sides=20))
    g["cyan"].append(b_ring(0.0, 16.1, 16.5, 0.0, 3.8, 4.3, sides=20))
    g["trim"].append(b_cyl(0.0, 15.8, 19.2, 0.0, 0.22, 0.05, sides=14))

    # Perimeter civic sky-garden planters around biodome plinth
    for k in range(12):
        a = 2.0 * math.pi * k / 12 + 0.13
        px, pz = math.cos(a) * 19.6, math.sin(a) * 15.8
        if abs(px) > 5.2 and abs(pz) > 5.2:
            g["ceramic"].append(b_cyl(px, 1.1, 2.5, pz, 1.7, 1.9, sides=12, bevel=0.05))
            g["foliage"].append(b_foliage_cluster(px, 4.0, pz, 1.6, 1.8, 1.6, seed=910 + k * 19))
    emit_all(g, SCIFI_SPECS, mats, "scifi_organic_dome")
    return export_glb(os.path.join(out_dir, "scifi_organic_dome.glb"))


# =============================================================================
# 9. MAIN CLI ENTRYPOINT
# =============================================================================
def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ind_dir = DEFAULT_INDUSTRIAL_DIR
    scifi_dir = DEFAULT_SCIFI_DIR
    only = None
    i = 0
    while i < len(argv):
        if argv[i] == "--industrial-dir" and i + 1 < len(argv):
            ind_dir = argv[i + 1]
            i += 2
        elif argv[i] == "--scifi-dir" and i + 1 < len(argv):
            scifi_dir = argv[i + 1]
            i += 2
        elif argv[i] == "--only" and i + 1 < len(argv):
            only = argv[i + 1]
            i += 2
        else:
            i += 1

    tex_dir = os.path.join(tempfile.gettempdir(), "wx_era_late_pbr_tex")
    print(f"[build_era_late_glb] Generating 1K PBR textures in {tex_dir}...")
    tex = generate_textures(tex_dir, size=1024)

    jobs = [
        ("industrial_factory", lambda: build_industrial_factory(tex, ind_dir)),
        ("industrial_warehouse", lambda: build_industrial_warehouse(tex, ind_dir)),
        ("industrial_office", lambda: build_industrial_office(tex, ind_dir)),
        ("industrial_apartment", lambda: build_industrial_apartment(tex, ind_dir)),
        ("industrial_station", lambda: build_industrial_station(tex, ind_dir)),
        ("industrial_gasometer", lambda: build_industrial_gasometer(tex, ind_dir)),
        ("scifi_tower", lambda: build_scifi_tower(tex, scifi_dir)),
        ("scifi_organic_ribbon", lambda: build_scifi_organic_ribbon(tex, scifi_dir)),
        ("scifi_twin_skybridge", lambda: build_scifi_twin_skybridge(tex, scifi_dir)),
        ("scifi_stepped_garden", lambda: build_scifi_stepped_garden(tex, scifi_dir)),
        ("scifi_wide_pavilion", lambda: build_scifi_wide_pavilion(tex, scifi_dir)),
        ("scifi_organic_dome", lambda: build_scifi_organic_dome(tex, scifi_dir)),
    ]

    total = 0
    for name, fn in jobs:
        if only and only not in name:
            continue
        print(f"[build_era_late_glb] Building {name}...")
        total += fn()
    print(f"[build_era_late_glb] Done! Total exported triangles: {total:,}")


if __name__ == "__main__":
    main()
