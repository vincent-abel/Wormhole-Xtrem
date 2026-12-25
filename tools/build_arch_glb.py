"""Build the HD Prismatic Arch (.glb) in Blender with 2K procedural PBR basalt textures.

Generates a monumental, asymmetric interlocking hexagonal basalt monolith with:
  - Wide multi-segment beveled monolith slabs (~2.8 m deep) & stepped overlapping crown seam
  - Recessed outer flank buttress plates and sculpted inner beveled jambs
  - Crisp thin recessed golden-amber emissive grooves & flush harmonic lock bars
  - 6-step chamfered dark basalt hexagonal platform with subtle riser lamps
  - Slender dark veined-stone console pedestal with brushed titanium frame
  - Embedded 2K PBR textures (albedo, roughness/metallic, tangent-space normal)
  - Vertex color COLOR_0 carrying bevel edge-wear (R), crevice AO (G), and per-slab tone (B)

Usage:
  /usr/bin/blender --background --python tools/build_arch_glb.py -- [out_glb_path]
Default output:
  assets/models/prismatic_arch.glb (relative to repo root or -- argument)
"""
import math
import os
import sys
import tempfile

import numpy as np
from PIL import Image, ImageFilter

import bmesh
import bpy
from mathutils import Matrix, Vector


# =============================================================================
# 1. PROCEDURAL 2K PBR TEXTURES (volcanic basalt, dark steps, veined console)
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


def height_to_normal(h, strength):
    """Tangent-space normal map (OpenGL +Y up) from a tileable height field."""
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz)
    rgb = np.stack([nx / norm, ny / norm, nz / norm], axis=-1) * 0.5 + 0.5
    return to8(rgb)


def save_rgb(arr_u8, path):
    Image.fromarray(arr_u8, mode="RGB").save(path, optimize=True)


def save_gray(arr_f32, path):
    g = to8(np.clip(arr_f32, 0.0, 1.0))
    Image.fromarray(g, mode="L").save(path, optimize=True)


def generate_basalt_textures(tex_dir, n=2048):
    """Weathered charcoal-to-mid-grey volcanic basalt with mineral mottling, micro-cracks & pores."""
    macro = fnoise(n, 1.65, 101)
    strata = fnoise(n, 1.25, 102, ax=0.65, ay=2.4)
    mid = fnoise(n, 0.95, 103)
    grain = fnoise(n, 0.35, 104, kmax=n * 0.38)
    pores = fnoise(n, 0.10, 105, kmax=n * 0.44)

    # Multi-scale fracture micro-cracks via ridged noise
    c1 = fnoise(n, 1.35, 106)
    c2 = fnoise(n, 1.15, 107, ax=1.3, ay=0.8)
    c3 = fnoise(n, 0.90, 108, ax=0.8, ay=1.5)
    crack1 = sstep(-np.abs(c1 + 0.22 * mid), -0.055, -0.010)
    crack2 = sstep(-np.abs(c2 + 0.18 * grain), -0.038, -0.008) * 0.72
    crack3 = sstep(-np.abs(c3), -0.025, -0.005) * 0.45
    cracks = np.clip(np.maximum(np.maximum(crack1, crack2), crack3), 0.0, 1.0)
    cracks *= sstep(fnoise(n, 1.5, 109), -0.45, 0.55)

    # Volcanic micro-pits
    pits = sstep(-pores - 0.35 * mid, 1.45, 2.35)

    # Mineral flecks & pale weathered patches
    weathered = sstep(macro + 0.45 * strata, -0.15, 1.35)
    warm_mineral = sstep(fnoise(n, 1.1, 110) + 0.3 * mid, 0.35, 1.65)
    quartz = sstep(grain + 0.5 * fnoise(n, 0.25, 111), 1.85, 2.65)

    # Base volcanic charcoal-grey palette (sRGB values calibrated to read as sculpted weathered basalt,
    # NOT flat black plastic)
    dark_basalt = np.array([0.21, 0.215, 0.225], dtype=np.float32)
    mid_basalt = np.array([0.33, 0.335, 0.345], dtype=np.float32)
    warm_grey = np.array([0.43, 0.415, 0.395], dtype=np.float32)
    pale_fleck = np.array([0.56, 0.55, 0.53], dtype=np.float32)

    col = mix(dark_basalt, mid_basalt, sstep(macro * 0.65 + strata * 0.35, -1.2, 1.1))
    col = mix(col, warm_grey, weathered * 0.55 + warm_mineral * 0.28)
    col = col * (0.88 + 0.12 * np.tanh(mid * 0.8 + grain * 0.5))[..., None]
    col = mix(col, pale_fleck, quartz * 0.35)
    # Darken cracks and volcanic pits
    col = mix(col, np.array([0.08, 0.08, 0.085], dtype=np.float32), cracks * 0.78)
    col = mix(col, np.array([0.11, 0.11, 0.12], dtype=np.float32), pits * 0.55)

    # Roughness: realistic matte-to-satin stone variation (0.50 worn facets -> 0.88 crevices/pores)
    rough = 0.66 + 0.10 * np.tanh(-macro) - 0.08 * weathered + 0.06 * np.tanh(grain)
    rough = rough + 0.20 * cracks + 0.16 * pits
    rough = np.clip(rough, 0.46, 0.92)

    # Height field for crisp strong normal map
    h = (0.45 * macro + 0.32 * strata + 0.24 * mid + 0.14 * grain
         - 1.35 * cracks - 0.75 * pits)
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    slope = float(np.mean(np.sqrt(gx * gx + gy * gy))) + 1e-9
    nrm = height_to_normal(h, 0.42 / slope)

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "basalt_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "basalt_rough.png"))
    save_rgb(nrm, os.path.join(tex_dir, "basalt_normal.png"))
    print("  generated 2K basalt PBR textures")


