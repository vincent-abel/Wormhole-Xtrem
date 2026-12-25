"""Build the Ultra-HD Prismatic Arch (.glb) in Blender with CC0 2K photographic PBR textures.

Generates a AAA hero-asset asymmetric interlocking hexagonal volcanic basalt monolith (~45k-60k tris):
  - High-density subdivided monolith slabs with multi-scale geometric volcanic rock displacement,
    chipped/eroded stone bevels, and sharp architectural creases
  - Layered interlocking stone armor plates, recessed structural masonry seams, and corner brackets
  - Dark brushed-bronze recessed channel housings framing razor-thin golden-amber emissive grooves
    and 7 sculpted bronze-framed harmonic lock bars
  - 6-step hexagonal platform constructed from individual chamfered dark stone blocks/tiles +
    paver deck tiles and bronze-framed riser lamps
  - Sculpted console pedestal with photographic honed black-and-white veined marble core,
    machined dark brushed-titanium side rails, rear louvers, and beveled glass screen cradle
  - Embedded 2K CC0 Poly Haven photographic PBR textures (dark_rock, rock_face_03, slate_floor_02,
    marble_01, metal_plate_02) blended with cavity AO, edge wear & micro-cracks (procedural fallback)
  - Vertex color COLOR_0 carrying chipped ridge/edge-wear (R), cavity/seam AO (G), per-block tone (B)

Usage:
  /usr/bin/blender --background --python tools/build_arch_glb.py -- [out_glb_path]
Default output:
  assets/models/prismatic_arch.glb (relative to repo root or -- argument)
"""
import json
import math
import os
import sys
import tempfile
import urllib.request

import numpy as np
from PIL import Image, ImageFilter

import bmesh
import bpy
from mathutils import Vector


CACHE_DIR = "/tmp/arch_polyhaven_cache"


# =============================================================================
# 1. CC0 POLY HAVEN 2K PHOTOGRAPHIC PBR TEXTURES + PROCEDURAL FALLBACK
# =============================================================================
def fnoise(n, beta, seed, ax=1.0, ay=1.0, kmax=None):
    """Tileable spectral noise of unit variance."""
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
    """Tangent-space normal vectors (OpenGL +Y up) in [-1, 1] from tileable height field."""
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9
    return np.stack([nx / norm, ny / norm, nz / norm], axis=-1)


def blend_normals_rnm(n1, n2, weight2=1.0):
    """Blend two tangent-space normal maps (arrays in [-1, 1]) via UDN/RNM."""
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
    g = to8(np.clip(arr_f32, 0.0, 1.0))
    Image.fromarray(g, mode="L").save(path, optimize=True)


def fetch_polyhaven_maps(slug, maps=("Diffuse", "nor_gl", "arm"), res="2k"):
    """Download & cache CC0 Poly Haven 2K JPG textures; returns dict of local paths or None."""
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
            headers={"User-Agent": "wormhole-xtrem-arch-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-arch-builder"})
            with urllib.request.urlopen(dreq, timeout=30) as r:
                data = r.read()
            with open(paths[m], "wb") as f:
                f.write(data)
            print(f"    downloaded CC0 Poly Haven {slug}/{m} ({res})")
        return paths
    except Exception as exc:
        print(f"    warning: Poly Haven fetch failed for {slug}: {exc}")
        return None


def load_img_f32(path, size):
    img = Image.open(path).convert("RGB")
    if img.size != (size, size):
        img = img.resize((size, size), Image.Resampling.LANCZOS)
    return np.asarray(img, dtype=np.float32) / 255.0


