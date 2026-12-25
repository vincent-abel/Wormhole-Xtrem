"""Build Ultra-HD PBR Outpost Prefab Models (.glb) in Blender with CC0 2K Poly Haven PBR textures.

Generates 4 hero modular outpost prefabs matching data/prefabs/build.wxprefab footprints:
  1. outpost_habitat.glb    (id 6 HabitatPod): sculpted sci-fi bio-dome habitat with recessed
     dual-leaf airlock doors, beveled pearl ceramic wall panels, arched structural ribs,
     panoramic glass windows with titanium mullions, rooftop skylight bio-dome & solar/vent pods.
  2. outpost_watchtower.glb (id 7 WatchTower): sculpted tapered ceramic/titanium control tower,
     anchored buttress plinth, recessed maintenance ladders/fins, cantilevered 360-deg angled
     glass observation deck with interior mullions & console ring, radar dish & cyan beacon spire.
  3. outpost_landingpad.glb (id 8 LandingPad): chamfered octagonal composite/asphalt deck (top
     flush at y=1.0m) with crisp recessed cyan/amber lighting strips, louvered blast deflectors,
     painted H + dual concentric circle markings, and 4 detailed corner guide stanchions.
  4. outpost_beacon.glb     (id 9 BeaconPylon): sculpted tapered relay obelisk with dark titanium
     anchor struts, recessed conduit slits, cooling collars, split upper emitter fork, and
     suspended glowing cyan energy core with containment rings.

Usage:
  /usr/bin/blender --background --python tools/build_outpost_glb.py -- [out_dir]
Default output directory:
  assets/models (relative to repo root or -- argument)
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


def generate_outpost_textures(tex_dir):
    """Generate 2K/1K CC0 photographic PBR textures with procedural fallback."""
    # 1. Aerospace pearl-white ceramic composite (concrete_floor_painted / metal_plate_02)
    n = 1024
    ph_cer = fetch_polyhaven_maps("concrete_floor_painted", ("Diffuse", "nor_gl", "arm"), "2k")
    if ph_cer is None:
        ph_cer = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    micro = fnoise(n, 0.55, 801, kmax=n * 0.42)
    subtle = fnoise(n, 1.45, 802)
    if ph_cer is not None:
        diff = load_img_f32(ph_cer["Diffuse"], n)
        arm = load_img_f32(ph_cer["arm"], n)
        nrm = load_img_f32(ph_cer["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5), 0.0, 1.0)
        ao = np.clip(arm[..., 0], 0.58, 1.0)
        col = mix((0.72, 0.74, 0.77), (0.88, 0.895, 0.91), sstep(l_norm * 0.6 + 0.4 * (0.5 + 0.22 * subtle), 0.10, 0.90))
        col *= (0.88 + 0.12 * ao)[..., None] * (1.0 + 0.02 * micro)[..., None]
        rough = np.clip(0.28 + 0.18 * arm[..., 1] + 0.04 * (1.0 - ao), 0.24, 0.50)
        nrm_b = blend_normals_rnm(nrm * np.array([0.35, 0.35, 1.0], dtype=np.float32),
                                  height_to_normal_f32(0.06 * micro, 1.0), 0.4)
        nrm_u8 = to8(nrm_b * 0.5 + 0.5)
    else:
        col = mix((0.74, 0.76, 0.79), (0.88, 0.89, 0.90), sstep(subtle, -1.2, 1.2))
        rough = np.clip(0.34 + 0.08 * np.tanh(-subtle), 0.25, 0.48)
        nrm_u8 = to8(height_to_normal_f32(0.08 * micro, 1.1) * 0.5 + 0.5)
    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "ceramic_albedo.jpg"))
    save_gray(rough, os.path.join(tex_dir, "ceramic_rough.png"))
    save_rgb(nrm_u8, os.path.join(tex_dir, "ceramic_normal.jpg"))

    # 2. Dark brushed titanium & brushed aluminum trim (metal_plate_02)
    ph_met = fetch_polyhaven_maps("metal_plate_02", ("Diffuse", "nor_gl", "arm"), "2k")
    brush = fnoise(n, 0.65, 811, ax=0.20, ay=3.4)
    brush_n = height_to_normal_f32(brush * 0.09, 1.4)
    if ph_met is not None:
        diff = load_img_f32(ph_met["Diffuse"], n)
        arm = load_img_f32(ph_met["arm"], n)
        nrm = load_img_f32(ph_met["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 5)) / (np.percentile(luma, 95) - np.percentile(luma, 5) + 1e-5), 0.0, 1.0)
        ti_col = mix((0.15, 0.165, 0.19), (0.30, 0.325, 0.36), l_norm)
        ti_rough = np.clip(0.24 + 0.22 * arm[..., 1], 0.20, 0.48)
        al_col = mix((0.56, 0.59, 0.63), (0.76, 0.79, 0.83), l_norm)
        al_rough = np.clip(0.20 + 0.18 * arm[..., 1], 0.16, 0.40)
        nrm_u8 = to8(blend_normals_rnm(nrm * np.array([0.70, 0.70, 1.0], dtype=np.float32), brush_n, 0.35) * 0.5 + 0.5)
    else:
        t = sstep(brush, -1.0, 1.0)
        ti_col = mix((0.16, 0.175, 0.20), (0.29, 0.315, 0.35), t)
        ti_rough = np.clip(0.28 + 0.08 * np.tanh(brush), 0.20, 0.46)
        al_col = mix((0.58, 0.61, 0.65), (0.76, 0.79, 0.83), t)
        al_rough = np.clip(0.24 + 0.07 * np.tanh(brush), 0.16, 0.38)
        nrm_u8 = to8(brush_n * 0.5 + 0.5)
    for prefix, c, r in (("titanium", ti_col, ti_rough), ("trim", al_col, al_rough)):
        save_rgb(to8(np.clip(c, 0.0, 1.0)), os.path.join(tex_dir, f"{prefix}_albedo.jpg"))
        save_gray(r, os.path.join(tex_dir, f"{prefix}_rough.png"))
        save_rgb(nrm_u8, os.path.join(tex_dir, f"{prefix}_normal.jpg"))

    # 3. Dark composite asphalt landing deck & architectural concrete plinth (slate_floor_02 + concrete_floor_02)
    ph_asp = fetch_polyhaven_maps("slate_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    ph_con = fetch_polyhaven_maps("concrete_floor_02", ("Diffuse", "nor_gl", "arm"), "2k")
    grit = fnoise(n, 0.35, 821, kmax=n * 0.45)
    if ph_asp is not None:
        diff = load_img_f32(ph_asp["Diffuse"], n)
        arm = load_img_f32(ph_asp["arm"], n)
        nrm = load_img_f32(ph_asp["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5), 0.0, 1.0)
        ao = np.clip(arm[..., 0], 0.38, 1.0)
        asp_col = mix((0.13, 0.145, 0.17), (0.25, 0.27, 0.305), sstep(l_norm, 0.08, 0.92))
        asp_col *= (0.76 + 0.24 * ao)[..., None] * (0.96 + 0.04 * np.tanh(grit))[..., None]
        asp_rough = np.clip(0.52 + 0.30 * arm[..., 1] + 0.08 * (1.0 - ao), 0.46, 0.90)
        asp_nrm = to8(blend_normals_rnm(nrm * np.array([0.75, 0.75, 1.0], dtype=np.float32),
                                        height_to_normal_f32(0.10 * grit, 1.5), 0.35) * 0.5 + 0.5)
    else:
        asp_col = mix((0.14, 0.155, 0.18), (0.24, 0.26, 0.29), sstep(grit, -1.2, 1.2))
        asp_rough = np.clip(0.68 + 0.10 * np.tanh(-grit), 0.50, 0.88)
        asp_nrm = to8(height_to_normal_f32(0.16 * grit, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(asp_col, 0.0, 1.0)), os.path.join(tex_dir, "asphalt_albedo.jpg"))
    save_gray(asp_rough, os.path.join(tex_dir, "asphalt_rough.png"))
    save_rgb(asp_nrm, os.path.join(tex_dir, "asphalt_normal.jpg"))

    if ph_con is not None:
        diff = load_img_f32(ph_con["Diffuse"], n)
        arm = load_img_f32(ph_con["arm"], n)
        nrm = load_img_f32(ph_con["nor_gl"], n) * 2.0 - 1.0
        luma = 0.299 * diff[..., 0] + 0.587 * diff[..., 1] + 0.114 * diff[..., 2]
        l_norm = np.clip((luma - np.percentile(luma, 4)) / (np.percentile(luma, 96) - np.percentile(luma, 4) + 1e-5), 0.0, 1.0)
        ao = np.clip(arm[..., 0], 0.42, 1.0)
        con_col = mix((0.28, 0.30, 0.33), (0.44, 0.46, 0.49), sstep(l_norm, 0.10, 0.90))
        con_col *= (0.78 + 0.22 * ao)[..., None]
        con_rough = np.clip(0.54 + 0.28 * arm[..., 1] + 0.08 * (1.0 - ao), 0.46, 0.90)
        con_nrm = to8(nrm * 0.5 + 0.5)
    else:
        con_col = mix((0.29, 0.31, 0.34), (0.43, 0.45, 0.48), sstep(subtle, -1.1, 1.1))
        con_rough = np.clip(0.65 + 0.12 * np.tanh(-subtle), 0.48, 0.88)
        con_nrm = to8(height_to_normal_f32(0.18 * subtle + 0.10 * grit, 1.8) * 0.5 + 0.5)
    save_rgb(to8(np.clip(con_col, 0.0, 1.0)), os.path.join(tex_dir, "concrete_albedo.jpg"))
    save_gray(con_rough, os.path.join(tex_dir, "concrete_rough.png"))
    save_rgb(con_nrm, os.path.join(tex_dir, "concrete_normal.jpg"))

    # 4. Crisp photovoltaic solar cell grid (512x512)
    sn = 512
    yy, xx = np.mgrid[0:sn, 0:sn].astype(np.float32) / sn
    cell_x = np.abs(np.mod(xx * 6.0, 1.0) - 0.5)
    cell_y = np.abs(np.mod(yy * 12.0, 1.0) - 0.5)
    bus = np.maximum(sstep(cell_x, 0.46, 0.49), sstep(cell_y, 0.44, 0.48))
    fine = sstep(np.abs(np.mod(xx * 36.0, 1.0) - 0.5), 0.45, 0.49) * 0.35
    grid = np.clip(bus + fine, 0.0, 1.0)
    sol_col = mix((0.05, 0.10, 0.22), (0.58, 0.64, 0.72), grid)
    sol_rough = mix(0.16, 0.36, grid)
    sol_nrm = to8(height_to_normal_f32(-0.20 * bus, 2.0) * 0.5 + 0.5)
    save_rgb(to8(np.clip(sol_col, 0.0, 1.0)), os.path.join(tex_dir, "solar_albedo.jpg"))
    save_gray(sol_rough, os.path.join(tex_dir, "solar_rough.png"))
    save_rgb(sol_nrm, os.path.join(tex_dir, "solar_normal.jpg"))

    print("  generated CC0 photographic + photovoltaic PBR texture set for outpost models")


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
        "ceramic": make_pbr_mat("outpost_ceramic", tex_dir, "ceramic", metallic=0.08, normal_strength=0.60),
        "titanium": make_pbr_mat("outpost_titanium", tex_dir, "titanium", metallic=0.86, normal_strength=0.75),
        "trim": make_pbr_mat("outpost_trim", tex_dir, "trim", metallic=0.84, normal_strength=0.55),
        "asphalt": make_pbr_mat("outpost_asphalt", tex_dir, "asphalt", metallic=0.04, normal_strength=0.85),
        "concrete": make_pbr_mat("outpost_concrete", tex_dir, "concrete", metallic=0.03, normal_strength=0.80),
        "solar": make_pbr_mat("outpost_solar", tex_dir, "solar", metallic=0.55, normal_strength=0.50),
        "glass": make_simple_mat("outpost_glass", (0.20, 0.44, 0.64), metallic=0.12, roughness=0.06),
        "cyan": make_simple_mat("outpost_cyan", (0.20, 0.85, 1.0), metallic=0.15, roughness=0.14,
                                emission=(0.30, 0.90, 1.0), emission_strength=2.8),
        "amber": make_simple_mat("outpost_amber", (0.95, 0.68, 0.22), metallic=0.15, roughness=0.18,
                                 emission=(1.0, 0.72, 0.24), emission_strength=2.2),
        "paint_white": make_simple_mat("outpost_paint_white", (0.92, 0.94, 0.96), metallic=0.02, roughness=0.55),
        "paint_amber": make_simple_mat("outpost_paint_amber", (0.90, 0.70, 0.20), metallic=0.02, roughness=0.52),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & BMESH BUILDERS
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


def build_box(cx, cy, cz, hx, hy, hz, bevel=0.02, segs=1):
    return build_chamfer_box((cx, cy, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1), (hx, hy, hz), bevel, segs)


def build_frustum(cx, y0, y1, cz, r0, r1, sides=16, phase=0.0, bevel=0.02):
    """Vertical chamfered frustum/prism along +Y from y0 to y1."""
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
                            segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_chamfer_rect_prism(cx, y0, y1, cz, hx0, hz0, hx1, hz1, cut0, cut1, bevel=0.02):
    """Vertical chamfered-corner rectangular prism (octagon with flat sides) from y0 to y1."""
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
                        segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_ring_tube(cx, cy, cz, r_in, r_out, half_h, sides=32, phase=0.0, bevel=0.01):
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
                            segments=1, profile=0.5, affect="EDGES", clamp_overlap=True)
    return bm


def build_dome(cx, y_base, cz, radius, height, rings=8, segs=24):
    """Smooth hemispherical/ellipsoidal dome in site coords."""
    bm = bmesh.new()
    ring_verts = []
    for r_i in range(rings):
        phi = (math.pi * 0.5) * (r_i / rings)
        rr = math.cos(phi) * radius
        yy = y_base + math.sin(phi) * height
        row = []
        for s_i in range(segs):
            a = 2.0 * math.pi * s_i / segs
            row.append(bm.verts.new(S(cx + math.cos(a) * rr, yy, cz + math.sin(a) * rr)))
        ring_verts.append(row)
    apex = bm.verts.new(S(cx, y_base + height, cz))
    bm.faces.new(list(reversed(ring_verts[0])))
    for r_i in range(rings - 1):
        for s_i in range(segs):
            sj = (s_i + 1) % segs
            bm.faces.new([ring_verts[r_i][s_i], ring_verts[r_i][sj],
                          ring_verts[r_i + 1][sj], ring_verts[r_i + 1][s_i]])
    top_row = ring_verts[-1]
    for s_i in range(segs):
        sj = (s_i + 1) % segs
        bm.faces.new([top_row[s_i], top_row[sj], apex])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_strut(p0, p1, radius, sides=10):
    """Build a cylindrical/octagonal strut from site point p0 to p1."""
    a = Vector(p0)
    b = Vector(p1)
    d = b - a
    length = d.length
    if length < 1e-5:
        return bmesh.new()
    az = d / length
    ref = Vector((0, 1, 0)) if abs(az.y) < 0.9 else Vector((1, 0, 0))
    ax = ref.cross(az).normalized()
    ay = az.cross(ax).normalized()
    bm = bmesh.new()
    v0, v1 = [], []
    for i in range(sides):
        ang = 2.0 * math.pi * i / sides
        rad = ax * (math.cos(ang) * radius) + ay * (math.sin(ang) * radius)
        q0 = a + rad
        q1 = b + rad
        v0.append(bm.verts.new(S(q0.x, q0.y, q0.z)))
        v1.append(bm.verts.new(S(q1.x, q1.y, q1.z)))
    bm.faces.new(list(reversed(v0)))
    bm.faces.new(v1)
    for i in range(sides):
        j = (i + 1) % sides
        bm.faces.new([v0[i], v0[j], v1[j], v1[i]])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def build_arch_rib(span_half, y_base, y_peak, thickness, depth, axis="X", segs=18):
    """Sculpted parabolic/elliptical exterior structural arch rib."""
    bm = bmesh.new()
    rings = []
    for i in range(segs + 1):
        t = -1.0 + 2.0 * (i / segs)  # -1..1
        ang = t * (math.pi * 0.5)
        u = math.sin(ang) * span_half
        y = y_base + math.cos(ang) * (y_peak - y_base)
        # Tangent along arch
        du = math.cos(ang) * span_half
        dy = -math.sin(ang) * (y_peak - y_base)
        tlen = math.hypot(du, dy) + 1e-6
        nu, ny = -dy / tlen, du / tlen  # outward normal
        pts = []
        for su in (-0.5, 0.5):
            for sd in (-0.5, 0.5):
                pu = u + nu * (su * thickness)
                py = y + ny * (su * thickness)
                pd = sd * depth
                if axis == "X":
                    pts.append(bm.verts.new(S(pu, py, pd)))
                else:
                    pts.append(bm.verts.new(S(pd, py, pu)))
        # Order quad around cross-section: (0,1,3,2)
        rings.append([pts[0], pts[1], pts[3], pts[2]])
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    for i in range(segs):
        r0, r1 = rings[i], rings[i + 1]
        for k in range(4):
            kn = (k + 1) % 4
            bm.faces.new([r0[k], r0[kn], r1[kn], r1[k]])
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


def finalize_mesh_obj(name, bm, mat, tile_m=2.6, block_tone=0.5, base_ao=1.0,
                      contact_y=None, edge_wear_boost=1.0, smooth_angle_deg=36.0):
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
        angle_wear = max(0.0, min(1.0, (1.0 - min_dot) * 1.3)) if curv > 0.0004 else 0.0
        ridge_wear = max(0.0, min(1.0, curv * 18.0))
        vert_wear[v.index] = max(0.0, min(1.0, max(angle_wear * 0.85, ridge_wear * 0.60) * edge_wear_boost))
        vert_cav[v.index] = 1.0 - max(0.0, min(0.40, -curv * 16.0))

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
                if dy < 0.55:
                    ao *= 0.64 + 0.36 * max(0.0, min(1.0, dy / 0.55))
            if n.z < -0.5:
                ao *= 0.74
            loop[col_layer] = (wear, max(0.28, min(1.0, ao)), block_tone, 1.0)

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
    for key, (bms, tile_m, tone, ao, contact_y, wear, smooth_deg) in groups.items():
        if not bms:
            continue
        objs.append(finalize_mesh_obj(
            f"{prefix}_{key}", merge_bmeshes(bms), mats[key],
            tile_m=tile_m, block_tone=tone, base_ao=ao,
            contact_y=contact_y, edge_wear_boost=wear, smooth_angle_deg=smooth_deg,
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
    print(f"  exported {out_path} ({tris:,} tris, {sz_mb:.2f} MB)")


# =============================================================================
# 4. HERO MODEL 1: HABITAT POD (id 6, size 5 x 5 x 4.5 m)
# =============================================================================
def build_habitat_pod(mats):
    con, cer, ti, trm, gls, sol, cyn, amb = [], [], [], [], [], [], [], []

    # Heavy chamfered concrete foundation plinth (y = -1.0 .. 0.40) + titanium bumper skirt
    con.append(build_chamfer_rect_prism(0, -1.0, 0.36, 0, 5.15, 5.15, 5.05, 5.05, 0.95, 0.90, bevel=0.04))
    ti.append(build_chamfer_rect_prism(0, 0.30, 0.46, 0, 5.08, 5.08, 4.92, 4.92, 0.90, 0.85, bevel=0.02))
    # 4 corner hydraulic leveling pads
    for sx in (-1, 1):
        for sz in (-1, 1):
            ti.append(build_box(sx * 4.55, 0.10, sz * 4.55, 0.55, 0.45, 0.55, bevel=0.03))

    # Main sculpted ceramic hull core (chamfered octagon, y = 0.44 .. 3.65)
    cer.append(build_chamfer_rect_prism(0, 0.44, 3.65, 0, 4.62, 4.62, 4.55, 4.55, 0.82, 0.80, bevel=0.04))

    # Cladded exterior ceramic armor panels with recessed horizontal/vertical seam reveals
    for side in (-1, 1):
        # East / West walls: full panoramic window bays with lower ceramic wainscot & upper header
        cer.append(build_box(side * 4.66, 0.80, 0.0, 0.09, 0.34, 3.65, bevel=0.02))
        cer.append(build_box(side * 4.66, 3.32, 0.0, 0.09, 0.32, 3.65, bevel=0.02))
        # Recessed window frame & panoramic glass
        ti.append(build_box(side * 4.64, 2.05, 0.0, 0.11, 0.94, 3.55, bevel=0.02))
        gls.append(build_box(side * 4.68, 2.05, 0.0, 0.06, 0.84, 3.42, bevel=0.01))
        # Vertical titanium mullions + exterior sun visor
        for mz in (-2.25, -0.75, 0.75, 2.25):
            ti.append(build_box(side * 4.74, 2.05, mz, 0.06, 0.90, 0.07, bevel=0.01))
        trm.append(build_box(side * 4.80, 2.98, 0.0, 0.14, 0.06, 3.55, bevel=0.015))

        # North / South walls: central recessed dual-leaf airlock door + flanking panoramic windows
        # Lower wainscot & upper header panels
        cer.append(build_box(0.0, 3.34, side * 4.66, 3.65, 0.30, 0.09, bevel=0.02))
        for wx in (-2.55, 2.55):
            cer.append(build_box(wx, 0.80, side * 4.66, 1.08, 0.34, 0.09, bevel=0.02))
            ti.append(build_box(wx, 2.05, side * 4.64, 1.04, 0.92, 0.11, bevel=0.02))
            gls.append(build_box(wx, 2.05, side * 4.68, 0.94, 0.82, 0.06, bevel=0.01))
            ti.append(build_box(wx, 2.05, side * 4.74, 0.06, 0.88, 0.06, bevel=0.01))
            trm.append(build_box(wx, 2.98, side * 4.80, 1.04, 0.06, 0.14, bevel=0.015))

        # Recessed Airlock Bulkhead (x = -1.25 .. 1.25, y = 0.44 .. 3.02)
        ti.append(build_box(0.0, 1.74, side * 4.72, 1.32, 1.32, 0.22, bevel=0.04))
        # Dual chamfered blast-door leaves
        for dx in (-0.54, 0.54):
            trm.append(build_box(dx, 1.66, side * 4.82, 0.50, 1.14, 0.08, bevel=0.025))
            # Recessed door viewport slit
            gls.append(build_box(dx, 2.15, side * 4.88, 0.22, 0.24, 0.03, bevel=0.005))
        # Threshold step grate
        ti.append(build_box(0.0, 0.46, side * 5.02, 1.35, 0.08, 0.30, bevel=0.02))
        # Glowing cyan airlock header bar & amber status keypad
        cyn.append(build_box(0.0, 3.06, side * 4.92, 1.24, 0.07, 0.07, bevel=0.01))
        amb.append(build_box(1.14 * side, 1.65, side * 4.94, 0.08, 0.16, 0.04, bevel=0.008))

    # Corner angled ceramic buttress ribs
    for sx in (-1, 1):
        for sz in (-1, 1):
            ang = math.atan2(sz, sx)
            ax = (math.cos(ang), 0.0, math.sin(ang))
            az = (-math.sin(ang), 0.0, math.cos(ang))
            cer.append(build_chamfer_box((sx * 4.30, 2.05, sz * 4.30), ax, (0, 1, 0), az, (0.24, 1.62, 0.55), 0.04, 2))
            ti.append(build_chamfer_box((sx * 4.50, 2.05, sz * 4.50), ax, (0, 1, 0), az, (0.10, 1.45, 0.14), 0.02, 1))

    # Two grand crossing arched structural ribs spanning ±5.20m
    cer.append(build_arch_rib(5.18, 0.40, 4.62, 0.32, 0.56, axis="X", segs=20))
    cer.append(build_arch_rib(5.18, 0.40, 4.62, 0.32, 0.56, axis="Z", segs=20))
    ti.append(build_arch_rib(5.26, 0.40, 4.68, 0.10, 0.22, axis="X", segs=20))
    ti.append(build_arch_rib(5.26, 0.40, 4.68, 0.10, 0.22, axis="Z", segs=20))

    # Tapered chamfered roof cornice & deck collar (y = 3.65 .. 4.18)
    trm.append(build_chamfer_rect_prism(0, 3.65, 4.15, 0, 4.92, 4.92, 4.48, 4.48, 0.92, 0.85, bevel=0.04))
    ti.append(build_ring_tube(0, 4.20, 0, 3.15, 3.52, 0.12, sides=24, bevel=0.02))

    # Rooftop Panoramic Glass Skylight Bio-Dome (y = 4.18 .. 6.08, r = 3.32)
    gls.append(build_dome(0, 4.18, 0, 3.30, 1.88, rings=8, segs=24))
    # 8 curved meridian ribs + equatorial collar + apex crown hub
    for k in range(8):
        a = k * math.pi / 4.0
        ca, sa = math.cos(a), math.sin(a)
        for ri in range(6):
            p0 = (math.pi * 0.5) * (ri / 6.0)
            p1 = (math.pi * 0.5) * ((ri + 1) / 6.0)
            q0 = (ca * math.cos(p0) * 3.34, 4.18 + math.sin(p0) * 1.91, sa * math.cos(p0) * 3.34)
            q1 = (ca * math.cos(p1) * 3.34, 4.18 + math.sin(p1) * 1.91, sa * math.cos(p1) * 3.34)
            ti.append(build_strut(q0, q1, 0.065, sides=6))
    ti.append(build_frustum(0, 5.96, 6.18, 0, 0.56, 0.40, sides=16, bevel=0.02))
    cyn.append(build_ring_tube(0, 6.08, 0, 0.42, 0.50, 0.04, sides=16, bevel=0.005))

    # Rooftop corner solar array panels (2 corners) & HVAC louvered vent pods (2 corners)
    for sx, sz in ((-1, -1), (1, 1)):
        # Angled solar panel rack
        ti.append(build_box(sx * 3.45, 4.30, sz * 3.45, 0.72, 0.14, 0.72, bevel=0.02))
        sol.append(build_chamfer_box((sx * 3.45, 4.48, sz * 3.45), (1, 0, 0), (0, 0.94, 0.34), (0, -0.34, 0.94),
                                     (0.70, 0.04, 0.65), 0.015, 1))
    for sx, sz in ((-1, 1), (1, -1)):
        # Life-support HVAC louver pod
        trm.append(build_box(sx * 3.55, 4.42, sz * 3.55, 0.62, 0.28, 0.52, bevel=0.03))
        for ly in (4.30, 4.42, 4.54):
            ti.append(build_box(sx * 3.55, ly, sz * 3.55, 0.66, 0.03, 0.42, bevel=0.005))

    groups = {
        "concrete": (con, 2.8, 0.46, 0.90, -0.5, 0.85, 32.0),
        "ceramic": (cer, 2.6, 0.54, 0.96, 0.4, 0.85, 36.0),
        "titanium": (ti, 2.0, 0.42, 0.92, 0.4, 1.00, 32.0),
        "trim": (trm, 2.2, 0.50, 0.95, 0.4, 0.90, 32.0),
        "glass": (gls, 2.0, 0.50, 1.00, None, 0.20, 45.0),
        "solar": (sol, 1.2, 0.50, 0.96, None, 0.30, 20.0),
        "cyan": (cyn, 1.0, 0.50, 1.00, None, 0.10, 20.0),
        "amber": (amb, 1.0, 0.50, 1.00, None, 0.10, 20.0),
    }
    return emit_groups(groups, mats, "habitat")


# =============================================================================
# 5. HERO MODEL 2: WATCH TOWER (id 7, size 3 x 3 x 18 m, spire to 21.8 m)
# =============================================================================
def build_watchtower(mats):
    con, cer, ti, trm, gls, cyn, amb = [], [], [], [], [], [], []

    # Anchored octagonal-square base plinth (y = -1.5 .. 0.85) + 4 titanium anchor buttresses
    con.append(build_chamfer_rect_prism(0, -1.5, 0.82, 0, 3.30, 3.30, 3.18, 3.18, 0.72, 0.70, bevel=0.04))
    ti.append(build_chamfer_rect_prism(0, 0.78, 0.98, 0, 3.22, 3.22, 3.02, 3.02, 0.70, 0.65, bevel=0.02))
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        ti.append(build_strut((ca * 3.15, 0.50, sa * 3.15), (ca * 2.15, 4.80, sa * 2.15), 0.24, sides=8))
        con.append(build_frustum(ca * 3.15, -0.4, 0.85, sa * 3.15, 0.50, 0.42, sides=8, bevel=0.02))

    # Ground-level recessed access hatch on -Z face
    ti.append(build_box(0.0, 1.95, -2.72, 0.82, 1.05, 0.22, bevel=0.03))
    trm.append(build_box(0.0, 1.92, -2.84, 0.64, 0.92, 0.08, bevel=0.02))
    cyn.append(build_box(0.0, 2.96, -2.86, 0.68, 0.06, 0.06, bevel=0.01))

    # Sculpted tapered lower ceramic tower body (y = 0.95 .. 5.65)
    cer.append(build_frustum(0, 0.95, 5.65, 0, 2.95, 2.02, sides=12, phase=math.pi / 12.0, bevel=0.03))
    ti.append(build_ring_tube(0, 5.60, 0, 1.88, 2.18, 0.16, sides=16, bevel=0.02))

    # Main fluted tower shaft (y = 5.65 .. 14.0, r = 1.92) + horizontal titanium structural bands
    cer.append(build_frustum(0, 5.65, 14.0, 0, 1.92, 1.82, sides=16, bevel=0.02))
    for by in (8.2, 10.8, 13.4):
        ti.append(build_ring_tube(0, by, 0, 1.82, 2.02, 0.14, sides=16, bevel=0.015))
    # 4 vertical recessed dark titanium cable/spine channels
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        ti.append(build_box(ca * 1.90, 9.80, sa * 1.90, 0.16 if abs(ca) > 0.5 else 0.22,
                            4.10, 0.22 if abs(ca) > 0.5 else 0.16, bevel=0.02))

    # Left & Right aerodynamic titanium stabilizer fins + recessed maintenance ladder rungs (x = ±2.05)
    for sx in (-1, 1):
        trm.append(build_box(sx * 2.12, 9.70, 0.0, 0.24, 4.15, 0.44, bevel=0.03))
        ti.append(build_box(sx * 2.34, 9.70, 0.0, 0.08, 4.05, 0.18, bevel=0.015))
        cyn.append(build_box(sx * 2.38, 12.40, 0.0, 0.05, 0.90, 0.06, bevel=0.008))
        # Ladder rungs on +X side
        if sx > 0:
            for ry in range(14):
                yy = 6.0 + ry * 0.56
                ti.append(build_box(2.26, yy, 0.48, 0.20, 0.03, 0.03, bevel=0.005))
            ti.append(build_box(2.38, 9.7, 0.52, 0.03, 4.0, 0.03, bevel=0.005))

    # Cantilevered Observation Deck Support Struts (8 radial diagonal struts, y = 12.2 .. 14.15)
    for k in range(8):
        a = k * math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        ti.append(build_strut((ca * 1.85, 12.25, sa * 1.85), (ca * 2.95, 14.18, sa * 2.95), 0.12, sides=6))

    # Flared cantilever deck floor & exterior catwalk ring (y = 14.0 .. 14.65)
    trm.append(build_frustum(0, 14.0, 14.62, 0, 2.20, 3.18, sides=24, bevel=0.03))
    ti.append(build_ring_tube(0, 14.66, 0, 2.98, 3.22, 0.08, sides=24, bevel=0.015))
    # Exterior safety handrail ring
    ti.append(build_ring_tube(0, 15.32, 0, 3.12, 3.18, 0.04, sides=24, bevel=0.005))
    for k in range(12):
        a = k * math.pi / 6.0
        ti.append(build_strut((math.cos(a) * 3.15, 14.65, math.sin(a) * 3.15),
                              (math.cos(a) * 3.15, 15.32, math.sin(a) * 3.15), 0.035, sides=6))

    # 360-deg Outward-Canted Panoramic Glass Observation Deck (y = 14.65 .. 17.25)
    # Interior central elevator core & control console ring visible behind glass
    ti.append(build_frustum(0, 14.65, 17.25, 0, 1.15, 1.15, sides=16, bevel=0.02))
    ti.append(build_ring_tube(0, 15.25, 0, 1.55, 2.05, 0.35, sides=16, bevel=0.02))
    # Outward-canted panoramic glass drum (ATC style: r = 2.65 -> 2.92)
    gls.append(build_frustum(0, 14.68, 17.22, 0, 2.65, 2.92, sides=24, bevel=0.01))
    # 12 sloped exterior/interior mullions
    for k in range(12):
        a = k * math.pi / 6.0
        ca, sa = math.cos(a), math.sin(a)
        ti.append(build_strut((ca * 2.68, 14.65, sa * 2.68), (ca * 2.96, 17.25, sa * 2.96), 0.075, sides=6))

    # Sculpted overhanging ceramic dome roof & cyan status collar (y = 17.22 .. 18.55)
    ti.append(build_ring_tube(0, 17.30, 0, 2.86, 3.16, 0.14, sides=24, bevel=0.02))
    cyn.append(build_ring_tube(0, 17.30, 0, 3.14, 3.19, 0.045, sides=24, bevel=0.005))
    cer.append(build_dome(0, 17.38, 0, 3.04, 1.22, rings=7, segs=24))

    # Rooftop Radar Dish Assembly (offset on roof at x = -1.15, z = 0.75)
    ti.append(build_frustum(-1.15, 18.25, 19.25, 0.75, 0.24, 0.18, sides=10, bevel=0.01))
    # Tilted parabolic radar dish (facing -Z / +X)
    dish_c = (-1.15, 19.55, 0.75)
    dish_dir = Vector((0.35, 0.32, -0.88)).normalized()
    dish_x = Vector((0, 1, 0)).cross(dish_dir).normalized()
    dish_y = dish_dir.cross(dish_x).normalized()
    # Dish bowl built from 2 concentric chamfered rings + back hub
    trm.append(build_chamfer_box(dish_c, dish_x, dish_y, dish_dir, (0.92, 0.92, 0.08), 0.03, 1))
    ti.append(build_chamfer_box(tuple(Vector(dish_c) - dish_dir * 0.10), dish_x, dish_y, dish_dir, (0.42, 0.42, 0.12), 0.02, 1))
    # Feed horn tripod
    horn_tip = tuple(Vector(dish_c) + dish_dir * 0.78)
    for k in range(3):
        a = k * 2.0 * math.pi / 3.0
        base_pt = Vector(dish_c) + dish_x * (math.cos(a) * 0.72) + dish_y * (math.sin(a) * 0.72)
        ti.append(build_strut(tuple(base_pt), horn_tip, 0.028, sides=6))
    amb.append(build_frustum(horn_tip[0], horn_tip[1] - 0.08, horn_tip[1] + 0.08, horn_tip[2], 0.08, 0.08, sides=8, bevel=0.01))

    # Central Spire Mast & Glowing Cyan Beacon Crown (y = 18.50 .. 21.80)
    ti.append(build_frustum(0, 18.45, 20.65, 0, 0.34, 0.20, sides=12, bevel=0.015))
    for ry in (19.2, 20.0, 20.6):
        trm.append(build_ring_tube(0, ry, 0, 0.22, 0.42, 0.06, sides=16, bevel=0.01))
    # Glowing cyan beacon spire tip
    cyn.append(build_frustum(0, 20.62, 21.82, 0, 0.34, 0.05, sides=12, bevel=0.01))
    ti.append(build_ring_tube(0, 20.95, 0, 0.30, 0.38, 0.04, sides=12, bevel=0.005))

    groups = {
        "concrete": (con, 2.8, 0.46, 0.90, -0.5, 0.85, 32.0),
        "ceramic": (cer, 2.8, 0.54, 0.96, 0.8, 0.85, 38.0),
        "titanium": (ti, 2.0, 0.42, 0.92, 0.8, 1.00, 32.0),
        "trim": (trm, 2.2, 0.50, 0.95, 0.8, 0.90, 32.0),
        "glass": (gls, 2.0, 0.50, 1.00, None, 0.15, 45.0),
        "cyan": (cyn, 1.0, 0.50, 1.00, None, 0.10, 20.0),
        "amber": (amb, 1.0, 0.50, 1.00, None, 0.10, 20.0),
    }
    return emit_groups(groups, mats, "watchtower")


# =============================================================================
# 6. HERO MODEL 3: LANDING PAD (id 8, size 16 x 16 x 1 m, top flush at y=1.0)
# =============================================================================
def build_landingpad(mats):
    con, asp, ti, trm, pw, pa, cyn, amb = [], [], [], [], [], [], [], []

    # Heavy chamfered octagonal concrete foundation skirt (y = -2.0 .. 0.72, half = 16.0)
    con.append(build_chamfer_rect_prism(0, -2.0, 0.72, 0, 16.0, 16.0, 15.85, 15.85, 3.8, 3.7, bevel=0.08))
    # Exterior vertical structural foundation buttresses along all 4 main sides
    for side in (-1, 1):
        for offset in (-8.5, -4.25, 0.0, 4.25, 8.5):
            ti.append(build_box(offset, -0.45, side * 15.95, 0.42, 1.15, 0.28, bevel=0.03))
            ti.append(build_box(side * 15.95, -0.45, offset, 0.28, 1.15, 0.42, bevel=0.03))

    # Main dark composite/asphalt octagonal landing deck (y = 0.72 .. 1.00, flush at y = 1.00!)
    asp.append(build_chamfer_rect_prism(0, 0.70, 1.00, 0, 15.45, 15.45, 15.30, 15.30, 3.5, 3.45, bevel=0.04))

    # Perimeter chamfered titanium curb plates & recessed lighting strips
    for side in (-1, 1):
        # Flush curb & recessed cyan guide light channels along N/S and E/W edges
        ti.append(build_box(0.0, 0.99, side * 15.08, 11.4, 0.06, 0.34, bevel=0.02))
        ti.append(build_box(side * 15.08, 0.99, 0.0, 0.34, 0.06, 11.4, bevel=0.02))
        for seg in (-7.5, -2.5, 2.5, 7.5):
            cyn.append(build_box(seg, 1.03, side * 15.05, 1.85, 0.035, 0.11, bevel=0.008))
            cyn.append(build_box(side * 15.05, 1.03, seg, 0.11, 0.035, 1.85, bevel=0.008))
        # Approach amber threshold lights at mid-edges
        for ox in (-1.2, 0.0, 1.2):
            amb.append(build_box(ox, 1.035, side * 14.35, 0.28, 0.03, 0.12, bevel=0.006))

    # Louvered angled blast deflectors along North (+Z) and East (+X) perimeter edges
    for bx in (-6.0, 0.0, 6.0):
        # Sloped blast shield panels
        trm.append(build_chamfer_box((bx, 1.48, 15.32), (1, 0, 0), (0, 0.78, -0.62), (0, 0.62, 0.78),
                                     (2.15, 0.72, 0.10), 0.02, 1))
        for strut_x in (bx - 1.5, bx + 1.5):
            ti.append(build_strut((strut_x, 1.00, 15.72), (strut_x, 1.80, 15.05), 0.09, sides=6))

    # Crisp Painted Markings (slightly raised y = 1.008 so zero Z-fighting and razor-sharp from afar!)
    # Outer white landing circle (r = 11.45 .. 11.95)
    pw.append(build_ring_tube(0, 1.008, 0, 11.45, 11.95, 0.008, sides=48, bevel=0.0))
    # Inner amber safety circle (r = 8.40 .. 8.95)
    pa.append(build_ring_tube(0, 1.008, 0, 8.40, 8.95, 0.008, sides=48, bevel=0.0))
    # 4 cardinal white alignment tick marks
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        pw.append(build_box(ca * 10.2, 1.008, sa * 10.2, 1.05 if abs(ca) > 0.5 else 0.34,
                            0.008, 0.34 if abs(ca) > 0.5 else 1.05, bevel=0.0))
    # Bold central 'H' helipad/starport marking
    pw.append(build_box(-2.65, 1.008, 0.0, 0.58, 0.008, 4.45, bevel=0.0))
    pw.append(build_box(2.65, 1.008, 0.0, 0.58, 0.008, 4.45, bevel=0.0))
    pw.append(build_box(0.0, 1.008, 0.0, 2.65, 0.008, 0.58, bevel=0.0))

    # 4 Detailed Corner Guide Stanchions at (±14.8, ±14.8) matching build.wxprefab!
    for sx in (-1, 1):
        for sz in (-1, 1):
            cx, cz = sx * 14.8, sz * 14.8
            # Heavy bolted pedestal base
            ti.append(build_frustum(cx, 0.72, 1.18, cz, 0.82, 0.68, sides=8, bevel=0.02))
            trm.append(build_frustum(cx, 1.18, 1.54, cz, 0.58, 0.46, sides=12, bevel=0.02))
            # Amber hazard collar ring
            pa.append(build_ring_tube(cx, 1.38, cz, 0.48, 0.56, 0.07, sides=12, bevel=0.008))
            # Protective cage struts around beacon dome
            for k in range(4):
                a = k * math.pi * 0.5 + math.pi * 0.25
                ti.append(build_strut((cx + math.cos(a) * 0.46, 1.48, cz + math.sin(a) * 0.46),
                                      (cx + math.cos(a) * 0.34, 1.94, cz + math.sin(a) * 0.34), 0.035, sides=6))
            ti.append(build_ring_tube(cx, 1.92, cz, 0.28, 0.38, 0.035, sides=12, bevel=0.005))
            # Glowing cyan beacon dome (y = 1.52 .. 1.90)
            cyn.append(build_dome(cx, 1.52, cz, 0.36, 0.38, rings=5, segs=16))

    groups = {
        "concrete": (con, 3.6, 0.46, 0.90, -0.5, 0.80, 28.0),
        "asphalt": (asp, 4.2, 0.50, 0.96, None, 0.60, 24.0),
        "titanium": (ti, 2.2, 0.42, 0.92, 0.8, 1.00, 32.0),
        "trim": (trm, 2.4, 0.50, 0.95, 0.8, 0.90, 32.0),
        "paint_white": (pw, 2.0, 0.52, 1.00, None, 0.05, 10.0),
        "paint_amber": (pa, 2.0, 0.52, 1.00, None, 0.05, 10.0),
        "cyan": (cyn, 1.0, 0.50, 1.00, None, 0.10, 24.0),
        "amber": (amb, 1.0, 0.50, 1.00, None, 0.10, 20.0),
    }
    return emit_groups(groups, mats, "landingpad")


# =============================================================================
# 7. HERO MODEL 4: BEACON PYLON (id 9, size 1 x 1 x 12 m)
# =============================================================================
def build_beacon_pylon(mats):
    con, cer, ti, trm, cyn, amb = [], [], [], [], [], []

    # Anchored octagonal base plinth (y = -1.0 .. 0.82)
    con.append(build_chamfer_rect_prism(0, -1.0, 0.78, 0, 1.32, 1.32, 1.22, 1.22, 0.36, 0.34, bevel=0.03))
    ti.append(build_chamfer_rect_prism(0, 0.74, 0.96, 0, 1.24, 1.24, 1.06, 1.06, 0.34, 0.30, bevel=0.02))

    # 4 sculpted dark titanium anchor struts clamping obelisk shaft to base
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        ca, sa = math.cos(a), math.sin(a)
        ti.append(build_strut((ca * 1.18, 0.65, sa * 1.18), (ca * 0.68, 2.85, sa * 0.68), 0.13, sides=6))
        ti.append(build_frustum(ca * 1.18, 0.42, 0.88, sa * 1.18, 0.26, 0.20, sides=8, bevel=0.015))

    # Tapered pearl-ceramic obelisk shaft (y = 0.90 .. 9.15)
    cer.append(build_chamfer_rect_prism(0, 0.90, 9.15, 0, 0.86, 0.86, 0.56, 0.56, 0.24, 0.18, bevel=0.03))

    # Recessed vertical titanium spine channels + glowing cyan energy slits on all 4 sides
    for k in range(4):
        a = k * math.pi * 0.5
        ca, sa = math.cos(a), math.sin(a)
        for seg_y, r_off in ((3.2, 0.78), (6.0, 0.68), (8.2, 0.60)):
            ti.append(build_box(ca * r_off, seg_y, sa * r_off,
                                0.08 if abs(ca) > 0.5 else 0.14, 1.15,
                                0.14 if abs(ca) > 0.5 else 0.08, bevel=0.015))
            cyn.append(build_box(ca * (r_off + 0.06), seg_y, sa * (r_off + 0.06),
                                 0.03 if abs(ca) > 0.5 else 0.045, 0.95,
                                 0.045 if abs(ca) > 0.5 else 0.03, bevel=0.005))

    # 3 machined titanium & brushed-aluminum cooling collars along shaft
    for cy_pos, r_col in ((3.0, 0.92), (5.8, 0.82), (8.6, 0.74)):
        trm.append(build_frustum(0, cy_pos - 0.14, cy_pos + 0.14, 0, r_col, r_col * 0.94, sides=8, phase=math.pi / 8.0, bevel=0.02))
        ti.append(build_ring_tube(0, cy_pos, 0, r_col * 0.78, r_col * 1.04, 0.05, sides=8, phase=math.pi / 8.0, bevel=0.01))

    # Upper emitter pedestal collar (y = 8.95 .. 9.35)
    ti.append(build_frustum(0, 8.95, 9.35, 0, 0.68, 0.86, sides=8, phase=math.pi / 8.0, bevel=0.02))

    # Split Upper Emitter Fork (2 sweeping ceramic + titanium prongs on ±X, y = 9.20 .. 12.28)
    for sx in (-1, 1):
        pts = [
            (sx * 0.52, 9.20, 0.0),
            (sx * 1.08, 9.85, 0.0),
            (sx * 1.16, 11.10, 0.0),
            (sx * 0.82, 12.15, 0.0),
        ]
        for i in range(len(pts) - 1):
            p0, p1 = pts[i], pts[i + 1]
            d = Vector(p1) - Vector(p0)
            mid = (Vector(p0) + Vector(p1)) * 0.5
            ay = d.normalized()
            ax = ay.cross(Vector((0, 0, 1))).normalized()
            cer.append(build_chamfer_box(tuple(mid), ax, ay, (0, 0, 1),
                                         (0.18, d.length * 0.54, 0.28), 0.025, 1))
            ti.append(build_chamfer_box(tuple(mid + ax * (-sx * 0.14)), ax, ay, (0, 0, 1),
                                        (0.07, d.length * 0.48, 0.18), 0.015, 1))
        # Inner induction emitter node pointing at the core
        trm.append(build_box(sx * 0.84, 10.55, 0.0, 0.16, 0.34, 0.16, bevel=0.02))
        amb.append(build_box(sx * 0.82, 12.22, 0.0, 0.08, 0.08, 0.08, bevel=0.01))

    # Suspended Glowing Cyan Energy Core (y = 9.45 .. 11.75, r = 0.30) + floating containment rings
    cyn.append(build_frustum(0, 9.50, 11.70, 0, 0.26, 0.26, sides=12, bevel=0.02))
    cyn.append(build_dome(0, 11.70, 0, 0.26, 0.24, rings=4, segs=12))
    cyn.append(build_frustum(0, 9.30, 9.52, 0, 0.14, 0.26, sides=12, bevel=0.01))
    # Floating dark-titanium containment rings around the core
    for ry in (9.95, 10.60, 11.25):
        ti.append(build_ring_tube(0, ry, 0, 0.36, 0.46, 0.055, sides=16, bevel=0.01))

    groups = {
        "concrete": (con, 2.2, 0.46, 0.90, -0.5, 0.85, 32.0),
        "ceramic": (cer, 2.2, 0.54, 0.96, 0.8, 0.85, 36.0),
        "titanium": (ti, 1.8, 0.42, 0.92, 0.8, 1.00, 32.0),
        "trim": (trm, 2.0, 0.50, 0.95, 0.8, 0.90, 32.0),
        "cyan": (cyn, 1.0, 0.50, 1.00, None, 0.10, 24.0),
        "amber": (amb, 1.0, 0.50, 1.00, None, 0.10, 20.0),
    }
    return emit_groups(groups, mats, "beacon")


# =============================================================================
# 8. MAIN ENTRYPOINT
# =============================================================================
def main():
    argv = sys.argv
    out_dir = "assets/models"
    if "--" in argv:
        extra = argv[argv.index("--") + 1:]
        if extra:
            out_dir = extra[0]

    print(f"Building Ultra-HD Outpost Prefab GLBs -> {out_dir}")
    with tempfile.TemporaryDirectory(prefix="outpost_tex_") as tex_dir:
        generate_outpost_textures(tex_dir)

        targets = [
            ("outpost_habitat.glb", build_habitat_pod),
            ("outpost_watchtower.glb", build_watchtower),
            ("outpost_landingpad.glb", build_landingpad),
            ("outpost_beacon.glb", build_beacon_pylon),
        ]
        for filename, builder in targets:
            reset_scene()
            mats = create_materials(tex_dir)
            builder(mats)
            export_glb(os.path.join(out_dir, filename))


if __name__ == "__main__":
    main()