def generate_steps_textures(tex_dir, n=1024):
    """Sleek dark carved basalt slabs for the hexagonal stepped platform."""
    macro = fnoise(n, 1.5, 201)
    mid = fnoise(n, 0.9, 202)
    grain = fnoise(n, 0.3, 203, kmax=n * 0.4)
    c1 = fnoise(n, 1.2, 204)
    crack = sstep(-np.abs(c1), -0.025, -0.005) * sstep(macro, -0.2, 0.8) * 0.5

    # Subtle architectural paver joints
    u = np.linspace(0.0, 1.0, n, endpoint=False)
    gx = np.abs(((u * 4.0) % 1.0) - 0.5)
    gy = np.abs(((u * 4.0) % 1.0) - 0.5)
    joint_x = 1.0 - sstep(gx[None, :], 0.006, 0.014)
    joint_y = 1.0 - sstep(gy[:, None], 0.006, 0.014)
    joint = np.maximum(joint_x, joint_y) * 0.65

    col = mix((0.18, 0.185, 0.195), (0.28, 0.285, 0.295), sstep(macro + 0.35 * mid, -1.0, 1.2))
    col = col * (0.90 + 0.10 * np.tanh(grain))[..., None]
    col = mix(col, (0.09, 0.09, 0.10), np.clip(crack + joint * 0.75, 0.0, 1.0))

    rough = np.clip(0.62 + 0.12 * np.tanh(-macro) + 0.05 * np.tanh(grain) + 0.22 * joint, 0.48, 0.90)
    h = 0.35 * macro + 0.22 * mid + 0.12 * grain - 0.8 * crack - 1.1 * joint
    gx_h = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy_h = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    slope = float(np.mean(np.sqrt(gx_h * gx_h + gy_h * gy_h))) + 1e-9
    nrm = height_to_normal(h, 0.28 / slope)

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "steps_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "steps_rough.png"))
    save_rgb(nrm, os.path.join(tex_dir, "steps_normal.png"))
    print("  generated 1K steps PBR textures")


