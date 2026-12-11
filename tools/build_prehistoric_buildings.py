"""Build the HD buildings of the prehistoric era (neolithic to bronze age villages) in Blender.

Six models, each its own .glb with a studio preview, all made here from code:
  prehistoric_roundhouse_cluster  three thatched roundhouses on stone plinths, porch, fences, racks
  prehistoric_longhouse           timber longhouse, hipped thatch ridge roof, smoke vents, fenced yard
  prehistoric_stilt_house         two gabled huts on a pile-built platform, ladder, fish racks
  prehistoric_enclosure           dry-stone walled farmstead: roundhouse, granary, racks, hearth
  prehistoric_stone_circle        megalithic ring with lintels, trilithon horseshoe, bank (landmark)
  prehistoric_palisade_gate       log palisade, twin lashed watch towers, gate and walkway (landmark)

Textures are procedural PBR pictures (albedo, roughness, normal from height) computed with numpy:
straw thatch, wattle-and-daub clay, bark, weathered stone, trodden earth, split timber. The thatch
is real geometry: overlapping courses with a thick ragged butt edge, roped ridges and top knots.
At night, doorways, gable vents and smoke holes glow with a warm hearth light (emissive).

Usage:
  blender -b --python tools/build_prehistoric_buildings.py -- OUT_DIR [name ...] [--no-preview]
"""
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageFilter

try:
    import bmesh
    import bpy
    from mathutils import Vector
except ImportError:  # textures only, outside Blender
    bpy = None


# =============================================================================
# 1. PROCEDURAL TEXTURES (tileable, spectral noise)
# =============================================================================
def fnoise(n, beta, seed, ax=1.0, ay=1.0, kmax=None):
    """Tileable noise of unit variance: white noise shaped by 1/k^beta, anisotropic by (ax, ay).
    A large ay makes features long along the picture's height (v)."""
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


def height_to_normal(h, strength):
    """Tangent-space normal map (OpenGL, +v up) from a height field, wrapping at the borders."""
    gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
    gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz)
    rgb = np.stack([nx / norm, ny / norm, nz / norm], axis=-1) * 0.5 + 0.5
    return np.clip(rgb * 255.0 + 0.5, 0, 255).astype(np.uint8)


def to8(a):
    return np.clip(a * 255.0 + 0.5, 0, 255).astype(np.uint8)


def tex_thatch(n):
    strands = fnoise(n, 0.45, 11, ax=1.0, ay=16.0)
    fine = fnoise(n, 0.2, 12, ax=1.0, ay=24.0, kmax=n * 0.35)
    bundles = fnoise(n, 1.1, 13, ax=1.0, ay=5.0)
    patches = fnoise(n, 1.2, 14)
    moss = fnoise(n, 1.3, 15)
    h = 0.45 * strands + 0.25 * fine + 0.45 * bundles
    gaps = sstep(-h, 1.0, 2.0)
    straw = (0.80, 0.66, 0.42)
    aged = (0.60, 0.55, 0.47)
    t = sstep(patches, -0.6, 1.3)
    col = mix(straw, aged, t)
    col = col * (0.76 + 0.17 * np.tanh(strands) + 0.09 * np.tanh(fine))[..., None]
    col = mix(col, (0.17, 0.13, 0.09), gaps * 0.8)
    m = sstep(moss + 0.4 * bundles, 2.0, 2.7)
    col = mix(col, (0.22, 0.25, 0.13), m * 0.5)
    rough = 0.80 + 0.12 * gaps + 0.05 * np.tanh(fine)
    return col, rough, h - 1.2 * gaps, 2.2


def tex_daub(n):
    low = fnoise(n, 1.6, 21)
    mid = fnoise(n, 1.0, 22, ax=1.0, ay=2.5)
    hi = fnoise(n, 0.3, 23, kmax=n * 0.3)
    c1 = fnoise(n, 1.15, 24)
    c2 = fnoise(n, 1.0, 25)
    crack = np.maximum(sstep(-np.abs(c1), -0.045, -0.012), 0.6 * sstep(-np.abs(c2), -0.03, -0.008))
    crack *= sstep(fnoise(n, 1.4, 26), -0.3, 0.6)
    lime = sstep(low + 0.3 * mid, 0.2, 1.0)
    clay = mix((0.70, 0.58, 0.44), (0.62, 0.50, 0.37), sstep(mid, -1.0, 1.0))
    col = mix(clay, (0.84, 0.79, 0.70), lime * 0.75)
    col = col * (0.93 + 0.07 * np.tanh(hi))[..., None]
    specks = sstep(hi + 0.4 * fnoise(n, 0.0, 27), 2.2, 2.8)
    col = mix(col, (0.72, 0.60, 0.36), specks * 0.6)
    col = mix(col, (0.22, 0.16, 0.11), crack * 0.85)
    rain = sstep(fnoise(n, 0.9, 28, ax=1.0, ay=10.0), 0.6, 1.8)
    col = col * (1.0 - 0.18 * rain)[..., None]
    rough = 0.86 + 0.06 * (1 - lime) + 0.05 * crack
    h = 0.6 * low + 0.35 * mid + 0.12 * hi - 2.0 * crack
    return col, rough, h, 2.4


def tex_bark(n):
    furrow = fnoise(n, 0.8, 31, ax=1.0, ay=9.0)
    plates = fnoise(n, 1.1, 32, ax=1.0, ay=3.0)
    hi = fnoise(n, 0.3, 33, kmax=n * 0.3)
    lich = fnoise(n, 1.2, 34)
    ridge = 1.0 - np.abs(np.tanh(furrow * 0.8))
    deep = sstep(-furrow - 0.3 * plates, 0.5, 1.6)
    col = mix((0.44, 0.37, 0.30), (0.60, 0.55, 0.48), sstep(ridge + 0.3 * plates, 0.3, 1.2))
    col = col * (0.9 + 0.1 * np.tanh(hi))[..., None]
    col = mix(col, (0.14, 0.11, 0.08), deep * 0.75)
    lm = sstep(lich + 0.5 * hi, 1.3, 2.0) * (1 - deep)
    col = mix(col, (0.55, 0.57, 0.44), lm * 0.7)
    rough = 0.82 + 0.12 * deep
    h = 0.8 * ridge + 0.3 * plates - 1.2 * deep + 0.08 * hi
    return col, rough, h, 3.5


def tex_stone(n):
    a = fnoise(n, 1.25, 41)
    b = fnoise(n, 0.85, 42)
    hi = fnoise(n, 0.15, 43, kmax=n * 0.4)
    lich = fnoise(n, 1.2, 44)
    lich2 = fnoise(n, 0.9, 45)
    pit = sstep(-(0.6 * b + 0.4 * hi), 1.6, 2.4)
    tone = sstep(a, -1.2, 1.2)
    col = mix((0.58, 0.57, 0.53), (0.74, 0.71, 0.64), tone)
    col = col * (0.88 + 0.12 * np.tanh(hi * 0.8))[..., None]
    col = mix(col, (0.18, 0.17, 0.16), pit * 0.7)
    crust = sstep(lich + 0.4 * hi, 1.0, 1.5)
    col = mix(col, (0.84, 0.84, 0.78), crust * 0.6)
    orange = sstep(lich2 + 0.3 * hi, 1.9, 2.3)
    col = mix(col, (0.66, 0.50, 0.20), orange * 0.7)
    moss = sstep(-lich - 0.5 * a + 0.3 * hi, 1.7, 2.4)
    col = mix(col, (0.17, 0.22, 0.10), moss * 0.75)
    rough = 0.78 + 0.1 * pit + 0.08 * crust
    h = 0.7 * a + 0.35 * b + 0.12 * hi - 1.0 * pit + 0.25 * crust
    return col, rough, h, 3.0


def tex_earth(n):
    a = fnoise(n, 1.4, 51)
    b = fnoise(n, 0.7, 52)
    hi = fnoise(n, 0.1, 53, kmax=n * 0.45)
    grass = fnoise(n, 1.3, 54)
    peb = sstep(fnoise(n, 0.55, 55, kmax=n * 0.2), 2.0, 2.4)
    col = mix((0.50, 0.41, 0.31), (0.60, 0.50, 0.38), sstep(a + 0.4 * b, -1.0, 1.0))
    col = col * (0.88 + 0.12 * np.tanh(hi))[..., None]
    g = sstep(grass + 0.5 * hi, 0.6, 1.4)
    col = mix(col, (0.38, 0.42, 0.22), g * 0.7)
    col = mix(col, (0.55, 0.52, 0.46), peb)
    rough = 0.9 - 0.08 * peb
    h = 0.5 * a + 0.4 * b + 0.25 * hi + 1.2 * peb + 0.3 * g
    return col, rough, h, 2.0


def tex_turf(n):
    blades = fnoise(n, 0.3, 71, ax=1.0, ay=3.0, kmax=n * 0.4)
    clump = fnoise(n, 1.0, 72)
    a = fnoise(n, 1.4, 73)
    dirt = sstep(-(a + 0.4 * clump), 0.9, 1.6)
    dry = sstep(fnoise(n, 1.2, 74), 0.2, 1.2)
    col = mix((0.36, 0.42, 0.20), (0.55, 0.52, 0.30), dry * 0.8)
    col = col * (0.78 + 0.22 * np.tanh(blades * 1.2) * 0.5 + 0.1 * np.tanh(clump))[..., None]
    col = mix(col, (0.50, 0.41, 0.30), dirt)
    rough = 0.88 + 0.06 * dirt
    h = 0.4 * blades + 0.5 * clump - 0.6 * dirt
    return col, rough, h, 2.0


def tex_wood(n):
    grain = fnoise(n, 0.6, 61, ax=1.0, ay=30.0)
    rings = fnoise(n, 1.0, 62, ax=1.0, ay=12.0)
    hi = fnoise(n, 0.2, 63, kmax=n * 0.4)
    weather = fnoise(n, 1.4, 64)
    knots = sstep(fnoise(n, 1.0, 65, kmax=n * 0.05), 2.3, 2.8)
    split = sstep(-grain, 1.6, 2.4)
    col = mix((0.64, 0.52, 0.38), (0.58, 0.54, 0.48), sstep(weather, -1.0, 1.0))
    col = col * (0.85 + 0.1 * np.tanh(rings) + 0.05 * np.tanh(hi))[..., None]
    col = mix(col, (0.16, 0.11, 0.07), np.maximum(split * 0.85, knots * 0.8))
    rough = 0.76 + 0.12 * split + 0.06 * sstep(weather, 0, 1)
    h = 0.5 * grain + 0.3 * rings + 0.1 * hi - 1.4 * split - 0.6 * knots
    return col, rough, h, 3.0


# name: (generator, albedo size, normal size, metres covered by one repeat). Computed at 1024 px;
# the smaller surfaces keep 512 px pictures so that a model stays near 10 MB.
TEXTURES = {
    "thatch": (tex_thatch, 1024, 1024, 1.8),
    "daub": (tex_daub, 1024, 512, 2.6),
    "bark": (tex_bark, 512, 512, 1.4),
    "stone": (tex_stone, 1024, 512, 2.4),
    "earth": (tex_earth, 512, 512, 4.0),
    "wood": (tex_wood, 512, 512, 2.0),
    "turf": (tex_turf, 512, 512, 3.0),
}
GEN = 1024


