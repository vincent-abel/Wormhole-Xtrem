"""Build the Ultra-HD Wormhole Relay (.glb) in Blender with CC0 2K photographic PBR textures.

Generates a AAA hero-asset futuristic 3-pylon gravitational relay (~35k-52k tris):
  - 3 monumental oblique sci-fi pylons at 120 deg:
      * Heavy stepped dark brushed-titanium anchor buttress feet straddling the circular stairs
      * Detailed circular mechanical hinge hubs with concentric bearing rings & perimeter bolts
      * Dual telescoping hydraulic pistons/struts (titanium barrels + brushed-chrome rods + clevises)
      * Multi-layered light pearl ceramic armor shells with chamfered panel seams, cheek plates & vents
      * Dark brushed-titanium internal skeleton chassis & tapered upper crown head with cyan tip slit
      * Recessed inner electromagnetic coil bays with 15 stacked glowing cyan coil fins,
        14 copper/titanium heat-sink dividers, twin copper power busbars & containment rails
  - 5-step circular light-stone/granite platform constructed from individual chamfered radial blocks,
    concentric granite deck pavers, flush titanium trim rings, embedded glowing cyan ring conduit
    with 3 radial pylon feed conduits, and 24 recessed perimeter uplights
  - Sculpted sci-fi holographic console pedestal (dark titanium + pearl ceramic accents + cooling louvers)
  - Embedded 2K CC0 Poly Haven photographic PBR textures (reusing metal_plate_02, slate_floor_02,
    plastered_wall_04/concrete_floor_02 with clean procedural fallback)
  - Vertex color COLOR_0 carrying bevel edge-wear (R), cavity/seam AO (G), per-panel tone (B)

Usage:
  /usr/bin/blender --background --python tools/build_relay_glb.py -- [out_glb_path]
Default output:
  assets/models/wormhole_relay.glb (relative to repo root or -- argument)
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
    nx = n1[..., 0] + n2[..., 0] * weight2
    ny = n1[..., 1] + n2[..., 1] * weight2
    nz = np.maximum(0.15, n1[..., 2] * n2[..., 2])
    inv = 1.0 / (np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-9)
    return np.stack([nx * inv, ny * inv, nz * inv], axis=-1)


def save_rgb(arr_u8, path):
    Image.fromarray(arr_u8, mode="RGB").save(path, optimize=True)


def save_gray(arr_f32, path):
    Image.fromarray(to8(np.clip(arr_f32, 0.0, 1.0)), mode="L").save(path, optimize=True)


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
            headers={"User-Agent": "wormhole-xtrem-relay-builder"},
        )
        with urllib.request.urlopen(req, timeout=15) as resp:
            meta = json.loads(resp.read().decode("utf-8"))
        for m in missing:
            url = meta[m][res]["jpg"]["url"]
            dreq = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-relay-builder"})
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


def generate_ceramic_textures(tex_dir, n=2048):
    """2K CC0 aerospace pearl-white matte-satin ceramic armor (painted/metal_plate_02 + micro-grain)."""
    ph = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is None:
        ph = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")

    micro = fnoise(n, 0.55, 501, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 502)
    # Subtle aerospace panel seam micro-scratches
    scratch = fnoise(n, 0.85, 503, ax=0.30, ay=3.2)

    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0

        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip(
            (luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5),
            0.0, 1.0,
        )
        ao = np.clip(arm[..., 0], 0.55, 1.0)

        # Clean warm-pearl aerospace ceramic palette matching concept art (bright off-white composite)
        base_lo = np.array([0.66, 0.67, 0.68], dtype=np.float32)
        base_hi = np.array([0.82, 0.825, 0.82], dtype=np.float32)
        col = mix(base_lo, base_hi, sstep(l_norm * 0.65 + 0.35 * (0.5 + 0.25 * subtle), 0.10, 0.90))
        col *= (0.86 + 0.14 * ao)[..., None]
        col *= (1.0 + 0.025 * micro)[..., None]

        # Satin-matte aerospace ceramic coating (0.28..0.48)
        rough = 0.29 + 0.16 * np.clip(arm[..., 1], 0.0, 1.0) + 0.05 * (1.0 - ao) + 0.025 * np.tanh(scratch)
        rough = np.clip(rough, 0.25, 0.52)

        # Keep ceramic normal crisp but refined (not rocky)
        micro_n = height_to_normal_f32(0.08 * micro + 0.04 * scratch, 1.2)
        nrm_blend = blend_normals_rnm(nrm * np.array([0.38, 0.38, 1.0], dtype=np.float32), micro_n, 0.45)
        nrm_u8 = to8(nrm_blend * 0.5 + 0.5)
        print("  generated 2K CC0 pearl ceramic armor PBR textures")
    else:
        col = mix((0.68, 0.69, 0.70), (0.82, 0.825, 0.82), sstep(subtle, -1.2, 1.2))
        col *= (1.0 + 0.03 * micro)[..., None]
        rough = np.clip(0.35 + 0.08 * np.tanh(-subtle), 0.26, 0.50)
        nrm_u8 = to8(height_to_normal_f32(0.12 * micro + 0.06 * scratch, 1.4) * 0.5 + 0.5)
        print("  generated 2K procedural fallback ceramic PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "ceramic_normal.png"))


def generate_granite_textures(tex_dir, n=2048):
    """2K CC0 light honed architectural granite/travertine pavers (slate_floor_02 / concrete_floor_02)."""
    ph = fetch_polyhaven_maps("concrete_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph is None:
        ph = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")

    grain = fnoise(n, 0.40, 601, kmax=n * 0.44)
    fleck = fnoise(n, 0.25, 602, kmax=n * 0.46)

    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0

        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip(
            (luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5),
            0.0, 1.0,
        )
        ao = np.clip(arm[..., 0], 0.42, 1.0)

        # Clean sunlit warm-light architectural granite matching concept art steps
        dark_g = np.array([0.52, 0.525, 0.53], dtype=np.float32)
        light_g = np.array([0.74, 0.74, 0.73], dtype=np.float32)
        col = mix(dark_g, light_g, sstep(l_norm, 0.08, 0.92))
        # Subtle fine mineral granite speckles
        col *= (0.95 + 0.05 * np.tanh(fleck))[..., None]
        col *= (0.76 + 0.24 * ao)[..., None]

        rough = 0.44 + 0.28 * np.clip(arm[..., 1], 0.0, 1.0) + 0.10 * (1.0 - ao)
        rough = np.clip(rough, 0.38, 0.82)

        grain_n = height_to_normal_f32(0.10 * grain, 1.5)
        nrm_blend = blend_normals_rnm(nrm * np.array([0.65, 0.65, 1.0], dtype=np.float32), grain_n, 0.35)
        nrm_u8 = to8(nrm_blend * 0.5 + 0.5)
        print("  generated 2K CC0 light architectural granite PBR textures")
    else:
        macro = fnoise(n, 1.5, 603)
        col = mix((0.54, 0.545, 0.55), (0.73, 0.73, 0.72), sstep(macro, -1.1, 1.1))
        col *= (0.95 + 0.05 * np.tanh(fleck))[..., None]
        rough = np.clip(0.56 + 0.12 * np.tanh(-macro), 0.40, 0.82)
        nrm_u8 = to8(height_to_normal_f32(0.28 * macro + 0.14 * grain, 2.2) * 0.5 + 0.5)
        print("  generated 2K procedural fallback granite PBR textures")

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "granite_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "granite_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "granite_normal.png"))


def generate_metal_textures(tex_dir, n=1024):
    """1K CC0 dark brushed titanium, silver chrome-steel, and warm brushed copper (metal_plate_02)."""
    ph = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 701, ax=0.22, ay=3.4)
    brush_n = height_to_normal_f32(brush * 0.09, 1.4)

    if ph is not None:
        diff = load_img_f32(ph["Diffuse"], n)
        arm = load_img_f32(ph["arm"], n)
        nrm = load_img_f32(ph["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip(
            (luma - np.percentile(luma, 5)) / (np.percentile(luma, 95) - np.percentile(luma, 5) + 1e-5),
            0.0, 1.0,
        )

        # Dark brushed gunmetal/charcoal titanium skeleton & upper crown
        ti_col = mix((0.14, 0.15, 0.168), (0.28, 0.298, 0.322), l_norm)
        ti_rough = np.clip(0.24 + 0.22 * arm[..., 1], 0.20, 0.48)

        # Brushed silver-steel / hydraulic piston chrome
        ch_col = mix((0.64, 0.66, 0.69), (0.84, 0.86, 0.89), l_norm)
        ch_rough = np.clip(0.16 + 0.16 * arm[..., 1], 0.14, 0.34)

        # Warm brushed copper/bronze coil heat-sinks & busbars
        cu_col = mix((0.46, 0.26, 0.16), (0.72, 0.44, 0.27), l_norm)
        cu_rough = np.clip(0.22 + 0.18 * arm[..., 1], 0.18, 0.42)

        nrm_blend = blend_normals_rnm(nrm * np.array([0.75, 0.75, 1.0], dtype=np.float32), brush_n, 0.35)
        nrm_u8 = to8(nrm_blend * 0.5 + 0.5)
        print("  generated 1K CC0 brushed titanium, chrome & copper PBR textures (metal_plate_02)")
    else:
        t = sstep(brush, -1.0, 1.0)
        ti_col = mix((0.15, 0.16, 0.175), (0.27, 0.285, 0.31), t)
        ti_rough = np.clip(0.30 + 0.08 * np.tanh(brush), 0.20, 0.46)
        ch_col = mix((0.66, 0.68, 0.71), (0.84, 0.86, 0.89), t)
        ch_rough = np.clip(0.20 + 0.06 * np.tanh(brush), 0.14, 0.32)
        cu_col = mix((0.48, 0.27, 0.17), (0.72, 0.44, 0.28), t)
        cu_rough = np.clip(0.26 + 0.07 * np.tanh(brush), 0.18, 0.40)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
        print("  generated 1K procedural fallback metal PBR textures")

    for prefix, col, rough in (
        ("titanium", ti_col, ti_rough),
        ("chrome", ch_col, ch_rough),
        ("copper", cu_col, cu_rough),
    ):
        save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.png"))
        save_gray(rough, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.png"))


# =============================================================================
# 2. BLENDER MATERIALS
# =============================================================================
def load_packed_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    img.pack()
    return img


def make_pbr_mat(name, tex_dir, prefix, metallic=0.05, normal_strength=1.0):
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
        "ceramic": make_pbr_mat("relay_ceramic", tex_dir, "ceramic", metallic=0.08, normal_strength=0.65),
        "titanium": make_pbr_mat("relay_titanium", tex_dir, "titanium", metallic=0.86, normal_strength=0.75),
        "granite": make_pbr_mat("relay_granite", tex_dir, "granite", metallic=0.02, normal_strength=0.80),
        "chrome": make_pbr_mat("relay_chrome", tex_dir, "chrome", metallic=0.94, normal_strength=0.50),
        "copper": make_pbr_mat("relay_copper", tex_dir, "copper", metallic=0.90, normal_strength=0.60),
        "coil": make_simple_mat(
            "relay_coil", (0.14, 0.58, 0.88), metallic=0.25, roughness=0.14,
            emission=(0.28, 0.82, 1.0), emission_strength=3.2,
        ),
        "lamp": make_simple_mat(
            "relay_lamp", (0.28, 0.28, 0.28), metallic=0.10, roughness=0.20,
            emission=(1.0, 0.94, 0.82), emission_strength=1.8,
        ),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & MESH PRIMITIVE HELPERS
# =============================================================================
# Site coordinates: +X east, +Y up, +Z north.
# glTF export_yup=True maps Blender (bx, by, bz) -> glTF (bx, bz, -by).
# So site (x, y, z) -> Blender (x, -z, y).
def S(x, y, z):
    return Vector((x, -z, y))


def _hash3(ix, iy, iz):
    n = (ix * 374761393 + iy * 668265263 + iz * 2147483647) & 0xFFFFFFFF
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((n ^ (n >> 16)) & 0xFFFFFF) / 16777216.0


def build_chamfer_box(center_site, axis_x, axis_y, axis_z, half_extents, bevel_offset=0.02, segments=2):
    """Build a beveled oriented box in site coordinates."""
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
            profile=0.52,
            affect="EDGES",
            clamp_overlap=True,
        )
    return bm


def build_tapered_box(center_site, axis_x, axis_y, axis_z, half_y, hx0, hz0, hx1, hz1,
                      shift_z0=0.0, shift_z1=0.0, bevel_offset=0.03, segments=2):
    """Build a beveled tapered trapezoidal prism along axis_y from -half_y to +half_y."""
    bm = bmesh.new()
    ax = Vector(axis_x).normalized()
    ay = Vector(axis_y).normalized()
    az = Vector(axis_z).normalized()
    c = Vector(center_site)

    corners = []
    for sx in (-1, 1):
        for sy in (-1, 1):
            hx = hx0 if sy < 0 else hx1
            hz = hz0 if sy < 0 else hz1
            sz_off = shift_z0 if sy < 0 else shift_z1
            for sz in (-1, 1):
                p = c + ax * (sx * hx) + ay * (sy * half_y) + az * (sz * hz + sz_off)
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
            profile=0.52,
            affect="EDGES",
            clamp_overlap=True,
        )
    return bm


def build_cylinder(center_site, axis_x, axis_y, axis_z, radius, half_len, segments=24, bevel_offset=0.015):
    """Build a beveled cylinder along axis_z in site coordinates."""
    bm = bmesh.new()
    ax = Vector(axis_x).normalized()
    ay = Vector(axis_y).normalized()
    az = Vector(axis_z).normalized()
    c = Vector(center_site)

    v0, v1 = [], []
    for i in range(segments):
        ang = 2.0 * math.pi * i / segments
        radial = ax * (math.cos(ang) * radius) + ay * (math.sin(ang) * radius)
        p0 = c + radial - az * half_len
        p1 = c + radial + az * half_len
        v0.append(bm.verts.new(S(p0.x, p0.y, p0.z)))
        v1.append(bm.verts.new(S(p1.x, p1.y, p1.z)))

    bm.faces.new(list(reversed(v0)))
    bm.faces.new(v1)
    for i in range(segments):
        j = (i + 1) % segments
        bm.faces.new([v0[i], v0[j], v1[j], v1[i]])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        cap_edges = [e for e in bm.edges if len(e.link_faces) == 2 and
                     abs(e.link_faces[0].normal.dot(e.link_faces[1].normal)) < 0.35]
        if cap_edges:
            bmesh.ops.bevel(
                bm, geom=cap_edges, offset=bevel_offset, offset_type="OFFSET",
                segments=2, profile=0.5, affect="EDGES", clamp_overlap=True,
            )
    return bm


def build_ring_tube(center_site, axis_x, axis_y, axis_z, r_inner, r_outer, half_len,
                    segments=32, bevel_offset=0.012):
    """Build a beveled hollow cylindrical ring/collar along axis_z in site coordinates."""
    bm = bmesh.new()
    ax = Vector(axis_x).normalized()
    ay = Vector(axis_y).normalized()
    az = Vector(axis_z).normalized()
    c = Vector(center_site)

    in0, in1, out0, out1 = [], [], [], []
    for i in range(segments):
        ang = 2.0 * math.pi * i / segments
        ca, sa = math.cos(ang), math.sin(ang)
        d = ax * ca + ay * sa
        p_in0 = c + d * r_inner - az * half_len
        p_in1 = c + d * r_inner + az * half_len
        p_out0 = c + d * r_outer - az * half_len
        p_out1 = c + d * r_outer + az * half_len
        in0.append(bm.verts.new(S(p_in0.x, p_in0.y, p_in0.z)))
        in1.append(bm.verts.new(S(p_in1.x, p_in1.y, p_in1.z)))
        out0.append(bm.verts.new(S(p_out0.x, p_out0.y, p_out0.z)))
        out1.append(bm.verts.new(S(p_out1.x, p_out1.y, p_out1.z)))

    for i in range(segments):
        j = (i + 1) % segments
        bm.faces.new([out0[i], out0[j], out1[j], out1[i]])
        bm.faces.new([in0[j], in0[i], in1[i], in1[j]])
        bm.faces.new([out1[i], out1[j], in1[j], in1[i]])
        bm.faces.new([in0[i], in0[j], out0[j], out0[i]])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 abs(e.link_faces[0].normal.dot(e.link_faces[1].normal)) < 0.35]
        if sharp:
            bmesh.ops.bevel(
                bm, geom=sharp, offset=bevel_offset, offset_type="OFFSET",
                segments=1, profile=0.5, affect="EDGES", clamp_overlap=True,
            )
    return bm


def build_arc_wedge(r0, r1, a0, a1, y0, y1, bevel_offset=0.015):
    """Build a chamfered circular-arc stone block in site coordinates (Y up)."""
    bm = bmesh.new()
    # 2 intermediate points along outer/inner arc for smooth circular silhouette
    sub = 2
    bot_in, bot_out, top_in, top_out = [], [], [], []
    for k in range(sub + 1):
        a = a0 + (a1 - a0) * (k / sub)
        ca, sa = math.cos(a), math.sin(a)
        bot_in.append(bm.verts.new(S(ca * r0, y0, sa * r0)))
        bot_out.append(bm.verts.new(S(ca * r1, y0, sa * r1)))
        top_in.append(bm.verts.new(S(ca * r0, y1, sa * r0)))
        top_out.append(bm.verts.new(S(ca * r1, y1, sa * r1)))

    for k in range(sub):
        bm.faces.new([bot_out[k], bot_out[k + 1], top_out[k + 1], top_out[k]])
        bm.faces.new([bot_in[k + 1], bot_in[k], top_in[k], top_in[k + 1]])
        bm.faces.new([top_in[k], top_out[k], top_out[k + 1], top_in[k + 1]])
        bm.faces.new([bot_out[k], bot_in[k], bot_in[k + 1], bot_out[k + 1]])

    bm.faces.new([bot_in[0], bot_out[0], top_out[0], top_in[0]])
    bm.faces.new([bot_out[-1], bot_in[-1], top_in[-1], top_out[-1]])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    if bevel_offset > 0.0:
        sharp = [e for e in bm.edges if len(e.link_faces) == 2 and
                 e.link_faces[0].normal.dot(e.link_faces[1].normal) < 0.72]
        if sharp:
            bmesh.ops.bevel(
                bm, geom=sharp, offset=bevel_offset, offset_type="OFFSET",
                segments=1, profile=0.5, affect="EDGES", clamp_overlap=True,
            )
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
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=38.0):
    """Assign cubic world-space UVs, compute geometric curvature wear + cavity AO in COLOR_0."""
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
        curv = 0.0
        if nbr_cnt > 0:
            curv = (v.co - nbr_sum / nbr_cnt).dot(avg_n)

        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.35)) if curv > 0.0004 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 20.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.65) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.42, -curv * 18.0))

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
                if dy < 0.65:
                    ao *= 0.62 + 0.38 * max(0.0, min(1.0, dy / 0.65))
            if n.z < -0.5:
                ao *= 0.72
            loop[col_layer] = (wear, max(0.26, min(1.0, ao)), block_tone, 1.0)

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


# =============================================================================
# 4. ULTRA-HD WORMHOLE RELAY SCENE ASSEMBLY
# =============================================================================
def build_relay_scene(mats):
    objs = []
    up = Vector((0.0, 1.0, 0.0))

    # -------------------------------------------------------------------------
    # A. 5-Step Circular Light-Stone / Granite Platform + Embedded Cyan Conduit
    # -------------------------------------------------------------------------
    radii = [8.95, 8.20, 7.45, 6.70, 5.95]
    step_h = 0.24  # 5 steps -> y = 1.20 m

    # Solid recessed core under the circular steps to eliminate any seam light leaks
    core_bms = []
    for s, r in enumerate(radii):
        y_bot = -0.70 if s == 0 else s * step_h - 0.02
        y_top = (s + 1) * step_h - 0.018
        core_bms.append(build_cylinder(
            (0.0, (y_bot + y_top) * 0.5, 0.0),
            (1, 0, 0), (0, 0, 1), (0, 1, 0),
            r - 0.08, (y_top - y_bot) * 0.5, segments=48, bevel_offset=0.0,
        ))
    objs.append(finalize_mesh_obj(
        "relay_platform_core", merge_bmeshes(core_bms), mats["granite"],
        tile_m=2.8, block_tone=0.36, base_ao=0.58, smooth_angle_deg=25.0,
    ))

    # Individual chamfered radial granite step blocks (3 subtle tone groups)
    granite_groups = [[], [], []]
    block_counts = [36, 33, 30, 27, 24]
    for s, r_out in enumerate(radii):
        r_in = (radii[s + 1] - 0.06) if s < len(radii) - 1 else 5.20
        y_bot = -0.24 if s == 0 else s * step_h - 0.008
        y_top = (s + 1) * step_h
        n_blk = block_counts[s]
        phase = (s % 2) * (math.pi / n_blk)
        gap_ang = 0.016 / r_out
        for bi in range(n_blk):
            a0 = phase + 2.0 * math.pi * bi / n_blk + gap_ang * 0.5
            a1 = phase + 2.0 * math.pi * (bi + 1) / n_blk - gap_ang * 0.5
            h_jit = (_hash3(s * 19, bi * 37, 13) - 0.5) * 0.004
            bm = build_arc_wedge(r_in, r_out, a0, a1, y_bot, y_top + h_jit, bevel_offset=0.015)
            granite_groups[(s + bi) % 3].append(bm)

    # Concentric top-deck chamfered granite pavers (y = 1.20 m)
    deck_rings = [
        (4.56, 5.24, 24),
        (3.52, 4.34, 18),
        (1.65, 3.36, 12),
    ]
    for ri, (r0, r1, cnt) in enumerate(deck_rings):
        gap_ang = 0.014 / ((r0 + r1) * 0.5)
        phase = ri * 0.19
        for bi in range(cnt):
            a0 = phase + 2.0 * math.pi * bi / cnt + gap_ang * 0.5
            a1 = phase + 2.0 * math.pi * (bi + 1) / cnt - gap_ang * 0.5
            h_jit = (_hash3(ri * 29 + 5, bi * 41, 23) - 0.5) * 0.003
            bm = build_arc_wedge(r0, r1, a0, a1, 1.13, 1.202 + h_jit, bevel_offset=0.010)
            granite_groups[(ri + bi) % 3].append(bm)

    # Central circular granite medallion stone (r = 0..1.62m)
    granite_groups[1].append(build_cylinder(
        (0.0, 1.175, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        1.62, 0.030, segments=32, bevel_offset=0.010,
    ))

    for gi, bms in enumerate(granite_groups):
        objs.append(finalize_mesh_obj(
            f"relay_granite_{gi}", merge_bmeshes(bms), mats["granite"],
            tile_m=2.6, block_tone=0.44 + 0.06 * gi, base_ao=0.96,
            edge_wear_boost=0.85, smooth_angle_deg=32.0,
        ))

    # Flush dark-titanium deck trim rings, cyan conduit bezel, and 24 perimeter uplights
    plat_ti_bms = []
    plat_coil_bms = []
    plat_lamp_bms = []

    # Outer & inner flush titanium trim rings
    plat_ti_bms.append(build_ring_tube(
        (0.0, 1.208, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        5.22, 5.42, 0.014, segments=64, bevel_offset=0.004,
    ))
    plat_ti_bms.append(build_ring_tube(
        (0.0, 1.208, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        3.35, 3.53, 0.014, segments=64, bevel_offset=0.004,
    ))
    # Recessed dark-titanium conduit channel framing the embedded cyan ring (r = 4.35..4.55m)
    plat_ti_bms.append(build_ring_tube(
        (0.0, 1.204, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        4.33, 4.41, 0.016, segments=64, bevel_offset=0.004,
    ))
    plat_ti_bms.append(build_ring_tube(
        (0.0, 1.204, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        4.49, 4.57, 0.016, segments=64, bevel_offset=0.004,
    ))
    # Embedded glowing cyan energy conduit ring (r = 4.41..4.49m)
    plat_coil_bms.append(build_ring_tube(
        (0.0, 1.206, 0.0), (1, 0, 0), (0, 0, 1), (0, 1, 0),
        4.415, 4.485, 0.012, segments=64, bevel_offset=0.003,
    ))
    # 3 radial cyan power-feed conduits linking the ring to the 3 pylon inner bases
    for k in range(3):
        a = 2.0 * math.pi * k / 3.0
        out_dir = Vector((math.sin(a), 0.0, math.cos(a)))
        right = Vector((math.cos(a), 0.0, -math.sin(a)))
        for s in (-1.0, 1.0):
            p = out_dir * 4.92 + right * (s * 0.07) + up * 1.208
            plat_ti_bms.append(build_chamfer_box(
                (p.x, p.y, p.z), (right.x, 0, right.z), (0, 1, 0), (out_dir.x, 0, out_dir.z),
                (0.025, 0.014, 0.44), bevel_offset=0.004, segments=1,
            ))
        pc = out_dir * 4.92 + up * 1.208
        plat_coil_bms.append(build_chamfer_box(
            (pc.x, pc.y, pc.z), (right.x, 0, right.z), (0, 1, 0), (out_dir.x, 0, out_dir.z),
            (0.042, 0.011, 0.43), bevel_offset=0.003, segments=1,
        ))

    # 24 recessed warm-white perimeter floor uplights around outer plaza ring (r = 9.18m)
    for i in range(24):
        a = 2.0 * math.pi * (i + 0.5) / 24.0
        radial = Vector((math.sin(a), 0.0, math.cos(a)))
        tangent = Vector((math.cos(a), 0.0, -math.sin(a)))
        p = radial * 9.18 + up * 0.014
        plat_ti_bms.append(build_chamfer_box(
            (p.x, p.y, p.z), (tangent.x, 0, tangent.z), (0, 1, 0), (radial.x, 0, radial.z),
            (0.145, 0.016, 0.085), bevel_offset=0.006, segments=1,
        ))
        pl = radial * 9.18 + up * 0.024
        plat_lamp_bms.append(build_chamfer_box(
            (pl.x, pl.y, pl.z), (tangent.x, 0, tangent.z), (0, 1, 0), (radial.x, 0, radial.z),
            (0.110, 0.010, 0.055), bevel_offset=0.003, segments=1,
        ))

    # -------------------------------------------------------------------------
    # B. 3 Monumental Oblique Sci-Fi Pylons at 120 Degrees
    # -------------------------------------------------------------------------
    ti_bms = list(plat_ti_bms)
    cer_bms_hi = []
    cer_bms_lo = []
    chrome_bms = []
    copper_bms = []
    coil_bms = list(plat_coil_bms)

    for k in range(3):
        a = 2.0 * math.pi * k / 3.0
        out_dir = Vector((math.sin(a), 0.0, math.cos(a)))
        right = Vector((math.cos(a), 0.0, -math.sin(a)))

        # ---------------------------------------------------------------------
        # B1. Heavy Stepped Dark Brushed-Titanium Anchor Buttress Foot
        # ---------------------------------------------------------------------
        # Main ankle bridge straddling upper steps (r = 5.20..7.10m, y = 0.65..2.05m)
        p_foot = out_dir * 6.18 + up * 1.32
        ti_bms.append(build_tapered_box(
            p_foot, right, up, out_dir,
            half_y=0.72, hx0=0.86, hz0=1.08, hx1=0.68, hz1=0.82,
            shift_z0=0.14, shift_z1=-0.06, bevel_offset=0.055, segments=2,
        ))
        # Outer stepped stabilizer claw reaching down over the outer steps to ground (r = 7.0..9.05m)
        shoe_p0 = out_dir * 6.95 + up * 1.48
        shoe_p1 = out_dir * 8.95 + up * 0.16
        shoe_axis = (shoe_p1 - shoe_p0).normalized()
        shoe_len = (shoe_p1 - shoe_p0).length
        shoe_up = right.cross(shoe_axis).normalized()
        if shoe_up.y < 0:
            shoe_up = -shoe_up
        ti_bms.append(build_tapered_box(
            (shoe_p0 + shoe_p1) * 0.5, right, shoe_axis, shoe_up,
            half_y=shoe_len * 0.5, hx0=0.62, hz0=0.38, hx1=0.76, hz1=0.22,
            bevel_offset=0.045, segments=2,
        ))
        # Outer ground anchor bumper shoe resting cleanly on y = 0.0 at r = 9.05m
        ti_bms.append(build_chamfer_box(
            out_dir * 9.02 + up * 0.18, right, up, out_dir,
            (0.80, 0.18, 0.34), bevel_offset=0.035, segments=2,
        ))
        # Flanking dark-titanium outer stabilizer side ribs with chamfered armor steps
        for s in (-1.0, 1.0):
            rib_p = (shoe_p0 + shoe_p1) * 0.5 + right * (s * 0.68) - shoe_up * 0.06
            ti_bms.append(build_chamfer_box(
                rib_p, right, shoe_axis, shoe_up,
                (0.11, shoe_len * 0.44, 0.24), bevel_offset=0.025, segments=2,
            ))
            # Ground-level side anchor bracket
            ti_bms.append(build_chamfer_box(
                out_dir * 8.35 + up * 0.30 + right * (s * 0.72), right, up, out_dir,
                (0.12, 0.30, 0.58), bevel_offset=0.022, segments=2,
            ))

        # Inner pearl-ceramic lower ankle skirt plates & vertical titanium intake louvers
        for s in (-1.0, 1.0):
            cer_bms_lo.append(build_tapered_box(
                out_dir * 5.65 + up * 1.62 + right * (s * 0.56), right, up, out_dir,
                half_y=0.44, hx0=0.20, hz0=0.52, hx1=0.18, hz1=0.46,
                bevel_offset=0.032, segments=2,
            ))
            # 3 recessed dark-titanium vertical intake louver slots on the lower ankle front
            for vi in range(3):
                vp = out_dir * 5.26 + up * (1.42 + vi * 0.18) + right * (s * 0.24)
                ti_bms.append(build_chamfer_box(
                    vp, right, up, out_dir,
                    (0.16, 0.042, 0.08), bevel_offset=0.010, segments=1,
                ))

        # ---------------------------------------------------------------------
        # B2. Detailed Circular Mechanical Hinge Hub (r = 5.72m, y = 2.38m)
        # ---------------------------------------------------------------------
        hub_c = out_dir * 5.72 + up * 2.38
        # Outer pearl-ceramic rounded hub shroud drum
        cer_bms_hi.append(build_cylinder(
            hub_c, out_dir, up, right,
            radius=0.76, half_len=0.78, segments=28, bevel_offset=0.045,
        ))
        # Dark-titanium outer bearing race ring protruding slightly on both sides
        for s in (-1.0, 1.0):
            race_c = hub_c + right * (s * 0.80)
            ti_bms.append(build_ring_tube(
                race_c, out_dir, up, right,
                r_inner=0.38, r_outer=0.58, half_len=0.065, segments=24, bevel_offset=0.014,
            ))
            # Brushed chrome inner bearing ring
            chrome_bms.append(build_ring_tube(
                hub_c + right * (s * 0.83), out_dir, up, right,
                r_inner=0.22, r_outer=0.37, half_len=0.045, segments=24, bevel_offset=0.010,
            ))
            # Dark-titanium recessed central axle cap
            ti_bms.append(build_cylinder(
                hub_c + right * (s * 0.84), out_dir, up, right,
                radius=0.21, half_len=0.055, segments=16, bevel_offset=0.012,
            ))
            # 8 perimeter hex fastener bolts around the circular ceramic hub collar
            for bi in range(8):
                bang = 2.0 * math.pi * bi / 8.0 + 0.2
                bp = hub_c + (out_dir * math.cos(bang) + up * math.sin(bang)) * 0.65 + right * (s * 0.785)
                chrome_bms.append(build_cylinder(
                    bp, out_dir, up, right,
                    radius=0.032, half_len=0.024, segments=6, bevel_offset=0.005,
                ))

        # ---------------------------------------------------------------------
        # B3. Main Oblique Leaning Pylon Arm (pBase -> pTip)
        # ---------------------------------------------------------------------
        p_base = out_dir * 5.62 + up * 2.28
        p_tip = out_dir * 2.32 + up * 10.75
        arm_axis = (p_tip - p_base).normalized()
        arm_len = (p_tip - p_base).length
        # Outward-up normal perpendicular to arm_axis and right
        arm_out = right.cross(arm_axis).normalized()
        if arm_out.dot(out_dir) < 0:
            arm_out = -arm_out

        # Dual telescoping hydraulic pistons/struts connecting outer stabilizer foot to lower arm
        for s in (-1.0, 1.0):
            h0 = out_dir * 7.82 + up * 0.88 + right * (s * 0.46)
            h1 = p_base + arm_axis * (arm_len * 0.25) + arm_out * 0.56 + right * (s * 0.46)
            h_dir = (h1 - h0).normalized()
            h_len = (h1 - h0).length
            h_perp = right.cross(h_dir).normalized()
            # Lower titanium clevis anchor & pin
            ti_bms.append(build_chamfer_box(
                h0, right, h_perp, h_dir, (0.12, 0.12, 0.14), bevel_offset=0.02, segments=1,
            ))
            # Lower hydraulic cylinder barrel (dark titanium, lower 52% of stroke)
            bar_c = h0 + h_dir * (h_len * 0.28)
            ti_bms.append(build_cylinder(
                bar_c, right, h_perp, h_dir, radius=0.095, half_len=h_len * 0.26, segments=16, bevel_offset=0.012,
            ))
            # Gland collar ring at top of barrel (brushed chrome)
            chrome_bms.append(build_cylinder(
                h0 + h_dir * (h_len * 0.54), right, h_perp, h_dir,
                radius=0.112, half_len=0.055, segments=16, bevel_offset=0.010,
            ))
            # Upper gleaming brushed-chrome piston rod telescoping into upper clevis
            rod_c = h0 + h_dir * (h_len * 0.76)
            chrome_bms.append(build_cylinder(
                rod_c, right, h_perp, h_dir, radius=0.058, half_len=h_len * 0.24, segments=16, bevel_offset=0.008,
            ))
            # Upper titanium clevis mount bracket on pylon spine
            ti_bms.append(build_chamfer_box(
                h1, right, h_perp, h_dir, (0.12, 0.14, 0.14), bevel_offset=0.02, segments=1,
            ))

        # Core dark brushed-titanium internal structural chassis spine (full length, tapered)
        ti_bms.append(build_tapered_box(
            p_base + arm_axis * (arm_len * 0.50), right, arm_axis, arm_out,
            half_y=arm_len * 0.50, hx0=0.52, hz0=0.58, hx1=0.34, hz1=0.40,
            bevel_offset=0.045, segments=2,
        ))

        # 3-Tier Multi-Layered Light Pearl Ceramic Armor Shells (t = 0.03 .. 0.68)
        # Separated by crisp recessed panel seam grooves showing dark titanium beneath!
        ceramic_tiers = [
            # (t0, t1, hx0, hz0, hx1, hz1, out_shift, group)
            (0.03, 0.22, 0.68, 0.42, 0.64, 0.40, 0.24, cer_bms_lo),
            (0.235, 0.47, 0.64, 0.40, 0.58, 0.37, 0.26, cer_bms_hi),
            (0.485, 0.685, 0.57, 0.36, 0.50, 0.32, 0.24, cer_bms_hi),
        ]
        for t0, t1, hx0, hz0, hx1, hz1, out_s, grp in ceramic_tiers:
            tm = (t0 + t1) * 0.5
            hy = (t1 - t0) * arm_len * 0.5
            pc = p_base + arm_axis * (arm_len * tm) + arm_out * out_s
            grp.append(build_tapered_box(
                pc, right, arm_axis, arm_out,
                half_y=hy, hx0=hx0, hz0=hz0, hx1=hx1, hz1=hz1,
                bevel_offset=0.050, segments=2,
            ))

        # Outer dorsal pearl-ceramic ridge spine cap (t = 0.16 .. 0.66)
        cer_bms_lo.append(build_tapered_box(
            p_base + arm_axis * (arm_len * 0.42) + arm_out * 0.58, right, arm_axis, arm_out,
            half_y=arm_len * 0.24, hx0=0.28, hz0=0.14, hx1=0.20, hz1=0.11,
            bevel_offset=0.032, segments=2,
        ))

        # Flanking chamfered pearl-ceramic side cheek armor cowlings + dark titanium seam bolts
        for s in (-1.0, 1.0):
            # Lower-mid side cheek plate
            cer_bms_hi.append(build_tapered_box(
                p_base + arm_axis * (arm_len * 0.35) + right * (s * 0.58) + arm_out * 0.06,
                right, arm_axis, arm_out,
                half_y=arm_len * 0.21, hx0=0.12, hz0=0.46, hx1=0.10, hz1=0.38,
                bevel_offset=0.028, segments=2,
            ))
            # Upper-mid stepped ceramic side fin
            cer_bms_lo.append(build_tapered_box(
                p_base + arm_axis * (arm_len * 0.58) + right * (s * 0.51) + arm_out * 0.08,
                right, arm_axis, arm_out,
                half_y=arm_len * 0.10, hx0=0.10, hz0=0.34, hx1=0.08, hz1=0.28,
                bevel_offset=0.022, segments=2,
            ))
            # 6 machined titanium armor fastener pins along each side seam
            for fi in range(6):
                ft = 0.14 + fi * 0.095
                fp = p_base + arm_axis * (arm_len * ft) + right * (s * 0.64 - s * fi * 0.015) + arm_out * 0.16
                ti_bms.append(build_cylinder(
                    fp, arm_axis, arm_out, right,
                    radius=0.028, half_len=0.025, segments=8, bevel_offset=0.005,
                ))

        # ---------------------------------------------------------------------
        # B4. Upper Tapered Dark Brushed-Titanium Crown Head (t = 0.67 .. 1.00)
        # ---------------------------------------------------------------------
        ti_bms.append(build_tapered_box(
            p_base + arm_axis * (arm_len * 0.84) + arm_out * 0.10, right, arm_axis, arm_out,
            half_y=arm_len * 0.175, hx0=0.52, hz0=0.48, hx1=0.34, hz1=0.34,
            bevel_offset=0.052, segments=2,
        ))
        # Layered upper-crown side armor plates (t = 0.72 .. 0.96)
        for s in (-1.0, 1.0):
            ti_bms.append(build_tapered_box(
                p_base + arm_axis * (arm_len * 0.84) + right * (s * 0.45) + arm_out * 0.12,
                right, arm_axis, arm_out,
                half_y=arm_len * 0.12, hx0=0.085, hz0=0.36, hx1=0.065, hz1=0.24,
                bevel_offset=0.022, segments=2,
            ))
        # Upper dorsal crest cap at tip
        ti_bms.append(build_tapered_box(
            p_base + arm_axis * (arm_len * 0.91) + arm_out * 0.42, right, arm_axis, arm_out,
            half_y=arm_len * 0.09, hx0=0.22, hz0=0.14, hx1=0.15, hz1=0.10,
            bevel_offset=0.025, segments=2,
        ))
        # Recessed glowing cyan emitter slit on the inner crown tip (visible on back pylon in concept art!)
        tip_slit_c = p_base + arm_axis * (arm_len * 0.86) - arm_out * 0.34
        ti_bms.append(build_chamfer_box(
            tip_slit_c + arm_out * 0.03, right, arm_axis, arm_out,
            (0.14, 0.56, 0.055), bevel_offset=0.014, segments=1,
        ))
        coil_bms.append(build_chamfer_box(
            tip_slit_c - arm_out * 0.02, right, arm_axis, arm_out,
            (0.065, 0.46, 0.042), bevel_offset=0.010, segments=1,
        ))

        # ---------------------------------------------------------------------
        # B5. Recessed Inner Electromagnetic Coil Bay (facing focal orb)
        # ---------------------------------------------------------------------
        # Heavy dark-titanium containment rails flanking the recessed coil bay (t = 0.20 .. 0.67)
        for s in (-1.0, 1.0):
            rail_c = p_base + arm_axis * (arm_len * 0.435) - arm_out * 0.52 + right * (s * 0.39)
            ti_bms.append(build_tapered_box(
                rail_c, right, arm_axis, arm_out,
                half_y=arm_len * 0.24, hx0=0.085, hz0=0.22, hx1=0.072, hz1=0.18,
                bevel_offset=0.020, segments=2,
            ))
            # Twin copper power busbars tucked just inside the containment rails
            bus_c = p_base + arm_axis * (arm_len * 0.435) - arm_out * 0.56 + right * (s * 0.29)
            copper_bms.append(build_cylinder(
                bus_c, right, arm_out, arm_axis,
                radius=0.034, half_len=arm_len * 0.225, segments=10, bevel_offset=0.006,
            ))

        # Upper & lower dark-titanium coil bay bulkhead collars
        for t_cap in (0.195, 0.675):
            cap_c = p_base + arm_axis * (arm_len * t_cap) - arm_out * 0.54
            ti_bms.append(build_chamfer_box(
                cap_c, right, arm_axis, arm_out,
                (0.42, 0.14, 0.22), bevel_offset=0.025, segments=2,
            ))

        # 15 stacked glowing electric-cyan electromagnetic coil fins + 14 copper/chrome heat-sink dividers
        n_coils = 15
        for ci in range(n_coils):
            t_c = 0.225 + (ci / (n_coils - 1)) * 0.425
            # Slight taper in width as coils climb the pylon
            w_scale = 1.0 - 0.18 * (ci / (n_coils - 1))
            coil_c = p_base + arm_axis * (arm_len * t_c) - arm_out * 0.62
            coil_bms.append(build_chamfer_box(
                coil_c, right, arm_axis, arm_out,
                (0.28 * w_scale, 0.056, 0.135), bevel_offset=0.015, segments=1,
            ))
            # Brushed copper/titanium heat-sink divider fin between adjacent coils
            if ci < n_coils - 1:
                t_m = 0.225 + ((ci + 0.5) / (n_coils - 1)) * 0.425
                fin_c = p_base + arm_axis * (arm_len * t_m) - arm_out * 0.57
                (copper_bms if ci % 2 == 0 else chrome_bms).append(build_chamfer_box(
                    fin_c, right, arm_axis, arm_out,
                    (0.31 * w_scale, 0.022, 0.115), bevel_offset=0.006, segments=1,
                ))

        # Lower inner diagnostic emitter bay near the ankle (visible on rear pylon in concept art)
        for di in range(3):
            dt = 0.045 + di * 0.042
            dp = p_base + arm_axis * (arm_len * dt) - arm_out * 0.56
            coil_bms.append(build_chamfer_box(
                dp, right, arm_axis, arm_out,
                (0.18, 0.032, 0.055), bevel_offset=0.008, segments=1,
            ))

    # -------------------------------------------------------------------------
    # C. Sculpted Sci-Fi Holographic Console Pedestal (z = -16.0 m)
    # -------------------------------------------------------------------------
    cz = -16.0
    # Stepped dark brushed-titanium base plinth
    ti_bms.append(build_chamfer_box(
        (0.0, 0.026, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (0.48, 0.026, 0.32), bevel_offset=0.012, segments=2,
    ))
    cer_bms_hi.append(build_chamfer_box(
        (0.0, 0.058, cz + 0.004), (1, 0, 0), (0, 1, 0), (0, 0, 1),
        (0.38, 0.014, 0.23), bevel_offset=0.006, segments=1,
    ))

    # Slender angled dark brushed-titanium pedestal core (11 deg tilt)
    ped_tilt = 0.19
    ped_up = Vector((0.0, math.cos(ped_tilt), math.sin(ped_tilt)))
    ped_fwd = Vector((0.0, -math.sin(ped_tilt), math.cos(ped_tilt)))
    ped_c = Vector((0.0, 0.49, cz + 0.03))
    ti_bms.append(build_chamfer_box(
        (ped_c.x, ped_c.y, ped_c.z), (1, 0, 0), ped_up, ped_fwd,
        (0.265, 0.465, 0.130), bevel_offset=0.022, segments=2,
    ))
    # Flanking sculpted brushed-titanium side rails + pearl-ceramic outer cheek accents
    for s in (-1.0, 1.0):
        ti_bms.append(build_chamfer_box(
            (s * 0.290, ped_c.y, ped_c.z), (1, 0, 0), ped_up, ped_fwd,
            (0.042, 0.485, 0.158), bevel_offset=0.014, segments=2,
        ))
        cer_bms_hi.append(build_chamfer_box(
            (s * 0.330, ped_c.y + 0.03, ped_c.z + 0.01), (1, 0, 0), ped_up, ped_fwd,
            (0.014, 0.34, 0.100), bevel_offset=0.006, segments=1,
        ))
    # Rear cooling spine + 6 horizontal heat-sink louvers
    spine_p = ped_c + ped_fwd * 0.138
    ti_bms.append(build_chamfer_box(
        (spine_p.x, spine_p.y, spine_p.z), (1, 0, 0), ped_up, ped_fwd,
        (0.11, 0.42, 0.028), bevel_offset=0.008, segments=1,
    ))
    for li in range(6):
        lp = ped_c + ped_fwd * 0.148 + ped_up * (-0.20 + li * 0.08)
        chrome_bms.append(build_chamfer_box(
            (lp.x, lp.y, lp.z), (1, 0, 0), ped_up, ped_fwd,
            (0.175, 0.012, 0.020), bevel_offset=0.004, segments=1,
        ))

    # Tilted machined metallic screen cradle & side bezel clips for translucent holo display
    scr_tilt = 0.44
    scr_up = Vector((0.0, math.cos(scr_tilt), math.sin(scr_tilt)))
    scr_nrm = Vector((0.0, math.sin(scr_tilt), -math.cos(scr_tilt)))
    scr_c = Vector((0.0, 1.24, cz + 0.02))
    collar_p = scr_c - scr_up * 0.435
    ti_bms.append(build_chamfer_box(
        (collar_p.x, collar_p.y, collar_p.z), (1, 0, 0), scr_up, scr_nrm,
        (0.395, 0.048, 0.036), bevel_offset=0.012, segments=2,
    ))
    # Subtle glowing cyan projector strip inside the console collar
    proj_p = scr_c - scr_up * 0.405 + scr_nrm * 0.010
    coil_bms.append(build_chamfer_box(
        (proj_p.x, proj_p.y, proj_p.z), (1, 0, 0), scr_up, scr_nrm,
        (0.34, 0.010, 0.014), bevel_offset=0.003, segments=1,
    ))
    for s in (-1.0, 1.0):
        clip_p = scr_c + Vector((s * 0.395, 0.0, 0.0)) - scr_up * 0.28
        ti_bms.append(build_chamfer_box(
            (clip_p.x, clip_p.y, clip_p.z), (1, 0, 0), scr_up, scr_nrm,
            (0.018, 0.16, 0.024), bevel_offset=0.006, segments=1,
        ))

    # -------------------------------------------------------------------------
    # Finalize grouped mesh objects
    # -------------------------------------------------------------------------
    objs.append(finalize_mesh_obj(
        "relay_titanium_chassis", merge_bmeshes(ti_bms), mats["titanium"],
        tile_m=1.8, block_tone=0.50, base_ao=0.95, contact_y=0.0,
        edge_wear_boost=1.05, smooth_angle_deg=36.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_ceramic_primary", merge_bmeshes(cer_bms_hi), mats["ceramic"],
        tile_m=2.2, block_tone=0.54, base_ao=0.97, contact_y=1.20,
        edge_wear_boost=0.80, smooth_angle_deg=38.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_ceramic_secondary", merge_bmeshes(cer_bms_lo), mats["ceramic"],
        tile_m=2.2, block_tone=0.45, base_ao=0.95, contact_y=1.20,
        edge_wear_boost=0.85, smooth_angle_deg=38.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_chrome_hardware", merge_bmeshes(chrome_bms), mats["chrome"],
        tile_m=1.2, block_tone=0.52, base_ao=0.98,
        edge_wear_boost=0.70, smooth_angle_deg=42.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_copper_heatsinks", merge_bmeshes(copper_bms), mats["copper"],
        tile_m=1.0, block_tone=0.50, base_ao=0.95,
        edge_wear_boost=0.75, smooth_angle_deg=38.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_cyan_coils", merge_bmeshes(coil_bms), mats["coil"],
        tile_m=1.0, block_tone=0.50, base_ao=1.0,
        edge_wear_boost=0.0, smooth_angle_deg=35.0,
    ))
    objs.append(finalize_mesh_obj(
        "relay_perimeter_lamps", merge_bmeshes(plat_lamp_bms), mats["lamp"],
        tile_m=1.0, block_tone=0.50, base_ao=1.0,
        edge_wear_boost=0.0, smooth_angle_deg=0.0,
    ))

    return objs


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if argv:
        out_glb = os.path.abspath(argv[0])
    else:
        repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        out_glb = os.path.join(repo_root, "assets", "models", "wormhole_relay.glb")

    os.makedirs(os.path.dirname(out_glb), exist_ok=True)
    bpy.ops.wm.read_factory_settings(use_empty=True)

    with tempfile.TemporaryDirectory(prefix="relay_tex_") as tex_dir:
        print("Generating Ultra-HD 2K CC0 photographic PBR textures for Wormhole Relay...")
        generate_ceramic_textures(tex_dir, n=2048)
        generate_granite_textures(tex_dir, n=2048)
        generate_metal_textures(tex_dir, n=1024)

        mats = create_materials(tex_dir)
        objs = build_relay_scene(mats)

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
