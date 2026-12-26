"""Build the Relays of Dawn Cathedral Basalt Portal (.glb) in Blender with CC0 2K PBR textures.

Generates a AAA hero-asset tall sculptural split-crown cathedral basalt portal (~48k-62k tris):
  - Two towering, sculpted dark-basalt monolith wings curving inward at the upper shoulders
    into a tall slender arched cathedral aperture, split cleanly open at the top apex so the
    luminous iridescent/golden-white veil rises through the cleft into the sky
  - Flanking stepped columnar basalt buttresses (Giant's Causeway-style hexagonal & pentagonal
    rock columns cascading organically down on both sides to root the portal into the terrain)
  - Richly molded multi-tiered burnished antique-gold / gilded-bronze inner frame running along
    the entire inner arch contour (angled lower-corner bevels, vertical jambs, curved upper
    shoulders, and vertical split-crown cleft caps) with engraved relief trim & warm glowing
    inner edge seams
  - Clean low stepped dark-stone threshold staircase tucked directly into the portal opening
    (leading smoothly from ground level to the y=1.20m threshold sill) + sleek dark-basalt,
    veined black marble & gilded-bronze-trimmed holographic dialing console at z=-16.0m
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
from PIL import Image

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

        diff2_raw = load_img_f32(ph2["Diffuse"], n // 2)
        arm2_raw = load_img_f32(ph2["arm"], n // 2)
        nrm2_raw = load_img_f32(ph2["nor_gl"], n // 2) * 2.0 - 1.0
        diff2 = np.tile(diff2_raw, (2, 2, 1))
        arm2 = np.tile(arm2_raw, (2, 2, 1))
        nrm2 = np.tile(nrm2_raw, (2, 2, 1))

        luma1 = 0.299 * diff1[..., 0] + 0.587 * diff1[..., 1] + 0.114 * diff1[..., 2]
        luma2 = 0.299 * diff2[..., 0] + 0.587 * diff2[..., 1] + 0.114 * diff2[..., 2]
        l1_norm = np.clip(
            (luma1 - np.percentile(luma1, 4)) / (np.percentile(luma1, 96) - np.percentile(luma1, 4) + 1e-5),
            0.0, 1.0,
        )
        l2_norm = np.clip(
            (luma2 - np.percentile(luma2, 5)) / (np.percentile(luma2, 95) - np.percentile(luma2, 5) + 1e-5),
            0.0, 1.0,
        )
        luma = np.clip(l1_norm * 0.68 + l2_norm * 0.32, 0.0, 1.0)

        ao = np.clip(arm1[..., 0] * 0.72 + arm2[..., 0] * 0.28, 0.25, 1.0)
        chroma = mix(diff1 / (luma1[..., None] + 0.08), diff2 / (luma2[..., None] + 0.08), 0.30)
        chroma = np.clip(mix(np.ones_like(chroma), chroma, 0.08), 0.94, 1.06)

        # Cool slate-charcoal volcanic basalt palette matching Relays of Dawn key art
        dark_basalt = np.array([0.130, 0.140, 0.156], dtype=np.float32)
        mid_basalt = np.array([0.290, 0.302, 0.320], dtype=np.float32)
        pale_ash = np.array([0.485, 0.492, 0.502], dtype=np.float32)

        col = mix(dark_basalt, mid_basalt, sstep(luma, 0.08, 0.65))
        col = mix(col, pale_ash, sstep(luma, 0.60, 0.96) * 0.76)
        col *= chroma
        col *= (0.58 + 0.42 * ao)[..., None]
        col = mix(col, np.array([0.052, 0.056, 0.066], dtype=np.float32), cracks * 0.78)

        rough = arm1[..., 1] * 0.65 + arm2[..., 1] * 0.35
        rough = 0.45 + 0.42 * np.clip((rough - 0.35) / 0.55, 0.0, 1.0)
        rough = rough + 0.18 * (1.0 - ao) + 0.16 * cracks - 0.08 * sstep(luma, 0.65, 0.95)
        rough = np.clip(rough, 0.38, 0.94)

        nrm = blend_normals_rnm(nrm1, nrm2, 0.55)
        nrm = blend_normals_rnm(nrm, crack_n, 0.42)
        nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 2K CC0 photographic volcanic basalt PBR textures (dark_rock + rock_face_03)")
    else:
        macro = fnoise(n, 1.65, 101)
        strata = fnoise(n, 1.25, 102, ax=0.65, ay=2.4)
        col = mix((0.15, 0.16, 0.175), (0.35, 0.36, 0.375), sstep(macro * 0.65 + strata * 0.35, -1.2, 1.1))
        col = mix(col, (0.06, 0.06, 0.07), cracks * 0.78)
        rough = np.clip(0.64 + 0.12 * np.tanh(-macro) + 0.20 * cracks, 0.44, 0.92)
        h = 0.45 * macro + 0.32 * strata + 0.24 * mid + 0.14 * grain - 1.35 * cracks
        nrm_u8 = to8(height_to_normal_f32(h, 4.5) * 0.5 + 0.5)
        print("  generated 2K procedural fallback basalt PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "basalt_normal.png"))


def generate_steps_textures(tex_dir, n=2048):
    """2K CC0 photographic dark chiseled slate/basalt slabs (slate_floor_02) for threshold steps."""
    ph = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0

        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip(
            (luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5),
            0.0, 1.0,
        )
        ao = np.clip(arm[..., 0], 0.30, 1.0)

        col = mix((0.125, 0.132, 0.145), (0.285, 0.295, 0.310), sstep(l_norm, 0.10, 0.90))
        col *= (0.64 + 0.36 * ao)[..., None]

        rough = 0.40 + 0.36 * np.clip(arm[..., 1], 0.0, 1.0) + 0.12 * (1.0 - ao)
        rough = np.clip(rough, 0.36, 0.88)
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
        inv = 1.0 - np.clip(
            (luma - np.percentile(luma, 3)) / (np.percentile(luma, 97) - np.percentile(luma, 3) + 1e-5),
            0.0, 1.0,
        )
        veins = sstep(inv, 0.52, 0.90)
        fine_vein = sstep(inv, 0.32, 0.62) * 0.28

        col = mix((0.065, 0.070, 0.078), (0.14, 0.148, 0.162), sstep(inv, 0.05, 0.55))
        col = mix(col, (0.76, 0.77, 0.78), np.clip(veins * 0.82 + fine_vein, 0.0, 0.92))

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
    """1K CC0 photographic burnished antique gilded-bronze & machined titanium (metal_plate_02)."""
    ph = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")

    # Subtle engraved relief filigree / brushed patina normal detail for the gilded-bronze inner arch
    yy, xx = np.mgrid[0:n, 0:n].astype(np.float32) / n
    engrave_lines = (
        sstep(np.abs(np.sin(xx * math.pi * 8.0)), 0.90, 0.99)
        + sstep(np.abs(np.sin(yy * math.pi * 16.0)), 0.92, 0.99) * 0.65
    )
    patina = fnoise(n, 1.1, 412)
    engrave_n = height_to_normal_f32(-0.35 * engrave_lines + 0.10 * patina, 1.6)

    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip(
            (luma - np.percentile(luma, 5)) / (np.percentile(luma, 95) - np.percentile(luma, 5) + 1e-5),
            0.0, 1.0,
        )
        # Rich burnished antique-gold / gilded-bronze matching the key art inner cathedral frame!
        bronze_dark = np.array([0.46, 0.35, 0.16], dtype=np.float32)
        bronze_mid = np.array([0.76, 0.60, 0.28], dtype=np.float32)
        bronze_hi = np.array([0.92, 0.78, 0.42], dtype=np.float32)
        bronze_col = mix(bronze_dark, bronze_mid, sstep(l_norm, 0.10, 0.68))
        bronze_col = mix(bronze_col, bronze_hi, sstep(l_norm, 0.65, 0.95) * 0.72)
        bronze_col *= (1.0 - 0.22 * np.clip(engrave_lines, 0.0, 1.0))[..., None]
        bronze_rough = np.clip(0.20 + 0.22 * arm[..., 1] + 0.10 * np.clip(engrave_lines, 0.0, 1.0), 0.18, 0.48)
        bronze_nrm = blend_normals_rnm(nrm, engrave_n, 0.45)

        # Cool dark machined titanium for console rails & cradle
        ti_col = mix((0.15, 0.16, 0.175), (0.30, 0.315, 0.335), l_norm)
        ti_rough = np.clip(0.22 + 0.22 * arm[..., 1], 0.18, 0.46)
        bronze_nrm_u8 = to8(bronze_nrm * 0.5 + 0.5)
        ti_nrm_u8 = to8(nrm * 0.5 + 0.5)
        print("  generated 1K CC0 photographic burnished gilded-bronze & titanium PBR textures (metal_plate_02)")
    else:
        brush = fnoise(n, 0.7, 401, ax=0.25, ay=3.0)
        bronze_col = mix((0.48, 0.36, 0.16), (0.86, 0.70, 0.34), sstep(brush, -1.0, 1.0))
        bronze_rough = np.clip(0.26 + 0.08 * np.tanh(brush), 0.18, 0.44)
        ti_col = mix((0.16, 0.17, 0.185), (0.28, 0.295, 0.315), sstep(brush, -1.0, 1.0))
        ti_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.44)
        bronze_nrm_u8 = to8(engrave_n * 0.5 + 0.5)
        ti_nrm_u8 = to8(height_to_normal_f32(brush * 0.12, 1.5) * 0.5 + 0.5)

    save_rgb(to8(np.clip(bronze_col, 0.0, 1.0)), os.path.join(tex_dir, "bronze_albedo.png"))
    save_gray(bronze_rough, os.path.join(tex_dir, "bronze_rough.png"))
    save_rgb(bronze_nrm_u8, os.path.join(tex_dir, "bronze_normal.png"))

    save_rgb(to8(np.clip(ti_col, 0.0, 1.0)), os.path.join(tex_dir, "titanium_albedo.png"))
    save_gray(ti_rough, os.path.join(tex_dir, "titanium_rough.png"))
    save_rgb(ti_nrm_u8, os.path.join(tex_dir, "titanium_normal.png"))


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
        "bronze_trim": make_pbr_mat("arch_bronze_trim", tex_dir, "bronze", metallic=0.90, normal_strength=0.85),
        "titanium": make_pbr_mat("arch_titanium", tex_dir, "titanium", metallic=0.88, normal_strength=0.65),
        "gold_vein": make_simple_mat(
            "arch_gold_vein", (0.96, 0.84, 0.48), metallic=0.92, roughness=0.16,
            emission=(1.0, 0.88, 0.52), emission_strength=2.4,
        ),
        "gold_node": make_simple_mat(
            "arch_gold_node", (0.86, 0.68, 0.30), metallic=0.92, roughness=0.18,
            emission=(1.0, 0.85, 0.45), emission_strength=2.0,
        ),
        "lamp": make_simple_mat(
            "arch_lamp", (0.28, 0.24, 0.18), metallic=0.10, roughness=0.20,
            emission=(1.0, 0.88, 0.64), emission_strength=1.5,
        ),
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
    n1 = value_noise_3d(x * 0.85, y * 1.35, z * 0.85) * 2.0 - 1.0
    r1 = 1.0 - 2.0 * abs(value_noise_3d(x * 1.9 + 5.3, y * 1.6 - 2.1, z * 1.9 + 1.7) * 2.0 - 1.0)
    n2 = value_noise_3d(x * 3.8 + 11.1, y * 3.8 + 3.7, z * 3.8 - 4.2) * 2.0 - 1.0
    n3 = value_noise_3d(x * 7.5 - 3.3, y * 7.5 + 8.9, z * 7.5 + 2.4) * 2.0 - 1.0
    return 0.42 * n1 + 0.30 * r1 + 0.18 * n2 + 0.10 * n3


def dist_point_to_seg_2d(px, py, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    l2 = dx * dx + dy * dy
    if l2 < 1e-12:
        return math.hypot(px - a[0], py - a[1])
    t = max(0.0, min(1.0, ((px - a[0]) * dx + (py - a[1]) * dy) / l2))
    return math.hypot(px - (a[0] + t * dx), py - (a[1] + t * dy))


def subdivide_to_density(bm, max_edge_len=0.38, max_passes=4):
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
    ngons = [f for f in bm.faces if len(f.verts) > 4]
    if ngons:
        bmesh.ops.triangulate(bm, faces=ngons)
    bm.normal_update()


def sculpt_rock_bmesh(bm, amp=0.028, chip_amp=0.020, protected_segs=None, protect_radius=0.22,
                      keep_bottom_y=None):
    """Apply real multi-scale geometric volcanic rock displacement & chipped bevel erosion."""
    bm.normal_update()
    v_norms = {}
    v_edge_factor = {}
    for v in bm.verts:
        n = v.normal.copy()
        if n.length < 1e-6:
            n = Vector((0.0, 0.0, 1.0))
        else:
            n.normalize()
        v_norms[v.index] = n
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

        mask = 1.0
        if keep_bottom_y is not None and sy < keep_bottom_y + 0.16:
            t = max(0.0, (sy - keep_bottom_y) / 0.16)
            mask *= t * t

        if protected_segs:
            min_d = 1e9
            for a, b in protected_segs:
                d = dist_point_to_seg_2d(sx, sy, a, b)
                if d < min_d:
                    min_d = d
            if min_d < protect_radius:
                t = max(0.0, min(1.0, (min_d - 0.08) / (protect_radius - 0.08)))
                mask *= t * t * (3.0 - 2.0 * t)

        h = rock_fbm_3d(sx, sy, sz)
        ef = v_edge_factor[v.index]
        chip = 0.0
        if ef > 0.12:
            cn = value_noise_3d(sx * 5.2 + 2.7, sy * 5.2 - 1.3, sz * 5.2 + 6.1)
            if cn < 0.36:
                chip = -chip_amp * ef * ((0.36 - cn) / 0.36) ** 1.4

        disp = (h * amp + chip) * mask
        v.co += n * disp

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()


def finalize_mesh_obj(name, bm, mat, tile_m=2.6, block_tone=0.5, base_ao=1.0,
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=0.0):
    """Assign cubic world-space UVs, compute geometric curvature wear + cavity AO in COLOR_0, create object."""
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

        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.40)) if curv > 0.0005 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 22.0))
        wear = max(angle_wear * 0.90, ridge_wear * 0.72) * edge_wear_boost
        vert_wear[v.index] = max(0.0, min(1.0, wear))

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
                if dy < 0.75:
                    ao *= 0.54 + 0.46 * max(0.0, min(1.0, dy / 0.75))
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


def build_extruded_poly_xy(poly_xy, z_center, half_z, bevel_offset=0.14, bevel_segments=2,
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


def build_basalt_column(cx, cz, y_bot, y_top, radius, sides=6, rot_rad=0.0, taper=0.92,
                        tilt_x=0.0, tilt_z=0.0, seed=1, bevel_offset=0.045):
    """Build a natural polygonal (5-6 sided) volcanic basalt column with subtle irregularity & beveled cap."""
    bm = bmesh.new()
    bot_verts = []
    top_verts = []
    for k in range(sides):
        ang = rot_rad + 2.0 * math.pi * k / sides + (_hash3(seed, k, 11) - 0.5) * 0.14
        r_var = radius * (0.88 + 0.24 * _hash3(seed, k, 23))
        dx = math.cos(ang) * r_var
        dz = math.sin(ang) * r_var
        bot_verts.append(bm.verts.new(S(cx + dx, y_bot, cz + dz)))
        # Subtle top cap tilt for natural geological fracture planes
        cap_dy = (dx * tilt_x + dz * tilt_z) * 0.22
        top_verts.append(bm.verts.new(S(cx + dx * taper, y_top + cap_dy, cz + dz * taper)))

    bm.faces.new(list(reversed(bot_verts)))
    bm.faces.new(top_verts)
    for k in range(sides):
        j = (k + 1) % sides
        bm.faces.new([bot_verts[k], bot_verts[j], top_verts[j], top_verts[k]])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=bevel_offset,
            offset_type="OFFSET",
            segments=2,
            profile=0.52,
            affect="EDGES",
            clamp_overlap=True,
        )
    return bm


def sweep_molding_along_polyline(pts_xy, side_sign, profile_2d):
    """Sweep a 2D cross-section profile (outward_d, z) along a 2D XY polyline with clean miters.

    side_sign: -1 for left arch wing (outward points toward -X / +Y), +1 for right wing (+X / +Y).
    profile_2d: closed loop of (outward_offset, z_coord) tuples in CCW order.
    """
    n_pts = len(pts_xy)
    n_prof = len(profile_2d)
    bm = bmesh.new()

    # Compute outward 2D unit miter vectors at each polyline vertex
    seg_normals = []
    for i in range(n_pts - 1):
        dx = pts_xy[i + 1][0] - pts_xy[i][0]
        dy = pts_xy[i + 1][1] - pts_xy[i][1]
        l = math.hypot(dx, dy) + 1e-9
        # Polyline goes bottom -> top.
        # For right wing (side_sign = +1): going up (+Y), outward is +X = (dy/l, -dx/l)
        # For left wing  (side_sign = -1): going up (+Y), outward is -X = (-dy/l, dx/l)
        nx = side_sign * (dy / l)
        ny = side_sign * (-dx / l)
        seg_normals.append((nx, ny))

    miters = []
    for i in range(n_pts):
        if i == 0:
            miters.append(seg_normals[0])
        elif i == n_pts - 1:
            miters.append(seg_normals[-1])
        else:
            n0 = seg_normals[i - 1]
            n1 = seg_normals[i]
            mx = n0[0] + n1[0]
            my = n0[1] + n1[1]
            ml = math.hypot(mx, my)
            if ml < 1e-5:
                miters.append(n0)
            else:
                mx /= ml
                my /= ml
                cos_half = max(0.55, mx * n0[0] + my * n0[1])
                scale = min(1.55, 1.0 / cos_half)
                miters.append((mx * scale, my * scale))

    rings = []
    for i in range(n_pts):
        px, py = pts_xy[i]
        mx, my = miters[i]
        ring = []
        for (od, zc) in profile_2d:
            vx = px + mx * od
            vy = py + my * od
            ring.append(bm.verts.new(S(vx, vy, zc)))
        rings.append(ring)

    # Connect rings into quad strips
    for i in range(n_pts - 1):
        r0 = rings[i]
        r1 = rings[i + 1]
        for k in range(n_prof):
            kn = (k + 1) % n_prof
            bm.faces.new([r0[k], r0[kn], r1[kn], r1[k]])

    # End caps
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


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
# 4. RELAYS OF DAWN CATHEDRAL BASALT PORTAL GEOMETRY
# =============================================================================
def build_inner_arch_contour(side_sign, arc_segs=12):
    """Exact inner aperture polyline for left (side_sign=-1) or right (side_sign=+1) wing.

    Matches gate_renderer.cpp kSurfaceFs aperture clip:
      - Sill at y=1.18, halfW=1.62
      - 45-deg lower corner bevel to (2.28, 1.98)
      - Tall vertical jamb to (2.28, 8.95)
      - Smooth cathedral quarter-ellipse shoulder to (0.64, 10.85)
      - Vertical split-crown cleft wall up to (0.64, 12.15)
    """
    pts = [
        (side_sign * 1.62, 1.18),
        (side_sign * 2.28, 1.98),
        (side_sign * 2.28, 5.45),
        (side_sign * 2.28, 8.95),
    ]
    for k in range(1, arc_segs + 1):
        t = k / arc_segs
        # Quarter-ellipse: x goes from 2.28 -> 0.64, y goes from 8.95 -> 10.85
        # Parameterize by angle theta in [0, pi/2] so points are evenly spaced along the curve
        theta = t * (math.pi * 0.5)
        x = 0.64 + (2.28 - 0.64) * math.cos(theta)
        y = 8.95 + (10.85 - 8.95) * math.sin(theta)
        pts.append((side_sign * x, y))
    # Vertical inner cleft lip rising to the split-crown apex
    pts.append((side_sign * 0.64, 12.15))
    return pts


def build_arch_scene(mats):
    objs = []
    half_z = 1.44  # 2.88 m deep monumental cathedral arch

    # Precompute left & right inner aperture contours + protected segments for rock sculpting
    left_contour = build_inner_arch_contour(-1.0, arc_segs=12)
    right_contour = build_inner_arch_contour(1.0, arc_segs=12)
    protected_segs = []
    for contour in (left_contour, right_contour):
        for i in range(len(contour) - 1):
            protected_segs.append((contour[i], contour[i + 1]))

    # -------------------------------------------------------------------------
    # A. Split-Crown Sculpted Dark-Basalt Monolith Wings (Left & Right)
    # -------------------------------------------------------------------------
    # Each wing is composed of 3 interlocking megalithic basalt courses (lower, mid-tall, crown)
    # plus a secondary stepped outer basalt cheek slab, subdivided & sculpted with volcanic cleavage!
    for side_idx, s in enumerate((-1.0, 1.0)):
        sname = "left" if s < 0 else "right"
        contour = left_contour if s < 0 else right_contour
        # Slight organic height/peak asymmetry (~8 cm) so it feels hand-carved, not sterile CAD
        asym_y = 0.08 if s < 0 else -0.04

        # Offset inner edge slightly outward (+0.34m) so the multi-tiered gilded-bronze frame
        # sits cleanly recessed inside the basalt stone aperture!
        # Course 1: Lower plinth monolith (y = -0.35 .. 4.35)
        poly_lower = [
            (s * 1.90, -0.35),
            (s * 4.38, -0.35),
            (s * 4.24, 4.35),
            (s * 2.58, 4.35),
            (s * 2.58, 1.92),
            (s * 1.90, 1.08),
        ]
        # Course 2: Tall central cathedral pillar (y = 4.30 .. 9.15)
        poly_mid = [
            (s * 2.58, 4.30),
            (s * 4.25, 4.30),
            (s * 4.02, 9.15),
            (s * 2.58, 9.15),
        ]
        # Course 3: Upper crisp faceted cathedral monolith gable & split-crown peak (y = 9.10 .. 12.82)
        # Sharp angular outer shoulder bevel rising cleanly to the split-crown peak (matching key art!)
        poly_crown = [
            (s * 2.58, 9.10),
            (s * 4.02, 9.10),
            (s * 3.92, 11.08 + asym_y * 0.5),
            (s * 1.18, 12.80 + asym_y),
            (s * 0.84, 12.66 + asym_y),
            (s * 0.84, 11.12),
        ]
        # Append curved inner recess vertices descending back to (2.58, 9.10)
        for k in range(10, 0, -1):
            theta = (k / 11.0) * (math.pi * 0.5)
            ix = 0.84 + (2.58 - 0.84) * math.cos(theta)
            iy = 9.10 + (11.12 - 9.10) * math.sin(theta)
            poly_crown.append((s * ix, iy))

        courses = [
            (f"arch_wing_{sname}_lower", poly_lower, half_z,        0.15, 0.44 + 0.02 * side_idx),
            (f"arch_wing_{sname}_mid",   poly_mid,   half_z + 0.02, 0.16, 0.52 - 0.02 * side_idx),
            (f"arch_wing_{sname}_crown", poly_crown, half_z + 0.04, 0.16, 0.58 - 0.03 * side_idx),
        ]
        for cname, poly, hz, bev, tone in courses:
            bm = build_extruded_poly_xy(poly, 0.0, hz, bevel_offset=bev, bevel_segments=3, bevel_profile=0.54)
            subdivide_to_density(bm, max_edge_len=0.32, max_passes=4)
            sculpt_rock_bmesh(
                bm, amp=0.030, chip_amp=0.022,
                protected_segs=protected_segs, protect_radius=0.38,
                keep_bottom_y=-0.35,
            )
            objs.append(finalize_mesh_obj(
                cname, bm, mats["basalt"], tile_m=2.6,
                block_tone=tone, base_ao=0.96, contact_y=0.0,
                edge_wear_boost=1.30, smooth_angle_deg=44.0,
            ))

        # Secondary stepped outer basalt armor cheek (adds rich cathedral relief depth on front/back)
        cheek_poly = [
            (s * 3.40, 2.20),
            (s * 4.55, 2.20),
            (s * 4.30, 8.85),
            (s * 4.02, 10.65),
            (s * 3.30, 11.15),
            (s * 3.10, 9.20),
        ]
        bm_cheek = build_extruded_poly_xy(cheek_poly, 0.0, half_z - 0.30, bevel_offset=0.13, bevel_segments=2)
        subdivide_to_density(bm_cheek, max_edge_len=0.38, max_passes=3)
        sculpt_rock_bmesh(bm_cheek, amp=0.026, chip_amp=0.020)
        objs.append(finalize_mesh_obj(
            f"arch_wing_{sname}_cheek", bm_cheek, mats["basalt"], tile_m=2.5,
            block_tone=0.39 + 0.03 * side_idx, base_ao=0.88, contact_y=0.0,
            edge_wear_boost=1.25, smooth_angle_deg=44.0,
        ))

    # -------------------------------------------------------------------------
    # B. Stepped Columnar Basalt Buttresses (Giant's Causeway Style!)
    # -------------------------------------------------------------------------
    # Clustered polygonal (5 & 6 sided) basalt columns cascading down both sides
    # to root the cathedral monolith organically into the earth.
    # Each entry: (x_mag, z, y_top, radius, sides)
    column_layout = [
        # Inner tall tier hugging the monolith flanks (height 5.6 .. 8.3m)
        (4.45,  0.00, 8.15, 0.56, 6),
        (4.55, -0.92, 7.10, 0.50, 6),
        (4.55,  0.94, 7.25, 0.52, 6),
        (4.85, -1.62, 5.45, 0.46, 5),
        (4.85,  1.65, 5.60, 0.46, 6),
        # Second cascading tier (height 3.4 .. 5.8m)
        (5.28, -0.38, 5.65, 0.52, 6),
        (5.30,  0.52, 5.20, 0.50, 6),
        (5.48, -1.25, 4.35, 0.48, 6),
        (5.48,  1.32, 4.50, 0.48, 5),
        (5.02, -2.18, 3.65, 0.44, 6),
        (5.05,  2.22, 3.80, 0.44, 6),
        # Third stepping tier (height 1.8 .. 3.6m)
        (6.08,  0.08, 3.55, 0.50, 6),
        (6.15, -0.85, 3.05, 0.48, 5),
        (6.18,  0.96, 2.95, 0.48, 6),
        (5.85, -1.78, 2.55, 0.45, 6),
        (5.88,  1.84, 2.45, 0.45, 6),
        (4.18, -2.42, 2.75, 0.46, 6),
        (4.22,  2.45, 2.65, 0.46, 6),
        (3.45, -2.35, 1.95, 0.42, 5),
        (3.48,  2.38, 1.88, 0.42, 6),
        # Outer grounded tier (height 0.75 .. 2.0m)
        (6.85, -0.35, 1.95, 0.48, 6),
        (6.92,  0.58, 1.75, 0.46, 6),
        (6.78, -1.35, 1.45, 0.46, 5),
        (6.82,  1.45, 1.38, 0.45, 6),
        (6.35, -2.30, 1.25, 0.44, 6),
        (6.38,  2.35, 1.20, 0.44, 6),
        (5.25, -2.85, 1.35, 0.42, 5),
        (5.28,  2.88, 1.28, 0.42, 6),
        # Low scattered basalt outcrops & broken shards rooting base into terrain (height 0.28 .. 0.95m)
        (7.62,  0.12, 0.92, 0.46, 6),
        (7.58, -0.88, 0.78, 0.44, 6),
        (7.65,  1.05, 0.72, 0.42, 5),
        (7.22, -1.92, 0.62, 0.42, 6),
        (7.25,  1.98, 0.58, 0.42, 6),
        (8.32, -0.32, 0.48, 0.44, 6),
        (8.28,  0.65, 0.42, 0.40, 5),
        (4.15, -3.35, 0.68, 0.40, 6),
        (4.18,  3.38, 0.64, 0.40, 6),
        (3.25, -3.55, 0.42, 0.36, 5),
        (3.28,  3.58, 0.40, 0.36, 6),
    ]

    col_groups = [[], [], [], []]
    for side_idx, s in enumerate((-1.0, 1.0)):
        for ci, (xm, zm, yh, rad, sides) in enumerate(column_layout):
            seed = (side_idx + 1) * 1009 + ci * 37
            # Subtle organic left/right asymmetry so both flanks feel naturally geological
            dx_jit = (_hash3(seed, 1, 7) - 0.5) * 0.18
            dz_jit = (_hash3(seed, 2, 13) - 0.5) * 0.22
            h_scale = 0.92 + 0.17 * _hash3(seed, 3, 19)
            rot = _hash3(seed, 4, 29) * math.pi * 2.0
            tx = (_hash3(seed, 5, 31) - 0.5) * 0.75
            tz = (_hash3(seed, 6, 41) - 0.5) * 0.75
            bm_c = build_basalt_column(
                cx=s * (xm + dx_jit),
                cz=zm + dz_jit,
                y_bot=-0.55,
                y_top=max(0.26, yh * h_scale),
                radius=rad * (0.94 + 0.12 * _hash3(seed, 7, 53)),
                sides=sides,
                rot_rad=rot,
                taper=0.91 + 0.05 * _hash3(seed, 8, 61),
                tilt_x=tx,
                tilt_z=tz,
                seed=seed,
                bevel_offset=0.042,
            )
            col_groups[(ci + side_idx) % 4].append(bm_c)

    for gi, bms in enumerate(col_groups):
        merged = merge_bmeshes(bms)
        subdivide_to_density(merged, max_edge_len=0.72, max_passes=2)
        sculpt_rock_bmesh(merged, amp=0.017, chip_amp=0.015, keep_bottom_y=-0.55)
        objs.append(finalize_mesh_obj(
            f"arch_basalt_columns_{gi}", merged, mats["basalt"], tile_m=2.3,
            block_tone=0.35 + 0.08 * gi, base_ao=0.92, contact_y=0.0,
            edge_wear_boost=1.35, smooth_angle_deg=38.0,
        ))

    # -------------------------------------------------------------------------
    # C. Recessed Sculpted Multi-Tiered Burnished Gilded-Bronze Inner Frame
    # -------------------------------------------------------------------------
    bronze_bms = []
    vein_bms = []
    node_bms = []

    for s in (-1.0, 1.0):
        contour = left_contour if s < 0 else right_contour

        # 1. Outer raised gilded-bronze fascia molding on BOTH front (-Z) and back (+Z) faces
        for face in (-1.0, 1.0):
            # Profile in (outward_offset, z) — richly stepped classical cathedral architrave!
            zf0 = face * (half_z - 0.08)
            zf1 = face * (half_z + 0.10)
            zf2 = face * (half_z + 0.16)
            outer_prof = [
                (0.06, zf0),
                (0.56, zf0),
                (0.56, zf1),
                (0.46, zf2),
                (0.18, zf2),
                (0.10, zf1),
                (0.06, zf1),
            ]
            if face < 0:
                outer_prof = list(reversed(outer_prof))
            bronze_bms.append(sweep_molding_along_polyline(contour, s, outer_prof))

            # 2. Inner recessed stepped gilded-bronze fillet hugging the portal opening
            zi0 = face * (half_z - 0.34)
            zi1 = face * (half_z - 0.10)
            inner_prof = [
                (-0.02, zi0),
                (0.18,  zi0),
                (0.18,  zi1),
                (0.04,  zi1),
                (-0.02, zi1 - face * 0.05),
            ]
            if face < 0:
                inner_prof = list(reversed(inner_prof))
            bronze_bms.append(sweep_molding_along_polyline(contour, s, inner_prof))

            # 3. Crisp warm-glowing golden-white inner edge seam tucked right inside the gilded molding
            zv0 = face * (half_z - 0.22)
            zv1 = face * (half_z - 0.15)
            vein_prof = [
                (-0.01, zv0),
                (0.045, zv0),
                (0.045, zv1),
                (-0.01, zv1),
            ]
            if face < 0:
                vein_prof = list(reversed(vein_prof))
            vein_bms.append(sweep_molding_along_polyline(contour, s, vein_prof))

        # 4. Deep inner jamb gilded-bronze lining spanning the portal throat (Z in [-1.18, +1.18])
        jamb_prof = [
            (-0.02, -1.16),
            (0.14,  -1.16),
            (0.14,   1.16),
            (-0.02,  1.16),
        ]
        bronze_bms.append(sweep_molding_along_polyline(contour, s, jamb_prof))

        # Central luminous golden-white aperture core strip facing directly into the energy veil
        core_prof = [
            (-0.025, -0.065),
            (0.025,  -0.065),
            (0.025,   0.065),
            (-0.025,  0.065),
        ]
        vein_bms.append(sweep_molding_along_polyline(contour, s, core_prof))

        # 5. Engraved decorative gilded relief bosses / harmonic chevrons along the outer fascia
        # (spaced cleanly along the vertical jambs and curved shoulder, matching key art filigree!)
        relief_ys = [2.65, 3.85, 5.05, 6.25, 7.45, 8.65]
        for ri, ry in enumerate(relief_ys):
            for face in (-1.0, 1.0):
                zf = face * (half_z + 0.165)
                # Recessed gilded relief boss plate
                bronze_bms.append(build_chamfer_box(
                    (s * 2.60, ry, zf),
                    (1, 0, 0), (0, 1, 0), (0, 0, 1),
                    (0.10, 0.26, 0.022), bevel_offset=0.008, segments=1,
                ))
                # Subtle golden harmonic lock inlay on alternating relief panels (3 per side + crown)
                if ri in (0, 2, 4):
                    node_bms.append(build_chamfer_box(
                        (s * 2.60, ry, zf + face * 0.016),
                        (1, 0, 0), (0, 1, 0), (0, 0, 1),
                        (0.042, 0.14, 0.014), bevel_offset=0.005, segments=1,
                    ))

        # Sculpted gilded-bronze crown finial cap framing the top split cleft
        for face in (-1.0, 1.0):
            zf = face * (half_z + 0.04)
            bronze_bms.append(build_chamfer_box(
                (s * 0.88, 12.18, zf),
                (1, 0, 0), (0, 1, 0), (0, 0, 1),
                (0.28, 0.14, 0.18), bevel_offset=0.025, segments=2,
            ))
        # Crown harmonic node right at the split-crown shoulder
        for face in (-1.0, 1.0):
            node_bms.append(build_chamfer_box(
                (s * 0.90, 11.65, face * (half_z + 0.16)),
                (1, 0, 0), (0, 1, 0), (0, 0, 1),
                (0.055, 0.18, 0.016), bevel_offset=0.006, segments=1,
            ))

    # Threshold gilded-bronze sill bar & warm luminous threshold seam
    bronze_bms.append(build_chamfer_box(
        (0.0, 1.21, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (1.66, 0.022, 0.16), bevel_offset=0.008, segments=1,
    ))
    vein_bms.append(build_chamfer_box(
        (0.0, 1.225, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (1.60, 0.014, 0.075), bevel_offset=0.004, segments=1,
    ))

    # -------------------------------------------------------------------------
    # D. Clean Low Stepped Stone Threshold & Grounded Apron (NO giant hex pyramid!)
    # -------------------------------------------------------------------------
    # 6 crisp low wide chamfered dark-stone steps tucked directly into the portal opening
    # (y = 0.0 -> 1.20m flush with kGatePlatformM), mirrored front (-Z) & back (+Z)
    step_groups = [[], [], []]
    lamp_bms = []

    # Solid dark stone core directly under the threshold opening so zero light leaks
    core_bm = build_chamfer_box(
        (0.0, 0.56, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (2.35, 0.62, 1.50), bevel_offset=0.02, segments=1,
    )
    objs.append(finalize_mesh_obj(
        "threshold_core", core_bm, mats["steps"], tile_m=2.2, block_tone=0.35, base_ao=0.72,
    ))

    # Threshold top deck pavers spanning z in [-1.52, +1.52], x in [-1.95, +1.95] at y = 1.20m
    for ix in range(-2, 3):
        for iz in range(-1, 2):
            px = ix * 0.78
            pz = iz * 0.98
            h_jit = (_hash3(ix + 10, iz + 10, 77) - 0.5) * 0.004
            step_groups[(ix + iz) % 3].append(build_chamfer_box(
                (px, 1.18 + h_jit * 0.5, pz),
                (1, 0, 0), (0, 1, 0), (0, 0, 1),
                (0.382, 0.032, 0.482), bevel_offset=0.012, segments=1,
            ))

    # 6 low clean steps descending smoothly from z = ±1.50 out to z = ±4.50
    n_steps = 6
    step_h = 0.20
    tread_d = 0.50
    for face in (-1.0, 1.0):
        for s_idx in range(n_steps):
            # s_idx = 0 is lowest step (y = 0.0..0.20, farthest in Z); s_idx = 5 is top step (y = 1.00..1.20)
            y_bot = -0.25 if s_idx == 0 else s_idx * step_h - 0.01
            y_top = (s_idx + 1) * step_h
            # Distance from portal center: top step (s_idx=5) at z=1.75, lowest step (s_idx=0) at z=4.25
            z_center = face * (1.50 + (n_steps - 1 - s_idx) * tread_d + tread_d * 0.5)
            # Width widens gracefully as steps descend into the ground (like the key art!)
            half_w = 2.02 + (n_steps - 1 - s_idx) * 0.22
            n_blocks = max(4, int(round((half_w * 2.0) / 0.92)))
            blk_w = (half_w * 2.0) / n_blocks
            for bi in range(n_blocks):
                bx = -half_w + (bi + 0.5) * blk_w
                h_jit = (_hash3(s_idx * 19 + (1 if face > 0 else 2), bi * 31, 83) - 0.5) * 0.005
                cy = (y_bot + y_top + h_jit) * 0.5
                bh = (y_top - y_bot + h_jit) * 0.5
                step_groups[(s_idx + bi) % 3].append(build_chamfer_box(
                    (bx, cy, z_center),
                    (1, 0, 0), (0, 1, 0), (0, 0, 1),
                    (blk_w * 0.488, bh, tread_d * 0.52),
                    bevel_offset=0.016, segments=1,
                ))

            # Subtle recessed warm step riser accent lamps on step 2 & step 4
            if s_idx in (2, 4):
                for lx in (-1.35, 1.35):
                    lz = face * (1.50 + (n_steps - 1 - s_idx) * tread_d + tread_d + 0.006)
                    bronze_bms.append(build_chamfer_box(
                        (lx, y_top - 0.09, lz),
                        (1, 0, 0), (0, 1, 0), (0, 0, 1),
                        (0.16, 0.022, 0.014), bevel_offset=0.005, segments=1,
                    ))
                    lamp_bms.append(build_chamfer_box(
                        (lx, y_top - 0.09, lz + face * 0.008),
                        (1, 0, 0), (0, 1, 0), (0, 0, 1),
                        (0.13, 0.012, 0.010), bevel_offset=0.003, segments=1,
                    ))

    # Subtle grounded approach flagstones in front of the bottom step (z = -4.6 .. -6.2)
    flagstones = [
        (-1.25, -4.95, 0.55, 0.36,  0.04),
        ( 0.05, -5.05, 0.62, 0.38, -0.03),
        ( 1.32, -4.92, 0.54, 0.35,  0.05),
        (-0.72, -5.80, 0.58, 0.36, -0.04),
        ( 0.68, -5.85, 0.56, 0.34,  0.03),
        ( 0.00, -6.55, 0.52, 0.32,  0.02),
    ]
    for fi, (fx, fz, fw, fd, fang) in enumerate(flagstones):
        ca, sa = math.cos(fang), math.sin(fang)
        step_groups[fi % 3].append(build_chamfer_box(
            (fx, 0.012, fz),
            (ca, 0.0, sa), (0.0, 1.0, 0.0), (-sa, 0.0, ca),
            (fw, 0.026, fd), bevel_offset=0.012, segments=1,
        ))

    for grp_idx, bms in enumerate(step_groups):
        objs.append(finalize_mesh_obj(
            f"platform_blocks_{grp_idx}", merge_bmeshes(bms), mats["steps"],
            tile_m=2.2, block_tone=0.38 + 0.08 * grp_idx, base_ao=0.95,
            contact_y=0.0, edge_wear_boost=1.10,
        ))

    objs.append(finalize_mesh_obj(
        "platform_lamps", merge_bmeshes(lamp_bms), mats["lamp"],
        tile_m=1.0, block_tone=0.5, base_ao=1.0,
    ))
    objs.append(finalize_mesh_obj(
        "arch_bronze_trim", merge_bmeshes(bronze_bms), mats["bronze_trim"],
        tile_m=1.4, block_tone=0.52, base_ao=0.96, edge_wear_boost=0.85, smooth_angle_deg=36.0,
    ))
    objs.append(finalize_mesh_obj(
        "arch_gold_veins", merge_bmeshes(vein_bms), mats["gold_vein"],
        tile_m=1.0, block_tone=0.50, base_ao=1.0,
    ))
    objs.append(finalize_mesh_obj(
        "arch_gold_nodes", merge_bmeshes(node_bms), mats["gold_node"],
        tile_m=1.0, block_tone=0.50, base_ao=1.0,
    ))

    # -------------------------------------------------------------------------
    # E. Sleek Dark-Basalt, Veined Marble & Gold-Trimmed Dialing Console (z = -16.0m)
    # -------------------------------------------------------------------------
    cz = -16.0
    base_bm = build_chamfer_box(
        (0.0, 0.024, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (0.50, 0.024, 0.34), bevel_offset=0.012, segments=2,
    )
    objs.append(finalize_mesh_obj(
        "console_base", base_bm, mats["steps"], tile_m=1.2, block_tone=0.44, base_ao=0.92,
    ))

    ped_tilt = 0.19
    ped_up = (0.0, math.cos(ped_tilt), math.sin(ped_tilt))
    ped_fwd = (0.0, -math.sin(ped_tilt), math.cos(ped_tilt))
    ped_center = (0.0, 0.49, cz + 0.03)
    ped_bm = build_chamfer_box(
        ped_center, (1, 0, 0), ped_up, ped_fwd,
        (0.255, 0.465, 0.125), bevel_offset=0.022, segments=3,
    )
    objs.append(finalize_mesh_obj(
        "console_pedestal", ped_bm, mats["console_stone"], tile_m=0.88,
        block_tone=0.50, base_ao=0.96, contact_y=0.0, smooth_angle_deg=35.0,
    ))

    rail_bms = []
    console_gold_bms = []
    rail_bms.append(build_chamfer_box(
        (0.0, 0.056, cz + 0.005), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (0.40, 0.016, 0.24), bevel_offset=0.008, segments=2,
    ))
    for s in (-1.0, 1.0):
        rail_bms.append(build_chamfer_box(
            (s * 0.285, ped_center[1], ped_center[2]),
            (1, 0, 0), ped_up, ped_fwd,
            (0.044, 0.485, 0.160), bevel_offset=0.014, segments=3,
        ))
        # Subtle burnished gilded-bronze inlay cheek plate on each console side rail
        console_gold_bms.append(build_chamfer_box(
            (s * 0.326, ped_center[1] + 0.04, ped_center[2] + 0.01),
            (1, 0, 0), ped_up, ped_fwd,
            (0.014, 0.36, 0.095), bevel_offset=0.006, segments=2,
        ))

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
    for s in (-1.0, 1.0):
        clip_p = scr_center + Vector((s * 0.395, 0.0, 0.0)) - scr_up * 0.28
        console_gold_bms.append(build_chamfer_box(
            (clip_p.x, clip_p.y, clip_p.z),
            (1, 0, 0), (scr_up.x, scr_up.y, scr_up.z), (scr_nrm.x, scr_nrm.y, scr_nrm.z),
            (0.018, 0.16, 0.024), bevel_offset=0.006, segments=2,
        ))

    objs.append(finalize_mesh_obj(
        "console_frame", merge_bmeshes(rail_bms), mats["titanium"],
        tile_m=0.9, block_tone=0.50, base_ao=0.96, edge_wear_boost=0.85,
    ))
    objs.append(finalize_mesh_obj(
        "console_gold_trim", merge_bmeshes(console_gold_bms), mats["bronze_trim"],
        tile_m=0.9, block_tone=0.54, base_ao=0.96, edge_wear_boost=0.80,
    ))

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
        print("Generating Relays of Dawn 2K CC0 photographic PBR textures...")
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