def save_png(arr, path, size, quant=1, blur=0.0):
    """Saved smaller, softened and quantised where it saves bytes: noise compresses badly."""
    im = Image.fromarray(arr)
    if blur:
        im = im.filter(ImageFilter.GaussianBlur(blur))
    if size != arr.shape[0]:
        im = im.resize((size, size), Image.LANCZOS)
    if quant > 1:
        a = np.asarray(im).astype(np.int32)
        im = Image.fromarray(np.clip(a // quant * quant + quant // 2, 0, 255).astype(np.uint8))
    im.save(path, optimize=True)


def generate_textures(tex_dir):
    os.makedirs(tex_dir, exist_ok=True)
    for name, (fn, na, nn, _tile) in TEXTURES.items():
        if os.path.exists(os.path.join(tex_dir, f"{name}_normal.png")):
            continue
        col, rough, h, strength = fn(GEN)
        big = na > 512
        save_png(to8(np.clip(col, 0, 1)), os.path.join(tex_dir, f"{name}_albedo.png"), na,
                 4 if big else 2, 0.5 if big else 0.0)
        save_png(to8(np.clip(rough, 0, 1)), os.path.join(tex_dir, f"{name}_rough.png"), 512)
        gx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * 0.5
        gy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * 0.5
        slope = float(np.mean(np.sqrt(gx * gx + gy * gy))) + 1e-9
        save_png(height_to_normal(h, 0.22 * strength / slope),
                 os.path.join(tex_dir, f"{name}_normal.png"), nn, 4 if nn > 512 else 1,
                 0.7 if nn > 512 else 0.0)
        print("texture", name)




# =============================================================================
# 2. MATERIALS
# =============================================================================
THATCH, DAUB, BARK, STONE, EARTH, WOOD, TURF, GLOW, HIDE, ROPE, CHAR, CLAY, SMOKE = range(13)
TEXTURED = ["thatch", "daub", "bark", "stone", "earth", "wood", "turf"]
TILE = [TEXTURES[n][3] for n in TEXTURED] + [1.0] * 6


def load_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    img.pack()
    return img


def make_pbr(name, tex_dir, normal_strength=1.0):
    mat = bpy.data.materials.new("prehistoric_" + name)
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    t_c = nt.nodes.new("ShaderNodeTexImage")
    t_c.image = load_image(os.path.join(tex_dir, f"{name}_albedo.png"), "sRGB")
    nt.links.new(t_c.outputs["Color"], bsdf.inputs["Base Color"])
    t_r = nt.nodes.new("ShaderNodeTexImage")
    t_r.image = load_image(os.path.join(tex_dir, f"{name}_rough.png"), "Non-Color")
    nt.links.new(t_r.outputs["Color"], bsdf.inputs["Roughness"])
    t_n = nt.nodes.new("ShaderNodeTexImage")
    t_n.image = load_image(os.path.join(tex_dir, f"{name}_normal.png"), "Non-Color")
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nmap.inputs["Strength"].default_value = normal_strength
    nt.links.new(t_n.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    bsdf.inputs["Metallic"].default_value = 0.0
    return mat


def make_flat(name, color, roughness, emission=None, strength=0.0):
    mat = bpy.data.materials.new("prehistoric_" + name)
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Metallic"].default_value = 0.0
    bsdf.inputs["Roughness"].default_value = roughness
    if emission is not None:
        bsdf.inputs["Emission Color"].default_value = (*emission, 1.0)
        bsdf.inputs["Emission Strength"].default_value = strength
    return mat


def create_materials(tex_dir):
    mats = [make_pbr(n, tex_dir) for n in TEXTURED]
    mats.append(make_flat("hearth_glow", (0.10, 0.05, 0.02), 0.9, (1.0, 0.42, 0.12), 1.0))
    mats.append(make_flat("hide", (0.55, 0.40, 0.27), 0.62))
    mats.append(make_flat("rope", (0.40, 0.33, 0.23), 0.92))
    mats.append(make_flat("charcoal", (0.035, 0.03, 0.027), 0.95))
    mats.append(make_flat("fired_clay", (0.45, 0.30, 0.20), 0.75))
    mats.append(make_flat("smoke_hole_glow", (0.06, 0.035, 0.02), 0.95, (0.85, 0.32, 0.09), 0.55))
    return mats


# =============================================================================
# 3. GEOMETRY KIT
# =============================================================================
PI = math.pi


def V(x, y, z):
    return Vector((x, y, z))


def xf(cx=0.0, cy=0.0, cz=0.0, yaw=0.0, outer=None):
    """Turn about z by yaw, then move; outer is applied afterwards."""
    c, s = math.cos(yaw), math.sin(yaw)

    def T(p):
        q = Vector((cx + c * p[0] - s * p[1], cy + s * p[0] + c * p[1], cz + p[2]))
        return outer(q) if outer else q
    return T


class Part:
    """Vertices and faces of one object; each face has a material, its own uvs (metres) or None
    for a box projection, and a smooth flag."""

    def __init__(self, name):
        self.name = name
        self.verts = []
        self.faces = []

    def add(self, verts, faces, mat, uvs=None, smooth=False, T=None):
        base = len(self.verts)
        self.verts.extend(Vector(T(v) if T else v) for v in verts)
        for i, f in enumerate(faces):
            m = mat[i] if isinstance(mat, list) else mat
            self.faces.append((tuple(base + j for j in f), m, uvs[i] if uvs else None, smooth))
        return base


def frame(d):
    dn = d.normalized()
    a = V(0, 0, 1) if abs(dn.z) < 0.9 else V(1, 0, 0)
    u = dn.cross(a).normalized()
    w = dn.cross(u)
    return dn, u, w


def cyl(P, p0, p1, r0, r1=None, segs=8, mat=BARK, caps=True, cap_mat=None, wob=0.0, seed=0,
        nrings=1, T=None):
    """A round pole from p0 to p1 (radius r0 to r1; r1 = 0 gives a point)."""
    p0, p1 = Vector(p0), Vector(p1)
    r1 = r0 if r1 is None else r1
    d = p1 - p0
    L = d.length
    dn, u, w = frame(d)
    rng = random.Random(seed)
    apex = r1 <= 1e-4
    rows = nrings if apex else nrings + 1
    verts = []
    for i in range(rows):
        t = i / nrings
        r = r0 + (r1 - r0) * t
        c = p0 + d * t
        for k in range(segs):
            a = 2 * PI * k / segs
            rr = r * (1 + (rng.uniform(-wob, wob) if wob else 0.0))
            verts.append(c + (u * math.cos(a) + w * math.sin(a)) * rr)
    if apex:
        verts.append(p1)
    circ = 2 * PI * max(r0, r1, 0.02)
    faces, uvs = [], []
    for i in range(rows - 1):
        for k in range(segs):
            k1 = (k + 1) % segs
            faces.append((i * segs + k, i * segs + k1, (i + 1) * segs + k1, (i + 1) * segs + k))
            ua, ub = circ * k / segs, circ * (k + 1) / segs
            va, vb = L * i / nrings, L * (i + 1) / nrings
            uvs.append([(ua, va), (ub, va), (ub, vb), (ua, vb)])
    if apex:
        top = len(verts) - 1
        i = rows - 1
        for k in range(segs):
            k1 = (k + 1) % segs
            faces.append((i * segs + k, i * segs + k1, top))
            ua, ub = circ * k / segs, circ * (k + 1) / segs
            uvs.append([(ua, L * i / nrings), (ub, L * i / nrings), ((ua + ub) / 2, L)])
    base = P.add(verts, faces, mat, uvs, smooth=True, T=T)
    if caps:
        cm = mat if cap_mat is None else cap_mat
        cf = [tuple(base + k for k in reversed(range(segs)))]
        if not apex:
            cf.append(tuple(base + (rows - 1) * segs + k for k in range(segs)))
        for f in cf:
            P.faces.append((f, cm, None, False))


def tube(P, pts, r, segs=4, mat=ROPE, T=None):
    """A rod or rope swept along a polyline."""
    pts = [Vector(p) for p in pts]
    n = len(pts)
    verts = []
    for i, p in enumerate(pts):
        t = pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)]
        _, u, w = frame(t)
        for k in range(segs):
            a = 2 * PI * k / segs
            verts.append(p + (u * math.cos(a) + w * math.sin(a)) * r)
    faces, uvs = [], []
    circ = 2 * PI * r
    vlen = 0.0
    for i in range(n - 1):
        seg = (pts[i + 1] - pts[i]).length
        for k in range(segs):
            k1 = (k + 1) % segs
            faces.append((i * segs + k, i * segs + k1, (i + 1) * segs + k1, (i + 1) * segs + k))
            uvs.append([(circ * k / segs, vlen), (circ * (k + 1) / segs, vlen),
                        (circ * (k + 1) / segs, vlen + seg), (circ * k / segs, vlen + seg)])
        vlen += seg
    P.add(verts, faces, mat, uvs, smooth=True, T=T)


def torus(P, c, axis, R, r, nu=10, nv=4, mat=ROPE, T=None):
    c = Vector(c)
    dn, u, w = frame(Vector(axis))
    verts = []
    for i in range(nu):
        a = 2 * PI * i / nu
        er = u * math.cos(a) + w * math.sin(a)
        for j in range(nv):
            b = 2 * PI * j / nv
            verts.append(c + er * (R + r * math.cos(b)) + dn * (r * math.sin(b)))
    faces = []
    for i in range(nu):
        for j in range(nv):
            i1, j1 = (i + 1) % nu, (j + 1) % nv
            faces.append((i * nv + j, i1 * nv + j, i1 * nv + j1, i * nv + j1))
    P.add(verts, faces, mat, None, smooth=True, T=T)


def lash(P, c, axis, r, wraps=3, T=None):
    """Rope lashing round a pole of radius r."""
    dn = Vector(axis).normalized()
    for i in range(wraps):
        torus(P, Vector(c) + dn * (0.045 * (i - (wraps - 1) / 2)), dn, r + 0.012, 0.02, 10, 4, ROPE, T)


def box(P, c, size, mat, yaw=0.0, T=None):
    hx, hy, hz = size[0] / 2, size[1] / 2, size[2] / 2
    vs = [V(sx * hx, sy * hy, sz * hz) for sz in (-1, 1) for sy in (-1, 1) for sx in (-1, 1)]
    faces = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
    P.add(vs, faces, mat, None, False, xf(c[0], c[1], c[2], yaw, T))


def rock(P, c, size, seed, n=2, rnd=0.55, amp=0.12, yaw=None, tilt=0.0, flat=0.42, mat=STONE,
         T=None, detail=0.0):
    """A stone: a rounded, dented box. size is its full extent (x, y, z); c its centre."""
    rng = random.Random(seed)
    waves = []
    for i in range(5 + (4 if detail else 0)):
        d = Vector((rng.gauss(0, 1), rng.gauss(0, 1), rng.gauss(0, 1))).normalized()
        f = rng.uniform(1.5, 3.5) if i < 5 else rng.uniform(6.0, 11.0)
        a = (1.0 if i < 5 else detail) * rng.uniform(0.5, 1.0)
        waves.append((d, f, rng.uniform(0, 2 * PI), a))
    tot = sum(w[3] for w in waves[:5])
    key_idx = {}
    verts = []
    faces = []

    def vid(p):
        key = tuple(int(round(x * n)) for x in p)
        if key not in key_idx:
            q = Vector(p)
            s = q.normalized()
            m = q * (1 - rnd) + s * rnd
            disp = sum(a * math.sin(f * d.dot(s) + ph) for d, f, ph, a in waves) / tot
            m = m * (1 + amp * disp)
            m = Vector((m.x * size[0] / 2, m.y * size[1] / 2, m.z * size[2] / 2))
            m.z = max(m.z, -flat * size[2])
            key_idx[key] = len(verts)
            verts.append(m)
        return key_idx[key]

    for ax in range(3):
        for sg in (-1, 1):
            for i in range(n):
                for j in range(n):
                    quad = []
                    for (a, b) in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)):
                        p = [0.0, 0.0, 0.0]
                        p[ax] = sg
                        p[(ax + 1) % 3] = -1 + 2 * a / n
                        p[(ax + 2) % 3] = -1 + 2 * b / n
                        quad.append(vid(p))
                    if sg < 0:
                        quad.reverse()
                    faces.append(tuple(quad))
    yaw = rng.uniform(0, 2 * PI) if yaw is None else yaw
    ct, st = math.cos(tilt), math.sin(tilt)
    out = []
    for v in verts:
        v = Vector((v.x, v.y * ct - v.z * st, v.y * st + v.z * ct))
        out.append(v)
    P.add(out, faces, mat, None, True, xf(c[0], c[1], c[2], yaw, T))


def sheet(P, rows, mat, double=True, T=None):
    """A grid of points rows[i][j] as a two-sided surface (hides, panels)."""
    nr, nc = len(rows), len(rows[0])
    verts = [Vector(p) for r in rows for p in r]
    faces = []
    for i in range(nr - 1):
        for j in range(nc - 1):
            faces.append((i * nc + j, i * nc + j + 1, (i + 1) * nc + j + 1, (i + 1) * nc + j))
    P.add(verts, faces, mat, None, True, T)
    if double:
        P.add(verts, [tuple(reversed(f)) for f in faces], mat, None, True, T)


def fix_orientation(faces_pts, want):
    """True when a face given by its points must be reversed to look along want."""
    a, b, c = faces_pts[0], faces_pts[1], faces_pts[2]
    return (b - a).cross(c - a).dot(want) < 0


# ---- thatch -----------------------------------------------------------------
def surf(ring_fn, s, closed):
    pts = ring_fn(s)
    pa, pb = ring_fn(max(s - 0.01, 1e-3)), ring_fn(s + 0.01)
    N = len(pts)
    nrm, down = [], []
    for k in range(N):
        if closed:
            dk = pts[(k + 1) % N] - pts[k - 1]
        else:
            dk = pts[min(k + 1, N - 1)] - pts[max(k - 1, 0)]
        ds = pb[k] - pa[k]
        nn = dk.cross(ds)
        if nn.z < 0:
            nn = -nn
        nrm.append(nn.normalized())
        down.append(ds.normalized())
    return pts, nrm, down


def thatch(P, ring_fn, s_top, s_bot, courses, th, closed, seed, jag=0.09, overlap=0.3, under=True,
           skip=None, T=None, flute=0.45):
    """Thatch laid in overlapping courses over the surface ring_fn(s) (s=0 top, s=1 eaves).
    Each course thickens from nothing at its top to th at its ragged butt edge."""
    rng = random.Random(seed)
    bounds = [s_top + (s_bot - s_top) * j / courses for j in range(courses + 1)]
    for j in range(courses):
        s1 = bounds[j + 1]
        s0 = bounds[j] - (overlap * (s1 - bounds[j]) if j > 0 else 0.0)
        rows = []
        # straw bundles: each course is fluted into lumps a few columns wide, shifted per course
        ph = rng.uniform(0, 2 * PI)
        bw = rng.choice((4, 5))
        N0 = len(ring_fn(s1))
        bump = [math.sin(2 * PI * k / bw + ph) * 0.6 + 0.4 * math.sin(2 * PI * k / (bw * 2.7) + 2 * ph)
                for k in range(N0)]
        for f, o in ((0.0, 0.0), (0.22, 0.25), (0.45, 0.5), (0.68, 0.74), (0.86, 0.9), (1.0, 1.0)):
            pts, nr, _ = surf(ring_fn, s0 + (s1 - s0) * f, closed)
            rows.append([p + q * (th * o * (1 + flute * b)) for p, q, b in zip(pts, nr, bump)])
        pts, nr, dn = surf(ring_fn, s1, closed)
        N = len(pts)
        inner = []
        for k in range(N):
            d = jag * (0.5 + 0.5 * bump[k]) * rng.uniform(0.6, 1.0)
            if k % 2:
                d += jag * rng.uniform(0.4, 0.9)  # loose straw tips
            rows[-1][k] = rows[-1][k] + dn[k] * d + nr[k] * (th * rng.uniform(-0.15, 0.2))
            inner.append(pts[k] + dn[k] * (d * 0.7) + nr[k] * (th * 0.08))
        rows.append(inner)
        # uvs: u along the butt edge, v down the slope
        us = [0.0]
        for k in range(1, N + (1 if closed else 0)):
            us.append(us[-1] + (pts[k % N] - pts[k - 1]).length)
        vs = [[0.0] * N]
        for r in range(1, len(rows)):
            vs.append([vs[-1][k] + (rows[r][k] - rows[r - 1][k]).length for k in range(N)])
        verts = [p for row in rows for p in row]
        faces, uvs = [], []
        ncol = N if closed else N - 1
        for r in range(len(rows) - 1):
            for k in range(ncol):
                k1 = (k + 1) % N
                if skip and skip(rows[0][k]):
                    continue
                faces.append((r * N + k, r * N + k1, (r + 1) * N + k1, (r + 1) * N + k))
                uk1 = us[k + 1]
                uvs.append([(us[k], -vs[r][k]), (uk1, -vs[r][k1]),
                            (uk1, -vs[r + 1][k1]), (us[k], -vs[r + 1][k])])
        if not faces:
            continue
        if fix_orientation([verts[0], verts[1], verts[N + 1]], nr[0]):
            faces = [tuple(reversed(f)) for f in faces]
            uvs = [list(reversed(u)) for u in uvs]
        P.add(verts, faces, THATCH, uvs, True, T)
    if under:
        rows = []
        ss = [s_top + (s_bot - s_top) * t for t in (0.0, 0.35, 0.7, 1.0)]
        for s in ss:
            pts, nr, _ = surf(ring_fn, s, closed)
            rows.append([p - q * 0.03 for p, q in zip(pts, nr)])
        N = len(rows[0])
        verts = [p for row in rows for p in row]
        faces = []
        for r in range(3):
            for k in range(N if closed else N - 1):
                k1 = (k + 1) % N
                if skip and skip(rows[0][k]):
                    continue
                faces.append((r * N + k, r * N + k1, (r + 1) * N + k1, (r + 1) * N + k))
        _, nr, _ = surf(ring_fn, ss[0], closed)
        if fix_orientation([verts[0], verts[1], verts[N + 1]], -nr[0]):
            faces = [tuple(reversed(f)) for f in faces]
        P.add(verts, faces, THATCH, None, True, T)


def cone_ring(R, z_eave, z_apex, N, seed, wob=0.025, sag=0.12):
    rng = random.Random(seed)
    ph = [rng.uniform(0, 2 * PI) for _ in range(2)]

    def f(s):
        z = z_apex - (z_apex - z_eave) * s - sag * math.sin(PI * min(s, 1.0))
        out = []
        for k in range(N):
            a = 2 * PI * k / N
            r = R * s * (1 + wob * math.sin(3 * a + ph[0]) + 0.6 * wob * math.sin(5 * a + ph[1]))
            out.append(V(r * math.cos(a), r * math.sin(a), z))
        return out
    return f


def stadium_pts(L, W, n_side, n_end):
    pts = []
    for i in range(n_side):
        pts.append((-L + 2 * L * i / n_side, -W))
    for i in range(n_end):
        a = -PI / 2 + PI * i / n_end
        pts.append((L + W * math.cos(a), W * math.sin(a)))
    for i in range(n_side):
        pts.append((L - 2 * L * i / n_side, W))
    for i in range(n_end):
        a = PI / 2 + PI * i / n_end
        pts.append((-L + W * math.cos(a), W * math.sin(a)))
    return pts