def generate_basalt_textures(tex_dir, n=2048):
    """2K CC0 photographic dark volcanic basalt (dark_rock + rock_face_03) with crisp fractures & AO."""
    ph1 = fetch_polyhaven_maps("dark_rock", ("Diffuse", "nor_gl", "arm"), "2k")
    ph2 = fetch_polyhaven_maps("rock_face_03", ("Diffuse", "nor_gl", "arm"), "2k")

    # High-frequency procedural fractures & mineral micro-detail to fuse with photography
    mid = fnoise(n, 0.95, 103)
    grain = fnoise(n, 0.35, 104, kmax=n * 0.40)
    c1 = fnoise(n, 1.30, 106)
    c2 = fnoise(n, 1.05, 107, ax=1.4, ay=0.75)
    crack1 = sstep(-np.abs(c1 + 0.20 * mid), -0.042, -0.008)
    crack2 = sstep(-np.abs(c2 + 0.16 * grain), -0.028, -0.006) * 0.65
    cracks = np.clip(np.maximum(crack1, crack2), 0.0, 1.0) * sstep(fnoise(n, 1.4, 109), -0.35, 0.60)
    crack_n = height_to_normal_f32(-1.4 * cracks + 0.16 * grain, 1.8)

    if ph1 is not None and ph2 is not None:
        diff1 = load_img_f32(ph1["Diffuse"], n)
        arm1 = load_img_f32(ph1["arm"], n)
        nrm1 = load_img_f32(ph1["nor_gl"], n) * 2.0 - 1.0

        # Tile rock_face_03 at 2x frequency for crisp chiseled strata & micro-cleavage
        diff2_raw = load_img_f32(ph2["Diffuse"], n // 2)
        arm2_raw = load_img_f32(ph2["arm"], n // 2)
        nrm2_raw = load_img_f32(ph2["nor_gl"], n // 2) * 2.0 - 1.0
        diff2 = np.tile(diff2_raw, (2, 2, 1))
        arm2 = np.tile(arm2_raw, (2, 2, 1))
        nrm2 = np.tile(nrm2_raw, (2, 2, 1))

        # Desaturate & grade into weathered volcanic charcoal-grey matching concept art
        luma1 = 0.299 * diff1[..., 0] + 0.587 * diff1[..., 1] + 0.114 * diff1[..., 2]
        luma2 = 0.299 * diff2[..., 0] + 0.587 * diff2[..., 1] + 0.114 * diff2[..., 2]
        # Normalize luminance contrast so rock ridges pop cleanly
        l1_norm = np.clip((luma1 - np.percentile(luma1, 4)) / (np.percentile(luma1, 96) - np.percentile(luma1, 4) + 1e-5), 0.0, 1.0)
        l2_norm = np.clip((luma2 - np.percentile(luma2, 5)) / (np.percentile(luma2, 95) - np.percentile(luma2, 5) + 1e-5), 0.0, 1.0)
        luma = np.clip(l1_norm * 0.68 + l2_norm * 0.32, 0.0, 1.0)

        ao = np.clip(arm1[..., 0] * 0.72 + arm2[..., 0] * 0.28, 0.25, 1.0)
        # Pure cool volcanic charcoal-grey basalt (suppress rusty/brownish mineral chroma)
        chroma = mix(diff1 / (luma1[..., None] + 0.08), diff2 / (luma2[..., None] + 0.08), 0.30)
        chroma = np.clip(mix(np.ones_like(chroma), chroma, 0.07), 0.94, 1.06)

        # Calibrated volcanic basalt charcoal-to-weathered-ash palette (sRGB)
        dark_basalt = np.array([0.135, 0.140, 0.150], dtype=np.float32)
        mid_basalt = np.array([0.30, 0.305, 0.315], dtype=np.float32)
        pale_ash = np.array([0.48, 0.48, 0.475], dtype=np.float32)

        col = mix(dark_basalt, mid_basalt, sstep(luma, 0.08, 0.65))
        col = mix(col, pale_ash, sstep(luma, 0.60, 0.96) * 0.78)
        col *= chroma
        # Bake photographic cavity AO & procedural micro-cracks
        col *= (0.58 + 0.42 * ao)[..., None]
        col = mix(col, np.array([0.055, 0.055, 0.062], dtype=np.float32), cracks * 0.80)

        # Photographic roughness with strong ridge-to-crevice contrast (0.44 worn rock -> 0.92 crevices)
        rough = arm1[..., 1] * 0.65 + arm2[..., 1] * 0.35
        rough = 0.46 + 0.42 * np.clip((rough - 0.35) / 0.55, 0.0, 1.0)
        rough = rough + 0.18 * (1.0 - ao) + 0.16 * cracks - 0.08 * sstep(luma, 0.65, 0.95)
        rough = np.clip(rough, 0.40, 0.94)

        # Fuse photographic normals (dark_rock + 2x rock_face_03 + fine fractures)
        nrm = blend_normals_rnm(nrm1, nrm2, 0.55)
        nrm = blend_normals_rnm(nrm, crack_n, 0.42)
        nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 2K CC0 photographic volcanic basalt PBR textures (dark_rock + rock_face_03)")
    else:
        macro = fnoise(n, 1.65, 101)
        strata = fnoise(n, 1.25, 102, ax=0.65, ay=2.4)
        col = mix((0.16, 0.165, 0.175), (0.36, 0.365, 0.375), sstep(macro * 0.65 + strata * 0.35, -1.2, 1.1))
        col = mix(col, (0.06, 0.06, 0.07), cracks * 0.78)
        rough = np.clip(0.64 + 0.12 * np.tanh(-macro) + 0.20 * cracks, 0.44, 0.92)
        h = 0.45 * macro + 0.32 * strata + 0.24 * mid + 0.14 * grain - 1.35 * cracks
        nrm_u8 = to8(height_to_normal_f32(h, 4.5) * 0.5 + 0.5)
        print("  generated 2K procedural fallback basalt PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "basalt_normal.png"))


def generate_steps_textures(tex_dir, n=2048):
    """2K CC0 photographic dark chiseled slate/basalt slabs (slate_floor_02) for stepped platform."""
    ph = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0

        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5), 0.0, 1.0)
        ao = np.clip(arm[..., 0], 0.30, 1.0)

        # Dark honed architectural basalt-slate with subtle pale mineral wear
        col = mix((0.12, 0.125, 0.135), (0.28, 0.285, 0.295), sstep(l_norm, 0.10, 0.90))
        col *= (0.64 + 0.36 * ao)[..., None]

        # Honed satin-matte dark basalt-slate treads (0.44..0.84) catching warm golden portal sheen
        rough = 0.44 + 0.34 * np.clip(arm[..., 1], 0.0, 1.0) + 0.12 * (1.0 - ao)
        rough = np.clip(rough, 0.42, 0.88)
        nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 2K CC0 photographic steps PBR textures (slate_floor_02)")
    else:
        macro = fnoise(n, 1.5, 201)
        mid = fnoise(n, 0.9, 202)
        col = mix((0.14, 0.145, 0.155), (0.26, 0.265, 0.275), sstep(macro + 0.35 * mid, -1.0, 1.2))
        rough = np.clip(0.54 + 0.14 * np.tanh(-macro), 0.38, 0.85)
        nrm_u8 = to8(height_to_normal_f32(0.35 * macro + 0.22 * mid, 2.5) * 0.5 + 0.5)
        print("  generated 2K procedural fallback steps PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "steps_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "steps_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "steps_normal.png"))


def generate_console_stone_textures(tex_dir, n=1024):
    """1K CC0 photographic honed black marble with crisp white/silver veins (marble_01)."""
    ph = fetch_polyhaven_maps("marble_01", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0

        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        # marble_01 is white with dark veins -> invert luminance so veins become crisp white on obsidian-black!
        inv = 1.0 - np.clip((luma - np.percentile(luma, 3)) / (np.percentile(luma, 97) - np.percentile(luma, 3) + 1e-5), 0.0, 1.0)
        veins = sstep(inv, 0.52, 0.90)
        fine_vein = sstep(inv, 0.32, 0.62) * 0.28

        # Deep honed Nero Marquina black marble with crisp silver-white mineral veins
        col = mix((0.065, 0.070, 0.078), (0.14, 0.148, 0.162), sstep(inv, 0.05, 0.55))
        col = mix(col, (0.76, 0.77, 0.78), np.clip(veins * 0.82 + fine_vein, 0.0, 0.92))

        # Polished satin-gloss marble (0.16..0.34)
        rough = np.clip(0.18 + 0.12 * arm[..., 1] + 0.06 * veins, 0.15, 0.36)
        nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 1K CC0 photographic black veined marble PBR textures (marble_01)")
    else:
        macro = fnoise(n, 1.6, 301)
        yy, xx = np.mgrid[0:n, 0:n].astype(np.float32) / n
        warp = fnoise(n, 1.4, 303) * 0.14
        v1 = np.sin((xx * 2.5 + yy * 1.8 + warp) * math.pi * 2.0)
        veins = sstep(-np.abs(v1), -0.07, -0.012)
        col = mix((0.08, 0.085, 0.095), (0.72, 0.73, 0.74), veins * 0.78)
        rough = np.clip(0.22 + 0.08 * np.tanh(macro), 0.16, 0.36)
        nrm_u8 = to8(height_to_normal_f32(0.15 * macro - 0.12 * veins, 1.5) * 0.5 + 0.5)
        print("  generated 1K procedural fallback console marble PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "console_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "console_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "console_normal.png"))


def generate_metal_textures(tex_dir, n=1024):
    """1K CC0 photographic brushed dark bronze & machined titanium (metal_plate_02)."""
    ph = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 5)) / (np.percentile(luma, 95) - np.percentile(luma, 5) + 1e-5), 0.0, 1.0)
        # Warm dark brushed bronze-gunmetal for the recessed golden vein housings
        bronze_col = mix((0.12, 0.105, 0.088), (0.26, 0.22, 0.165), l_norm)
        bronze_rough = np.clip(0.24 + 0.24 * arm[..., 1], 0.20, 0.50)
        # Cool dark machined titanium for console rails & cradle
        ti_col = mix((0.15, 0.16, 0.175), (0.30, 0.315, 0.335), l_norm)
        ti_rough = np.clip(0.22 + 0.22 * arm[..., 1], 0.18, 0.46)
        nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 1K CC0 photographic brushed bronze & titanium PBR textures (metal_plate_02)")
    else:
        brush = fnoise(n, 0.7, 401, ax=0.25, ay=3.0)
        bronze_col = mix((0.14, 0.12, 0.095), (0.24, 0.20, 0.15), sstep(brush, -1.0, 1.0))
        bronze_rough = np.clip(0.32 + 0.08 * np.tanh(brush), 0.22, 0.46)
        ti_col = mix((0.16, 0.17, 0.185), (0.28, 0.295, 0.315), sstep(brush, -1.0, 1.0))
        ti_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.44)
        nrm_u8 = to8(height_to_normal_f32(brush * 0.12, 1.5) * 0.5 + 0.5)

    save_rgb(to8(np.clip(bronze_col, 0.0, 1.0)), os.path.join(tex_dir, "bronze_albedo.png"))
    save_gray(bronze_rough, os.path.join(tex_dir, "bronze_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "bronze_normal.png"))

    save_rgb(to8(np.clip(ti_col, 0.0, 1.0)), os.path.join(tex_dir, "titanium_albedo.png"))
    save_gray(ti_rough, os.path.join(tex_dir, "titanium_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "titanium_normal.png"))


# =============================================================================
# 2. BLENDER MATERIALS
# =============================================================================
def load_packed_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    img.pack()
    return img


def make_pbr_mat(name, tex_dir, prefix, metallic=0.04, normal_strength=1.0):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")

    t_c = nt.nodes.new("ShaderNodeTexImage")
    t_c.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_albedo.png"), "sRGB")
    nt.links.new(t_c.outputs["Color"], bsdf.inputs["Base Color"])

    t_r = nt.nodes.new("ShaderNodeTexImage")
    t_r.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_rough.png"), "Non-Color")
    nt.links.new(t_r.outputs["Color"], bsdf.inputs["Roughness"])

    t_n = nt.nodes.new("ShaderNodeTexImage")
    t_n.image = load_packed_image(os.path.join(tex_dir, f"{prefix}_normal.png"), "Non-Color")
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
        "basalt": make_pbr_mat("arch_basalt", tex_dir, "basalt", metallic=0.05, normal_strength=1.45),
        "steps": make_pbr_mat("arch_steps", tex_dir, "steps", metallic=0.03, normal_strength=0.85),
        "console_stone": make_pbr_mat("arch_console_stone", tex_dir, "console", metallic=0.06, normal_strength=0.70),
        "bronze_trim": make_pbr_mat("arch_bronze_trim", tex_dir, "bronze", metallic=0.86, normal_strength=0.80),
        "titanium": make_pbr_mat("arch_titanium", tex_dir, "titanium", metallic=0.88, normal_strength=0.65),
        "gold_vein": make_simple_mat("arch_gold_vein", (0.88, 0.68, 0.26), metallic=0.92, roughness=0.18,
                                     emission=(1.0, 0.72, 0.24), emission_strength=2.5),
        "gold_node": make_simple_mat("arch_gold_node", (0.76, 0.56, 0.22), metallic=0.90, roughness=0.20,
                                     emission=(1.0, 0.75, 0.26), emission_strength=2.1),
        "lamp": make_simple_mat("arch_lamp", (0.25, 0.20, 0.14), metallic=0.10, roughness=0.22,
                                emission=(1.0, 0.80, 0.48), emission_strength=1.6),
    }


# =============================================================================
# 3. COORDINATE CONVERSION, PROCEDURAL 3D ROCK SCULPTING & MESH HELPERS
# =============================================================================
# Site coordinates: +X east (right), +Y up, +Z north (away from console).
# Blender is Z-up and glTF exporter (export_yup=True) maps Blender (bx, by, bz) -> glTF (bx, bz, -by).
# Therefore: site (x, y, z) -> Blender (x, -z, y).
def S(x, y, z):
    return Vector((x, -z, y))


def to_site(v):
    """Inverse of S(): Blender (bx, by, bz) -> site (x, y, z)."""
    return (v.x, v.z, -v.y)


def _hash3(ix, iy, iz):
    n = (ix * 374761393 + iy * 668265263 + iz * 2147483647) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFFFF) / 16777216.0


def value_noise_3d(x, y, z):
    ix, iy, iz = math.floor(x), math.floor(y), math.floor(z)
    fx, fy, fz = x - ix, y - iy, z - iz
    ux = fx * fx * (3.0 - 2.0 * fx)
    uy = fy * fy * (3.0 - 2.0 * fy)
    uz = fz * fz * (3.0 - 2.0 * fz)
    c000 = _hash3(ix, iy, iz)
    c100 = _hash3(ix + 1, iy, iz)
    c010 = _hash3(ix, iy + 1, iz)
    c110 = _hash3(ix + 1, iy + 1, iz)
    c001 = _hash3(ix, iy, iz + 1)
    c101 = _hash3(ix + 1, iy, iz + 1)
    c011 = _hash3(ix, iy + 1, iz + 1)
    c111 = _hash3(ix + 1, iy + 1, iz + 1)
    x00 = c000 + (c100 - c000) * ux
    x10 = c010 + (c110 - c010) * ux
    x01 = c001 + (c101 - c001) * ux
    x11 = c011 + (c111 - c011) * ux
    y0 = x00 + (x10 - x00) * uy
    y1 = x01 + (x11 - x01) * uy
    return y0 + (y1 - y0) * uz


def rock_fbm_3d(x, y, z):
    """Multi-scale volcanic rock cleavage & chiseled strata height in [-1, 1]."""
    # Anisotropic strata (slightly compressed vertically like volcanic basalt bedding)
    n1 = value_noise_3d(x * 0.85, y * 1.35, z * 0.85) * 2.0 - 1.0
    # Ridged angular cleavage planes
    r1 = 1.0 - 2.0 * abs(value_noise_3d(x * 1.9 + 5.3, y * 1.6 - 2.1, z * 1.9 + 1.7) * 2.0 - 1.0)
    # Medium chiseled stone relief
    n2 = value_noise_3d(x * 3.8 + 11.1, y * 3.8 + 3.7, z * 3.8 - 4.2) * 2.0 - 1.0
    # Crisp micro-chipping
    n3 = value_noise_3d(x * 7.5 - 3.3, y * 7.5 + 8.9, z * 7.5 + 2.4) * 2.0 - 1.0
    return 0.42 * n1 + 0.30 * r1 + 0.18 * n2 + 0.10 * n3


def dist_point_to_seg_2d(px, py, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    l2 = dx * dx + dy * dy
    if l2 < 1e-12:
        return math.hypot(px - a[0], py - a[1])
    t = max(0.0, min(1.0, ((px - a[0]) * dx + (py - a[1]) * dy) / l2))
    return math.hypot(px - (a[0] + t * dx), py - (a[1] + t * dy))


def subdivide_to_density(bm, max_edge_len=0.34, max_passes=4):
    """Subdivide long edges to produce a clean high-density mesh for geometric rock sculpting."""
    for _ in range(max_passes):
        long_edges = [e for e in bm.edges if e.calc_length() > max_edge_len]
        if not long_edges:
            break
        bmesh.ops.subdivide_edges(
            bm,
            edges=long_edges,
            cuts=1,
            use_grid_fill=True,
            use_single_edge=True,
        )
    # Triangulate any remaining n-gons cleanly before sculpting
    ngons = [f for f in bm.faces if len(f.verts) > 4]
    if ngons:
        bmesh.ops.triangulate(bm, faces=ngons)
    bm.normal_update()


def sculpt_rock_bmesh(bm, amp=0.026, chip_amp=0.018, protected_segs=None, protect_radius=0.17,
                      keep_bottom_y=None):
    """Apply real multi-scale geometric volcanic rock displacement & chipped bevel erosion."""
    bm.normal_update()
    # Precompute vertex normals & convexity before moving vertices
    v_norms = {}
    v_edge_factor = {}
    for v in bm.verts:
        n = v.normal.copy()
        if n.length < 1e-6:
            n = Vector((0.0, 0.0, 1.0))
        else:
            n.normalize()
        v_norms[v.index] = n
        # Detect convex bevel ridges for subtle stone chipping
        min_dot = 1.0
        for e in v.link_edges:
            if len(e.link_faces) == 2:
                d = max(-1.0, min(1.0, e.link_faces[0].normal.dot(e.link_faces[1].normal)))
                if d < min_dot:
                    min_dot = d
        v_edge_factor[v.index] = max(0.0, min(1.0, (1.0 - min_dot) * 1.5))

    for v in bm.verts:
        sx, sy, sz = to_site(v.co)
        n = v_norms[v.index]

        # Protect ground contact plane so monolith sits flush on platform
        mask = 1.0
        if keep_bottom_y is not None and sy < keep_bottom_y + 0.16:
            t = max(0.0, (sy - keep_bottom_y) / 0.16)
            mask *= t * t

        # Protect recessed golden-vein & bronze channel corridors so trim stays razor-sharp
        recess = 0.0
        if protected_segs:
            min_d = 1e9
            for a, b in protected_segs:
                d = dist_point_to_seg_2d(sx, sy, a, b)
                if d < min_d:
                    min_d = d
            if min_d < protect_radius:
                t = max(0.0, min(1.0, (min_d - 0.065) / (protect_radius - 0.065)))
                mask *= t * t * (3.0 - 2.0 * t)
                # Slightly carve a crisp recessed stone bed directly under the bronze channel housing
                if min_d < 0.072 and abs(n.y) > 0.5:
                    recess = -0.012 * (1.0 - min_d / 0.072)

        h = rock_fbm_3d(sx, sy, sz)
        # Chipped stone bevel erosion along sharp ridges
        ef = v_edge_factor[v.index]
        chip = 0.0
        if ef > 0.12:
            cn = value_noise_3d(sx * 5.2 + 2.7, sy * 5.2 - 1.3, sz * 5.2 + 6.1)
            if cn < 0.36:
                chip = -chip_amp * ef * ((0.36 - cn) / 0.36) ** 1.4

        disp = (h * amp + chip) * mask + recess
        v.co += n * disp

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()


def finalize_mesh_obj(name, bm, mat, tile_m=2.6, block_tone=0.5, base_ao=1.0,
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=0.0):
    """Assign cubic world-space UVs, compute geometric curvature wear + cavity AO in COLOR_0, create object."""
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    # Optional edge-split for crisp architectural creases + smooth sculpted rock faces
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

    # Compute per-vertex geometric curvature: convex ridges -> wear (R), concave crevices -> cavity AO (G)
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

        # Neighbor centroid relative to vertex along normal gives signed mean curvature
        nbr_sum = Vector((0.0, 0.0, 0.0))
        nbr_cnt = 0
        min_dot = 1.0
        for e in v.link_edges:
            other = e.other_vert(v)
            nbr_sum += other.co
            nbr_cnt += 1
            if len(e.link_faces) == 2:
                d = max(-1.0, min(1.0, e.link_faces[0].normal.dot(e.link_faces[1].normal)))
                if d < min_dot:
                    min_dot = d
        curv = 0.0
        if nbr_cnt > 0:
            nbr_avg = nbr_sum / nbr_cnt
            curv = (v.co - nbr_avg).dot(avg_n)

        # Convex ridge wear (from both sharp architectural bevels and sculpted rock ridges)
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.40)) if curv > 0.0005 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 22.0))
        wear = max(angle_wear * 0.90, ridge_wear * 0.72) * edge_wear_boost
        vert_wear[v.index] = max(0.0, min(1.0, wear))

        # Concave cavity AO (darkens sculpted rock troughs & crevices)
        cav_ao = 1.0 - max(0.0, min(0.45, -curv * 20.0))
        vert_cav[v.index] = cav_ao

    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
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
            if contact_y is not None:
                dy = p.z - contact_y
                if dy < 0.70:
                    ao *= 0.56 + 0.44 * max(0.0, min(1.0, dy / 0.70))
            if n.z < -0.5:
                ao *= 0.70
            loop[col_layer] = (wear, max(0.22, min(1.0, ao)), block_tone, 1.0)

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