def generate_console_stone_textures(tex_dir, n=1024):
    """Dark honed basalt/marble with delicate pale-grey mineral veins for the console pedestal."""
    macro = fnoise(n, 1.6, 301)
    mid = fnoise(n, 0.9, 302)
    # Diagonal mineral veins
    yy, xx = np.mgrid[0:n, 0:n].astype(np.float32) / n
    warp = fnoise(n, 1.4, 303) * 0.14 + fnoise(n, 0.8, 304) * 0.04
    v1 = np.sin((xx * 2.5 + yy * 1.8 + warp) * math.pi * 2.0)
    v2 = np.sin((xx * 4.0 - yy * 2.2 + warp * 1.3) * math.pi * 2.0)
    vein1 = sstep(-np.abs(v1), -0.08, -0.015)
    vein2 = sstep(-np.abs(v2), -0.05, -0.010) * 0.55
    veins = np.clip(np.maximum(vein1, vein2), 0.0, 1.0)

    col = mix((0.14, 0.15, 0.165), (0.23, 0.24, 0.26), sstep(macro, -1.0, 1.0))
    col = mix(col, (0.58, 0.58, 0.56), veins * 0.52)
    rough = np.clip(0.38 + 0.10 * np.tanh(mid) - 0.06 * veins, 0.25, 0.58)
    h = 0.25 * macro + 0.12 * mid - 0.18 * veins
    gx_h = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy_h = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    slope = float(np.mean(np.sqrt(gx_h * gx_h + gy_h * gy_h))) + 1e-9
    nrm = height_to_normal(h, 0.16 / slope)

    save_rgb(to8(np.clip(col, 0.0, 1.0)), os.path.join(tex_dir, "console_albedo.png"))
    save_gray(rough, os.path.join(tex_dir, "console_rough.png"))
    save_rgb(nrm, os.path.join(tex_dir, "console_normal.png"))
    print("  generated 1K console veined-stone PBR textures")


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
        "basalt": make_pbr_mat("arch_basalt", tex_dir, "basalt", metallic=0.04, normal_strength=1.25),
        "steps": make_pbr_mat("arch_steps", tex_dir, "steps", metallic=0.03, normal_strength=0.95),
        "console_stone": make_pbr_mat("arch_console_stone", tex_dir, "console", metallic=0.05, normal_strength=0.65),
        "titanium": make_simple_mat("arch_titanium", (0.20, 0.21, 0.23), metallic=0.84, roughness=0.32),
        "gold_vein": make_simple_mat("arch_gold_vein", (0.85, 0.65, 0.24), metallic=0.90, roughness=0.20,
                                     emission=(1.0, 0.72, 0.24), emission_strength=2.4),
        "gold_node": make_simple_mat("arch_gold_node", (0.72, 0.54, 0.20), metallic=0.88, roughness=0.22,
                                     emission=(1.0, 0.75, 0.26), emission_strength=2.0),
        "lamp": make_simple_mat("arch_lamp", (0.25, 0.20, 0.14), metallic=0.10, roughness=0.25,
                                emission=(1.0, 0.80, 0.48), emission_strength=1.5),
    }


# =============================================================================
# 3. COORDINATE CONVERSION & GEOMETRY HELPERS
# =============================================================================
# Site coordinates: +X east (right), +Y up, +Z north (away from console).
# Blender is Z-up and glTF exporter (export_yup=True) maps Blender (bx, by, bz) -> glTF (bx, bz, -by).
# Therefore: site (x, y, z) -> Blender (x, -z, y).
def S(x, y, z):
    return Vector((x, -z, y))