def stadium_ring(L, W0, z_eave, z_ridge, n_side, n_end, sag=0.15):
    def f(s):
        z = z_ridge - (z_ridge - z_eave) * s - sag * math.sin(PI * min(s, 1.0))
        return [V(x, y, z) for x, y in stadium_pts(L, W0 * s, n_side, n_end)]
    return f


def gable_ring(Lh, We, z_eave, z_ridge, sgn, n, sag=0.1):
    def f(s):
        z = z_ridge - (z_ridge - z_eave) * s - sag * math.sin(PI * min(s, 1.0))
        return [V(-Lh + 2 * Lh * i / (n - 1), sgn * We * s, z) for i in range(n)]
    return f


# ---- walls ------------------------------------------------------------------
def wall(P, pts, z0, z1, thick, mat=DAUB, gaps=(), seed=0, bulge=0.04, closed=True, T=None):
    """A wall along a counter-clockwise outline, leaving out the segments inside gaps (x, y, r)."""
    rng = random.Random(seed)
    N = len(pts)
    P2 = [Vector((x, y, 0)) for x, y in pts]
    nrm = []
    for i in range(N):
        a = P2[(i + 1) % N] if closed or i < N - 1 else P2[i]
        b = P2[i - 1] if closed or i > 0 else P2[i]
        t = (a - b).normalized()
        nrm.append(Vector((t.y, -t.x, 0)))
    zs = [z0, z0 + (z1 - z0) * 0.5, z1]
    bul = [[0.0, rng.uniform(0, bulge), 0.0] for _ in range(N)]
    ztop = [z1 + rng.uniform(-0.035, 0.035) for _ in range(N)]
    outer, inner = [], []
    for i in range(N):
        orow, irow = [], []
        for r, z in enumerate(zs):
            zz = ztop[i] if r == 2 else z
            orow.append(V(P2[i].x + nrm[i].x * bul[i][r], P2[i].y + nrm[i].y * bul[i][r], zz))
            irow.append(V(P2[i].x - nrm[i].x * thick, P2[i].y - nrm[i].y * thick, zz))
        outer.append(orow)
        inner.append(irow)
    us = [0.0]
    for i in range(1, N + 1):
        us.append(us[-1] + (P2[i % N] - P2[i - 1]).length)

    def in_gap(p):
        return any((p.x - gx) ** 2 + (p.y - gy) ** 2 < gr * gr for gx, gy, gr in gaps)
    keep = []
    for i in range(N if closed else N - 1):
        mid = (P2[i] + P2[(i + 1) % N]) * 0.5
        keep.append(not in_gap(mid))
    verts = []
    faces, uvs, mats = [], [], []

    def addq(q, uv):
        b = len(verts)
        verts.extend(q)
        faces.append((b, b + 1, b + 2, b + 3))
        uvs.append(uv)
    nseg = len(keep)
    for i in range(nseg):
        if not keep[i]:
            continue
        j = (i + 1) % N
        ua, ub = us[i], us[i + 1]
        for r in range(2):
            za, zb = zs[r], zs[r + 1]
            addq([outer[i][r], outer[j][r], outer[j][r + 1], outer[i][r + 1]],
                 [(ua, za), (ub, za), (ub, zb), (ua, zb)])
            addq([inner[j][r], inner[i][r], inner[i][r + 1], inner[j][r + 1]],
                 [(ub, za), (ua, za), (ua, zb), (ub, zb)])
        addq([outer[i][2], outer[j][2], inner[j][2], inner[i][2]],
             [(ua, 0), (ub, 0), (ub, thick), (ua, thick)])
        if not keep[i - 1] or (not closed and i == 0):
            for r in range(2):
                addq([inner[i][r], outer[i][r], outer[i][r + 1], inner[i][r + 1]],
                     [(0, zs[r]), (thick, zs[r]), (thick, zs[r + 1]), (0, zs[r + 1])])
        if (i + 1 < nseg and not keep[i + 1]) or (closed and i + 1 == nseg and not keep[0]) or \
                (not closed and i + 1 == nseg):
            for r in range(2):
                addq([outer[j][r], inner[j][r], inner[j][r + 1], outer[j][r + 1]],
                     [(0, zs[r]), (thick, zs[r]), (thick, zs[r + 1]), (0, zs[r + 1])])
    P.add(verts, faces, mat, uvs, False, T)


def stone_course(P, pts, z, size, gaps=(), seed=0, out=0.08, step=0.85, closed=True, T=None, n=3):
    """Rough stones laid along an outline (plinth or dry-stone course)."""
    rng = random.Random(seed)
    N = len(pts)
    P2 = [Vector((x, y, 0)) for x, y in pts]
    segs = N if closed else N - 1
    carry = rng.uniform(0, size * step)
    for i in range(segs):
        a, b = P2[i], P2[(i + 1) % N]
        d = b - a
        L = d.length
        if L < 1e-6:
            continue
        t = d / L
        nrm = Vector((t.y, -t.x, 0))
        pos = carry
        while pos < L:
            p = a + t * pos
            sz = size * rng.uniform(0.75, 1.2)
            if not any((p.x - gx) ** 2 + (p.y - gy) ** 2 < gr * gr for gx, gy, gr in gaps):
                c = p + nrm * (out + rng.uniform(-0.04, 0.04))
                yaw = math.atan2(t.y, t.x) + rng.uniform(-0.25, 0.25)
                rock(P, (c.x, c.y, z + sz * 0.3), (sz * rng.uniform(1.1, 1.5), sz * rng.uniform(0.8, 1.0),
                     sz * rng.uniform(0.6, 0.8)), rng.randrange(1 << 30), n=n, rnd=0.5, amp=0.16,
                     yaw=yaw, T=T)
            pos += sz * step * rng.uniform(1.05, 1.3)
        carry = pos - L


def circle_pts(R, N, seed=0, wob=0.015):
    rng = random.Random(seed)
    ph = rng.uniform(0, 2 * PI)
    return [(R * (1 + wob * math.sin(3 * a + ph)) * math.cos(a), R * (1 + wob * math.sin(3 * a + ph)) * math.sin(a))
            for a in (2 * PI * k / N for k in range(N))]


def pad(P, pts, h=0.06, mat=EARTH, T=None):
    """A low trodden-earth floor under a group."""
    N = len(pts)
    top = [V(x, y, h) for x, y in pts]
    bot = [V(x * 1.02, y * 1.02, -0.02) for x, y in pts]
    verts = top + bot
    faces = [tuple(range(N))]
    for i in range(N):
        j = (i + 1) % N
        faces.append((N + i, N + j, j, i))
    P.add(verts, faces, mat, None, False, T)


def fit_mesh_count(P):
    return sum(len(f[0]) - 2 for f in P.faces)


# =============================================================================
# 4. BUILDING PARTS
# =============================================================================
def doorway(P, c, ang, width, height, depth, z0=0.0, seed=0, T=None, inside=GLOW):
    """Timber door frame in a wall gap; inside, the hearth light (or a plank door)."""
    n = V(math.cos(ang), math.sin(ang), 0)
    t = V(-math.sin(ang), math.cos(ang), 0)
    C = V(c[0], c[1], z0)
    jr = 0.12
    for sg in (-1, 1):
        b = C + t * (sg * (width / 2 + jr * 0.8)) + n * 0.03
        cyl(P, b + V(0, 0, -0.05), b + V(0, 0, height + 0.25), jr, jr * 0.9, 8, BARK, seed=seed + sg, T=T)
    lt = C + V(0, 0, height + 0.13) + n * 0.06
    cyl(P, lt - t * (width / 2 + 0.28), lt + t * (width / 2 + 0.28), 0.13, 0.12, 8, BARK, seed=seed, T=T)
    for sg in (-1, 1):
        lash(P, C + t * (sg * (width / 2 + jr * 0.8)) + n * 0.06 + V(0, 0, height + 0.13), t, 0.13, 2, T)
    hw = width / 2 + 0.02
    back = C - n * (depth + 0.4)
    front = C - n * 0.02
    h = V(0, 0, height)
    q = [back - t * hw, back + t * hw, back + t * hw + h, back - t * hw + h]
    P.add(q, [(0, 1, 2, 3)], inside, None, False, T)
    for sg in (-1, 1):
        a, b = front + t * (sg * hw), back + t * (sg * hw)
        f = (0, 1, 2, 3) if sg < 0 else (3, 2, 1, 0)
        P.add([a, b, b + h, a + h], [f], CHAR, None, False, T)
    P.add([front - t * hw + h, front + t * hw + h, back + t * hw + h, back - t * hw + h], [(3, 2, 1, 0)], CHAR,
          None, False, T)
    P.add([front - t * hw + V(0, 0, 0.02), front + t * hw + V(0, 0, 0.02), back + t * hw + V(0, 0, 0.02),
           back - t * hw + V(0, 0, 0.02)], [(0, 1, 2, 3)], EARTH, None, False, T)
    if inside == GLOW:
        # a hide curtain drawn to one side of the doorway
        rng = random.Random(seed + 5)
        side = 1 if rng.random() < 0.5 else -1
        cw = width * rng.uniform(0.35, 0.5)
        rows = []
        for a in range(6):
            z = height - 0.02 - (height - 0.08) * a / 5
            row = []
            for b in range(4):
                lat = side * (hw - cw * b / 3) - side * 0.04 * (a / 5) * b
                row.append(C - n * 0.12 + t * lat + n * (0.04 * math.sin(b * 2.0 + a)) + V(0, 0, z))
            rows.append(row)
        sheet(P, rows, HIDE, True, T)
    st = C + n * 0.35
    rock(P, (st.x, st.y, z0 + 0.04), (width + 0.2, 0.6, 0.16), seed + 7, n=2, rnd=0.4, amp=0.1,
         yaw=ang + PI / 2, T=T)


def topknot(P, ring, s_top, apex, seed, T=None, smoke=True):
    """Bound straw top knot raised on sticks, with the smoke hole glowing below it."""
    top = ring(s_top)
    z_top = sum(p.z for p in top) / len(top)
    r_top = sum(math.hypot(p.x, p.y) for p in top) / len(top)
    if smoke:
        cyl(P, V(0, 0, z_top - 0.12), V(0, 0, apex + 0.05), r_top * 1.08, 0.0, 12, SMOKE, caps=False, T=T)
    hz = z_top + 0.13
    hr = r_top + 0.22
    cyl(P, V(0, 0, hz), V(0, 0, hz + hr * 0.75), hr, 0.0, 18, THATCH, caps=True, nrings=2, T=T)
    cyl(P, V(0, 0, hz + hr * 0.45), V(0, 0, hz + hr * 0.75 + 0.3), 0.15, 0.1, 8, THATCH, T=T)
    torus(P, V(0, 0, hz + hr * 0.75 + 0.08), V(0, 0, 1), 0.14, 0.03, 10, 4, ROPE, T)
    torus(P, V(0, 0, hz + 0.1), V(0, 0, 1), hr * 0.86, 0.03, 18, 4, ROPE, T)
    for k in range(4):
        a = PI / 4 + k * PI / 2
        p = V(math.cos(a), math.sin(a), 0) * (r_top * 0.95)
        cyl(P, p + V(0, 0, z_top - 0.25), p * 1.15 + V(0, 0, hz + 0.25), 0.04, 0.035, 6, BARK, T=T)


def roof_rope(P, ring, k, s0, s1, off, closed=True, T=None, n=12):
    pts = []
    for i in range(n):
        s = s0 + (s1 - s0) * i / (n - 1)
        pp, nr, _ = surf(ring, s, closed)
        pts.append(pp[k] + nr[k] * off)
    tube(P, pts, 0.022, 4, ROPE, T)
    return pts