def build_extruded_poly_xy(poly_xy, z_center, half_z, bevel_offset=0.18, bevel_segments=3,
                           bevel_profile=0.55):
    """Build a beveled 3D prism in site coordinates from a 2D XY polygon extruded along Z."""
    area = 0.0
    n = len(poly_xy)
    for i in range(n):
        x0, y0 = poly_xy[i]
        x1, y1 = poly_xy[(i + 1) % n]
        area += x0 * y1 - x1 * y0
    pts = list(poly_xy) if area > 0 else list(reversed(poly_xy))

    bm = bmesh.new()
    z0 = z_center - half_z
    z1 = z_center + half_z
    front_verts = [bm.verts.new(S(x, y, z0)) for (x, y) in pts]
    back_verts = [bm.verts.new(S(x, y, z1)) for (x, y) in pts]

    bm.faces.new(front_verts)
    bm.faces.new(list(reversed(back_verts)))
    for i in range(n):
        j = (i + 1) % n
        bm.faces.new([front_verts[i], back_verts[i], back_verts[j], front_verts[j]])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=bevel_offset,
            offset_type="OFFSET",
            segments=bevel_segments,
            profile=bevel_profile,
            affect="EDGES",
            clamp_overlap=True,
        )
    return bm


def build_chamfer_box(center_site, axis_x, axis_y, axis_z, half_extents, bevel_offset=0.02, segments=2):
    """Build a beveled oriented box in site coordinates."""
    bm = bmesh.new()
    hx, hy, hz = half_extents
    cx, cy, cz = center_site
    ax = Vector(axis_x).normalized()
    ay = Vector(axis_y).normalized()
    az = Vector(axis_z).normalized()
    c = Vector((cx, cy, cz))

    corners = []
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                p = c + ax * (sx * hx) + ay * (sy * hy) + az * (sz * hz)
                corners.append(bm.verts.new(S(p.x, p.y, p.z)))

    face_idx = [
        (0, 1, 3, 2), (4, 6, 7, 5),
        (0, 4, 5, 1), (2, 3, 7, 6),
        (0, 2, 6, 4), (1, 5, 7, 3),
    ]
    for fi in face_idx:
        bm.faces.new([corners[k] for k in fi])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=bevel_offset,
            offset_type="OFFSET",
            segments=segments,
            profile=0.5,
            affect="EDGES",
            clamp_overlap=True,
        )
    return bm