def finalize_mesh_obj(name, bm, mat, tile_m=2.6, block_tone=0.5, base_ao=1.0,
                      contact_y=None, edge_wear_boost=1.0):
    """Assign cubic world-space UVs, compute bevel edge-wear + crevice AO in COLOR_0, and create object."""
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.normal_update()

    uv_layer = bm.loops.layers.uv.verify()
    col_layer = bm.loops.layers.color.verify()

    # Precompute per-vertex convexity / edge-wear from incident face normals
    vert_wear = {}
    for v in bm.verts:
        faces = v.link_faces
        if len(faces) < 2:
            vert_wear[v.index] = 0.0
            continue
        min_dot = 1.0
        convex = False
        avg_n = Vector((0.0, 0.0, 0.0))
        for f in faces:
            avg_n += f.normal
        if avg_n.length > 1e-6:
            avg_n.normalize()
        for e in v.link_edges:
            if len(e.link_faces) == 2:
                f0, f1 = e.link_faces[0], e.link_faces[1]
                d = max(-1.0, min(1.0, f0.normal.dot(f1.normal)))
                if d < min_dot:
                    min_dot = d
                # Convex if edge midpoint is farther out along avg_n than face centers
                mid_f = (f0.calc_center_median() + f1.calc_center_median()) * 0.5
                if (v.co - mid_f).dot(avg_n) > 0.002:
                    convex = True
        angle_factor = max(0.0, min(1.0, (1.0 - min_dot) * 1.45))
        wear = (angle_factor * 0.92 if convex else 0.0) * edge_wear_boost
        vert_wear[v.index] = max(0.0, min(1.0, wear))

    # Assign box-projected UVs and vertex colors (R=edge_wear, G=ao, B=block_tone, A=1)
    for f in bm.faces:
        n = f.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for loop in f.loops:
            p = loop.vert.co
            # p is in Blender space: p.x = site_x, p.y = -site_z, p.z = site_y
            if ax >= ay and ax >= az:
                u, v_coord = p.y / tile_m, p.z / tile_m
            elif ay >= ax and ay >= az:
                u, v_coord = p.x / tile_m, p.z / tile_m
            else:
                u, v_coord = p.x / tile_m, p.y / tile_m
            loop[uv_layer].uv = (u, v_coord)

            wear = vert_wear.get(loop.vert.index, 0.0)
            ao = base_ao
            if contact_y is not None:
                dy = p.z - contact_y
                if dy < 0.65:
                    ao *= 0.62 + 0.38 * max(0.0, min(1.0, dy / 0.65))
            # Subtle upward skylight boost on top-facing surfaces
            if n.z < -0.5:
                ao *= 0.72
            loop[col_layer] = (wear, max(0.25, min(1.0, ao)), block_tone, 1.0)

    bmesh.ops.triangulate(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(mat)
    # Smooth shading only across small bevel angles; keep crisp architectural facets
    for poly in mesh.polygons:
        poly.use_smooth = False

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def build_extruded_poly_xy(poly_xy, z_center, half_z, bevel_offset=0.18, bevel_segments=3,
                           bevel_profile=0.55):
    """Build a beveled 3D prism in site coordinates from a 2D XY polygon extruded along Z."""
    # Ensure CCW in site XY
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

    # 6 faces of the cube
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


def add_segment_xy(bm_list, a, b, z_center, half_w, half_z):
    """Create a crisp thin bar along segment a -> b in the site XY plane."""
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
        (length * 0.5 + half_w * 0.85, half_w, half_z),
        bevel_offset=min(half_w, half_z) * 0.25,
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
# 4. PRISMATIC ARCH MONOLITH, HEX PLATFORM, AND CONSOLE PEDESTAL
# =============================================================================
def build_arch_scene(mats):
    objs = []

    # -------------------------------------------------------------------------
    # A. 6-Step Dark Hexagonal Stepped Platform (flat front/back edges)
    # -------------------------------------------------------------------------
    radii = [9.6, 8.9, 8.2, 7.5, 6.8, 6.1]
    step_h = 0.20
    for s, r in enumerate(radii):
        bottom = -0.80 if s == 0 else s * step_h
        top = (s + 1) * step_h
        bm = bmesh.new()
        bot_v = []
        top_v = []
        for k in range(6):
            ang = math.pi * k / 3.0  # flat south/north edges
            x = math.cos(ang) * r
            z = math.sin(ang) * r
            bot_v.append(bm.verts.new(S(x, bottom, z)))
            top_v.append(bm.verts.new(S(x, top, z)))
        bm.faces.new(list(reversed(bot_v)))
        bm.faces.new(top_v)
        for k in range(6):
            j = (k + 1) % 6
            bm.faces.new([bot_v[k], bot_v[j], top_v[j], top_v[k]])
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        # Bevel top rim and vertical corners cleanly
        bmesh.ops.bevel(
            bm,
            geom=list(bm.edges),
            offset=0.026,
            offset_type="OFFSET",
            segments=2,
            profile=0.55,
            affect="EDGES",
            clamp_overlap=True,
        )
        tone = 0.44 + 0.03 * (s % 2)
        objs.append(finalize_mesh_obj(f"platform_step_{s}", bm, mats["steps"],
                                      tile_m=2.6, block_tone=tone, base_ao=0.94,
                                      edge_wear_boost=0.85))

    # Subtle recessed warm amber step riser lamps on top hexagonal riser
    lamp_bms = []
    for k in range(6):
        a0 = math.pi * k / 3.0
        a1 = math.pi * ((k + 1) % 6) / 3.0
        p0 = Vector((math.cos(a0) * 6.12, 0.0, math.sin(a0) * 6.12))
        p1 = Vector((math.cos(a1) * 6.12, 0.0, math.sin(a1) * 6.12))
        edge = (p1 - p0).normalized()
        out = Vector((0.0, 1.0, 0.0)).cross(edge).normalized()
        for t in (0.28, 0.50, 0.72):
            p = p0.lerp(p1, t) + Vector((0.0, 1.09, 0.0))
            lamp_bms.append(build_chamfer_box(
                (p.x, p.y, p.z),
                (edge.x, edge.y, edge.z),
                (0.0, 1.0, 0.0),
                (out.x, out.y, out.z),
                (0.14, 0.014, 0.016),
                bevel_offset=0.004,
                segments=1,
            ))
    objs.append(finalize_mesh_obj("platform_lamps", merge_bmeshes(lamp_bms), mats["lamp"],
                                  tile_m=1.0, block_tone=0.5, base_ao=1.0))

    # -------------------------------------------------------------------------
    # B. Monumental Asymmetric Interlocking Hexagonal Basalt Arch (~2.8 m deep)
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

    # Helper to interpolate 2D points
    def lerp2(a, b, t):
        return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)

    # 6 main interlocking basalt monolith slabs with varied depth & tonal variation
    main_slabs = [
        ("arch_slab_lower_left",  [I0, O0, O1, I1],    0.0, half_z,        0.19, 0.46),
        ("arch_slab_upper_left",  [I1, O1, O2, I2],    0.0, half_z + 0.02, 0.20, 0.54),
        ("arch_slab_crown_left",  [I2, O2, O2bL, I2b], 0.0, half_z + 0.11, 0.21, 0.58),
        ("arch_slab_crown_right", [I2b, O2bR, O3, I3], 0.0, half_z - 0.07, 0.19, 0.43),
        ("arch_slab_upper_right", [I3, O3, O4, I4],    0.0, half_z,        0.20, 0.52),
        ("arch_slab_lower_right", [I4, O4, O5, I5],    0.0, half_z,        0.19, 0.45),
    ]
    for sname, poly, zc, hz, bev, tone in main_slabs:
        bm = build_extruded_poly_xy(poly, zc, hz, bevel_offset=bev, bevel_segments=3, bevel_profile=0.55)
        objs.append(finalize_mesh_obj(sname, bm, mats["basalt"], tile_m=2.7,
                                      block_tone=tone, base_ao=0.96, contact_y=1.20,
                                      edge_wear_boost=1.15))

    # Sculpted recessed inner jamb chamfer frames (catching warm golden portal light!)
    inner_pairs = [
        (I0, I1, O0, O1),
        (I1, I2, O1, O2),
        (I2, I2b, O2, O2bL),
        (I2b, I3, O2bR, O3),
        (I3, I4, O3, O4),
        (I4, I5, O4, O5),
    ]
    for idx, (ia, ib, oa, ob) in enumerate(inner_pairs):
        # Slightly inset stone jamb collar framing the opening
        ja = lerp2(ia, oa, 0.16)
        jb = lerp2(ib, ob, 0.16)
        bm = build_extruded_poly_xy([ia, ja, jb, ib], 0.0, half_z - 0.24,
                                    bevel_offset=0.12, bevel_segments=3, bevel_profile=0.52)
        objs.append(finalize_mesh_obj(f"arch_inner_jamb_{idx}", bm, mats["basalt"], tile_m=2.4,
                                      block_tone=0.48, base_ao=0.90, contact_y=1.20,
                                      edge_wear_boost=1.10))

    # Threshold sill flush with the hexagonal opening base
    sill_bm = build_chamfer_box((0.0, 1.22, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                (2.32, 0.04, 1.12), bevel_offset=0.018, segments=2)
    objs.append(finalize_mesh_obj("arch_sill", sill_bm, mats["basalt"], tile_m=2.2,
                                  block_tone=0.45, base_ao=0.88))

    # Recessed secondary outer flank armor plates (sculpted stepped buttresses on left & right)
    def out_normal_2d(a, b, sign=1.0):
        dx, dy = b[0] - a[0], b[1] - a[1]
        l = math.hypot(dx, dy)
        return (sign * (-dy / l), sign * (dx / l))

    # Left upper flank plate (bold sculpted stepped buttress matching concept art)
    l_lo = lerp2(O1, O2, 0.08)
    l_hi = lerp2(O1, O2, 0.66)
    l_n = out_normal_2d(O1, O2, -1.0)  # points outward-left (-X, +Y)
    l_poly = [
        (l_lo[0] + 0.22, l_lo[1]),
        (l_lo[0] + l_n[0] * 0.58, l_lo[1] + l_n[1] * 0.58),
        (l_hi[0] + l_n[0] * 0.40, l_hi[1] + l_n[1] * 0.40),
        (l_hi[0] + 0.22, l_hi[1]),
    ]
    bm = build_extruded_poly_xy(l_poly, 0.0, 0.98, bevel_offset=0.14, bevel_segments=3, bevel_profile=0.55)
    objs.append(finalize_mesh_obj("arch_flank_left_upper", bm, mats["basalt"], tile_m=2.6,
                                  block_tone=0.40, base_ao=0.86, edge_wear_boost=1.15))

    # Right upper flank plate (bold sculpted stepped buttress matching concept art)
    r_lo = lerp2(O4, O3, 0.08)
    r_hi = lerp2(O4, O3, 0.62)
    r_n = out_normal_2d(O4, O3, 1.0)  # points outward-right (+X, +Y)
    r_poly = [
        (r_lo[0] - 0.22, r_lo[1]),
        (r_hi[0] - 0.22, r_hi[1]),
        (r_hi[0] + r_n[0] * 0.40, r_hi[1] + r_n[1] * 0.40),
        (r_lo[0] + r_n[0] * 0.56, r_lo[1] + r_n[1] * 0.56),
    ]
    bm = build_extruded_poly_xy(r_poly, 0.0, 0.98, bevel_offset=0.14, bevel_segments=3, bevel_profile=0.55)
    objs.append(finalize_mesh_obj("arch_flank_right_upper", bm, mats["basalt"], tile_m=2.6,
                                  block_tone=0.42, base_ao=0.86, edge_wear_boost=1.15))

    # Lower outer buttress plinth facets (left & right lower flanks)
    ll_lo = lerp2(O0, O1, 0.12)
    ll_hi = lerp2(O0, O1, 0.78)
    ll_n = out_normal_2d(O0, O1, -1.0)
    ll_poly = [
        (ll_lo[0] + 0.16, ll_lo[1]),
        (ll_lo[0] + ll_n[0] * 0.28, ll_lo[1] + ll_n[1] * 0.28),
        (ll_hi[0] + ll_n[0] * 0.34, ll_hi[1] + ll_n[1] * 0.34),
        (ll_hi[0] + 0.16, ll_hi[1]),
    ]
    bm = build_extruded_poly_xy(ll_poly, 0.0, 1.06, bevel_offset=0.11, bevel_segments=2)
    objs.append(finalize_mesh_obj("arch_flank_left_lower", bm, mats["basalt"], tile_m=2.6,
                                  block_tone=0.40, base_ao=0.84, contact_y=1.20))

    rl_lo = lerp2(O5, O4, 0.12)
    rl_hi = lerp2(O5, O4, 0.78)
    rl_n = out_normal_2d(O5, O4, 1.0)
    rl_poly = [
        (rl_lo[0] - 0.16, rl_lo[1]),
        (rl_hi[0] - 0.16, rl_hi[1]),
        (rl_hi[0] + rl_n[0] * 0.34, rl_hi[1] + rl_n[1] * 0.34),
        (rl_lo[0] + rl_n[0] * 0.28, rl_lo[1] + rl_n[1] * 0.28),
    ]
    bm = build_extruded_poly_xy(rl_poly, 0.0, 1.06, bevel_offset=0.11, bevel_segments=2)
    objs.append(finalize_mesh_obj("arch_flank_right_lower", bm, mats["basalt"], tile_m=2.6,
                                  block_tone=0.41, base_ao=0.84, contact_y=1.20))

    # -------------------------------------------------------------------------
    # C. Crisp Thin Recessed Golden-Amber Emissive Grooves & Harmonic Lock Bars
    # -------------------------------------------------------------------------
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

    vein_bms = []
    # Threshold sill golden line
    vein_bms.append(build_chamfer_box((0.0, 1.262, 0.0), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                      (2.16, 0.012, 0.075), bevel_offset=0.004, segments=1))

    for face in (-1.0, 1.0):
        z_face = face * (half_z + 0.012)
        z_ul = face * (half_z + 0.032)
        z_crown_l = face * (half_z + 0.122)
        z_crown_r = face * (half_z - 0.058)
        z_inner = face * (half_z - 0.22)

        # Continuous outer mid-frame hexagonal golden groove (crisp & thin: 0.026 m half-width)
        add_segment_xy(vein_bms, mid_ring[0], mid_ring[1], z_face, 0.026, 0.018)
        add_segment_xy(vein_bms, mid_ring[1], mid_ring[2], z_ul, 0.026, 0.018)
        add_segment_xy(vein_bms, mid_ring[2], mid_crown, z_crown_l, 0.026, 0.018)
        add_segment_xy(vein_bms, mid_crown, mid_ring[3], z_crown_r, 0.026, 0.018)
        add_segment_xy(vein_bms, mid_ring[3], mid_ring[4], z_face, 0.026, 0.018)
        add_segment_xy(vein_bms, mid_ring[4], mid_ring[5], z_face, 0.026, 0.018)

        # Iconic upper-left diagonal golden seam rising cleanly to the asymmetric peak O2
        peak_tip = lerp2(O2, I2, 0.08)
        add_segment_xy(vein_bms, mid_ring[2], peak_tip, z_crown_l, 0.022, 0.016)

        # Continuous inner-rim golden glowing frame hugging the hexagonal opening
        for i in range(5):
            add_segment_xy(vein_bms, inner_ring[i], inner_ring[i + 1], z_inner, 0.028, 0.022)
        add_segment_xy(vein_bms, I0, I5, z_inner, 0.024, 0.018)

    # Inner jamb luminous golden core strips facing directly into the opening
    for i in range(5):
        add_segment_xy(vein_bms, inner_ring[i], inner_ring[i + 1], 0.0, 0.024, 0.065)

    objs.append(finalize_mesh_obj("arch_gold_veins", merge_bmeshes(vein_bms), mats["gold_vein"],
                                  tile_m=1.0, block_tone=0.5, base_ao=1.0))

    # 7 sleek flush golden harmonic lock bars along the mid-frame hexagonal vein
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
        z_off = (half_z + 0.128) if i == 6 else (half_z + 0.036 if i in (1, 2) else half_z + 0.020)
        for face in (-1.0, 1.0):
            node_bms.append(build_chamfer_box(
                (lock_pts[i][0], lock_pts[i][1], face * z_off),
                (ux, uy, 0.0),
                (px, py, 0.0),
                (0.0, 0.0, 1.0),
                (0.18, 0.052, 0.022),
                bevel_offset=0.008,
                segments=1,
            ))
    objs.append(finalize_mesh_obj("arch_gold_nodes", merge_bmeshes(node_bms), mats["gold_node"],
                                  tile_m=1.0, block_tone=0.5, base_ao=1.0))

    # -------------------------------------------------------------------------
    # D. Slender Dark Veined-Stone Console Pedestal + Metallic Frame (z = -16.0)
    # -------------------------------------------------------------------------
    # Note: The translucent cyan-glass holographic screen + animated keys/slots are
    # rendered in GateRenderer's blended transparent pass so the plaza/city shines through!
    cz = -16.0
    # Slim beveled dark basalt base plate
    base_bm = build_chamfer_box((0.0, 0.034, cz), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                                (0.48, 0.034, 0.32), bevel_offset=0.015, segments=2)
    objs.append(finalize_mesh_obj("console_base", base_bm, mats["basalt"], tile_m=1.2,
                                  block_tone=0.45, base_ao=0.92))

    # Slender backward-leaning veined-stone pedestal core (~11 deg tilt)
    ped_tilt = 0.19
    ped_up = (0.0, math.cos(ped_tilt), math.sin(ped_tilt))
    ped_fwd = (0.0, -math.sin(ped_tilt), math.cos(ped_tilt))
    ped_center = (0.0, 0.48, cz + 0.03)
    ped_bm = build_chamfer_box(ped_center, (1, 0, 0), ped_up, ped_fwd,
                               (0.255, 0.46, 0.125), bevel_offset=0.022, segments=3)
    objs.append(finalize_mesh_obj("console_pedestal", ped_bm, mats["console_stone"], tile_m=0.95,
                                  block_tone=0.50, base_ao=0.95, contact_y=0.0))

    # Flanking brushed dark-titanium side rails & collar holding the tilted glass tablet
    rail_bms = []
    for s in (-1.0, 1.0):
        rail_bms.append(build_chamfer_box(
            (s * 0.285, ped_center[1], ped_center[2]),
            (1, 0, 0), ped_up, ped_fwd,
            (0.044, 0.485, 0.158), bevel_offset=0.012, segments=2,
        ))
    # Tilted metallic collar supporting the bottom of the cyan-glass screen
    scr_tilt = 0.44
    scr_up = Vector((0.0, math.cos(scr_tilt), math.sin(scr_tilt)))
    scr_nrm = Vector((0.0, math.sin(scr_tilt), -math.cos(scr_tilt)))
    scr_center = Vector((0.0, 1.24, cz + 0.02))
    collar_pos = scr_center - scr_up * 0.415
    rail_bms.append(build_chamfer_box(
        (collar_pos.x, collar_pos.y, collar_pos.z),
        (1, 0, 0), (scr_up.x, scr_up.y, scr_up.z), (scr_nrm.x, scr_nrm.y, scr_nrm.z),
        (0.375, 0.055, 0.038), bevel_offset=0.010, segments=2,
    ))
    objs.append(finalize_mesh_obj("console_frame", merge_bmeshes(rail_bms), mats["titanium"],
                                  tile_m=1.0, block_tone=0.50, base_ao=0.96))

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
        print("Generating 2K PBR volcanic basalt textures...")
        generate_basalt_textures(tex_dir, n=2048)
        generate_steps_textures(tex_dir, n=1024)
        generate_console_stone_textures(tex_dir, n=1024)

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