def roundhouse(P, cx, cy, R, wall_h, apex, door_ang, seed, z0=0.0, porch=True, netting=False,
               plinth=True, door_w=1.15, door_h=1.7, oh=None, T=None, inside=GLOW, N=36):
    """Round wattle-and-daub house on a stone plinth under a conical thatch."""
    Tl = xf(cx, cy, z0, 0.0, T)
    pts = circle_pts(R, N, seed)
    dx, dy = R * math.cos(door_ang), R * math.sin(door_ang)
    gaps = [(dx, dy, door_w / 2 + 0.2)]
    if plinth:
        stone_course(P, pts, 0.0, 0.42, gaps, seed, out=0.07, T=Tl)
    wall(P, pts, 0.0, wall_h, 0.3, DAUB, gaps, seed, T=Tl)
    doorway(P, (dx, dy), door_ang, door_w, door_h, 0.3, 0.0, seed, Tl, inside)
    # roof: the thatch rests on the wall top and hangs past it
    oh = 0.55 + 0.05 * R if oh is None else oh
    Re = R + oh
    sw = R / Re
    sag = 0.1
    ze = apex - (apex - (wall_h + 0.1) - sag * math.sin(PI * sw)) / sw
    NR = max(48, int(2 * PI * Re / 0.13) // 4 * 4)
    ring = cone_ring(Re, ze, apex, NR, seed, sag=sag)
    slant = math.hypot(Re, apex - ze)
    nc = max(6, int(slant / 0.5))
    s_top = 0.42 / Re + 0.02
    skip = None
    big = min(1.0, max(0.0, (R - 2.0) / 2.0))
    porch_len = oh + 0.4 + 0.5 * big
    pw = door_w / 2 + 0.3 + 0.2 * big
    pe = door_h + 0.25 + 0.15 * big
    pr = pe + 0.75 + 0.4 * big
    if porch:
        ddir = V(math.cos(door_ang), math.sin(door_ang), 0)

        def skip(p):
            fwd = p.x * ddir.x + p.y * ddir.y
            lat = abs(p.x * ddir.y - p.y * ddir.x)
            return fwd > 0.3 and lat < pw + 0.25 and p.z < pr - (pr - pe) * lat / pw + 0.1
    thatch(P, ring, s_top, 1.0, nc, 0.15, True, seed, skip=skip, T=Tl)
    topknot(P, ring, s_top, apex, seed, Tl, smoke=(inside == GLOW))
    # rafters: poles running from the wall head to past the eaves, seen under the thatch
    nraf = max(8, int(2 * PI * R / 0.55))
    for i in range(nraf):
        k = int(round(i * NR / nraf)) % NR
        a = 2 * PI * k / NR
        if porch and abs((a - door_ang + PI) % (2 * PI) - PI) < math.atan2(pw + 0.4, R):
            continue
        pa, na, _ = surf(ring, max(s_top + 0.05, sw - 0.12), True)
        pb, nb, _ = surf(ring, 1.03, True)
        cyl(P, pa[k] - na[k] * 0.09, pb[k] - nb[k] * 0.09, 0.065, 0.055, 6, BARK, caps=True, cap_mat=WOOD, T=Tl)
    # wall plate ring on the wall head
    wp = [V((R - 0.12) * math.cos(2 * PI * i / 40), (R - 0.12) * math.sin(2 * PI * i / 40), wall_h + 0.04)
          for i in range(41)]
    tube(P, wp, 0.09, 6, BARK, Tl)
    # patches where the wattle shows through the daub
    if inside == GLOW and R > 1.8:
        rngw = random.Random(seed + 77)
        for j in range(2 if R > 3 else 1):
            a0 = door_ang + PI * rngw.uniform(0.45, 1.5)
            wattle_patch(P, R, a0, a0 + rngw.uniform(0.9, 1.4) / R, rngw.uniform(0.5, 0.8),
                         rngw.uniform(1.3, wall_h - 0.2), seed + 80 + j, Tl)
    # sway ropes round the roof
    for sr in (0.32, 0.62):
        pp, nr, _ = surf(ring, sr, True)
        loop = [p + q * 0.17 for p, q in zip(pp, nr)]
        tube(P, loop + [loop[0]], 0.022, 4, ROPE, Tl)
    if netting:
        rng = random.Random(seed + 3)
        for i in range(12):
            k = int(i * NR / 12 + 1) % NR
            a = 2 * PI * k / NR
            if porch and abs((a - door_ang + PI) % (2 * PI) - PI) < 0.5:
                continue
            pts_r = roof_rope(P, ring, k, s_top + 0.05, 1.0, 0.17, T=Tl)
            end = pts_r[-1]
            drop = rng.uniform(0.25, 0.45)
            tube(P, [end, end + V(0, 0, -drop)], 0.018, 4, ROPE, Tl)
            rock(P, end + V(0, 0, -drop - 0.12), (0.26, 0.22, 0.28), seed + 40 + i, n=2, T=Tl)
    if porch:
        Tp = xf(dx, dy, 0.0, door_ang, Tl)
        r_pr = Re * (apex - pr) / (apex - ze)
        x0 = -(R - r_pr) - 0.3
        for sg in (-1, 1):
            cyl(P, V(porch_len - 0.25, sg * (pw - 0.1), -0.05), V(porch_len - 0.25, sg * (pw - 0.1), pe + 0.05),
                0.12, 0.11, 8, BARK, seed=seed + sg, T=Tp)
            cyl(P, V(-0.2, sg * (pw - 0.1), pe), V(porch_len + 0.1, sg * (pw - 0.1), pe), 0.1, 0.09, 8, BARK,
                T=Tp)
            lash(P, V(porch_len - 0.25, sg * (pw - 0.1), pe), V(0, 0, 1), 0.12, 3, Tp)
            rock(P, (porch_len - 0.25, sg * (pw - 0.1), 0.08), (0.45, 0.45, 0.22), seed + 20 + sg, T=Tp)
        gable_roof(P, x0, porch_len + 0.35, pw, pe, pr, 0.35, seed + 9, T=Tp, horns=(False, True),
                   courses=4, th=0.12)
        gable_end(P, porch_len + 0.3, pw - 0.1, pe + 0.05, pr, 1, False, Tp, open_frame=True)


def gable_roof(P, x0, x1, half_w, wall_top, ridge_z, oh, seed, T=None, horns=(True, True), courses=None,
               th=0.13, ridge=True):
    """Two thatched slopes between x0 and x1, ridge along x, roped ridge roll and crossed barge poles."""
    Tg = xf((x0 + x1) / 2, 0, 0, 0, T)
    Lh = (x1 - x0) / 2
    We = half_w + oh
    sag = 0.08
    sw = half_w / We
    ze = ridge_z - (ridge_z - (wall_top + 0.08) - sag * math.sin(PI * sw)) / sw
    slant = math.hypot(We, ridge_z - ze)
    nc = courses or max(4, int(slant / 0.5))
    n = max(8, int(2 * Lh / 0.13) + 1)
    for sgn in (-1, 1):
        thatch(P, gable_ring(Lh, We, ze, ridge_z, sgn, n, sag), 0.035, 1.0, nc, th, False, seed + sgn, T=Tg)
    if ridge:
        cyl(P, V(-Lh - 0.05, 0, ridge_z + 0.06), V(Lh + 0.05, 0, ridge_z + 0.06), 0.19, 0.19, 10, THATCH,
            T=Tg)
        k = int(2 * Lh / 0.7)
        for i in range(k + 1):
            x = -Lh + 0.2 + (2 * Lh - 0.4) * i / max(k, 1)
            torus(P, V(x, 0, ridge_z + 0.06), V(1, 0, 0), 0.19, 0.028, 10, 4, ROPE, Tg)
    for end, on in zip((-1, 1), horns):
        if not on:
            continue
        x = end * (Lh + 0.06)
        for sgn in (-1, 1):
            a = V(x, sgn * We, ze - 0.05)
            b = V(x, 0, ridge_z + 0.1)
            d = (b - a).normalized()
            cyl(P, a, b + d * 0.75, 0.065, 0.05, 6, BARK, T=Tg)
        lash(P, V(x, 0, ridge_z + 0.12), V(1, 0, 0), 0.07, 3, Tg)
    return ze


def rect_pts(Lh, Wh, step=0.5):
    pts = []
    corners = [(-Lh, -Wh), (Lh, -Wh), (Lh, Wh), (-Lh, Wh)]
    for i in range(4):
        a, b = corners[i], corners[(i + 1) % 4]
        L = math.hypot(b[0] - a[0], b[1] - a[1])
        n = max(1, int(round(L / step)))
        for j in range(n):
            pts.append((a[0] + (b[0] - a[0]) * j / n, a[1] + (b[1] - a[1]) * j / n))
    return pts


def gable_end(P, x, half_w, wall_top, ridge_z, sg, vent=True, T=None, open_frame=False):
    """Daub gable triangle at x (sg: the side it faces), with a glowing smoke vent at its peak;
    open_frame gives only a tie beam and a king post (porches)."""
    a, b, c = V(x, -half_w, wall_top - 0.02), V(x, half_w, wall_top - 0.02), V(x, 0, ridge_z - 0.12)
    if open_frame:
        cyl(P, a + V(0, -0.15, 0), b + V(0, 0.15, 0), 0.09, 0.085, 7, BARK, T=T)
        cyl(P, (a + b) * 0.5, c, 0.07, 0.06, 6, BARK, T=T)
        return
    d = V(-sg * 0.2, 0, 0)
    f_out = (0, 1, 2) if sg > 0 else (2, 1, 0)
    f_in = (2, 1, 0) if sg > 0 else (0, 1, 2)
    P.add([a, b, c], [f_out], DAUB, None, False, T)
    P.add([a + d, b + d, c + d], [f_in], DAUB, None, False, T)
    if vent:
        h = ridge_z - wall_top
        e = V(sg * 0.02, 0, 0)
        va = V(x, -0.22, ridge_z - 0.2 - 0.3 * h) + e
        vb = V(x, 0.22, ridge_z - 0.2 - 0.3 * h) + e
        vc = V(x, 0, ridge_z - 0.25) + e
        P.add([va, vb, vc], [f_out], GLOW, None, False, T)


def gable_hut(P, cx, cy, yaw, Lh, Wh, wall_h, ridge_z, seed, z0=0.0, T=None, door=True, oh=0.5, ohx=0.45,
              plinth=False, posts=True):
    """Rectangular hut: daub walls on posts, door in the -y side, gabled thatch."""
    Tl = xf(cx, cy, z0, yaw, T)
    rect = rect_pts(Lh, Wh, 0.5)
    gaps = [(0.0, -Wh, 0.62)] if door else []
    if plinth:
        stone_course(P, rect, 0.0, 0.38, gaps, seed, out=0.06, T=Tl)
    wall(P, rect, 0.0, wall_h, 0.22, DAUB, gaps, seed, T=Tl)
    if door:
        doorway(P, (0.0, -Wh), -PI / 2, 0.95, min(1.65, wall_h - 0.25), 0.22, 0.0, seed, Tl)
    if posts:
        for sx in (-1, 1):
            for sy in (-1, 1):
                cyl(P, V(sx * (Lh + 0.04), sy * (Wh + 0.04), -0.05), V(sx * (Lh + 0.04), sy * (Wh + 0.04),
                    wall_h + 0.1), 0.14, 0.13, 8, BARK, seed=seed + sx + 3 * sy, T=Tl)
    for sg in (-1, 1):
        gable_end(P, sg * Lh, Wh, wall_h, ridge_z, sg, True, Tl)
    gable_roof(P, -Lh - ohx, Lh + ohx, Wh, wall_h, ridge_z, oh, seed, Tl)


def hurdle(P, pts, height, seed, T=None, spacing=0.42, rods=7):
    """Woven wattle fence: stakes with hazel rods weaving in and out."""
    rng = random.Random(seed)
    stakes = []
    for i in range(len(pts) - 1):
        a, b = Vector((*pts[i], 0)), Vector((*pts[i + 1], 0))
        d = b - a
        L = d.length
        t = d / L
        nrm = Vector((t.y, -t.x, 0))
        n = max(1, int(round(L / spacing)))
        for j in range(n + (1 if i == len(pts) - 2 else 0)):
            stakes.append((a + d * (j / n), nrm))
    for p, _ in stakes:
        top = height + rng.uniform(0.05, 0.22)
        cyl(P, p + V(0, 0, -0.05), p + V(rng.uniform(-0.03, 0.03), rng.uniform(-0.03, 0.03), top),
            0.045, 0.035, 6, BARK, caps=True, seed=rng.randrange(999), T=T)
    for j in range(rods):
        z = 0.15 + (height - 0.2) * j / (rods - 1)
        path = []
        for i, (p, nrm) in enumerate(stakes):
            sgn = 1 if (i + j) % 2 else -1
            path.append(p + nrm * (0.055 * sgn) + V(0, 0, z + rng.uniform(-0.02, 0.02)))
            if i + 1 < len(stakes):
                q = (p + stakes[i + 1][0]) * 0.5
                path.append(q + V(0, 0, z))
        tube(P, path, 0.03, 4, BARK, T)


def rack(P, c, yaw, length, height, seed, T=None, hides=2, sheaves=3, fish=False):
    """A-frame drying rack with hides over the bar and bundles hanging under it."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    for x in (-length / 2, length / 2):
        for sg in (-1, 1):
            cyl(P, V(x, sg * 0.75, -0.05), V(x, -sg * 0.12, height + 0.3), 0.06, 0.05, 6, BARK,
                seed=rng.randrange(99), T=Tl)
        lash(P, V(x, 0, height), V(1, 0, 0), 0.07, 3, Tl)
    cyl(P, V(-length / 2 - 0.3, 0, height + 0.05), V(length / 2 + 0.3, 0, height + 0.05), 0.055, 0.05, 6, BARK,
        T=Tl)
    for i in range(hides):
        xc = -length / 2 + length * (i + 0.5) / hides + rng.uniform(-0.15, 0.15)
        w = rng.uniform(0.9, 1.2)
        rows = []
        for a in range(7):
            u = -1 + 2 * a / 6
            row = []
            for b in range(5):
                x = xc - w / 2 + w * b / 4
                drop = abs(u) ** 1.25 * rng.uniform(1.0, 1.2)
                y = u * 0.42 + 0.03 * math.sin(b * 2.1 + a)
                z = height + 0.1 - drop * 1.05 + 0.04 * math.sin(a * 1.7 + b)
                row.append(V(x, y, z))
            rows.append(row)
        sheet(P, rows, HIDE, True, Tl)
    for i in range(sheaves):
        x = -length / 2 + 0.3 + (length - 0.6) * (i + 0.5) / sheaves
        if hides and abs(((x + length / 2) / length * hides) % 1 - 0.5) < 0.35:
            continue
        tube(P, [V(x, 0, height), V(x, 0, height - 0.3)], 0.012, 4, ROPE, Tl)
        if fish:
            for f in range(3):
                rock(P, (x + 0.12 * (f - 1), 0, height - 0.55), (0.09, 0.05, 0.42), seed + 50 + i * 3 + f,
                     n=2, rnd=0.85, amp=0.05, yaw=0.0, mat=HIDE, T=Tl, flat=0.6)
        else:
            cyl(P, V(x, 0, height - 0.25), V(x, 0, height - 1.0), 0.07, 0.17, 8, THATCH, T=Tl)
            torus(P, V(x, 0, height - 0.38), V(0, 0, 1), 0.09, 0.02, 8, 4, ROPE, Tl)


def woodpile(P, c, yaw, length, layers, seed, T=None):
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    for i in range(layers):
        n = layers + 2 - i
        for j in range(n):
            r = rng.uniform(0.09, 0.13)
            y = (j - (n - 1) / 2) * 0.25
            z = 0.12 + i * 0.205
            dx = rng.uniform(-0.15, 0.15)
            cyl(P, V(-length / 2 + dx, y, z), V(length / 2 + dx, y + rng.uniform(-0.05, 0.05), z), r, r * 0.95, 7,
                BARK, caps=True, cap_mat=WOOD, seed=rng.randrange(999), T=Tl)
    for sg in (-1, 1):
        cyl(P, V(sg * length * 0.3, -(layers + 2) * 0.14, -0.05), V(sg * length * 0.3, -(layers + 2) * 0.14,
            layers * 0.22 + 0.1), 0.05, 0.04, 6, BARK, T=Tl)
        cyl(P, V(sg * length * 0.3, (layers + 2) * 0.14, -0.05), V(sg * length * 0.3, (layers + 2) * 0.14,
            layers * 0.22 + 0.1), 0.05, 0.04, 6, BARK, T=Tl)


def hearth(P, c, seed, T=None, r=0.62, tripod=True):
    """Ring of stones round glowing embers, charred logs, a pot hung from a lashed tripod."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, 0.0, T)
    for k in range(11):
        a = 2 * PI * k / 11 + rng.uniform(-0.1, 0.1)
        rock(P, (r * math.cos(a), r * math.sin(a), 0.1), (0.32, 0.26, 0.24), seed + k, n=2, yaw=a, T=Tl)
    N = 12
    ring_pts = [V(r * 0.78 * math.cos(2 * PI * k / N), r * 0.78 * math.sin(2 * PI * k / N), 0.05) for k in range(N)]
    P.add(ring_pts + [V(0, 0, 0.16)], [(k, (k + 1) % N, N) for k in range(N)], GLOW, None, True, Tl)
    for k in range(4):
        a = 2 * PI * k / 4 + rng.uniform(-0.3, 0.3)
        cyl(P, V(r * 0.95 * math.cos(a), r * 0.95 * math.sin(a), 0.1), V(0.1 * math.cos(a), 0.1 * math.sin(a), 0.3),
            0.07, 0.05, 6, CHAR, T=Tl)
    if tripod:
        top = V(0, 0, 1.75)
        for k in range(3):
            a = 2 * PI * k / 3 + 0.4
            foot = V(1.05 * math.cos(a), 1.05 * math.sin(a), -0.05)
            d = (top - foot).normalized()
            cyl(P, foot, top + d * 0.3, 0.04, 0.035, 6, BARK, T=Tl)
        lash(P, top, V(0, 0, 1), 0.07, 3, Tl)
        tube(P, [top, V(0, 0, 0.95)], 0.012, 4, ROPE, Tl)
        rock(P, (0, 0, 0.72), (0.5, 0.5, 0.42), seed + 99, n=3, rnd=0.92, amp=0.03, mat=CLAY, flat=0.5, T=Tl)


def ladder(P, p0, p1, width=0.55, T=None, step=0.33):
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    side = Vector((d.y, -d.x, 0)).normalized() * (width / 2)
    for sg in (-1, 1):
        cyl(P, p0 + side * sg, p1 + side * sg + d.normalized() * 0.5, 0.055, 0.05, 6, BARK, T=T)
    n = int(d.length / step)
    for i in range(1, n + 1):
        q = p0 + d * (i / (n + 0.5))
        cyl(P, q - side * 1.2, q + side * 1.2, 0.035, 0.035, 6, WOOD, T=T)


def granary(P, c, yaw, seed, T=None, R=1.2):
    """Raised store on mushroom staddle stones, round and thatched, with a plank door."""
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    for sx in (-1, 1):
        for sy in (-1, 1):
            p = (sx * R * 0.62, sy * R * 0.62)
            rock(P, (p[0], p[1], 0.28), (0.26, 0.26, 0.62), seed + sx + 2 * sy, n=2, rnd=0.6, T=Tl)
            rock(P, (p[0], p[1], 0.64), (0.6, 0.6, 0.15), seed + 5 + sx + 2 * sy, n=2, rnd=0.7, amp=0.06, T=Tl,
                 flat=0.5)
    for j in range(9):
        y = -R - 0.05 + (2 * R + 0.1) * (j + 0.5) / 9
        box(P, (0, y, 0.76), (2 * R + 0.3, (2 * R + 0.1) / 9 - 0.02, 0.1), WOOD, 0.0, Tl)
    roundhouse(P, 0, 0, R, 1.25, 1.25 + R * 1.35 + 0.5, -PI / 2, seed + 1, z0=0.8, plinth=False, door_w=0.6,
               door_h=0.85, oh=0.45, T=Tl, inside=WOOD, N=20, porch=False)
    cyl(P, V(0, -R - 1.1, 0.0), V(0, -R - 0.2, 1.0), 0.1, 0.09, 7, BARK, T=Tl)
    for i in range(3):
        q = V(0, -R - 1.1, 0.0).lerp(V(0, -R - 0.2, 1.0), (i + 1) / 4)
        torus(P, q, V(0, 0.9, 1.0), 0.1, 0.02, 8, 4, WOOD, Tl)


# ---- household clutter ------------------------------------------------------
def lathe(P, c, prof, segs, mat, T=None, yaw=0.0, closed_top=False):
    """A turned shape: prof is a list of (radius, z) from the foot upwards (pots, querns, baskets)."""
    verts = []
    for r, z in prof:
        for k in range(segs):
            a = 2 * PI * k / segs + yaw
            verts.append(V(c[0] + r * math.cos(a), c[1] + r * math.sin(a), c[2] + z))
    faces, uvs = [], []
    vacc = [0.0]
    for i in range(1, len(prof)):
        vacc.append(vacc[-1] + math.hypot(prof[i][0] - prof[i - 1][0], prof[i][1] - prof[i - 1][1]))
    circ = 2 * PI * max(r for r, _ in prof)
    for i in range(len(prof) - 1):
        for k in range(segs):
            k1 = (k + 1) % segs
            faces.append((i * segs + k, i * segs + k1, (i + 1) * segs + k1, (i + 1) * segs + k))
            uvs.append([(circ * k / segs, vacc[i]), (circ * (k + 1) / segs, vacc[i]),
                        (circ * (k + 1) / segs, vacc[i + 1]), (circ * k / segs, vacc[i + 1])])
    P.add(verts, faces, mat, uvs, True, T)
    P.faces.append((tuple(len(P.verts) - len(verts) + k for k in reversed(range(segs))), mat, None, False))


def pot(P, c, h, seed, T=None, mat=CLAY, lid=False):
    """Hand-built clay vessel: foot, belly, shoulder, neck, everted rim, hollow mouth."""
    rng = random.Random(seed)
    b = rng.uniform(0.32, 0.45)
    prof = [(0.0, 0.0), (b * 0.45 * h, 0.0), (b * 0.8 * h, 0.12 * h), (b * h, 0.4 * h),
            (b * 0.92 * h, 0.66 * h), (b * 0.62 * h, 0.84 * h), (b * 0.55 * h, 0.92 * h),
            (b * 0.66 * h, 1.0 * h), (b * 0.58 * h, 1.0 * h), (b * 0.5 * h, 0.9 * h), (b * 0.6 * h, 0.55 * h)]
    lathe(P, c, prof, 14, mat, T)
    # incised cord band
    torus(P, V(c[0], c[1], c[2] + 0.62 * h), V(0, 0, 1), b * 0.95 * h, 0.008 + 0.01 * h, 14, 3, mat, T)
    if lid:
        lathe(P, (c[0], c[1], c[2] + 0.97 * h), [(0, 0), (b * 0.7 * h, 0), (b * 0.5 * h, 0.06 * h),
                                                  (0.03, 0.1 * h)], 12, WOOD, T)


def basket(P, c, r, h, T=None):
    prof = [(0.0, 0.0), (r * 0.75, 0.0), (r, h * 0.6), (r * 1.05, h), (r * 0.95, h), (r * 0.9, h * 0.4)]
    lathe(P, c, prof, 16, BARK, T)
    for i in range(4):
        z = h * (0.2 + 0.25 * i)
        torus(P, V(c[0], c[1], c[2] + z), V(0, 0, 1), r * (0.8 + 0.2 * min(1, z / (0.6 * h))), 0.015, 16, 3, ROPE, T)
    torus(P, V(c[0], c[1], c[2] + h), V(0, 0, 1), r * 1.03, 0.025, 16, 4, ROPE, T)


def quern(P, c, seed, T=None):
    rng = random.Random(seed)
    rock(P, (c[0], c[1], 0.13), (0.95, 0.75, 0.3), seed, n=3, rnd=0.5, amp=0.08, T=T)
    lathe(P, (c[0], c[1], 0.26), [(0.0, 0.0), (0.3, 0.0), (0.3, 0.14), (0.24, 0.2), (0.06, 0.2), (0.05, 0.12),
                                  (0.0, 0.12)], 14, STONE, T)
    a = rng.uniform(0, 2 * PI)
    cyl(P, V(c[0] + 0.22 * math.cos(a), c[1] + 0.22 * math.sin(a), 0.38), V(c[0] + 0.22 * math.cos(a),
        c[1] + 0.22 * math.sin(a), 0.62), 0.025, 0.022, 6, WOOD, T=T)


def chopping_block(P, c, seed, T=None):
    rng = random.Random(seed)
    cyl(P, V(c[0], c[1], 0.0), V(c[0], c[1], 0.5), 0.26, 0.25, 10, BARK, cap_mat=WOOD, T=T)
    a = rng.uniform(0, 2 * PI)
    d = V(math.cos(a), math.sin(a), 0)
    head = V(c[0], c[1], 0.56) + d * 0.05
    cyl(P, head, head + d * 0.6 + V(0, 0, 0.32), 0.022, 0.02, 6, WOOD, T=T)
    rock(P, (head.x, head.y, head.z), (0.18, 0.06, 0.12), seed + 1, n=2, rnd=0.3, amp=0.05, yaw=a, T=T)
    for i in range(5):
        b = rng.uniform(0, 2 * PI)
        p = V(c[0], c[1], 0) + V(math.cos(b), math.sin(b), 0) * rng.uniform(0.45, 0.9)
        e = V(math.cos(b + 1.3), math.sin(b + 1.3), 0) * 0.22
        cyl(P, p - e + V(0, 0, 0.05), p + e + V(0, 0, 0.05), 0.05, 0.045, 6, BARK, cap_mat=WOOD, T=T)


def kindling(P, c, yaw, seed, T=None, n=14, L=1.3):
    """A bundle of sticks bound with two ropes, lying on the ground."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    for i in range(n):
        a = 2 * PI * i / n
        r = 0.09 * math.sqrt((i % 5) / 4 + 0.2)
        y, z = r * math.cos(a), 0.13 + r * math.sin(a)
        cyl(P, V(-L / 2 + rng.uniform(-0.1, 0.1), y, z), V(L / 2 + rng.uniform(-0.1, 0.1), y * 1.1, z),
            0.018, 0.016, 5, BARK, T=Tl)
    for x in (-L * 0.25, L * 0.25):
        torus(P, V(x, 0, 0.13), V(1, 0, 0), 0.11, 0.015, 10, 3, ROPE, Tl)


def stook(P, c, seed, T=None, n=7):
    """Sheaves of grain leant together in a stook."""
    rng = random.Random(seed)
    for i in range(n):
        a = 2 * PI * i / n + rng.uniform(-0.2, 0.2)
        d = V(math.cos(a), math.sin(a), 0)
        foot = V(c[0], c[1], 0) + d * 0.32
        top = V(c[0], c[1], 1.15) + d * 0.04
        cyl(P, foot, top, 0.13, 0.07, 8, THATCH, caps=True, T=T)
        cyl(P, top - (top - foot).normalized() * 0.05, top + (top - foot).normalized() * 0.28, 0.08, 0.14, 8,
            THATCH, T=T)
        torus(P, foot.lerp(top, 0.62), (top - foot), 0.085, 0.015, 8, 3, ROPE, T)


def haystack(P, c, r, h, seed, T=None):
    """Round hay rick round a pole, thatched cap, roped and weighted with stones."""
    c = (c[0], c[1], 0.0)
    prof = [(r * 0.9, 0.0), (r, h * 0.25), (r * 1.02, h * 0.55), (r * 0.85, h * 0.75), (r * 0.45, h * 0.92),
            (0.12, h), (0.0, h + 0.05)]
    lathe(P, c, prof, 36, THATCH, T)
    cyl(P, V(c[0], c[1], h - 0.2), V(c[0], c[1], h + 0.9), 0.06, 0.05, 6, BARK, T=T)
    for i in range(8):
        a = 2 * PI * i / 8
        pts = [V(c[0] + (pr + 0.03) * math.cos(a), c[1] + (pr + 0.03) * math.sin(a), c[2] + z)
               for pr, z in reversed(prof[1:-1])]
        tube(P, pts, 0.018, 4, ROPE, T)
        e = pts[-1]
        rock(P, (e.x * 1.0, e.y, e.z - 0.15), (0.22, 0.2, 0.24), seed + i, n=2, T=T)


def hide_frame(P, c, yaw, seed, T=None, w=1.5, h=1.7):
    """A hide laced into a lashed pole frame, propped up to dry."""
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    lean = 0.35
    def fp(x, z):
        return V(x, z * math.sin(lean), z * math.cos(lean))
    for x in (-w / 2, w / 2):
        cyl(P, fp(x, -0.1), fp(x, h + 0.2), 0.04, 0.035, 6, BARK, T=Tl)
    for z in (0.15, h):
        cyl(P, fp(-w / 2 - 0.15, z), fp(w / 2 + 0.15, z), 0.035, 0.03, 6, BARK, T=Tl)
        for x in (-w / 2, w / 2):
            lash(P, fp(x, z), V(1, 0, 0), 0.04, 2, Tl)
    cyl(P, V(0, 0.0, 0.0), fp(0, h * 0.8) + V(0, 0.05, 0), 0.03, 0.03, 6, BARK, T=Tl)
    rows = []
    for i in range(6):
        z = 0.3 + (h - 0.45) * i / 5
        row = []
        for j in range(6):
            x = (-w / 2 + 0.15) + (w - 0.3) * j / 5
            x *= 0.85 + 0.15 * math.sin(i * 1.3)
            row.append(fp(x, z) + V(0, -0.02 * math.sin(j + i), 0))
        rows.append(row)
    sheet(P, rows, HIDE, True, Tl)
    for i in range(6):
        z = 0.3 + (h - 0.45) * i / 5
        for x in (-w / 2, w / 2):
            tube(P, [fp(x, z), fp(x * 0.82, z)], 0.008, 3, ROPE, Tl)


def loom(P, c, yaw, seed, T=None, w=1.4, h=2.0):
    """Warp-weighted loom leant against a wall: cloth at the top, warp threads, clay weights."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    lean = 0.18
    def fp(x, z):
        return V(x, z * math.sin(lean), z * math.cos(lean))
    for x in (-w / 2 - 0.1, w / 2 + 0.1):
        cyl(P, fp(x, -0.05), fp(x, h + 0.25), 0.05, 0.045, 6, BARK, T=Tl)
    cyl(P, fp(-w / 2 - 0.3, h), fp(w / 2 + 0.3, h), 0.05, 0.05, 8, WOOD, T=Tl)
    cyl(P, fp(-w / 2 - 0.15, h * 0.55), fp(w / 2 + 0.15, h * 0.55), 0.025, 0.025, 6, WOOD, T=Tl)
    cloth_b = h - 0.55
    rows = [[fp(-w / 2 + w * j / 4, z) + V(0, -0.01, 0) for j in range(5)] for z in (h - 0.05, cloth_b)]
    sheet(P, rows, DAUB, True, Tl)
    n = 26
    for i in range(n):
        x = -w / 2 + w * (i + 0.5) / n
        zb = 0.32 + rng.uniform(-0.04, 0.04)
        tube(P, [fp(x, cloth_b), fp(x * 0.97, zb)], 0.005, 3, ROPE, Tl)
        if i % 2 == 0:
            q = fp(x, zb - 0.07)
            torus(P, q, V(0, 1, 0), 0.045, 0.028, 8, 4, CLAY, Tl)


def yard_clutter(P, c, yaw, seed, T=None, big=True):
    """Pots, a basket, a quern, a block with its axe and some kindling, grouped by a door."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, yaw, T)
    for i in range(rng.randint(3, 5)):
        pot(P, (rng.uniform(-0.6, 0.2), rng.uniform(-0.3, 0.3), 0.0), rng.uniform(0.3, 0.6), seed + i, Tl,
            lid=rng.random() < 0.3)
    basket(P, (0.6, 0.3, 0.0), 0.24, 0.32, Tl)
    if big:
        quern(P, (1.3, -0.4), seed + 11, Tl)
        chopping_block(P, (-1.6, 0.5), seed + 12, Tl)
        kindling(P, (0.3, 1.0), 0.2, seed + 13, Tl)


def wattle_patch(P, R, a0, a1, z0, z1, seed, T=None):
    """Where the daub has fallen away: the woven hazel of the wall shows, stakes and rods."""
    rng = random.Random(seed)
    n = max(3, int(R * (a1 - a0) / 0.28))
    stakes = [a0 + (a1 - a0) * i / (n - 1) for i in range(n)]
    for a in stakes:
        p = V(R * math.cos(a), R * math.sin(a), 0) * 1.0
        cyl(P, p + V(0, 0, z0 - 0.05), p + V(0, 0, z1 + 0.05), 0.035, 0.03, 5, BARK, caps=False, T=T)
    rods = int((z1 - z0) / 0.09)
    for j in range(rods):
        z = z0 + (z1 - z0) * (j + 0.5) / rods
        pts = []
        for i, a in enumerate(stakes):
            rr = R + 0.045 * (1 if (i + j) % 2 else -1) + 0.012
            pts.append(V(rr * math.cos(a), rr * math.sin(a), z + rng.uniform(-0.01, 0.01)))
            if i + 1 < len(stakes):
                am = (a + stakes[i + 1]) / 2
                pts.append(V((R + 0.012) * math.cos(am), (R + 0.012) * math.sin(am), z))
        tube(P, pts, 0.022, 4, BARK, T)


def pebbles(P, pts2d, n, seed, T=None):
    rng = random.Random(seed)
    xs = [p[0] for p in pts2d]
    ys = [p[1] for p in pts2d]
    for i in range(n):
        x = rng.uniform(min(xs), max(xs)) * 0.9
        y = rng.uniform(min(ys), max(ys)) * 0.9
        s = rng.uniform(0.08, 0.22)
        rock(P, (x, y, s * 0.2), (s * 1.3, s, s * 0.6), seed * 1000 + i, n=1, rnd=0.7, T=T)


def tufts(P, spots, seed, T=None, blades=7, h=0.35, mat=TURF, zf=None):
    """Grass or reed tufts: thin blades fanning from each spot (x, y)."""
    rng = random.Random(seed)
    verts, faces = [], []
    for (x, y) in spots:
        z0 = zf(x, y) if zf else 0.0
        hh = h * rng.uniform(0.6, 1.3)
        for i in range(blades):
            a = rng.uniform(0, 2 * PI)
            lean = rng.uniform(0.15, 0.6)
            w = 0.025 * rng.uniform(0.7, 1.3)
            d = V(math.cos(a), math.sin(a), 0)
            sd = V(-d.y, d.x, 0) * w
            base = V(x, y, z0) + d * rng.uniform(0, 0.05)
            mid = base + d * (hh * lean * 0.4) + V(0, 0, hh * 0.6)
            tip = base + d * (hh * lean) + V(0, 0, hh)
            b0 = len(verts)
            verts += [base - sd, base + sd, mid + sd * 0.6, mid - sd * 0.6, tip]
            faces += [(b0, b0 + 1, b0 + 2, b0 + 3), (b0 + 3, b0 + 2, b0 + 4)]
    P.add(verts, faces, mat, None, True, T)


def scatter(rng, n, rmin, rmax, cx=0.0, cy=0.0):
    out = []
    for _ in range(n):
        a = rng.uniform(0, 2 * PI)
        r = math.sqrt(rng.uniform(rmin * rmin, rmax * rmax))
        out.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return out


def palisade(P, a, b, h, seed, T=None, r=0.19, inner=1, rails=True):
    """Pointed logs side by side from a to b, with rails lashed behind them (side inner)."""
    rng = random.Random(seed)
    a, b = Vector((*a, 0)), Vector((*b, 0))
    d = b - a
    L = d.length
    t = d / L
    nrm = Vector((t.y, -t.x, 0)) * inner
    n = max(1, int(L / (2 * r * 0.97)))
    for i in range(n):
        p = a + t * (L * (i + 0.5) / n)
        rr = r * rng.uniform(0.85, 1.1)
        hh = h * rng.uniform(0.93, 1.06)
        lean = Vector((rng.uniform(-0.04, 0.04), rng.uniform(-0.04, 0.04), 0))
        top = p + lean + V(0, 0, hh - 0.5)
        cyl(P, p + V(0, 0, -0.1), top, rr, rr * 0.93, 12, BARK, caps=False, seed=rng.randrange(999), T=T,
            nrings=5, wob=0.05)
        cyl(P, top, top + lean * 0.1 + V(0, 0, rng.uniform(0.45, 0.6)), rr * 0.93, 0.0, 12, WOOD, caps=False, T=T,
            nrings=2)
    if rails:
        for z in (1.0, h - 1.1):
            p0 = a + nrm * (r + 0.1) + V(0, 0, z)
            p1 = b + nrm * (r + 0.1) + V(0, 0, z)
            cyl(P, p0, p1, 0.11, 0.1, 8, BARK, seed=seed, T=T)
            k = max(1, int(L / 1.6))
            for i in range(k + 1):
                lash(P, p0.lerp(p1, (i + 0.5) / (k + 1)), t, 0.11, 2, T)


def watchtower(P, c, half, plat_z, eave_z, apex, seed, T=None, open_side=-1):
    """Four lashed posts, cross bracing, plank platform with wattle breastwork, thatched cone,
    a fire basket on the platform."""
    rng = random.Random(seed)
    Tl = xf(c[0], c[1], 0.0, 0.0, T)
    top_h = half * 0.86
    corners = [(sx, sy) for sx in (-1, 1) for sy in (-1, 1)]

    def post_at(sx, sy, z):
        f = z / eave_z
        hh = half + (top_h - half) * f
        return V(sx * hh, sy * hh, z)
    for sx, sy in corners:
        cyl(P, post_at(sx, sy, -0.1), post_at(sx, sy, eave_z + 0.15), 0.21, 0.17, 9, BARK, nrings=2,
            seed=rng.randrange(999), T=Tl)
    # bracing on each face, two storeys
    faces = [((-1, -1), (1, -1)), ((1, -1), (1, 1)), ((1, 1), (-1, 1)), ((-1, 1), (-1, -1))]
    levels = [(0.5, plat_z * 0.5), (plat_z * 0.5, plat_z - 0.35)]
    for (a, b) in faces:
        for z0, z1 in levels:
            for (pa, pb) in ((post_at(*a, z0), post_at(*b, z1)), (post_at(*b, z0), post_at(*a, z1))):
                cyl(P, pa, pb, 0.085, 0.08, 6, BARK, T=Tl)
            mid = (post_at(*a, (z0 + z1) / 2) + post_at(*b, (z0 + z1) / 2)) * 0.5
            lash(P, mid, (post_at(*b, 0) - post_at(*a, 0)).normalized(), 0.09, 3, Tl)
            for zz in (z0, z1):
                lash(P, post_at(*a, zz), V(0, 0, 1), 0.2, 2, Tl)
        # ring beams
        for z in (plat_z * 0.5, plat_z - 0.15):
            cyl(P, post_at(*a, z), post_at(*b, z), 0.12, 0.12, 8, BARK, T=Tl)
    # platform planks, wider than the posts
    ph = top_h + 0.25 + (half - top_h) * (1 - plat_z / eave_z)
    nplank = 11
    for j in range(nplank):
        y = -ph + 2 * ph * (j + 0.5) / nplank
        box(P, (rng.uniform(-0.05, 0.05), y, plat_z), (2 * ph + rng.uniform(0.1, 0.4), 2 * ph / nplank - 0.025, 0.1),
            WOOD, rng.uniform(-0.02, 0.02), Tl)
    # breastwork: wattle on four sides
    hw = ph - 0.05
    sides = [[(-hw, -hw), (hw, -hw)], [(hw, -hw), (hw, hw)], [(hw, hw), (-hw, hw)], [(-hw, hw), (-hw, -hw)]]
    for i, s in enumerate(sides):
        hurdle(P, s, 1.05, seed + i, xf(0, 0, plat_z + 0.05, 0, Tl), spacing=0.4, rods=6)
    # fire basket
    cyl(P, V(0, 0, plat_z + 0.05), V(0, 0, plat_z + 0.55), 0.08, 0.07, 6, BARK, T=Tl)
    rock(P, (0, 0, plat_z + 0.62), (0.7, 0.7, 0.3), seed + 77, n=3, rnd=0.9, amp=0.04, mat=CLAY, flat=0.3, T=Tl)
    cyl(P, V(0, 0, plat_z + 0.7), V(0, 0, plat_z + 1.25), 0.26, 0.0, 8, GLOW, caps=True, T=Tl)
    # roof
    Re = top_h + 1.0
    ring = cone_ring(Re, eave_z - 0.55, apex, max(48, int(2 * PI * Re / 0.13)), seed, sag=0.06)
    s_top = 0.5 / Re + 0.02
    nc = max(5, int(math.hypot(Re, apex - eave_z) / 0.6))
    thatch(P, ring, s_top, 1.0, nc, 0.14, True, seed, T=Tl)
    topknot(P, ring, s_top, apex, seed, Tl, smoke=True)
    for sr in (0.45,):
        pp, nr, _ = surf(ring, sr, True)
        loop = [p + q * 0.16 for p, q in zip(pp, nr)]
        tube(P, loop + [loop[0]], 0.022, 4, ROPE, Tl)
    return ph


def megalith(P, c, w, d, h, yaw, seed, lean=0.0, T=None):
    """A dressed standing stone, buried a little, leaning a little."""
    rock(P, (c[0], c[1], h * 0.46), (w, d, h), seed, n=9, rnd=0.13, amp=0.085, yaw=yaw, tilt=lean, flat=0.5,
         detail=0.35, T=T)


def bank(P, R, width, height, gap_ang, gap_half, seed, N=120, T=None):
    """Low earthen henge bank in a ring, open at gap_ang."""
    rng = random.Random(seed)
    prof = [(-0.5, 0.0), (-0.3, 0.55), (-0.1, 0.95), (0.1, 1.0), (0.3, 0.6), (0.5, 0.0)]
    a0 = gap_ang + gap_half
    span = 2 * PI - 2 * gap_half
    rows = []
    for i in range(N + 1):
        a = a0 + span * i / N
        taper = min(1.0, i / 4.0, (N - i) / 4.0)
        hh = height * (0.85 + 0.15 * math.sin(a * 5 + 1)) * (0.35 + 0.65 * taper)
        row = []
        for o, z in prof:
            r = R + o * width * (1 + 0.1 * math.sin(a * 7))
            row.append(V(r * math.cos(a), r * math.sin(a), z * hh - 0.03))
        rows.append(row)
    nc = len(prof)
    verts = [p for r in rows for p in r]
    faces = []
    for i in range(N):
        for j in range(nc - 1):
            faces.append((i * nc + j + 1, i * nc + j, (i + 1) * nc + j, (i + 1) * nc + j + 1))
    P.add(verts, faces, TURF, None, True, T)
    for i, sgn in ((0, 1), (N, -1)):
        f = tuple(i * nc + j for j in range(nc))
        P.faces.append((f if sgn < 0 else tuple(reversed(f)), TURF, None, False))


# =============================================================================
# 5. THE MODELS
# =============================================================================
def blob_pts(rx, ry, N, seed, wob=0.05):
    rng = random.Random(seed)
    ph = [rng.uniform(0, 2 * PI) for _ in range(3)]
    out = []
    for k in range(N):
        a = 2 * PI * k / N
        f = 1 + wob * (math.sin(2 * a + ph[0]) + 0.6 * math.sin(3 * a + ph[1]) + 0.3 * math.sin(5 * a + ph[2])) / 1.9
        out.append((rx * f * math.cos(a), ry * f * math.sin(a)))
    return out


def model_roundhouse_cluster():
    M = Part("main")
    pad(M, blob_pts(9.4, 9.4, 48, 1, 0.02), 0.05)
    roundhouse(M, -2.1, 2.3, 4.1, 2.15, 7.3, -PI / 2, 101, porch=True, netting=True)
    roundhouse(M, 5.1, -2.6, 2.7, 1.95, 5.6, -PI / 2 + 0.5, 202)
    roundhouse(M, -5.6, -4.4, 2.15, 1.8, 4.8, -PI / 2 - 0.35, 303)
    hearth(M, (0.9, -4.6), 7)
    woodpile(M, (-7.6, 2.0), PI / 2 + 0.1, 2.0, 3, 8)
    yard_clutter(M, (-0.3, -2.4), 0.2, 9)
    yard_clutter(M, (-4.4, -1.2), -0.5, 10, big=False)
    loom(M, (2.3, 1.2), -1.1, 11)
    haystack(M, (-6.3, 5.7), 1.1, 2.7, 12)
    stook(M, (-1.4, -7.8), 13)
    stook(M, (0.4, -8.4), 14, n=6)
    hide_frame(M, (7.7, 1.0), -1.7, 15)
    kindling(M, (-7.0, -0.6), 0.4, 16)
    pebbles(M, blob_pts(9.0, 9.0, 8, 1), 45, 17)
    tufts(M, scatter(random.Random(18), 320, 7.6, 9.3), 19, h=0.32, zf=lambda x, y: 0.05)
    opt = {}
    G = Part("opt_granary_p60")
    granary(G, (5.4, 5.0), 0.3, 404)
    opt[G.name] = G
    R = Part("opt_rack_p70")
    rack(R, (2.6, -7.6), 0.15, 2.6, 1.7, 505)
    opt[R.name] = R
    F = Part("opt_fence_p80")
    hurdle(F, [(8.9, 1.0), (8.4, 3.8), (7.4, 6.3), (5.6, 8.1), (3.2, 9.0)], 1.0, 606)
    opt[F.name] = F
    return M, opt


def model_longhouse():
    M = Part("main")
    cy = 2.6
    L, Ww = 7.0, 3.6
    T = xf(0, cy, 0, 0)
    pad(M, blob_pts(11.4, 9.7, 56, 2, 0.02), 0.05, mat=EARTH)
    outline = stadium_pts(L, Ww, 14, 9)
    door_front = (0.0, -Ww)
    door_end = (L + Ww, 0.0)
    gaps = [(door_front[0], door_front[1], 0.75), (door_end[0], door_end[1], 0.75)]
    stone_course(M, outline, 0.0, 0.45, gaps, 11, out=0.07, T=T)
    wall(M, outline, 0.0, 2.7, 0.32, DAUB, gaps, 11, T=T)
    doorway(M, door_front, -PI / 2, 1.2, 1.75, 0.32, 0.0, 12, T)
    doorway(M, door_end, 0.0, 1.1, 1.7, 0.32, 0.0, 13, T)
    # wall posts standing proud of the daub
    for i in range(8):
        x = -L + 2 * L * i / 7
        for sg in (-1, 1):
            if sg < 0 and abs(x) < 1.2:
                continue
            cyl(M, V(x, sg * (Ww + 0.06), -0.05), V(x, sg * (Ww + 0.06), 2.75), 0.15, 0.14, 8, BARK, seed=i * 3 + sg,
                T=T)
    # hipped thatch with rounded ends
    oh, ridge = 0.6, 7.7
    W0 = Ww + oh
    sw = Ww / W0
    sag = 0.15
    ze = ridge - (ridge - 2.8 - sag * math.sin(PI * sw)) / sw
    ring = stadium_ring(L, W0, ze, ridge, int(2 * L / 0.13), int(PI * W0 / 0.13), sag=sag)
    slant = math.hypot(W0, ridge - ze)
    s_top = 0.07
    thatch(M, ring, s_top, 1.0, max(8, int(slant / 0.5)), 0.17, True, 14, T=T)
    rt = ring(s_top)[0].z
    cyl(M, V(-L - 0.35, 0, rt + 0.12), V(L + 0.35, 0, rt + 0.12), 0.24, 0.24, 10, THATCH, T=T)
    for i in range(22):
        x = -L - 0.1 + (2 * L + 0.2) * i / 21
        torus(M, V(x, 0, rt + 0.12), V(1, 0, 0), 0.24, 0.03, 10, 4, ROPE, T)
    # smoke vents at both ends of the ridge, under small hoods
    for sg in (-1, 1):
        x = sg * (L + 0.42)
        q = [V(x, -0.34, rt - 0.42), V(x, 0.34, rt - 0.42), V(x, 0.0, rt + 0.02)]
        M.add(q, [(0, 1, 2) if sg > 0 else (2, 1, 0)], GLOW, None, False, T)
        for side in (-1, 1):
            a = V(x - sg * 0.1, side * 0.75, rt - 0.55)
            b = V(x + sg * 0.25, 0, rt + 0.35)
            cyl(M, a, b + (b - a).normalized() * 0.55, 0.06, 0.05, 6, BARK, T=T)
    # sway ropes along the slopes
    for sr in (0.4, 0.72):
        pp, nr, _ = surf(ring, sr, True)
        loop = [p + q * 0.18 for p, q in zip(pp, nr)]
        tube(M, loop + [loop[0]], 0.024, 4, ROPE, T)
    hearth(M, (2.8, -6.4), 15)
    woodpile(M, (-9.3, -2.2), PI / 2, 2.2, 3, 16)
    woodpile(M, (6.5, 0.9 - 2.6 + 2.6 - 4.15), 0.0, 2.6, 4, 21)
    yard_clutter(M, (-2.6, -5.0), 0.1, 22)
    yard_clutter(M, (4.4, -5.2), -0.3, 23, big=False)
    loom(M, (-4.6, -1.35), PI, 24)
    haystack(M, (-8.4, -7.0), 1.0, 2.6, 25)
    stook(M, (5.6, -8.1), 26)
    stook(M, (7.4, -8.4), 27, n=6)
    hide_frame(M, (9.9, -1.8), PI / 2 + 0.2, 28)
    kindling(M, (0.8, -3.2), 0.1, 29)
    pebbles(M, blob_pts(11.0, 9.3, 8, 2), 55, 30)
    tufts(M, [(x * 11.0 / 9.3, y) for x, y in scatter(random.Random(31), 380, 7.8, 9.3)], 32, h=0.32,
          zf=lambda x, y: 0.05)
    opt = {}
    F = Part("opt_yard_fence_p70")
    hurdle(F, [(-10.6, -3.6), (-10.3, -9.2), (-2.2, -9.6)], 1.05, 17)
    hurdle(F, [(2.2, -9.6), (10.3, -9.2), (10.6, -3.0)], 1.05, 18)
    for sg in (-1, 1):
        cyl(F, V(sg * 2.2, -9.6, -0.1), V(sg * 2.2, -9.6, 1.6), 0.13, 0.11, 8, BARK)
    opt[F.name] = F
    R = Part("opt_rack_p60")
    rack(R, (-5.0, -6.8), 0.05, 3.0, 1.75, 19)
    opt[R.name] = R
    G = Part("opt_granary_p40")
    granary(G, (7.6, -6.4), -0.2, 20, R=1.1)
    opt[G.name] = G
    return M, opt


def model_stilt_house():
    M = Part("main")
    rng = random.Random(3)
    PX, PY, PZ = 8.8, 6.2, 2.4
    xs = [-PX + 0.3 + (2 * PX - 0.6) * i / 5 for i in range(6)]
    ys = [-PY + 0.3 + (2 * PY - 0.6) * j / 3 for j in range(4)]
    for x in xs:
        for y in ys:
            top = PZ + (1.25 if (abs(y) > PY - 0.5 and abs(x) > 0) or abs(x) > PX - 0.5 else -0.05)
            cyl(M, V(x + rng.uniform(-0.1, 0.1), y + rng.uniform(-0.1, 0.1), -0.1), V(x, y, top),
                0.19, 0.16, 8, BARK, seed=rng.randrange(999), nrings=2)
            lash(M, V(x, y, PZ - 0.22), V(0, 0, 1), 0.18, 3)
    # stone footings packed around the piles
    for x in xs:
        for y in ys:
            for k in range(3):
                a = rng.uniform(0, 2 * PI)
                rock(M, (x + 0.35 * math.cos(a), y + 0.35 * math.sin(a), 0.1), (0.4, 0.32, 0.26), rng.randrange(1 << 20))
    # joists, diagonal braces
    for y in ys:
        cyl(M, V(-PX - 0.3, y, PZ - 0.2), V(PX + 0.3, y, PZ - 0.2), 0.15, 0.14, 8, BARK, nrings=2)
    for x in (xs[0], xs[-1], xs[2], xs[3]):
        for j in range(3):
            y0, y1 = ys[j], ys[j + 1]
            cyl(M, V(x, y0, 0.4), V(x, y1, PZ - 0.4), 0.08, 0.075, 6, BARK)
    for y in (ys[0], ys[-1]):
        for i in range(0, 5, 2):
            cyl(M, V(xs[i], y, 0.4), V(xs[i + 1], y, PZ - 0.4), 0.08, 0.075, 6, BARK)
    # split-log deck
    n = 58
    for i in range(n):
        x = -PX + 2 * PX * (i + 0.5) / n
        w = 2 * PX / n - 0.02
        box(M, (x, rng.uniform(-0.06, 0.06), PZ + rng.uniform(-0.01, 0.02)), (w, 2 * PY + rng.uniform(-0.2, 0.2), 0.12),
            WOOD, rng.uniform(-0.006, 0.006))
    # railing along the front and sides
    rail_z = PZ + 1.1
    front_y = ys[0]
    for (a, b) in [((-PX + 0.3, front_y), (-1.0, front_y)), ((1.0, front_y), (PX - 0.3, front_y)),
                   ((-PX + 0.3, front_y), (-PX + 0.3, ys[-1])), ((PX - 0.3, front_y), (PX - 0.3, ys[-1]))]:
        cyl(M, V(a[0], a[1], rail_z), V(b[0], b[1], rail_z), 0.07, 0.065, 6, BARK)
    for sg in (-1, 1):
        cyl(M, V(sg * 1.0, front_y, PZ), V(sg * 1.0, front_y, PZ + 1.4), 0.12, 0.11, 7, BARK)
    # wattle screens under the side and back rails
    Td0 = xf(0, 0, PZ + 0.06)
    hurdle(M, [(-PX + 0.3, front_y + 0.2), (-PX + 0.3, ys[-1])], 0.95, 45, Td0, rods=8)
    hurdle(M, [(PX - 0.3, front_y + 0.2), (PX - 0.3, ys[-1])], 0.95, 46, Td0, rods=8)
    hurdle(M, [(-PX + 0.3, PY - 0.15), (PX - 0.3, PY - 0.15)], 0.95, 47, Td0, rods=8)
    # a fishing net hung to dry between two piles, and wicker fish traps below
    nx0, nx1 = xs[3], xs[4]
    for i in range(9):
        x = nx0 + (nx1 - nx0) * i / 8
        tube(M, [V(x, front_y - 0.25, PZ - 0.35 - 0.25 * math.sin(PI * i / 8) * 0)] +
             [V(x, front_y - 0.25 - 0.03 * math.sin(j), PZ - 0.35 - 1.3 * j / 6 - 0.2 * math.sin(PI * i / 8))
              for j in range(1, 7)], 0.008, 3, ROPE)
    for j in range(7):
        z = PZ - 0.35 - 1.3 * j / 6
        tube(M, [V(nx0 + (nx1 - nx0) * i / 8, front_y - 0.25, z - 0.2 * math.sin(PI * i / 8)) for i in range(9)],
             0.008, 3, ROPE)
    for k, (tx, ty) in enumerate([(-6.5, -7.0), (-5.6, -7.4), (2.6, -7.3)]):
        Tt = xf(tx, ty, 0.25, 0.3 * k)
        lathe(M, (0, 0, 0), [(0.0, -0.25), (0.25, -0.25), (0.25, -0.24), (0.2, 0.25), (0.12, 0.7), (0.05, 0.9),
                             (0.0, 0.92)], 16, BARK, T=xf(0, 0, 0, 0, lambda q: Tt(Vector((q.z, q.y, q.x)))))

    # ladder from the shore
    ladder(M, (0, -PY - 2.3, 0.0), (0, -PY + 0.05, PZ + 0.05), 0.6)
    # the two huts
    gable_hut(M, -3.4, 1.2, 0.0, 3.2, 2.6, 2.2, 6.4, 31, z0=PZ + 0.06)
    gable_hut(M, 4.6, 1.6, PI / 2, 2.4, 2.0, 2.0, 5.4, 32, z0=PZ + 0.06)
    Td = xf(0, 0, PZ + 0.06)
    hearth(M, (2.2, -3.5), 33, T=Td, r=0.45, tripod=False)
    yard_clutter(M, (-1.4, -3.4), 0.0, 37, Td, big=False)
    basket(M, (5.6, -4.4, 0.0), 0.3, 0.35, Td)
    basket(M, (6.2, -4.0, 0.0), 0.22, 0.28, Td)
    hide_frame(M, (7.4, -2.0), -PI / 2, 38, Td, w=1.3, h=1.5)
    kindling(M, (3.6, -5.0), 0.05, 39, Td)
    woodpile(M, (-1.0, 0.8), 0.0, 3.0, 4, 40)
    for i in range(3):
        pot(M, (6.0 + 0.5 * i, -7.2 + 0.2 * i, 0.0), 0.5 + 0.1 * i, 41 + i)
    pebbles(M, [(-9, -8), (9, 6)], 40, 44)
    rngr = random.Random(48)
    reeds = [(rngr.uniform(-9.0, 9.0), rngr.uniform(-8.2, -6.6)) for _ in range(90)]
    reeds += [(rngr.uniform(-9.0, 9.0), rngr.uniform(-6.0, 6.0)) for _ in range(120)]
    tufts(M, reeds, 49, blades=9, h=1.2, mat=THATCH)
    for i in range(6):
        y = -2.0 + 0.32 * (i % 3)
        z = 0.16 + 0.3 * (i // 3)
        cyl(M, V(4.0, y + (0.16 if i >= 3 else 0), z), V(7.0, y + (0.16 if i >= 3 else 0), z), 0.16, 0.13, 10,
            THATCH, cap_mat=THATCH)
        for x in (4.6, 6.4):
            torus(M, V(x, y + (0.16 if i >= 3 else 0), z), V(1, 0, 0), 0.16, 0.018, 10, 3, ROPE)
    opt = {}
    R = Part("opt_fish_rack_p70")
    rack(R, (-4.2, -4.4), 0.0, 2.6, 1.6, 34, xf(0, 0, PZ + 0.06), hides=0, sheaves=6, fish=True)
    opt[R.name] = R
    C = Part("opt_canoe_p60")
    Tc = xf(-5.3, -PY - 1.6, 0.0, 0.08)
    rock(C, (0, 0, 0.22), (5.2, 0.75, 0.48), 35, n=4, rnd=0.85, amp=0.03, yaw=0.0, mat=WOOD, flat=0.45, T=Tc)
    rock(C, (0, 0, 0.42), (4.3, 0.5, 0.12), 36, n=3, rnd=0.85, amp=0.02, yaw=0.0, mat=CHAR, flat=0.5, T=Tc)
    cyl(C, V(0.4, 0.5, 0.05), V(2.0, -0.3, 0.6), 0.03, 0.03, 6, WOOD, T=Tc)
    opt[C.name] = C
    return M, opt


def model_enclosure():
    M = Part("main")
    RX, RY = 9.3, 9.1
    outline = blob_pts(RX, RY, 72, 4, 0.025)
    gate = [(0.0, -RY, 1.55)]
    pad(M, blob_pts(RX - 0.3, RY - 0.3, 48, 5, 0.02), 0.04)
    rng = random.Random(41)
    for i, (z, sz) in enumerate([(0.0, 0.7), (0.4, 0.6), (0.75, 0.5), (1.05, 0.4)]):
        shrink = 1 - 0.012 * i
        stone_course(M, [(x * shrink, y * shrink) for x, y in outline], z, sz, gate, 410 + i, out=0.0, step=0.82)
    for sg in (-1, 1):
        megalith(M, (sg * 1.45, -RY + 0.05), 0.75, 0.55, 2.1, rng.uniform(-0.1, 0.1), 420 + sg)
    roundhouse(M, 0.6, 2.4, 3.7, 2.0, 7.0, -PI / 2 - 0.15, 430, netting=True)
    hearth(M, (0.8, -3.6), 431)
    woodpile(M, (-6.2, 3.8), 1.0, 2.0, 3, 432)
    yard_clutter(M, (-2.4, -1.4), 0.3, 437)
    loom(M, (4.1, -0.4), 0.4 + PI, 438)
    haystack(M, (5.4, 5.0), 1.1, 2.7, 439)
    stook(M, (-6.8, 0.6), 440)
    hide_frame(M, (-2.4, -6.3), 0.15, 441)
    kindling(M, (-4.0, 5.6), 0.9, 442)
    pebbles(M, blob_pts(8.4, 8.2, 8, 5), 40, 443)
    tufts(M, scatter(random.Random(444), 420, 7.2, 8.9), 445, h=0.35, zf=lambda x, y: 0.04)
    opt = {}
    G = Part("opt_granary_p75")
    granary(G, (-5.0, -3.0), 0.4, 433)
    opt[G.name] = G
    R = Part("opt_racks_p70")
    rack(R, (5.4, -3.2), 1.25, 2.6, 1.7, 434)
    rack(R, (6.4, 1.6), 1.5, 2.2, 1.6, 435, hides=1, sheaves=3)
    opt[R.name] = R
    Q = Part("opt_gate_p50")
    hurdle(Q, [(-1.0, -RY - 0.6), (0.9, -RY - 1.1)], 1.1, 436, spacing=0.38)
    opt[Q.name] = Q
    return M, opt


def model_stone_circle():
    M = Part("main")
    rng = random.Random(51)
    pad(M, blob_pts(11.9, 11.9, 64, 6, 0.012), 0.035, mat=TURF)
    bank(M, 11.2, 1.8, 0.75, -PI / 2, 0.16, 52)
    R = 8.4
    n = 16
    stones = []
    for i in range(n):
        a = -PI / 2 + 2 * PI * (i + 0.5) / n
        h = rng.uniform(3.7, 4.2)
        stones.append((a, h))
    tops = {}
    for i, (a, h) in enumerate(stones):
        if i == 11:
            continue
        p = (R * math.cos(a), R * math.sin(a))
        megalith(M, p, rng.uniform(1.55, 1.85), rng.uniform(0.85, 1.05), h, a + PI / 2, 600 + i,
                 lean=rng.uniform(-0.04, 0.04))
        tops[i] = h
    for i in range(n):
        j = (i + 1) % n
        if i not in tops or j not in tops:
            continue
        a0, a1 = stones[i][0], stones[j][0]
        mid = (a0 + a1) / 2
        if math.sin(mid) < -0.35:
            continue
        z = min(tops[i], tops[j]) * 0.96 + 0.35
        chord = 2 * R * math.sin(PI / n)
        c = (R * math.cos(mid) * math.cos(PI / n), R * math.sin(mid) * math.cos(PI / n))
        rock(M, (c[0], c[1], z), (chord + 0.5, 0.95, 0.72), 650 + i, n=4, rnd=0.2, amp=0.06, yaw=mid + PI / 2,
             flat=0.5, detail=0.2)
    # fallen stone
    a = stones[11][0]
    rock(M, (R * math.cos(a) * 0.95, R * math.sin(a) * 0.95, 0.35), (4.0, 1.6, 0.85), 670, n=5, rnd=0.22, amp=0.07,
         yaw=a + 0.3, detail=0.25)
    # inner horseshoe of trilithons, opening to the front
    for k, (a, h) in enumerate([(PI / 2, 6.2), (PI / 2 + 0.85, 5.5), (PI / 2 - 0.85, 5.5)]):
        r = 4.4
        cx, cy = r * math.cos(a), r * math.sin(a)
        t = (-math.sin(a), math.cos(a))
        for sg in (-1, 1):
            megalith(M, (cx + t[0] * sg * 0.95, cy + t[1] * sg * 0.95), 1.5, 1.05, h, a + PI / 2, 700 + k * 2 + sg)
        rock(M, (cx, cy, h * 0.96 + 0.4), (3.7, 1.05, 0.8), 720 + k, n=4, rnd=0.2, amp=0.05, yaw=a + PI / 2,
             flat=0.5, detail=0.2)
    # ring of smaller bluestones
    for i in range(19):
        a = -PI / 2 + 2 * PI * (i + 0.5) / 19
        if math.sin(a) < -0.9:
            continue
        r = 6.5
        megalith(M, (r * math.cos(a), r * math.sin(a)), 0.7, 0.5, rng.uniform(1.6, 2.1), a + PI / 2 + rng.uniform(-0.2, 0.2),
                 740 + i, lean=rng.uniform(-0.08, 0.08))
    # altar stone, heel stone at the entrance
    rock(M, (0, 1.6, 0.3), (3.6, 1.0, 0.55), 760, n=4, rnd=0.2, amp=0.05, yaw=0.0, detail=0.2)
    megalith(M, (1.6, -11.1), 1.6, 1.3, 3.4, 0.4, 761, lean=0.12)

    def bank_z(x, y):
        r = math.hypot(x, y)
        return max(0.035, 0.72 * (1 - ((r - 11.2) / 0.95) ** 2))
    rngt = random.Random(763)
    tufts(M, scatter(rngt, 900, 10.3, 12.0), 764, h=0.42, zf=bank_z)
    tufts(M, scatter(rngt, 1100, 0.3, 10.3), 765, h=0.3, zf=lambda x, y: 0.035)
    for i in range(40):
        a = rngt.uniform(0, 2 * PI)
        r = rngt.uniform(2.5, 9.8)
        sz = rngt.uniform(0.2, 0.55)
        rock(M, (r * math.cos(a), r * math.sin(a), sz * 0.15), (sz * 1.4, sz, sz * 0.5), 800 + i, n=2, rnd=0.5)
    opt = {}
    Fp = Part("one_centre_fire_w2")
    hearth(Fp, (0, -1.4), 762, r=0.9, tripod=False)
    opt[Fp.name] = Fp
    D = Part("one_centre_dolmen")
    for k, (x, y, h) in enumerate([(-1.0, -2.0, 1.7), (1.0, -2.1, 1.8), (0.0, -0.7, 1.75)]):
        megalith(D, (x, y), 1.0, 0.6, h, rng.uniform(-0.3, 0.3) + (PI / 2 if k == 2 else 0), 770 + k)
    rock(D, (0, -1.6, 2.05), (3.2, 2.6, 0.6), 775, n=5, rnd=0.3, amp=0.08, yaw=0.2, detail=0.2)
    opt[D.name] = D
    return M, opt


def model_palisade_gate():
    M = Part("main")
    fy = -3.0
    gate_half = 1.6
    th = 3.0
    # palisade wings: along the front, then folding back
    palisade(M, (-10.4, fy), (-th - 1.05, fy), 4.2, 81, inner=-1)
    palisade(M, (th + 1.05, fy), (10.4, fy), 4.2, 82, inner=-1)
    palisade(M, (-10.4, 7.6), (-10.4, fy - 0.2), 4.0, 83, inner=-1)
    palisade(M, (10.4, fy - 0.2), (10.4, 7.6), 4.0, 84, inner=-1)
    # twin towers either side of the gate
    plat = 6.6
    ph = 0
    for sg in (-1, 1):
        ph = watchtower(M, (sg * th, fy + 0.2), 1.35, plat, plat + 2.2, 12.9, 85 + sg, open_side=sg)
    # fighting platform behind the front palisade, on posts, reached by ladders
    for sx in (-1, 1):
        xa, xb = sx * (th + 1.6), sx * 10.0
        n = 6
        for i in range(n + 1):
            x = xa + (xb - xa) * i / n
            cyl(M, V(x, fy + 1.4, -0.05), V(x, fy + 1.4, 3.1), 0.12, 0.11, 8, BARK, nrings=2)
            cyl(M, V(x, fy + 0.3, 2.25), V(x, fy + 1.55, 2.25), 0.09, 0.09, 6, BARK)
            lash(M, V(x, fy + 1.4, 2.25), V(0, 0, 1), 0.12, 3)
        cyl(M, V(xa, fy + 1.4, 3.0), V(xb, fy + 1.4, 3.0), 0.07, 0.07, 6, BARK)
        m = int(abs(xb - xa) / 0.3)
        for i in range(m):
            x = xa + (xb - xa) * (i + 0.5) / m
            box(M, (x, fy + 0.9, 2.36), (abs(xb - xa) / m - 0.03, 1.3, 0.09), WOOD, 0.0)
        ladder(M, (xa + sx * 2.0, fy + 3.2, 0.0), (xa + sx * 2.0, fy + 1.6, 2.4), 0.5)
        for i in range(5):
            x = xa + sx * (3.2 + 0.25 * i)
            cyl(M, V(x, fy + 1.25, 2.38), V(x + 0.15 * sx, fy + 1.5, 4.6), 0.02, 0.02, 5, WOOD)
            rock(M, (x + 0.16 * sx, fy + 1.51, 4.7), (0.07, 0.02, 0.24), 300 + i, n=1, rnd=0.2, amp=0.0, flat=0.6,
                 yaw=0.0)
    # walkway over the gate
    wz = 4.6
    for y in (fy - 0.6, fy + 0.9):
        cyl(M, V(-th, y, wz - 0.15), V(th, y, wz - 0.15), 0.17, 0.16, 8, BARK)
        for sg in (-1, 1):
            lash(M, V(sg * (th - 1.2), y, wz - 0.15), V(1, 0, 0), 0.17, 3)
    for i in range(14):
        x = -th + 1.0 + (2 * th - 2.0) * (i + 0.5) / 14
        box(M, (x, fy + 0.15, wz), ((2 * th - 2.0) / 14 - 0.03, 1.9, 0.1), WOOD, 0.0)
    for y in (fy - 0.75, fy + 1.05):
        hurdle(M, [(-th + 1.1, y), (th - 1.1, y)], 1.0, 87 + int(y), xf(0, 0, wz + 0.05), spacing=0.4, rods=6)
    # gate leaves, opened inwards
    for sg in (-1, 1):
        Tg = xf(sg * gate_half, fy + 0.1, 0.0, (PI / 2 + 0.35) * (1 if sg < 0 else -1) + (0 if sg < 0 else PI))
        for i in range(8):
            x = 0.2 * i + 0.1
            cyl(M, V(x, 0, 0.1), V(x, 0, 3.0 + 0.08 * math.sin(i * 2.3)), 0.1, 0.095, 7, BARK, caps=True,
                cap_mat=WOOD, T=Tg)
        for z in (0.6, 2.4):
            box(M, (0.8, 0.15, z), (1.75, 0.09, 0.22), WOOD, 0.0, Tg)
        box(M, (0.8, 0.16, 1.5), (2.2, 0.08, 0.2), WOOD, 0.95, Tg)
    # gate fires on poles
    for sg in (-1, 1):
        p = V(sg * (gate_half + 0.25), fy - 1.0, 0)
        cyl(M, p + V(0, 0, -0.05), p + V(0, 0, 2.3), 0.07, 0.06, 6, BARK)
        rock(M, (p.x, p.y, 2.4), (0.42, 0.42, 0.22), 90 + sg, n=3, rnd=0.85, amp=0.04, mat=CLAY, flat=0.3)
        cyl(M, p + V(0, 0, 2.45), p + V(0, 0, 2.9), 0.17, 0.0, 8, GLOW)
    # guard hut and stores inside
    roundhouse(M, 6.4, 3.8, 2.4, 1.85, 5.4, -PI / 2 - 0.5, 91)
    woodpile(M, (-7.2, 5.8), 0.0, 2.4, 3, 92)
    yard_clutter(M, (3.8, 1.2), 0.0, 94)
    haystack(M, (-6.8, 1.6), 1.0, 2.5, 95)
    kindling(M, (-4.0, 6.6), 0.0, 96)
    for sg in (-1, 1):
        stook(M, (sg * 7.8, 4.0), 97 + sg, n=6)
    opt = {}
    S = Part("opt_stakes_p60")
    for i in range(16):
        x = -9.6 + 19.2 * (i + 0.5) / 16
        if abs(x) < 2.4:
            continue
        for k, dy in enumerate((-0.15, 0.15)):
            a = V(x + 0.3 * k, fy - 2.2 + dy, 0.0)
            cyl(S, a + V(0, 0, -0.1), a + V(0.2 * (k - 0.5), -1.1, 1.3), 0.08, 0.0, 6, WOOD, caps=False)
        cyl(S, V(x - 0.5, fy - 2.2, 0.3), V(x + 0.8, fy - 2.2, 0.35), 0.07, 0.07, 6, BARK)
    opt[S.name] = S
    R = Part("opt_rack_p50")
    rack(R, (-4.6, 4.2), 0.1, 2.6, 1.7, 93)
    opt[R.name] = R
    return M, opt


MODELS = {
    "prehistoric_roundhouse_cluster": model_roundhouse_cluster,
    "prehistoric_longhouse": model_longhouse,
    "prehistoric_stilt_house": model_stilt_house,
    "prehistoric_enclosure": model_enclosure,
    "prehistoric_stone_circle": model_stone_circle,
    "prehistoric_palisade_gate": model_palisade_gate,
}


# =============================================================================
# 6. MESH, EXPORT, PREVIEW
# =============================================================================
def part_to_object(P, name, mats):
    bm = bmesh.new()
    bv = [bm.verts.new(v) for v in P.verts]
    bm.verts.index_update()
    uvl = bm.loops.layers.uv.new("UVMap")
    for idx, mat, uv, smooth in P.faces:
        if len(set(idx)) < 3:
            continue
        try:
            f = bm.faces.new([bv[i] for i in idx])
        except ValueError:
            continue
        f.material_index = mat
        f.smooth = smooth
        tile = TILE[mat]
        if uv is not None:
            for loop, (u, v) in zip(f.loops, uv):
                loop[uvl].uv = (u / tile, v / tile)
        else:
            f.normal_update()
            n = f.normal
            ax = max(range(3), key=lambda i: abs(n[i]))
            for loop in f.loops:
                co = loop.vert.co
                if ax == 2:
                    u, v = co.x, co.y
                elif ax == 0:
                    u, v = co.y, co.z
                else:
                    u, v = co.x, co.z
                loop[uvl].uv = (u / tile, v / tile)
    mesh = bpy.data.meshes.new(name + "_mesh")
    bm.to_mesh(mesh)
    bm.free()
    for m in mats:
        mesh.materials.append(m)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def render_preview(path, objs, night=False):
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 40
    scene.cycles.use_denoising = True
    scene.cycles.max_bounces = 4
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 960
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.exposure = -3.0 if not night else 0.0
    world = bpy.data.worlds.new("Daylight")
    scene.world = world
    nt = world.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputWorld")
    bg = nt.nodes.new("ShaderNodeBackground")
    sky = nt.nodes.new("ShaderNodeTexSky")
    sky.sky_type = "MULTIPLE_SCATTERING"
    sky.sun_disc = True
    sky.sun_elevation = math.radians(30)
    sky.sun_rotation = math.radians(125)
    bg.inputs["Strength"].default_value = 0.7
    nt.links.new(sky.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])
    col = bpy.data.collections.new("_preview")
    scene.collection.children.link(col)
    gm = bpy.data.meshes.new("_ground")
    gm.from_pydata([(-300, -300, -0.01), (300, -300, -0.01), (300, 300, -0.01), (-300, 300, -0.01)], [], [(0, 1, 2, 3)])
    ground = bpy.data.objects.new("_ground", gm)
    gmat = make_flat("preview_ground", (0.42, 0.40, 0.35), 0.9)
    gm.materials.append(gmat)
    col.objects.link(ground)
    lo = Vector((1e9, 1e9, 1e9))
    hi = -lo
    for o in objs:
        for v in o.data.vertices:
            w = o.matrix_world @ v.co
            lo = Vector((min(lo[i], w[i]) for i in range(3)))
            hi = Vector((max(hi[i], w[i]) for i in range(3)))
    size = hi - lo
    span = max(size.x, size.y, size.z * 1.4)
    target = Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, size.z * 0.33))
    cam_d = bpy.data.cameras.new("_cam")
    cam_d.lens = 35.0
    cam = bpy.data.objects.new("_cam", cam_d)
    col.objects.link(cam)
    scene.camera = cam
    d = span * 1.32
    az = math.radians(-58)
    cam.location = target + Vector((math.cos(az) * d, math.sin(az) * d, d * 0.42))
    cam.rotation_euler = (target - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


def build_one(name, out_dir, tex_dir, preview=True):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = create_materials(tex_dir)
    main, opts = MODELS[name]()
    # centre the footprint on the origin: the game measures it the same on both sides
    parts = [main] + list(opts.values())
    xs = [v.x for p in parts for v in p.verts]
    ys = [v.y for p in parts for v in p.verts]
    off = Vector(((min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, 0.0))
    for p in parts:
        for v in p.verts:
            v -= off
    root = part_to_object(main, name, mats)
    objs = [root]
    tris = sum(len(f[0]) - 2 for f in main.faces)
    for pname, part in opts.items():
        o = part_to_object(part, pname, mats)
        o.parent = root
        objs.append(o)
        tris += sum(len(f[0]) - 2 for f in part.faces)
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = root
    glb = os.path.join(out_dir, name + ".glb")
    bpy.ops.export_scene.gltf(filepath=glb, export_format="GLB", use_selection=True, export_yup=True,
                              export_apply=True)
    print(f"BUILT {name}: {tris} triangles, {os.path.getsize(glb) / 1e6:.1f} MB")
    if preview:
        render_preview(os.path.join(out_dir, f"preview_{name}.png"), objs)


PREFABS = """wxprefab 1
# The landmarks of the prehistoric cities: rarer than the houses, and the stone circle may
# shrink further to fit the common lots.
prefab city:prehistoric_stone_circle
  use city prehistoric
  part prehistoric_stone_circle
  scale 0.65 1.25
  share 70
end

prefab city:prehistoric_palisade_gate
  use city prehistoric
  part prehistoric_palisade_gate
  share 120
end
"""


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not argv:
        print(__doc__)
        return
    out_dir = argv[0]
    preview = "--no-preview" not in argv
    names = [a for a in argv[1:] if not a.startswith("--")] or list(MODELS)
    names = [n if n.startswith("prehistoric_") else "prehistoric_" + n for n in names]
    os.makedirs(out_dir, exist_ok=True)
    tex_dir = os.path.join(out_dir, "_textures")
    generate_textures(tex_dir)
    with open(os.path.join(out_dir, "prehistoric.wxprefab"), "w") as f:
        f.write(PREFABS)
    for n in names:
        build_one(n, out_dir, tex_dir, preview)


if __name__ == "__main__":
    if bpy is None:
        generate_textures(sys.argv[1])
    else:
        main()