def add_segment_xy(bm_list, a, b, z_center, half_w, half_z, extend_factor=0.85, bevel_frac=0.25):
    """Create a crisp bar along segment a -> b in the site XY plane."""
    dx = b[0] - a[0]
    dy = b[1] - a[1]
    length = math.hypot(dx, dy)
    if length < 1e-6:
        return
    ux, uy = dx / length, dy / length
    px, py = -uy, ux
    mid = ((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, z_center)
    bm = build_chamfer_box(
        mid,
        (ux, uy, 0.0),
        (px, py, 0.0),
        (0.0, 0.0, 1.0),
        (length * 0.5 + half_w * extend_factor, half_w, half_z),
        bevel_offset=min(half_w, half_z) * bevel_frac,
        segments=1,
    )
    bm_list.append(bm)


def merge_bmeshes(bm_list):
    """Merge a list of bmeshes into one bmesh."""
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


# =============================================================================
# 4. ULTRA-HD PRISMATIC ARCH, BLOCK-BUILT HEX STEPS & MARBLE/TITANIUM CONSOLE
# =============================================================================
def build_arch_scene(mats):
    objs = []

    # -------------------------------------------------------------------------
    # A. 6-Step Hexagonal Platform Built from Individual Chamfered Stone Blocks
    # -------------------------------------------------------------------------
    radii = [9.6, 8.9, 8.2, 7.5, 6.8, 6.1]
    step_h = 0.20

    # Solid inner dark core under the steps so there are zero light-leaks through masonry joints
    for s, r in enumerate(radii):
        r_core = r - 0.10
        bottom = -0.80 if s == 0 else s * step_h - 0.02
        top = (s + 1) * step_h - 0.015
        bm = bmesh.new()
        bot_v, top_v = [], []
        for k in range(6):
            ang = math.pi * k / 3.0
            x, z = math.cos(ang) * r_core, math.sin(ang) * r_core
            bot_v.append(bm.verts.new(S(x, bottom, z)))
            top_v.append(bm.verts.new(S(x, top, z)))
        bm.faces.new(list(reversed(bot_v)))
        bm.faces.new(top_v)
        for k in range(6):
            j = (k + 1) % 6
            bm.faces.new([bot_v[k], bot_v[j], top_v[j], top_v[k]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        objs.append(finalize_mesh_obj(f"platform_core_{s}", bm, mats["steps"],
                                      tile_m=2.6, block_tone=0.32, base_ao=0.55))

    # Individual chamfered dark stone blocks wrapping all 6 hexagonal steps (3 tone groups for variety)
    step_block_groups = [[], [], []]
    for s, r in enumerate(radii):
        y_bot = -0.32 if s == 0 else s * step_h - 0.01
        y_top = (s + 1) * step_h
        blk_h = y_top - y_bot
        tread_depth = 0.78 if s < 5 else 0.84
        for k in range(6):
            a0 = math.pi * k / 3.0
            a1 = math.pi * ((k + 1) % 6) / 3.0
            p0 = Vector((math.cos(a0) * r, 0.0, math.sin(a0) * r))
            p1 = Vector((math.cos(a1) * r, 0.0, math.sin(a1) * r))
            edge = p1 - p0
            side_len = edge.length
            edir = edge / side_len
            # Outward normal in site XZ plane
            out = Vector((0.0, 1.0, 0.0)).cross(edir).normalized()
            if out.dot(p0 + p1) < 0.0:
                out = -out

            # Split each hexagonal side into individual stone blocks (~1.05 m each, staggered per tier)
            n_blocks = max(6, int(round(side_len / 1.05)))
            joint_gap = 0.014
            # Slight miter extension at corners so adjacent hexagonal edges interlock crisply
            for bi in range(n_blocks):
                t0 = bi / n_blocks
                t1 = (bi + 1) / n_blocks
                # Inset slightly at joints between blocks
                l0 = t0 * side_len + (joint_gap * 0.5 if bi > 0 else -0.02)
                l1 = t1 * side_len - (joint_gap * 0.5 if bi < n_blocks - 1 else -0.02)
                seg_len = max(0.25, l1 - l0)
                mid_xz = p0 + edir * ((l0 + l1) * 0.5) - out * (tread_depth * 0.5 - 0.01)
                # Subtle organic stone-mason height jitter (±2.5 mm)
                h_jit = (_hash3(s * 17 + k, bi * 31, 91) - 0.5) * 0.005
                cy = (y_bot + y_top + h_jit) * 0.5
                bh = (blk_h + h_jit) * 0.5
                bm = build_chamfer_box(
                    (mid_xz.x, cy, mid_xz.z),
                    (edir.x, 0.0, edir.z),
                    (0.0, 1.0, 0.0),
                    (out.x, 0.0, out.z),
                    (seg_len * 0.5, bh, tread_depth * 0.5),
                    bevel_offset=0.018,
                    segments=1,
                )
                grp = (s + k + bi) % 3
                step_block_groups[grp].append(bm)

    # Top hexagonal terrace individual chamfered paver tiles (around the arch footprint)
    top_y = 6 * step_h
    tile_sz = 1.08
    for gx in range(-5, 6):
        for gz in range(-5, 6):
            tx = gx * tile_sz + (0.54 if gz % 2 else 0.0)
            tz = gz * tile_sz
            # Stay inside the inner top hexagon (apothem ~ 5.28 m)
            if abs(tz) > 4.55 or abs(tx * 0.866 + tz * 0.5) > 4.55 or abs(tx * 0.866 - tz * 0.5) > 4.55:
                continue
            h_jit = (_hash3(gx + 50, gz + 50, 77) - 0.5) * 0.004
            bm = build_chamfer_box(
                (tx, top_y - 0.03 + h_jit * 0.5, tz),
                (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0),
                (tile_sz * 0.492, 0.032 + h_jit * 0.5, tile_sz * 0.492),
                bevel_offset=0.012,
                segments=1,
            )
            step_block_groups[(gx + gz) % 3].append(bm)

    for grp_idx, bms in enumerate(step_block_groups):
        tone = 0.40 + 0.07 * grp_idx
        objs.append(finalize_mesh_obj(
            f"platform_blocks_{grp_idx}", merge_bmeshes(bms), mats["steps"],
            tile_m=2.4, block_tone=tone, base_ao=0.95, edge_wear_boost=1.05,
        ))

    # Recessed warm amber step riser lamps framed in dark bronze bezels on top hexagonal riser
    lamp_bms = []
    lamp_bezel_bms = []
    for k in range(6):
        a0 = math.pi * k / 3.0
        a1 = math.pi * ((k + 1) % 6) / 3.0
        p0 = Vector((math.cos(a0) * 6.13, 0.0, math.sin(a0) * 6.13))
        p1 = Vector((math.cos(a1) * 6.13, 0.0, math.sin(a1) * 6.13))
        edge = (p1 - p0).normalized()
        out = Vector((0.0, 1.0, 0.0)).cross(edge).normalized()
        if out.dot(p0 + p1) < 0.0:
            out = -out
        for t in (0.28, 0.50, 0.72):
            p = p0.lerp(p1, t) + Vector((0.0, 1.09, 0.0))
            lamp_bezel_bms.append(build_chamfer_box(
                (p.x, p.y, p.z),
                (edge.x, edge.y, edge.z), (0.0, 1.0, 0.0), (out.x, out.y, out.z),
                (0.165, 0.024, 0.014), bevel_offset=0.005, segments=1,
            ))
            p_lens = p + out * 0.008
            lamp_bms.append(build_chamfer_box(
                (p_lens.x, p_lens.y, p_lens.z),
                (edge.x, edge.y, edge.z), (0.0, 1.0, 0.0), (out.x, out.y, out.z),
                (0.135, 0.013, 0.012), bevel_offset=0.003, segments=1,
            ))
    objs.append(finalize_mesh_obj("platform_lamps", merge_bmeshes(lamp_bms), mats["lamp"],
                                  tile_m=1.0, block_tone=0.5, base_ao=1.0))

    # -------------------------------------------------------------------------
    # B. Monumental Asymmetric Sculpted Volcanic Basalt Arch (~2.8 m deep)
    # -------------------------------------------------------------------------
    # Inner hexagonal opening (exact match to gate_renderer.cpp curtain clip!)
    I0 = (-2.15, 1.22)
    I1 = (-3.25, 3.65)
    I2 = (-1.65, 8.75)
    I2b = (0.00, 8.52)
    I3 = (1.65, 8.30)
    I4 = (3.25, 3.65)
    I5 = (2.15, 1.22)

    # Outer asymmetric monumental silhouette
    O0 = (-3.92, 1.20)
    O1 = (-5.58, 3.70)
    O2 = (-3.12, 11.48)
    O2bL = (-0.10, 10.66)
    O2bR = (-0.10, 10.12)
    O3 = (3.15, 9.46)
    O4 = (5.48, 3.55)
    O5 = (3.92, 1.20)

    half_z = 1.38  # 2.76 m total monolith depth

    def lerp2(a, b, t):
        return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)

    def out_normal_2d(a, b, sign=1.0):
        dx, dy = b[0] - a[0], b[1] - a[1]
        l = math.hypot(dx, dy)
        return (sign * (-dy / l), sign * (dx / l))

    # Golden vein polylines (used both to build bronze housings + veins AND to mask rock sculpting)
    inner_ring = [I0, I1, I2, I3, I4, I5]
    mid_ring = [
        lerp2(I0, O0, 0.42),
        lerp2(I1, O1, 0.42),
        lerp2(I2, O2, 0.40),
        lerp2(I3, O3, 0.40),
        lerp2(I4, O4, 0.42),
        lerp2(I5, O5, 0.42),
    ]
    mid_crown = lerp2(mid_ring[2], mid_ring[3], 0.48)
    peak_tip = lerp2(O2, I2, 0.08)

    protected_vein_segs = [
        (mid_ring[0], mid_ring[1]),
        (mid_ring[1], mid_ring[2]),
        (mid_ring[2], mid_crown),
        (mid_crown, mid_ring[3]),
        (mid_ring[3], mid_ring[4]),
        (mid_ring[4], mid_ring[5]),
        (mid_ring[2], peak_tip),
        (I0, I1), (I1, I2), (I2, I3), (I3, I4), (I4, I5),
    ]

    # 6 main high-density sculpted interlocking basalt monolith slabs
    main_slabs = [
        ("arch_slab_lower_left",  [I0, O0, O1, I1],    0.0, half_z,        0.19, 0.44),
        ("arch_slab_upper_left",  [I1, O1, O2, I2],    0.0, half_z + 0.03, 0.20, 0.56),
        ("arch_slab_crown_left",  [I2, O2, O2bL, I2b], 0.0, half_z + 0.12, 0.21, 0.62),
        ("arch_slab_crown_right", [I2b, O2bR, O3, I3], 0.0, half_z - 0.07, 0.19, 0.40),
        ("arch_slab_upper_right", [I3, O3, O4, I4],    0.0, half_z,        0.20, 0.52),
        ("arch_slab_lower_right", [I4, O4, O5, I5],    0.0, half_z,        0.19, 0.43),
    ]
    for sname, poly, zc, hz, bev, tone in main_slabs:
        bm = build_extruded_poly_xy(poly, zc, hz, bevel_offset=bev, bevel_segments=3, bevel_profile=0.55)
        subdivide_to_density(bm, max_edge_len=0.34, max_passes=4)
        sculpt_rock_bmesh(bm, amp=0.028, chip_amp=0.020, protected_segs=protected_vein_segs,
                          protect_radius=0.18, keep_bottom_y=1.20)
        objs.append(finalize_mesh_obj(sname, bm, mats["basalt"], tile_m=2.5,
                                      block_tone=tone, base_ao=0.96, contact_y=1.20,
                                      edge_wear_boost=1.25, smooth_angle_deg=44.0))

    # Sculpted recessed inner jamb chamfer frames (catching intense warm golden portal light!)
    inner_pairs = [
        (I0, I1, O0, O1),
        (I1, I2, O1, O2),
        (I2, I2b, O2, O2bL),
        (I2b, I3, O2bR, O3),
        (I3, I4, O3, O4),
        (I4, I5, O4, O5),
    ]
    for idx, (ia, ib, oa, ob) in enumerate(inner_pairs):
        ja = lerp2(ia, oa, 0.17)
        jb = lerp2(ib, ob, 0.17)
        bm = build_extruded_poly_xy([ia, ja, jb, ib], 0.0, half_z - 0.23,
                                    bevel_offset=0.11, bevel_segments=3, bevel_profile=0.52)
        subdivide_to_density(bm, max_edge_len=0.36, max_passes=3)
        sculpt_rock_bmesh(bm, amp=0.016, chip_amp=0.012, protected_segs=protected_vein_segs,
                          protect_radius=0.14, keep_bottom_y=1.20)
        objs.append(finalize_mesh_obj(f"arch_inner_jamb_{idx}", bm, mats["basalt"], tile_m=2.3,
                                      block_tone=0.49, base_ao=0.92, contact_y=1.20,
                                      edge_wear_boost=1.20, smooth_angle_deg=44.0))

    # Threshold sill flush with the hexagonal opening base (3 interlocking carved basalt sill stones)
    for si, sx_c in enumerate((-1.48, 0.0, 1.48)):
        sw = 0.72 if si != 1 else 0.74
        sill_bm = build_chamfer_box((sx_c, 1.22, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                    (sw, 0.045, 1.16), bevel_offset=0.020, segments=2)
        objs.append(finalize_mesh_obj(f"arch_sill_{si}", sill_bm, mats["basalt"], tile_m=2.0,
                                      block_tone=0.42 + 0.05 * si, base_ao=0.90))

    # Stepped layered outer flank stone armor buttresses (multi-tiered matching concept art)
    # 1. Left upper primary & secondary stepped buttress plates
    l_lo = lerp2(O1, O2, 0.06)
    l_hi = lerp2(O1, O2, 0.68)
    l_n = out_normal_2d(O1, O2, -1.0)
    l_poly = [
        (l_lo[0] + 0.24, l_lo[1]),
        (l_lo[0] + l_n[0] * 0.60, l_lo[1] + l_n[1] * 0.60),
        (l_hi[0] + l_n[0] * 0.42, l_hi[1] + l_n[1] * 0.42),
        (l_hi[0] + 0.24, l_hi[1]),
    ]
    bm = build_extruded_poly_xy(l_poly, 0.0, 1.00, bevel_offset=0.14, bevel_segments=3, bevel_profile=0.55)
    subdivide_to_density(bm, max_edge_len=0.36, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.024, chip_amp=0.018)
    objs.append(finalize_mesh_obj("arch_flank_left_upper", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.38, base_ao=0.86, edge_wear_boost=1.25, smooth_angle_deg=44.0))

    # Left upper secondary interlocking cap plate (layered masonry step!)
    l2_lo = lerp2(O1, O2, 0.36)
    l2_hi = lerp2(O1, O2, 0.84)
    l2_poly = [
        (l2_lo[0] + 0.30, l2_lo[1]),
        (l2_lo[0] + l_n[0] * 0.26, l2_lo[1] + l_n[1] * 0.26),
        (l2_hi[0] + l_n[0] * 0.22, l2_hi[1] + l_n[1] * 0.22),
        (l2_hi[0] + 0.30, l2_hi[1]),
    ]
    bm = build_extruded_poly_xy(l2_poly, 0.0, 1.24, bevel_offset=0.10, bevel_segments=2)
    subdivide_to_density(bm, max_edge_len=0.38, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.020, chip_amp=0.015)
    objs.append(finalize_mesh_obj("arch_flank_left_cap", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.50, base_ao=0.88, edge_wear_boost=1.20, smooth_angle_deg=44.0))

    # 2. Right upper primary & secondary stepped buttress plates
    r_lo = lerp2(O4, O3, 0.06)
    r_hi = lerp2(O4, O3, 0.64)
    r_n = out_normal_2d(O4, O3, 1.0)
    r_poly = [
        (r_lo[0] - 0.24, r_lo[1]),
        (r_hi[0] - 0.24, r_hi[1]),
        (r_hi[0] + r_n[0] * 0.42, r_hi[1] + r_n[1] * 0.42),
        (r_lo[0] + r_n[0] * 0.58, r_lo[1] + r_n[1] * 0.58),
    ]
    bm = build_extruded_poly_xy(r_poly, 0.0, 1.00, bevel_offset=0.14, bevel_segments=3, bevel_profile=0.55)
    subdivide_to_density(bm, max_edge_len=0.36, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.024, chip_amp=0.018)
    objs.append(finalize_mesh_obj("arch_flank_right_upper", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.40, base_ao=0.86, edge_wear_boost=1.25, smooth_angle_deg=44.0))

    r2_lo = lerp2(O4, O3, 0.34)
    r2_hi = lerp2(O4, O3, 0.82)
    r2_poly = [
        (r2_lo[0] - 0.30, r2_lo[1]),
        (r2_hi[0] - 0.30, r2_hi[1]),
        (r2_hi[0] + r_n[0] * 0.22, r2_hi[1] + r_n[1] * 0.22),
        (r2_lo[0] + r_n[0] * 0.26, r2_lo[1] + r_n[1] * 0.26),
    ]
    bm = build_extruded_poly_xy(r2_poly, 0.0, 1.22, bevel_offset=0.10, bevel_segments=2)
    subdivide_to_density(bm, max_edge_len=0.38, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.020, chip_amp=0.015)
    objs.append(finalize_mesh_obj("arch_flank_right_cap", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.52, base_ao=0.88, edge_wear_boost=1.20, smooth_angle_deg=44.0))

    # 3. Lower outer buttress plinths (left & right lower flanks)
    ll_lo = lerp2(O0, O1, 0.10)
    ll_hi = lerp2(O0, O1, 0.80)
    ll_n = out_normal_2d(O0, O1, -1.0)
    ll_poly = [
        (ll_lo[0] + 0.18, ll_lo[1]),
        (ll_lo[0] + ll_n[0] * 0.30, ll_lo[1] + ll_n[1] * 0.30),
        (ll_hi[0] + ll_n[0] * 0.36, ll_hi[1] + ll_n[1] * 0.36),
        (ll_hi[0] + 0.18, ll_hi[1]),
    ]
    bm = build_extruded_poly_xy(ll_poly, 0.0, 1.08, bevel_offset=0.11, bevel_segments=2)
    subdivide_to_density(bm, max_edge_len=0.38, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.020, chip_amp=0.015, keep_bottom_y=1.20)
    objs.append(finalize_mesh_obj("arch_flank_left_lower", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.39, base_ao=0.84, contact_y=1.20, smooth_angle_deg=44.0))

    rl_lo = lerp2(O5, O4, 0.10)
    rl_hi = lerp2(O5, O4, 0.80)
    rl_n = out_normal_2d(O5, O4, 1.0)
    rl_poly = [
        (rl_lo[0] - 0.18, rl_lo[1]),
        (rl_hi[0] - 0.18, rl_hi[1]),
        (rl_hi[0] + rl_n[0] * 0.36, rl_hi[1] + rl_n[1] * 0.36),
        (rl_lo[0] + rl_n[0] * 0.30, rl_lo[1] + rl_n[1] * 0.30),
    ]
    bm = build_extruded_poly_xy(rl_poly, 0.0, 1.08, bevel_offset=0.11, bevel_segments=2)
    subdivide_to_density(bm, max_edge_len=0.38, max_passes=3)
    sculpt_rock_bmesh(bm, amp=0.020, chip_amp=0.015, keep_bottom_y=1.20)
    objs.append(finalize_mesh_obj("arch_flank_right_lower", bm, mats["basalt"], tile_m=2.5,
                                  block_tone=0.41, base_ao=0.84, contact_y=1.20, smooth_angle_deg=44.0))

    # -------------------------------------------------------------------------
    # C. Dark Brushed-Bronze Channel Housings, Corner Brackets & Golden Veins
    # -------------------------------------------------------------------------
    bronze_bms = list(lamp_bezel_bms)
    vein_bms = []

    # Threshold sill bronze channel + golden line
    bronze_bms.append(build_chamfer_box((0.0, 1.258, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                        (2.22, 0.012, 0.125), bevel_offset=0.005, segments=1))
    vein_bms.append(build_chamfer_box((0.0, 1.268, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                      (2.16, 0.011, 0.068), bevel_offset=0.004, segments=1))

    for face in (-1.0, 1.0):
        z_face = face * (half_z + 0.008)
        z_ul = face * (half_z + 0.036)
        z_crown_l = face * (half_z + 0.126)
        z_crown_r = face * (half_z - 0.062)
        z_inner = face * (half_z - 0.215)

        # Helper to emit a dark brushed-bronze channel housing with a razor-thin golden vein nested inside
        def add_framed_vein(a, b, zc, vein_w=0.022, vein_z=0.016, housing_w=0.068, housing_z=0.018):
            add_segment_xy(bronze_bms, a, b, zc - face * 0.004, housing_w, housing_z, extend_factor=0.95)
            add_segment_xy(vein_bms, a, b, zc + face * 0.009, vein_w, vein_z, extend_factor=0.85)

        # Continuous outer mid-frame hexagonal bronze-housed golden groove
        add_framed_vein(mid_ring[0], mid_ring[1], z_face)
        add_framed_vein(mid_ring[1], mid_ring[2], z_ul)
        add_framed_vein(mid_ring[2], mid_crown, z_crown_l)
        add_framed_vein(mid_crown, mid_ring[3], z_crown_r)
        add_framed_vein(mid_ring[3], mid_ring[4], z_face)
        add_framed_vein(mid_ring[4], mid_ring[5], z_face)

        # Iconic upper-left diagonal crown seam rising cleanly to peak O2
        add_framed_vein(mid_ring[2], peak_tip, z_crown_l, vein_w=0.019, housing_w=0.058)

        # Continuous inner-rim golden glowing frame with dark bronze collar
        for i in range(5):
            add_framed_vein(inner_ring[i], inner_ring[i + 1], z_inner, vein_w=0.025, vein_z=0.020,
                            housing_w=0.062, housing_z=0.020)
        add_framed_vein(I0, I5, z_inner, vein_w=0.021, vein_z=0.016, housing_w=0.056, housing_z=0.016)

        # Sleek flush dark-bronze corner collars at hexagonal slab joints
        joint_corners = [
            (mid_ring[1], z_ul, -0.35),
            (mid_ring[2], z_crown_l, 0.25),
            (mid_ring[3], z_crown_r, -0.25),
            (mid_ring[4], z_face, 0.35),
            (mid_crown, z_crown_l, -0.14),
        ]
        for (cx, cy), cz, ang in joint_corners:
            ca, sa = math.cos(ang), math.sin(ang)
            bronze_bms.append(build_chamfer_box(
                (cx, cy, cz - face * 0.002),
                (ca, sa, 0.0), (-sa, ca, 0.0), (0.0, 0.0, 1.0),
                (0.072, 0.072, 0.019), bevel_offset=0.008, segments=1,
            ))

    # Inner jamb luminous golden core strips facing directly into the opening
    for i in range(5):
        add_segment_xy(bronze_bms, inner_ring[i], inner_ring[i + 1], 0.0, 0.048, 0.11, extend_factor=0.8)
        add_segment_xy(vein_bms, inner_ring[i], inner_ring[i + 1], 0.0, 0.022, 0.068, extend_factor=0.8)

    # 7 sculpted bronze-framed golden harmonic lock bars along the mid-frame hexagonal vein
    lock_pts = [
        lerp2(mid_ring[0], mid_ring[1], 0.55),
        lerp2(mid_ring[1], mid_ring[2], 0.30),
        lerp2(mid_ring[1], mid_ring[2], 0.72),
        lerp2(mid_ring[4], mid_ring[5], 0.45),
        lerp2(mid_ring[3], mid_ring[4], 0.70),
        lerp2(mid_ring[3], mid_ring[4], 0.28),
        lerp2(mid_ring[2], mid_ring[3], 0.50),
    ]
    lock_dirs = [
        (mid_ring[1][0] - mid_ring[0][0], mid_ring[1][1] - mid_ring[0][1]),
        (mid_ring[2][0] - mid_ring[1][0], mid_ring[2][1] - mid_ring[1][1]),
        (mid_ring[2][0] - mid_ring[1][0], mid_ring[2][1] - mid_ring[1][1]),
        (mid_ring[5][0] - mid_ring[4][0], mid_ring[5][1] - mid_ring[4][1]),
        (mid_ring[4][0] - mid_ring[3][0], mid_ring[4][1] - mid_ring[3][1]),
        (mid_ring[4][0] - mid_ring[3][0], mid_ring[4][1] - mid_ring[3][1]),
        (mid_ring[3][0] - mid_ring[2][0], mid_ring[3][1] - mid_ring[2][1]),
    ]
    node_bms = []
    for i in range(7):
        dx, dy = lock_dirs[i]
        l = math.hypot(dx, dy)
        ux, uy = dx / l, dy / l
        px, py = -uy, ux
        z_off = (half_z + 0.132) if i == 6 else (half_z + 0.042 if i in (1, 2) else half_z + 0.018)
        for face in (-1.0, 1.0):
            # Dark bronze lock bezel housing
            bronze_bms.append(build_chamfer_box(
                (lock_pts[i][0], lock_pts[i][1], face * z_off),
                (ux, uy, 0.0), (px, py, 0.0), (0.0, 0.0, 1.0),
                (0.24, 0.088, 0.024), bevel_offset=0.010, segments=2,
            ))
            # Glowing golden lock core nested inside bezel
            node_bms.append(build_chamfer_box(
                (lock_pts[i][0], lock_pts[i][1], face * (z_off + 0.014)),
                (ux, uy, 0.0), (px, py, 0.0), (0.0, 0.0, 1.0),
                (0.175, 0.046, 0.018), bevel_offset=0.007, segments=1,
            ))

    objs.append(finalize_mesh_obj("arch_bronze_trim", merge_bmeshes(bronze_bms), mats["bronze_trim"],
                                  tile_m=1.4, block_tone=0.50, base_ao=0.94, edge_wear_boost=0.80))
    objs.append(finalize_mesh_obj("arch_gold_veins", merge_bmeshes(vein_bms), mats["gold_vein"],
                                  tile_m=1.0, block_tone=0.50, base_ao=1.0))
    objs.append(finalize_mesh_obj("arch_gold_nodes", merge_bmeshes(node_bms), mats["gold_node"],
                                  tile_m=1.0, block_tone=0.50, base_ao=1.0))

    # -------------------------------------------------------------------------
    # D. Sculpted Console Pedestal (Honed Black Veined Marble + Machined Frame)
    # -------------------------------------------------------------------------
    cz = -16.0
    # Tiered beveled base plinth (basalt lower plinth + machined metallic upper collar)
    base_bm = build_chamfer_box((0.0, 0.024, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                (0.50, 0.024, 0.34), bevel_offset=0.012, segments=2)
    objs.append(finalize_mesh_obj("console_base", base_bm, mats["steps"], tile_m=1.2,
                                  block_tone=0.45, base_ao=0.92))

    # Slender backward-leaning veined black-and-white marble pedestal core (~11 deg tilt)
    ped_tilt = 0.19
    ped_up = (0.0, math.cos(ped_tilt), math.sin(ped_tilt))
    ped_fwd = (0.0, -math.sin(ped_tilt), math.cos(ped_tilt))
    ped_center = (0.0, 0.49, cz + 0.03)
    ped_bm = build_chamfer_box(ped_center, (1, 0, 0), ped_up, ped_fwd,
                               (0.255, 0.465, 0.125), bevel_offset=0.022, segments=3)
    objs.append(finalize_mesh_obj("console_pedestal", ped_bm, mats["console_stone"], tile_m=0.88,
                                  block_tone=0.50, base_ao=0.96, contact_y=0.0, smooth_angle_deg=35.0))

    # Machined dark brushed-titanium chassis: plinth collar, flanking sculpted side rails,
    # rear structural spine + cooling louvers, and beveled angled screen cradle bezel!
    rail_bms = []
    # Upper base metallic collar
    rail_bms.append(build_chamfer_box((0.0, 0.056, cz + 0.005), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                      (0.40, 0.016, 0.24), bevel_offset=0.008, segments=2))
    # Flanking sculpted brushed-titanium side rails with stepped outer flanges
    for s in (-1.0, 1.0):
        rail_bms.append(build_chamfer_box(
            (s * 0.285, ped_center[1], ped_center[2]),
            (1, 0, 0), ped_up, ped_fwd,
            (0.044, 0.485, 0.160), bevel_offset=0.014, segments=3,
        ))
        # Outer stepped machined cheek plate on each rail
        rail_bms.append(build_chamfer_box(
            (s * 0.326, ped_center[1] + 0.04, ped_center[2] + 0.01),
            (1, 0, 0), ped_up, ped_fwd,
            (0.014, 0.36, 0.105), bevel_offset=0.006, segments=2,
        ))
    # Rear structural spine & cooling fins
    ped_up_v = Vector(ped_up)
    ped_fwd_v = Vector(ped_fwd)
    ped_c_v = Vector(ped_center)
    spine_p = ped_c_v + ped_fwd_v * 0.135
    rail_bms.append(build_chamfer_box(
        (spine_p.x, spine_p.y, spine_p.z),
        (1, 0, 0), ped_up, ped_fwd,
        (0.11, 0.42, 0.028), bevel_offset=0.008, segments=2,
    ))
    for li in range(5):
        lp = ped_c_v + ped_fwd_v * 0.145 + ped_up_v * (-0.18 + li * 0.09)
        rail_bms.append(build_chamfer_box(
            (lp.x, lp.y, lp.z),
            (1, 0, 0), ped_up, ped_fwd,
            (0.18, 0.014, 0.022), bevel_offset=0.004, segments=1,
        ))

    # Tilted machined metallic screen cradle & corner bezel clamps holding the cyan-glass tablet
    scr_tilt = 0.44
    scr_up = Vector((0.0, math.cos(scr_tilt), math.sin(scr_tilt)))
    scr_nrm = Vector((0.0, math.sin(scr_tilt), -math.cos(scr_tilt)))
    scr_center = Vector((0.0, 1.24, cz + 0.02))
    collar_pos = scr_center - scr_up * 0.435
    rail_bms.append(build_chamfer_box(
        (collar_pos.x, collar_pos.y, collar_pos.z),
        (1, 0, 0), (scr_up.x, scr_up.y, scr_up.z), (scr_nrm.x, scr_nrm.y, scr_nrm.z),
        (0.395, 0.048, 0.036), bevel_offset=0.012, segments=2,
    ))
    # Machined side bezel clips cradling the lower 35% of the glass tablet
    for s in (-1.0, 1.0):
        clip_p = scr_center + Vector((s * 0.395, 0.0, 0.0)) - scr_up * 0.28
        rail_bms.append(build_chamfer_box(
            (clip_p.x, clip_p.y, clip_p.z),
            (1, 0, 0), (scr_up.x, scr_up.y, scr_up.z), (scr_nrm.x, scr_nrm.y, scr_nrm.z),
            (0.018, 0.16, 0.024), bevel_offset=0.006, segments=2,
        ))
    objs.append(finalize_mesh_obj("console_frame", merge_bmeshes(rail_bms), mats["titanium"],
                                  tile_m=0.9, block_tone=0.50, base_ao=0.96, edge_wear_boost=0.85))

    return objs


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if argv:
        out_glb = os.path.abspath(argv[0])
    else:
        repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        out_glb = os.path.join(repo_root, "assets", "models", "prismatic_arch.glb")

    os.makedirs(os.path.dirname(out_glb), exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)

    with tempfile.TemporaryDirectory(prefix="arch_tex_") as tex_dir:
        print("Generating Ultra-HD 2K CC0 photographic PBR textures...")
        generate_basalt_textures(tex_dir, n=2048)
        generate_steps_textures(tex_dir, n=2048)
        generate_console_stone_textures(tex_dir, n=1024)
        generate_metal_textures(tex_dir, n=1024)

        mats = create_materials(tex_dir)
        objs = build_arch_scene(mats)

        bpy.ops.object.select_all(action="DESELECT")
        for o in objs:
            o.select_set(True)
        bpy.context.view_layer.objects.active = objs[0]

        tris = sum(len(o.data.polygons) for o in objs)
        bpy.ops.export_scene.gltf(
            filepath=out_glb,
            export_format="GLB",
            use_selection=True,
            export_yup=True,
            export_apply=True,
            export_texcoords=True,
            export_normals=True,
            export_tangents=True,
            export_vertex_color="MATERIAL",
            export_all_vertex_colors=True,
        )
        size_mb = os.path.getsize(out_glb) / (1024.0 * 1024.0)
        print(f"EXPORTED {out_glb}: {len(objs)} objects, {tris} triangles, {size_mb:.2f} MB")


if __name__ == "__main__":
    main()
