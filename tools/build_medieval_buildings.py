"""Build a set of HD medieval town buildings (12th-15th century Europe) for the city lots.

Every model is generated here, geometry and textures alike:
  - procedural PBR textures with numpy (albedo, roughness, metallic, normal from height):
    coursed limestone ashlar 2048 px, lime plaster, oak timber, beaver-tail clay tiles,
    slate, diamond-leaded glass (1024 px);
  - real geometry for the relief: timber frames, jettied floors and joist ends, window frames
    with mullions and tracery, archivolts, buttresses with set-offs, machicolations and
    crenellations, roof tiles laid as overlapping rows, ridge and hip caps.

Models (front towards -Y, metres, footprint centred on the origin, standing on z=0):
  medieval_townhouses    row of three narrow half-timbered houses with jettied floors
  medieval_guildhall     stone guild hall, arcaded ground floor, stepped gables, wall dormer
  medieval_merchant_house stone merchant house with a corner tower
  medieval_market_hall   covered market hall on oak posts under a great hipped roof
  medieval_keep          donjon with machicolations and corner turrets (landmark)
  medieval_church        gothic church with buttresses, west tower and spire (landmark)

Night: the leaded glass is smooth under a clearcoat, so the game lights the rooms behind it.

Usage:
  blender -b --python tools/build_medieval_buildings.py -- OUT_DIR [model ...] [--no-preview]
"""
import math
import os
import random
import sys

import bmesh
import bpy
import numpy as np
from mathutils import Vector
from mathutils import noise as mnoise
from PIL import Image

X = Vector((1.0, 0.0, 0.0))
Y = Vector((0.0, 1.0, 0.0))
Z = Vector((0.0, 0.0, 1.0))


# =============================================================================
# 1. PROCEDURAL TEXTURES
# =============================================================================
def fft_noise(h, w, beta, rng, aniso=(1.0, 1.0)):
    """Tileable fractal noise, zero mean, unit deviation. aniso stretches it along an axis."""
    white = rng.normal(size=(h, w))
    fy = np.fft.fftfreq(h)[:, None] * aniso[1]
    fx = np.fft.fftfreq(w)[None, :] * aniso[0]
    f = np.sqrt(fx * fx + fy * fy)
    f[0, 0] = 1.0
    spec = np.fft.fft2(white) / (f ** beta)
    spec[0, 0] = 0.0
    n = np.real(np.fft.ifft2(spec))
    return ((n - n.mean()) / (n.std() + 1e-8)).astype(np.float32)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def height_to_normal(h, strength):
    gy, gx = np.gradient(h)
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-8
    rgb = np.stack([nx / norm, ny / norm, nz / norm], axis=-1) * 0.5 + 0.5
    return np.clip(rgb * 255.0, 0, 255).astype(np.uint8)


def half(a):
    """Halve the resolution (2x2 average), to keep the files light where full detail is not needed."""
    return (a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]) * 0.25


def save_set(tex_dir, name, alb, rough, hgt, nstrength, metal=None, detail_div=1):
    """Arrays are built in UV space (row 0 = v 0); images store row 0 at the top.
    detail_div 2 stores roughness and normal at half the albedo's resolution."""
    alb = np.flipud(alb)
    rough = np.flipud(rough)
    hgt = np.flipud(hgt)
    if detail_div == 2:
        rough = half(rough)
        hgt = half(hgt)
        nstrength *= 0.5
    rough = np.round(rough * 64.0) / 64.0
    Image.fromarray(np.clip(alb, 0, 255).astype(np.uint8), "RGB").save(
        os.path.join(tex_dir, f"{name}_albedo.png"), optimize=True)
    Image.fromarray(np.clip(rough * 255.0, 0, 255).astype(np.uint8), "L").save(
        os.path.join(tex_dir, f"{name}_rough.png"), optimize=True)
    Image.fromarray(height_to_normal(hgt, nstrength), "RGB").save(
        os.path.join(tex_dir, f"{name}_normal.png"), optimize=True)
    if metal is not None:
        metal = half(np.flipud(metal)) if detail_div == 2 else np.flipud(metal)
        Image.fromarray(np.clip(metal * 255.0, 0, 255).astype(np.uint8), "L").save(
            os.path.join(tex_dir, f"{name}_metal.png"), optimize=True)


def tex_stone(tex_dir, S=2048):
    """Coursed limestone ashlar, one tile = 4 m x 4 m."""
    rng = np.random.default_rng(1201)
    ppm = S / 4.0
    hs = []
    tot = 0.0
    while tot < 3.7:
        h = rng.uniform(0.30, 0.50)
        hs.append(h)
        tot += h
    hs = np.array(hs) * 4.0 / sum(hs)
    ey = np.concatenate([[0.0], np.cumsum(hs)]) * ppm
    ey[-1] = S
    alb = np.zeros((S, S, 3), np.float32)
    hgt = np.zeros((S, S), np.float32)
    bev = np.zeros((S, S), np.float32)
    rough = np.zeros((S, S), np.float32)
    base = np.array([172.0, 158.0, 132.0])
    xs0 = np.arange(S, dtype=np.float32)
    for ci in range(len(hs)):
        y0, y1 = int(round(ey[ci])), int(round(ey[ci + 1]))
        ws = []
        t = 0.0
        while t < 3.5:
            w = rng.uniform(0.55, 1.30)
            ws.append(w)
            t += w
        ws = np.array(ws) * 4.0 / sum(ws)
        ex = np.concatenate([[0.0], np.cumsum(ws)]) * ppm
        ex[-1] = S
        xs = (xs0 + rng.uniform(0, S)) % S
        idx = np.clip(np.searchsorted(ex, xs, side="right") - 1, 0, len(ws) - 1)
        dx = np.minimum(xs - ex[idx], ex[idx + 1] - xs)
        yy = np.arange(y0, y1, dtype=np.float32)
        dy = np.minimum(yy - y0, y1 - yy)[:, None]
        d = np.minimum(dx[None, :], dy)
        tone = rng.normal(0.0, 9.0, len(ws))
        warm = rng.normal(0.0, 3.5, len(ws))
        col = base[None, :] + tone[:, None] + warm[:, None] * np.array([1.0, 0.2, -1.0])[None, :]
        alb[y0:y1] = col[idx][None, :, :]
        b = smoothstep(3.0, 16.0, d)
        bev[y0:y1] = b
        hgt[y0:y1] = 0.12 + 0.88 * b
        rough[y0:y1] = 0.80 + rng.normal(0.0, 0.03, len(ws))[idx][None, :]
    large = fft_noise(S, S, 1.7, rng)
    mid = fft_noise(S, S, 1.1, rng)
    fine = fft_noise(S, S, 0.5, rng)
    streak = fft_noise(S, S, 1.4, rng, aniso=(1.0, 9.0))
    mortar = bev < 0.02
    hgt += (mid * 0.03 + fine * 0.006) * bev
    alb += (large * 7.0 + mid * 4.5 + fine * 1.5)[..., None]
    alb *= (0.80 + 0.20 * bev)[..., None]
    alb *= (1.0 + 0.05 * streak - 0.04 * np.clip(large, 0, None))[..., None]
    mcol = np.array([150.0, 142.0, 128.0])
    alb[mortar] = mcol + (mid[mortar] * 5.0 + fine[mortar] * 2.0)[:, None]
    rough[mortar] = 0.95
    rough += mid * 0.02
    hgt[mortar] = 0.02 + mid[mortar] * 0.01
    save_set(tex_dir, "stone", alb, np.clip(rough, 0, 1), hgt, 7.0, detail_div=2)


def tex_rock(tex_dir, S=1024):
    """Face of a dressed block: grain, pores and tooling marks, no joints. One tile = 1.5 m."""
    rng = np.random.default_rng(1207)
    large = fft_noise(S, S, 1.8, rng)
    mid = fft_noise(S, S, 1.1, rng)
    fine = fft_noise(S, S, 0.5, rng)
    tool = fft_noise(S, S, 1.0, rng, aniso=(1.0, 16.0))          # vertical claw-tool striations
    alb = np.zeros((S, S, 3), np.float32) + np.array([176.0, 162.0, 136.0])
    alb += (large * 6.0 + mid * 5.0 + fine * 2.0)[..., None]
    pores = smoothstep(1.9, 2.6, -mid)
    alb *= (1.0 - 0.25 * pores)[..., None]
    hgt = 0.5 + 0.05 * large + 0.04 * mid + 0.03 * tool + 0.01 * fine - 0.08 * pores
    rough = 0.82 + 0.03 * large
    save_set(tex_dir, "rock", alb, rough, hgt, 6.0, detail_div=2)


def tex_plaster(tex_dir, S=1024):
    """Lime-washed render, one tile = 3 m."""
    rng = np.random.default_rng(1202)
    large = fft_noise(S, S, 2.0, rng)
    mid = fft_noise(S, S, 1.2, rng)
    fine = fft_noise(S, S, 0.6, rng)
    streak = fft_noise(S, S, 1.5, rng, aniso=(1.0, 8.0))
    alb = np.zeros((S, S, 3), np.float32) + np.array([226.0, 216.0, 192.0])
    alb += (large * 7.0 + mid * 3.0 + fine * 1.5)[..., None]
    alb *= (1.0 - 0.05 * np.clip(streak, 0, None))[..., None]
    hgt = 0.5 + large * 0.05 + mid * 0.05 + fine * 0.006
    rough = 0.90 + large * 0.02
    save_set(tex_dir, "plaster", alb, rough, hgt, 1.6)


def tex_timber(tex_dir, S=1024):
    """Weathered dark oak, grain along u, one tile = 2 m."""
    rng = np.random.default_rng(1203)
    grain = fft_noise(S, S, 1.3, rng, aniso=(14.0, 1.0))
    fine = fft_noise(S, S, 0.6, rng, aniso=(20.0, 1.0))
    large = fft_noise(S, S, 1.8, rng)
    v = np.arange(S, dtype=np.float32)[:, None] / S
    rings = np.sin((v * 90.0 + grain * 1.8) * math.pi)
    t = 0.5 + 0.25 * rings + 0.12 * fine
    dark = np.array([52.0, 37.0, 25.0])
    light = np.array([96.0, 70.0, 47.0])
    alb = dark + (light - dark) * np.clip(t, 0, 1)[..., None]
    alb *= (1.0 + 0.10 * large)[..., None]
    hgt = 0.5 + 0.10 * rings + 0.06 * fine
    # drying checks along the grain
    for _ in range(26):
        y = rng.integers(0, S)
        x0 = rng.integers(0, S)
        ln = rng.integers(60, 300)
        xs = (np.arange(x0, x0 + ln)) % S
        alb[y, xs] *= 0.45
        hgt[y, xs] -= 0.25
        if y + 1 < S:
            alb[y + 1, xs] *= 0.7
    rough = 0.74 + 0.04 * grain
    save_set(tex_dir, "timber", alb, rough, hgt, 2.2, detail_div=2)


def tex_rowtiles(tex_dir, name, W, H, cols, base, var, rough0, rounded, seed):
    """Two rows of roof tiles in v (each row spans v 0..0.5 from its top to its visible lower edge),
    `cols` tiles across u. The lower edge of every row is at the larger v."""
    rng = np.random.default_rng(seed)
    hh = H // 2
    alb = np.zeros((H, W, 3), np.float32)
    hgt = np.zeros((H, W), np.float32)
    rough = np.zeros((H, W), np.float32)
    cw = W / cols
    U = np.arange(W, dtype=np.float32)
    T = (np.arange(hh, dtype=np.float32) + 0.5) / hh       # 0 at the row top, 1 at its lower edge
    lichen = fft_noise(H, W, 1.3, rng)
    fine = fft_noise(H, W, 0.6, rng)
    for r in range(2):
        uu = (U + r * cw * 0.5) % W
        col = (uu // cw).astype(int) % cols
        fx = (uu % cw) / cw
        dxn = 2.0 * fx - 1.0
        if rounded:
            edge = 1.0 - 0.28 * (1.0 - np.sqrt(np.clip(1.0 - dxn * dxn, 0.0, 1.0)))
        else:
            edge = 1.0 - 0.10 * np.clip((np.abs(dxn) - 0.80) / 0.2, 0.0, 1.0)
        inside = (T[:, None] < edge[None, :]) & (np.abs(dxn)[None, :] < 0.955)
        tone = rng.normal(0.0, 1.0, cols)
        burnt = rng.random(cols) < 0.18
        c = base[None, :] + tone[:, None] * var[None, :]
        c[burnt] *= 0.72
        tc = c[col]
        sl = slice(r * hh, (r + 1) * hh)
        shade = 0.55 + 0.45 * smoothstep(0.0, 0.35, T)[:, None]
        body = tc[None, :, :] * shade[..., None]
        gap = np.array(base) * 0.22
        alb[sl] = np.where(inside[..., None], body, gap)
        curv = 0.10 * (1.0 - dxn * dxn) if rounded else 0.03 * (1.0 - dxn * dxn)
        hgt[sl] = np.where(inside, 0.45 + 0.30 * T[:, None] + curv[None, :], 0.05)
        rough[sl] = np.where(inside, rough0, 0.95)
    lmask = smoothstep(1.2, 1.9, lichen)
    alb = alb * (1.0 - 0.55 * lmask[..., None]) + np.array([150.0, 148.0, 112.0]) * 0.55 * lmask[..., None]
    alb += (fine * 2.5)[..., None]
    hgt += fine * 0.004
    save_set(tex_dir, name, alb, np.clip(rough, 0, 1), hgt, 3.0)


def tex_glass(tex_dir, S=1024):
    """Diamond quarries in lead cames, one tile = 1.2 m."""
    rng = np.random.default_rng(1206)
    u = (np.arange(S, dtype=np.float32) + 0.5) / S
    U, V = np.meshgrid(u, u)
    a = U * 7.0 + V * 10.0
    b = U * 7.0 - V * 10.0
    fa = np.abs(a - np.round(a))
    fb = np.abs(b - np.round(b))
    px = math.sqrt(49 + 100) / S
    dist = np.minimum(fa, fb) / px                        # distance to the lead, in pixels
    lead = smoothstep(4.0, 2.0, dist)
    qid = (np.floor(a).astype(int) * 31 + np.floor(b).astype(int) * 17) % 97
    tone = rng.normal(0.0, 1.0, 97)[qid]
    tint = rng.random(97)[qid]
    ripple = fft_noise(S, S, 1.0, rng)
    gcol = np.stack([46.0 + tone * 5.0 + tint * 10.0,
                     60.0 + tone * 5.0 + tint * 6.0,
                     54.0 + tone * 4.0], axis=-1)
    gcol *= (1.0 + 0.06 * ripple)[..., None]
    lcol = np.array([58.0, 60.0, 62.0])
    alb = gcol * (1.0 - lead[..., None]) + lcol * lead[..., None]
    rough = 0.035 * (1.0 - lead) + 0.55 * lead
    metal = 0.45 * lead
    hgt = 0.3 + 0.02 * ripple + 0.6 * smoothstep(5.0, 0.0, dist)
    save_set(tex_dir, "glass", alb, rough, hgt, 2.5, metal=metal, detail_div=2)
    # candle and hearth light behind the quarries, for the lit windows
    flick = 0.72 + 0.28 * rng.random(97)[qid] + 0.08 * ripple
    emit = np.array([255.0, 168.0, 86.0]) * (np.clip(flick, 0, 1) * (1.0 - lead))[..., None]
    Image.fromarray(np.clip(half(np.flipud(emit)), 0, 255).astype(np.uint8), "RGB").save(
        os.path.join(tex_dir, "glass_emit.png"), optimize=True)


def generate_textures(tex_dir):
    os.makedirs(tex_dir, exist_ok=True)
    if os.path.exists(os.path.join(tex_dir, "rock_normal.png")):
        return
    tex_stone(tex_dir)
    tex_plaster(tex_dir)
    tex_timber(tex_dir)
    tex_rowtiles(tex_dir, "tile", 1024, 512, 4, np.array([166.0, 82.0, 52.0]),
                 np.array([14.0, 8.0, 6.0]), 0.72, True, 1204)
    tex_rowtiles(tex_dir, "slate", 1024, 512, 5, np.array([78.0, 84.0, 94.0]),
                 np.array([7.0, 7.0, 8.0]), 0.55, False, 1205)
    tex_glass(tex_dir)
    tex_rock(tex_dir)


# =============================================================================
# 2. MATERIALS
# =============================================================================
(STONE, STONE_D, PLASTER, TIMBER, TILE, SLATE, GLASS, IRON, DARK, GILT, CLOTH, PAINT, LANTERN, GLASS_LIT,
 IVY, CLOTH2, GLASS_DIM, FLOWER, BLOCK, BLOCK_D, GLASS_BRIGHT, GLOW) = range(22)
# metres covered by one texture tile, for the automatic box projection
UVM = {STONE: 4.0, STONE_D: 4.0, PLASTER: 3.0, TIMBER: 2.0, TILE: 1.0, SLATE: 1.0, GLASS: 1.2,
       IRON: 1.0, DARK: 1.0, GILT: 1.0, CLOTH: 1.0, PAINT: 2.0, LANTERN: 1.0, GLASS_LIT: 1.2,
       IVY: 1.0, CLOTH2: 1.0, GLASS_DIM: 1.2, FLOWER: 1.0,
       BLOCK: 1.5, BLOCK_D: 1.5, GLASS_BRIGHT: 1.2, GLOW: 1.0}
ROOFRND = random.Random(9)
# about half of the windows glow warm (own emission; glazing named dark_ so the game adds no rooms)
LIT = random.Random(5)


LIT_SHARE = [0.42]


def glass():
    r = LIT.random()
    return GLASS_LIT if r < LIT_SHARE[0] else (GLASS_DIM if r < LIT_SHARE[0] + 0.16 else GLASS)


def load_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    return img


def make_pbr(name, tex_dir, prefix, nstrength, tint=None, metallic=0.0, metal_tex=False, coat=False, emit=0.0):
    mat = bpy.data.materials.new(name=name)
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    tc = nt.nodes.new("ShaderNodeTexImage")
    tc.image = load_image(os.path.join(tex_dir, f"{prefix}_albedo.png"), "sRGB")
    if tint is not None:
        mix = nt.nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.blend_type = "MULTIPLY"
        mix.inputs["Factor"].default_value = 1.0
        mix.inputs["B"].default_value = (*tint, 1.0)
        nt.links.new(tc.outputs["Color"], mix.inputs["A"])
        nt.links.new(mix.outputs["Result"], bsdf.inputs["Base Color"])
    else:
        nt.links.new(tc.outputs["Color"], bsdf.inputs["Base Color"])
    tr = nt.nodes.new("ShaderNodeTexImage")
    tr.image = load_image(os.path.join(tex_dir, f"{prefix}_rough.png"), "Non-Color")
    nt.links.new(tr.outputs["Color"], bsdf.inputs["Roughness"])
    if metal_tex:
        tm = nt.nodes.new("ShaderNodeTexImage")
        tm.image = load_image(os.path.join(tex_dir, f"{prefix}_metal.png"), "Non-Color")
        nt.links.new(tm.outputs["Color"], bsdf.inputs["Metallic"])
    else:
        bsdf.inputs["Metallic"].default_value = metallic
    tn = nt.nodes.new("ShaderNodeTexImage")
    tn.image = load_image(os.path.join(tex_dir, f"{prefix}_normal.png"), "Non-Color")
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.inputs["Strength"].default_value = 1.0
    nt.links.new(tn.outputs["Color"], nm.inputs["Color"])
    nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    if coat:
        bsdf.inputs["Coat Weight"].default_value = 1.0
        bsdf.inputs["Coat Roughness"].default_value = 0.03
    if emit > 0.0:
        te = nt.nodes.new("ShaderNodeTexImage")
        te.image = load_image(os.path.join(tex_dir, f"{prefix}_emit.png"), "sRGB")
        nt.links.new(te.outputs["Color"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = emit
    return mat


def make_flat(name, color, metallic=0.0, roughness=0.5, emission=None, strength=0.0):
    mat = bpy.data.materials.new(name=name)
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if emission is not None:
        bsdf.inputs["Emission Color"].default_value = (*emission, 1.0)
        bsdf.inputs["Emission Strength"].default_value = strength
    return mat


def create_materials(tex_dir):
    return [
        make_pbr("Limestone_Ashlar", tex_dir, "stone", 1.0),
        make_pbr("Greystone_Ashlar", tex_dir, "stone", 1.0, tint=(0.70, 0.71, 0.74)),
        make_pbr("Lime_Plaster", tex_dir, "plaster", 1.0),
        make_pbr("Oak_Timber", tex_dir, "timber", 1.0),
        make_pbr("Clay_Roof_Tile", tex_dir, "tile", 1.0),
        make_pbr("Roof_Slate", tex_dir, "slate", 1.0),
        make_pbr("dark_Leaded_Glass", tex_dir, "glass", 1.0, metal_tex=True, coat=True),
        make_flat("Wrought_Iron", (0.06, 0.06, 0.065), metallic=0.85, roughness=0.55),
        make_flat("Dark_Interior", (0.025, 0.022, 0.02), roughness=0.95),
        make_flat("Gilt", (0.83, 0.62, 0.28), metallic=1.0, roughness=0.28),
        make_flat("Banner_Cloth", (0.40, 0.05, 0.05), roughness=0.85),
        make_flat("Painted_Wood", (0.17, 0.28, 0.24), roughness=0.70),
        make_flat("Lantern_Glow", (0.9, 0.7, 0.4), roughness=0.4, emission=(1.0, 0.66, 0.32), strength=1.0),
        make_pbr("dark_Leaded_Glass_Lit", tex_dir, "glass", 1.0, metal_tex=True, coat=True, emit=EMIT),
        make_flat("Ivy_Leaves", (0.045, 0.10, 0.025), roughness=0.62),
        make_flat("Linen_Ochre", (0.55, 0.40, 0.16), roughness=0.9),
        make_pbr("dark_Leaded_Glass_Dim", tex_dir, "glass", 1.0, metal_tex=True, coat=True, emit=EMIT * 0.4),
        make_flat("Flowers", (0.62, 0.10, 0.12), roughness=0.7),
        make_pbr("Limestone_Block", tex_dir, "rock", 1.0),
        make_pbr("Greystone_Block", tex_dir, "rock", 1.0, tint=(0.72, 0.73, 0.76)),
        make_pbr("dark_Leaded_Glass_Bright", tex_dir, "glass", 1.0, metal_tex=True, coat=True, emit=EMIT * 2.8),
        make_flat("dark_Candlelit_Nave", (0.05, 0.035, 0.02), roughness=0.9, emission=(1.0, 0.62, 0.3),
                  strength=0.35),
    ]


EMIT = 0.22


# =============================================================================
# 3. GEOMETRY HELPERS
# =============================================================================
WALLS = (STONE, STONE_D, PLASTER, BLOCK, BLOCK_D)


def wcol(co, mat, tint):
    """Weathering baked into vertex colours: dirt and damp at the foot of walls, rain streaks,
    blotches, moss on stone near the ground, lichen and soot on roofs."""
    if mat in WALLS:
        z = co.z
        foot = 0.58 + 0.42 * min(1.0, max(0.0, z / 2.2)) ** 0.7
        blot = mnoise.noise(co * 0.33)
        streak = mnoise.noise(Vector((co.x * 1.1 + co.y * 0.7, co.y * 1.1 - co.x * 0.4, co.z * 0.06)))
        k = foot * (1.0 - 0.11 * blot) * (1.0 - 0.13 * max(0.0, streak))
        r, g, b = tint[0] * k, tint[1] * k, tint[2] * k
        if mat != PLASTER and z < 1.4:
            m = (1.4 - z) / 1.4 * max(0.0, mnoise.noise(co * 0.9) + 0.3) * 0.6
            r, g, b = r * (1 - m * 0.35), g * (1 - m * 0.12), b * (1 - m * 0.45)
        top = max(0.0, mnoise.noise(co * 0.15 + Vector((5, 5, 5))))
        return (r * (1 - 0.08 * top), g * (1 - 0.08 * top), b * (1 - 0.06 * top), 1.0)
    if mat in (TILE, SLATE):
        k = 0.82 + 0.18 * mnoise.noise(co * 0.45)
        lich = max(0.0, mnoise.noise(co * 0.8 + Vector((3, 1, 2))))
        return (k * (1 + 0.05 * lich), k * (1 + 0.08 * lich), k * (1 - 0.05 * lich), 1.0)
    if mat == TIMBER:
        k = 0.82 + 0.18 * mnoise.noise(co * 0.6)
        return (k, k, k, 1.0)
    return (1.0, 1.0, 1.0, 1.0)


class Part:
    def __init__(self, name, tints=None, slice_m=2.0):
        self.name = name
        self.bm = bmesh.new()
        self.uv = self.bm.loops.layers.uv.verify()
        self.flag = self.bm.faces.layers.int.new("uvset")
        self.tone = self.bm.faces.layers.int.new("tone")
        self.tints = tints or {}
        self.slice_m = slice_m

    def tint_at(self, co, mat):
        t = self.tints.get(mat, (1.0, 1.0, 1.0))
        return t(co) if callable(t) else t

    def slice_walls(self):
        """Cut the big wall faces into a grid so that the weathering has vertices to live on."""
        bm = self.bm
        if not bm.verts:
            return
        xs = [v.co.x for v in bm.verts]
        ys = [v.co.y for v in bm.verts]
        zs = [v.co.z for v in bm.verts]
        planes = [((0, 0, z), (0, 0, 1)) for z in (0.3, 0.7, 1.2, 1.8, 2.6)]
        z = 3.6
        while z < max(zs):
            planes.append(((0, 0, z), (0, 0, 1)))
            z += self.slice_m * 1.4
        for lo, hi, ax in ((min(xs), max(xs), 0), (min(ys), max(ys), 1)):
            c = math.floor(lo / self.slice_m) * self.slice_m
            while c < hi:
                co = [0, 0, 0]
                no = [0, 0, 0]
                co[ax] = c + 0.013
                no[ax] = 1
                planes.append((tuple(co), tuple(no)))
                c += self.slice_m
        for co, no in planes:
            faces = [f for f in bm.faces if f.material_index in WALLS and f.calc_area() > 0.6]
            if not faces:
                continue
            edges = list({e for f in faces for e in f.edges})
            verts = list({v for f in faces for v in f.verts})
            bmesh.ops.bisect_plane(bm, geom=faces + edges + verts, dist=1e-4, plane_co=co, plane_no=no)

    def face(self, pts, mat, uvs=None, want=None, smooth=False):
        vs = [p if isinstance(p, bmesh.types.BMVert) else self.bm.verts.new(tuple(p)) for p in pts]
        if want is not None:
            co = [v.co for v in vs]
            n = Vector((0.0, 0.0, 0.0))
            for i in range(len(co)):
                a, b = co[i], co[(i + 1) % len(co)]
                n += Vector(((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y)))
            if n.dot(want) < 0.0:
                vs.reverse()
                if uvs is not None:
                    uvs = list(reversed(uvs))
        try:
            f = self.bm.faces.new(vs)
        except ValueError:
            return None
        f.material_index = mat
        f.smooth = smooth
        if uvs is not None:
            for loop, uv in zip(f.loops, uvs):
                loop[self.uv].uv = uv
            f[self.flag] = 1
        return f

    def finish(self):
        self.slice_walls()
        self.bm.normal_update()
        col = self.bm.loops.layers.color.new("Col")
        for f in self.bm.faces:
            m = f.material_index
            t = f[self.tone]
            k = 1.0 if t == 0 else 0.80 + 0.28 * (t / 1000.0)
            warm = 0.0 if t == 0 else ((t * 37) % 100 - 50) / 1600.0
            for loop in f.loops:
                c = wcol(loop.vert.co, m, self.tint_at(loop.vert.co, m))
                loop[col] = (c[0] * k * (1 + warm), c[1] * k, c[2] * k * (1 - warm), 1.0)
        for f in self.bm.faces:
            if f[self.flag]:
                continue
            s = 1.0 / UVM.get(f.material_index, 2.0)
            n = f.normal
            ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
            for loop in f.loops:
                c = loop.vert.co
                if az >= ax and az >= ay:
                    uv = (c.x * s, c.y * s)
                elif ax >= ay:
                    uv = (c.y * s, c.z * s)
                else:
                    uv = (c.x * s, c.z * s)
                loop[self.uv].uv = uv


def obox(P, c, A, B, C, ha, hb, hc, mat, rowmap=None):
    """Oriented box. UVs follow its own axes; rowmap=(Au, su, Bv, s0, L, v0, v1) maps tile rows."""
    c = Vector(c)
    A = Vector(A).normalized()
    B = Vector(B).normalized()
    C = Vector(C).normalized()
    if A.cross(B).dot(C) < 0.0:
        C = -C
    ax = {"A": A, "B": B, "C": C}
    h = {"A": ha, "B": hb, "C": hc}
    uvax = {"A": ("B", "C"), "B": ("A", "C"), "C": ("A", "B")}
    s = 1.0 / UVM.get(mat, 2.0)
    for d, sg, t1, t2 in (("C", 1, "A", "B"), ("C", -1, "B", "A"), ("B", 1, "C", "A"),
                          ("B", -1, "A", "C"), ("A", 1, "B", "C"), ("A", -1, "C", "B")):
        D = ax[d] * sg
        T1, T2 = ax[t1], ax[t2]
        cc = c + D * h[d]
        pts = [cc - T1 * h[t1] - T2 * h[t2], cc + T1 * h[t1] - T2 * h[t2],
               cc + T1 * h[t1] + T2 * h[t2], cc - T1 * h[t1] + T2 * h[t2]]
        if rowmap is not None:
            Au, su, Bv, s0, L, v0, v1 = rowmap
            uvs = [(p.dot(Au) * su, v0 + (p.dot(Bv) - s0) / L * (v1 - v0)) for p in pts]
        else:
            ua, va = uvax[d]
            uvs = [(p.dot(ax[ua]) * s, p.dot(ax[va]) * s) for p in pts]
        P.face(pts, mat, uvs)


def box(P, c, size, mat):
    obox(P, c, X, Y, Z, size[0] / 2, size[1] / 2, size[2] / 2, mat)


def boxr(P, x0, x1, y0, y1, z0, z1, mat):
    box(P, ((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), (abs(x1 - x0), abs(y1 - y0), abs(z1 - z0)), mat)


def beam(P, p0, p1, w, d, mat, C=Z):
    """Beam from p0 to p1, w wide across (perpendicular to C) and d thick along C."""
    p0, p1 = Vector(p0), Vector(p1)
    A = (p1 - p0)
    ln = A.length
    if ln < 1e-4:
        return
    A.normalize()
    C = Vector(C)
    C = (C - A * C.dot(A)).normalized()
    B = C.cross(A)
    obox(P, (p0 + p1) * 0.5, A, B, C, ln / 2, w / 2, d / 2, mat)


def tbox(P, cx, cy, z0, z1, hx0, hy0, hx1, hy1, mat, top=True, bottom=False):
    """Box whose top is smaller than its bottom (a battered plinth)."""
    b = [Vector((cx + sx * hx0, cy + sy * hy0, z0)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    t = [Vector((cx + sx * hx1, cy + sy * hy1, z1)) for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
    outs = [-Y, X, Y, -X]
    for i in range(4):
        j = (i + 1) % 4
        P.face([b[i], b[j], t[j], t[i]], mat, want=outs[i] + Z * 0.1)
    if top:
        P.face(t, mat, want=Z)
    if bottom:
        P.face(b, mat, want=-Z)


def tube(P, base, axis, prof, segs, mat, smooth=True, a0=0.0, cap_top=False, cap_bot=False,
         vmap=None, su=None):
    """Surface of revolution: prof is [(radius, t)] along axis from base; shared vertices per ring
    so that smooth shading works. vmap gives explicit v per profile point."""
    base = Vector(base)
    axis = Vector(axis).normalized()
    e1 = Vector((1.0, 0.0, 0.0)) if abs(axis.x) < 0.9 else Vector((0.0, 1.0, 0.0))
    e1 = (e1 - axis * e1.dot(axis)).normalized()
    e2 = axis.cross(e1)
    bm = P.bm
    rings = []
    for r, t in prof:
        ring = []
        for i in range(segs):
            a = a0 + 2.0 * math.pi * i / segs
            ring.append(bm.verts.new(tuple(base + axis * t + (e1 * math.cos(a) + e2 * math.sin(a)) * r)))
        rings.append(ring)
    s = su if su is not None else 1.0 / UVM.get(mat, 2.0)
    vs = []
    acc = 0.0
    for k, (r, t) in enumerate(prof):
        if k > 0:
            acc += math.hypot(r - prof[k - 1][0], t - prof[k - 1][1])
        vs.append(vmap[k] if vmap is not None else acc * s)
    for k in range(len(prof) - 1):
        rm = max(0.05, (prof[k][0] + prof[k + 1][0]) * 0.5)
        circ = 2.0 * math.pi * rm * s
        for i in range(segs):
            j = (i + 1) % segs
            u0 = circ * i / segs
            u1 = circ * (i + 1) / segs
            P.face([rings[k][i], rings[k][j], rings[k + 1][j], rings[k + 1][i]], mat,
                   uvs=[(u0, vs[k]), (u1, vs[k]), (u1, vs[k + 1]), (u0, vs[k + 1])], smooth=smooth)
    if cap_top and prof[-1][0] > 1e-4:
        P.face(list(rings[-1]), mat, smooth=False)
    if cap_bot and prof[0][0] > 1e-4:
        P.face(list(reversed(rings[0])), mat, smooth=False)


def cyl(P, cx, cy, z0, z1, r, segs, mat, cap=True, smooth=True, a0=0.0):
    tube(P, (cx, cy, z0), Z, [(r, 0.0), (r, z1 - z0)], segs, mat, smooth=smooth, a0=a0, cap_top=cap)


def rod(P, p0, p1, r, segs, mat, cap=True):
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    tube(P, p0, d, [(r, 0.0), (r, d.length)], segs, mat, cap_top=cap, cap_bot=cap)


class Fr:
    """A wall frame: u along the wall, v up, w out of the wall (towards the viewer)."""

    def __init__(self, O, U, V=Z):
        self.O = Vector(O)
        self.U = Vector(U).normalized()
        self.V = Vector(V).normalized()
        self.N = self.U.cross(self.V)

    def p(self, u, v, w=0.0):
        return self.O + self.U * u + self.V * v + self.N * w


def wall_frame(side, hx, hy, z0=0.0, cx=0.0, cy=0.0):
    """Frames of the four faces of a box centred on (cx, cy): 'f' front (-Y), 'b' back, 'r' +X, 'l' -X."""
    if side == "f":
        return Fr((cx, cy - hy, z0), X)
    if side == "b":
        return Fr((cx, cy + hy, z0), -X)
    if side == "r":
        return Fr((cx + hx, cy, z0), Y)
    return Fr((cx - hx, cy, z0), -Y)


def fbox(P, fr, u0, u1, v0, v1, w0, w1, mat):
    obox(P, fr.p((u0 + u1) / 2, (v0 + v1) / 2, (w0 + w1) / 2), fr.U, fr.V, fr.N,
         abs(u1 - u0) / 2, abs(v1 - v0) / 2, abs(w1 - w0) / 2, mat)


def fbeam(P, fr, a, b, width, w0, w1, mat):
    beam(P, fr.p(a[0], a[1], (w0 + w1) / 2), fr.p(b[0], b[1], (w0 + w1) / 2), width, abs(w1 - w0), mat, C=fr.N)


def ccw(pts):
    a = 0.0
    for i in range(len(pts)):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % len(pts)]
        a += x0 * y1 - x1 * y0
    return pts if a >= 0 else list(reversed(pts))


def fface(P, fr, pts, w, mat):
    pts = ccw(pts)
    P.face([fr.p(u, v, w) for u, v in pts], mat, want=fr.N)


def fpoly(P, fr, pts, w0, w1, mat, front=True, back=True):
    """Prism of a 2D outline between w0 and w1."""
    pts = ccw(pts)
    n = len(pts)
    if front:
        P.face([fr.p(u, v, w1) for u, v in pts], mat, want=fr.N)
    if back:
        P.face([fr.p(u, v, w0) for u, v in reversed(pts)], mat, want=-fr.N)
    for i in range(n):
        (ua, va), (ub, vb) = pts[i], pts[(i + 1) % n]
        du, dv = ub - ua, vb - va
        if abs(du) + abs(dv) < 1e-6:
            continue
        out = fr.U * dv - fr.V * du
        P.face([fr.p(ua, va, w0), fr.p(ub, vb, w0), fr.p(ub, vb, w1), fr.p(ua, va, w1)], mat, want=out)


def offset_pts(pts, t, closed):
    n = len(pts)

    def en(a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        ln = math.hypot(dx, dy) or 1.0
        return (dy / ln, -dx / ln)

    q = []
    for i in range(n):
        ns = []
        if closed or i > 0:
            ns.append(en(pts[i - 1], pts[i]))
        if closed or i < n - 1:
            ns.append(en(pts[i], pts[(i + 1) % n]))
        mx = sum(a for a, _ in ns)
        my = sum(b for _, b in ns)
        ml = math.hypot(mx, my) or 1.0
        mx, my = mx / ml, my / ml
        k = t / max(0.35, mx * ns[0][0] + my * ns[0][1])
        q.append((pts[i][0] + mx * k, pts[i][1] + my * k))
    return q


def fring(P, fr, pts, t, w_in, w_front, mat, closed=True, w_out=None):
    """A moulded frame swept along an outline (CCW if closed; right to left for an arch)."""
    if closed:
        pts = ccw(pts)
    w_out = w_in if w_out is None else w_out
    q = offset_pts(pts, t, closed)
    n = len(pts)
    edges = range(n) if closed else range(n - 1)
    for i in edges:
        j = (i + 1) % n
        (pa, pb), (qa, qb) = (pts[i], pts[j]), (q[i], q[j])
        du, dv = pb[0] - pa[0], pb[1] - pa[1]
        out = fr.U * dv - fr.V * du
        P.face([fr.p(*pa, w_front), fr.p(*qa, w_front), fr.p(*qb, w_front), fr.p(*pb, w_front)], mat, want=fr.N)
        P.face([fr.p(*qa, w_out), fr.p(*qb, w_out), fr.p(*qb, w_front), fr.p(*qa, w_front)], mat, want=out)
        P.face([fr.p(*pa, w_in), fr.p(*pb, w_in), fr.p(*pb, w_front), fr.p(*pa, w_front)], mat, want=-out)
    if not closed:
        for i, k in ((0, 1), (n - 1, n - 2)):
            d = Vector((pts[i][0] - pts[k][0], pts[i][1] - pts[k][1]))
            want = fr.U * d.x + fr.V * d.y
            P.face([fr.p(*pts[i], w_in), fr.p(*q[i], w_out), fr.p(*q[i], w_front), fr.p(*pts[i], w_front)],
                   mat, want=want)


def arch_rise(w, kind, k=1.0, rise=None):
    if kind == "pointed":
        r = k * w
        c = w / 2 - r
        return r * math.sin(math.acos(-c / r))
    if kind == "round":
        return w / 2
    if kind == "seg":
        return rise
    return 0.0


def arch_curve(w, hs, kind, k=1.0, rise=None, n=8):
    """The arch from its right spring to its left spring."""
    hw = w / 2
    if kind == "pointed":
        r = k * w
        c = hw - r
        amax = math.acos(-c / r)
        right = [(c + r * math.cos(amax * i / n), hs + r * math.sin(amax * i / n)) for i in range(n + 1)]
        left = [(-x, y) for x, y in reversed(right[:-1])]
        return right + left
    if kind == "round":
        m = 2 * n
        return [(hw * math.cos(math.pi * i / m), hs + hw * math.sin(math.pi * i / m)) for i in range(m + 1)]
    if kind == "seg":
        R = (hw * hw + rise * rise) / (2 * rise)
        cy = hs + rise - R
        th = math.asin(hw / R)
        m = n
        return [(R * math.cos(math.pi / 2 - th + 2 * th * i / m), cy + R * math.sin(math.pi / 2 - th + 2 * th * i / m))
                for i in range(m + 1)]
    return [(hw, hs), (-hw, hs)]


def opening(w, h, kind="pointed", k=1.0, rise=None, n=8):
    """Closed outline of an opening (bottom centre at 0,0), counter-clockwise."""
    hs = h - arch_rise(w, kind, k, rise)
    return [(-w / 2, 0.0), (w / 2, 0.0)] + arch_curve(w, hs, kind, k, rise, n), hs


def shift(pts, du, dv):
    return [(u + du, v + dv) for u, v in pts]


def circle(cu, cv, r, n=16):
    return [(cu + r * math.cos(2 * math.pi * i / n), cv + r * math.sin(2 * math.pi * i / n)) for i in range(n)]


# ---------------------------------------------------------------- windows & doors
OPENINGS = {}


def fkey(fr):
    return (round(fr.O.x, 2), round(fr.O.y, 2), round(fr.U.x, 2), round(fr.U.y, 2))


def hole(fr, u0, u1, v0, v1):
    """Note an opening on a wall, so that the ashlar leaves room for it (v in the frame's own height)."""
    OPENINGS.setdefault(fkey(fr), []).append((min(u0, u1), max(u0, u1), fr.O.z + v0, fr.O.z + v1))


def block(P, fr, a, b, v0, v1, proj, ch, mat, rough, rnd):
    """One ashlar block standing proud of the wall, chamfered, or rock-faced when rough."""
    o = [(a, v0), (b, v0), (b, v1), (a, v1)]
    i = [(a + ch, v0 + ch), (b - ch, v0 + ch), (b - ch, v1 - ch), (a + ch, v1 - ch)]
    wb = proj - ch
    tone = rnd.randint(1, 1000)
    faces = []
    for k in range(4):
        j = (k + 1) % 4
        d = Vector((o[j][0] - o[k][0], o[j][1] - o[k][1]))
        out = fr.U * d.y - fr.V * d.x
        faces.append(P.face([fr.p(*o[k], 0.0), fr.p(*o[j], 0.0), fr.p(*o[j], wb), fr.p(*o[k], wb)], mat, want=out))
        faces.append(P.face([fr.p(*o[k], wb), fr.p(*o[j], wb), fr.p(*i[j], proj), fr.p(*i[k], proj)], mat,
                            want=out + fr.N))
    if rough:
        c = ((a + b) / 2 + rnd.uniform(-0.08, 0.08), (v0 + v1) / 2 + rnd.uniform(-0.05, 0.05))
        cw = proj + rnd.uniform(0.03, 0.07)
        for k in range(4):
            j = (k + 1) % 4
            faces.append(P.face([fr.p(*i[k], proj), fr.p(*i[j], proj), fr.p(*c, cw)], mat, want=fr.N))
    else:
        faces.append(P.face([fr.p(*p_, proj) for p_ in i], mat, want=fr.N))
    for f in faces:
        if f is not None:
            f[P.tone] = tone


def ashlar(P, fr, u0, u1, v0, v1, seed, mat=BLOCK, rough_to=0.0, proj=0.055, ch=0.035, gap=0.014,
           course=(0.34, 0.5), length=(0.55, 1.25)):
    """Coursed ashlar as geometry over a wall face, offset course to course, leaving the noted openings
    free. Blocks below v = rough_to are rock-faced."""
    rnd = random.Random(seed)
    holes = OPENINGS.get(fkey(fr), [])
    z0 = fr.O.z
    v = v0
    while v < v1 - 0.12:
        top = min(v + rnd.uniform(*course), v1)
        if v1 - top < 0.15:
            top = v1
        u = u0 - rnd.uniform(0.0, 0.7)
        while u < u1:
            ln = rnd.uniform(*length)
            a, b = max(u, u0), min(u + ln, u1)
            u += ln
            if b - a < 0.18:
                continue
            za, zb = z0 + v, z0 + top
            if any(a < h[1] and b > h[0] and za < h[3] and zb > h[2] for h in holes):
                # cut the block short against the opening rather than leave the wall bare
                for h in holes:
                    if za < h[3] and zb > h[2] and a < h[1] and b > h[0]:
                        if h[0] - a > 0.18:
                            block(P, fr, a + gap, h[0] - gap, v + gap, top - gap, proj, ch, mat, v < rough_to, rnd)
                        if b - h[1] > 0.18:
                            block(P, fr, h[1] + gap, b - gap, v + gap, top - gap, proj, ch, mat, v < rough_to, rnd)
                        break
                continue
            block(P, fr, a + gap, b - gap, v + gap, top - gap, proj, ch, mat, v < rough_to, rnd)
        v = top


def putlogs(P, fr, u0, u1, v0, v1, seed, step_u=1.6, step_v=1.3):
    """Putlog holes left by the scaffolding: small dark squares in rows."""
    rnd = random.Random(seed)
    holes = OPENINGS.get(fkey(fr), [])
    v = v0
    while v < v1:
        u = u0 + rnd.uniform(0.2, step_u)
        while u < u1 - 0.2:
            z = fr.O.z + v
            if not any(u - 0.2 < h[1] and u + 0.2 > h[0] and z - 0.2 < h[3] and z + 0.2 > h[2] for h in holes):
                fface(P, fr, [(u - 0.09, v), (u + 0.09, v), (u + 0.09, v + 0.16), (u - 0.09, v + 0.16)], 0.062, DARK)
                fbox(P, fr, u - 0.15, u + 0.15, v - 0.07, v, 0.0, 0.08, STONE_D)
            u += step_u * rnd.uniform(0.8, 1.2)
        v += step_v


def clip_line(poly, p, d):
    """Parameter range of the line p + t d inside a convex CCW polygon, or None."""
    t0, t1 = -1e9, 1e9
    for i in range(len(poly)):
        a, b = poly[i], poly[(i + 1) % len(poly)]
        nx, ny = b[1] - a[1], -(b[0] - a[0])
        den = nx * d[0] + ny * d[1]
        num = nx * (a[0] - p[0]) + ny * (a[1] - p[1])
        if abs(den) < 1e-9:
            if num < 0:
                return None
            continue
        if den > 0:
            t1 = min(t1, num / den)
        else:
            t0 = max(t0, num / den)
    return (t0, t1) if t1 - t0 > 0.03 else None


def clip_poly(poly, a, b, c):
    """Keep the part of a polygon where a*u + b*v <= c."""
    out = []
    n = len(poly)
    for i in range(n):
        p, q = poly[i], poly[(i + 1) % n]
        fp, fq = a * p[0] + b * p[1] - c, a * q[0] + b * q[1] - c
        if fp <= 0:
            out.append(p)
        if (fp < 0 < fq) or (fq < 0 < fp):
            t = fp / (fp - fq)
            out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
    return out


def lattice(P, fr, poly, w, sp=0.17, ratio=1.45, bar=0.018):
    """Diamond lead cames over a pane, as geometry."""
    poly = ccw(poly)
    for sx in (1.0, -1.0):
        d = Vector((sx, ratio)).normalized()
        nrm = Vector((-d.y, d.x))
        proj = [nrm.x * u + nrm.y * v for u, v in poly]
        c = math.floor(min(proj) / sp) * sp + sp * 0.5
        while c < max(proj):
            p = (nrm.x * c, nrm.y * c)
            r = clip_line(poly, p, d)
            if r:
                a = (p[0] + d.x * r[0], p[1] + d.y * r[0])
                b = (p[0] + d.x * r[1], p[1] + d.y * r[1])
                fbeam(P, fr, a, b, bar, w, w + 0.012, IRON)
            c += sp


def curtains(P, fr, u0, u1, v0, v1, w):
    """Drapes drawn back on both sides of a window, a pelmet on top."""
    m = CLOTH if LIT.random() < 0.5 else CLOTH2
    wd = (u1 - u0) * LIT.uniform(0.22, 0.34)
    for side in (-1, 1):
        a = u0 if side < 0 else u1
        b = a - side * wd
        tie = v0 + (v1 - v0) * 0.38
        folds = 5
        for k in range(folds):
            ua = a + (b - a) * k / folds
            ub = a + (b - a) * (k + 1) / folds
            ta = a + (b - a) * 0.35 * k / folds
            tb = a + (b - a) * 0.35 * (k + 1) / folds
            dz = 0.012 if k % 2 else 0.0
            fface(P, fr, [(ta, v0), (tb, v0), (tb, tie), (ub, v1), (ua, v1), (ta, tie)], w + dz, m)
    fbox(P, fr, u0, u1, v1 - 0.14, v1, w, w + 0.03, m)


def glazing(P, fr, poly, gw, depth, rect=None):
    """Panes of an opening: glass with lead cames, sometimes curtains; returns the glass material."""
    g = glass()
    fface(P, fr, poly, gw, g)
    lattice(P, fr, poly, gw + 0.002)
    if rect is not None and rect[1] - rect[0] > 0.85 and LIT.random() < 0.35:
        curtains(P, fr, rect[0] + 0.02, rect[1] - 0.02, rect[2] + 0.05, rect[3] - 0.02, gw + 0.02)
    return g


def stone_window(P, fr, u, v0, w, h, kind="pointed", lights=1, mat=STONE, t=0.17, depth=0.34,
                 k=1.0, rise=None, transom=None, tracery=True, hood=True, sill=True, fill=None):
    out, hs = opening(w, h, kind, k, rise)
    out = shift(out, u, v0)
    hole(fr, u - w / 2 - t - 0.1, u + w / 2 + t + 0.1, v0 - 0.3, v0 + h + t + 0.15)
    gw = 0.03
    if fill is None:
        glazing(P, fr, out, gw, depth, rect=(u - w / 2, u + w / 2, v0, v0 + hs))
    else:
        fface(P, fr, out, gw, fill)
    fring(P, fr, out, t, gw, depth, mat, w_out=0.0)
    fring(P, fr, out, 0.05, depth - 0.02, depth + 0.04, mat, w_out=depth - 0.02)     # moulded edge
    bar = 0.11
    if lights > 1:
        for i in range(1, lights):
            x = u - w / 2 + w * i / lights
            top = hs + (arch_rise(w, kind, k, rise) * 0.35 if kind != "rect" else 0.0)
            fbox(P, fr, x - bar / 2, x + bar / 2, v0, v0 + top, gw, depth - 0.04, mat)
            fbox(P, fr, x - bar / 2 - 0.03, x + bar / 2 + 0.03, v0, v0 + 0.25, gw, depth - 0.02, mat)
        if kind == "pointed" and tracery:
            lw = w / lights
            for i in range(lights):
                cu = u - w / 2 + lw * (i + 0.5)
                sub = arch_curve(lw - bar, 0.0, "pointed", 1.0, n=6)
                fring(P, fr, shift(sub, cu, v0 + hs), 0.06, gw, depth - 0.05, mat, closed=False)
            rr = min(w * 0.17, arch_rise(w, kind, k) * 0.22)
            cv = v0 + hs + arch_rise(w, kind, k) * 0.52
            fring(P, fr, circle(u, cv, rr, 14), 0.06, gw, depth - 0.05, mat)
            for q in range(4):                                       # quatrefoil cusps
                a = math.pi / 4 + q * math.pi / 2
                fbeam(P, fr, (u, cv), (u + math.cos(a) * rr, cv + math.sin(a) * rr), 0.04, gw, depth - 0.06, mat)
    if transom is not None:
        fbox(P, fr, u - w / 2, u + w / 2, v0 + transom - bar / 2, v0 + transom + bar / 2, gw, depth - 0.04, mat)
    if sill:
        fbox(P, fr, u - w / 2 - t - 0.08, u + w / 2 + t + 0.08, v0 - 0.17, v0, 0.0, depth + 0.09, mat)
        fbox(P, fr, u - w / 2 - t - 0.02, u + w / 2 + t + 0.02, v0 - 0.28, v0 - 0.17, 0.0, depth, mat)
    if hood and kind != "rect":
        arc = shift(arch_curve(w + 2 * t + 0.10, hs, kind, k, rise), u, v0)
        fring(P, fr, arc, 0.10, 0.0, depth + 0.06, mat, closed=False)
        for sg in (-1, 1):                                           # label stops
            fbox(P, fr, u + sg * (w / 2 + t + 0.1) - 0.1, u + sg * (w / 2 + t + 0.1) + 0.1, v0 + hs - 0.25,
                 v0 + hs, 0.0, depth + 0.08, mat)
    elif hood:
        fbox(P, fr, u - w / 2 - t - 0.12, u + w / 2 + t + 0.12, v0 + h + t, v0 + h + t + 0.12, 0.0, depth + 0.08, mat)
        for sg in (-1, 1):
            fbox(P, fr, u + sg * (w / 2 + t + 0.06) - 0.06, u + sg * (w / 2 + t + 0.06) + 0.06,
                 v0 + h + t - 0.3, v0 + h + t, 0.0, depth + 0.06, mat)


def cross_window(P, fr, u, v0, w, h, mat=STONE):
    stone_window(P, fr, u, v0, w, h, "rect", lights=2, transom=h * 0.62, mat=mat, t=0.16, depth=0.30)


def slit(P, fr, u, v0, h, mat=STONE, cross=False):
    """Arrow slit with splayed reveals opening outwards, in a dressed surround."""
    hole(fr, u - 0.45, u + 0.45, v0 - 0.3, v0 + h + 0.3)
    inner = [(u - 0.06, v0), (u + 0.06, v0), (u + 0.06, v0 + h), (u - 0.06, v0 + h)]
    outer = [(u - 0.26, v0 - 0.12), (u + 0.26, v0 - 0.12), (u + 0.26, v0 + h + 0.12), (u - 0.26, v0 + h + 0.12)]
    wi, wo = 0.02, 0.22
    fface(P, fr, inner, wi, DARK)
    for k in range(4):
        j = (k + 1) % 4
        d = Vector((inner[j][0] - inner[k][0], inner[j][1] - inner[k][1]))
        P.face([fr.p(*inner[k], wi), fr.p(*inner[j], wi), fr.p(*outer[j], wo), fr.p(*outer[k], wo)], mat,
               want=fr.N - (fr.U * d.y - fr.V * d.x))
    fring(P, fr, outer, 0.2, 0.0, wo, mat, w_out=0.0)
    fbox(P, fr, u - 0.5, u + 0.5, v0 - 0.32, v0 - 0.12, 0.0, wo + 0.04, mat)
    fbox(P, fr, u - 0.5, u + 0.5, v0 + h + 0.12, v0 + h + 0.32, 0.0, wo + 0.04, mat)
    if cross:
        c = v0 + h * 0.55
        fface(P, fr, [(u - 0.35, c - 0.07), (u + 0.35, c - 0.07), (u + 0.35, c + 0.07), (u - 0.35, c + 0.07)], 0.021, DARK)


def leaf(P, fr, hinge_u, v0, w, h, angle, side):
    """An open casement leaf hinged at hinge_u, swung out by angle (side -1 hinge left)."""
    U = fr.U * (-side) * math.cos(angle) + fr.N * math.sin(angle)
    lf = Fr(fr.p(hinge_u, 0.0, 0.08), U)
    out = [(0.0, v0), (w, v0), (w, v0 + h), (0.0, v0 + h)]
    fface(P, lf, out, 0.0, GLASS)
    lattice(P, lf, out, 0.002)
    fring(P, lf, [(0.05, v0 + 0.05), (w - 0.05, v0 + 0.05), (w - 0.05, v0 + h - 0.05), (0.05, v0 + h - 0.05)],
          0.05, -0.02, 0.03, TIMBER, w_out=-0.02)


def casement(P, fr, u, v0, w, h, depth=0.10, flowers=None):
    """Timber casement with leaded glass, mullion and transom; some stand open on a curtained room."""
    out = [(u - w / 2, v0), (u + w / 2, v0), (u + w / 2, v0 + h), (u - w / 2, v0 + h)]
    hole(fr, u - w / 2 - 0.2, u + w / 2 + 0.2, v0 - 0.2, v0 + h + 0.25)
    if w > 0.85 and LIT.random() < 0.13:
        fface(P, fr, out, 0.015, DARK)
        curtains(P, fr, u - w / 2 + 0.03, u + w / 2 - 0.03, v0 + 0.05, v0 + h - 0.03, 0.03)
        for side in (-1, 1):
            leaf(P, fr, u + side * w / 2, v0, w / 2, h, math.radians(LIT.uniform(55, 100)), side)
    else:
        glazing(P, fr, out, 0.015, depth, rect=(u - w / 2, u + w / 2, v0, v0 + h))
        fbox(P, fr, u - 0.035, u + 0.035, v0, v0 + h, 0.015, depth - 0.02, TIMBER)
        fbox(P, fr, u - w / 2, u + w / 2, v0 + h * 0.64 - 0.03, v0 + h * 0.64 + 0.03, 0.015, depth - 0.02, TIMBER)
    fring(P, fr, out, 0.08, 0.015, depth, TIMBER, w_out=0.0)
    fbox(P, fr, u - w / 2 - 0.14, u + w / 2 + 0.14, v0 - 0.13, v0, 0.0, depth + 0.10, TIMBER)
    fbox(P, fr, u - w / 2 - 0.16, u + w / 2 + 0.16, v0 + h + 0.08, v0 + h + 0.2, 0.0, depth + 0.06, TIMBER)
    if flowers is not None and LIT.random() < 0.5:
        flower_box(flowers, fr, u, v0 - 0.13, w + 0.2)


def flower_box(P, fr, u, v, w):
    fbox(P, fr, u - w / 2, u + w / 2, v - 0.28, v, 0.12, 0.42, PAINT)
    for i in range(int(w / 0.09)):
        uu = u - w / 2 + 0.06 + i * 0.09 + LIT.uniform(-0.02, 0.02)
        hh = LIT.uniform(0.12, 0.3)
        ww = LIT.uniform(0.18, 0.36)
        fbox(P, fr, uu - 0.05, uu + 0.05, v, v + hh, ww - 0.05, ww + 0.05, IVY)
        if LIT.random() < 0.6:
            fbox(P, fr, uu - 0.035, uu + 0.035, v + hh, v + hh + 0.06, ww - 0.035, ww + 0.035, FLOWER)
    for i in range(int(w / 0.25)):                                   # trailing leaves
        uu = u - w / 2 + 0.1 + i * 0.25
        fbox(P, fr, uu - 0.06, uu + 0.06, v - 0.5, v - 0.05, 0.42, 0.45, IVY)


def plank_door(P, fr, u, v0, w, h, kind="pointed", frame_mat=STONE, t=0.24, depth=0.34, k=1.0, rise=None,
               hood=True, step=True, lamp=True):
    out, hs = opening(w, h, kind, k, rise)
    out = shift(out, u, v0)
    hole(fr, u - w / 2 - t - 0.1, u + w / 2 + t + 0.1, v0 - 0.1, v0 + h + t + 0.25)
    fface(P, fr, out, -0.06, DARK)
    n = max(3, int(round(w / 0.19)))
    for i in range(n):
        x0 = u - w / 2 + w * i / n + 0.008
        x1 = u - w / 2 + w * (i + 1) / n - 0.008
        pl = clip_poly(clip_poly(out, -1.0, 0.0, -x0), 1.0, 0.0, x1)
        if len(pl) >= 3:
            fpoly(P, fr, pl, -0.05, 0.04 + 0.012 * ((i * 7) % 3) / 2, TIMBER, back=False)
    for vv in (0.18, 0.5, 0.82):
        y = v0 + hs * vv
        fbox(P, fr, u - w / 2 + 0.04, u + w / 2 - 0.2, y, y + 0.07, 0.05, 0.08, IRON)
        tube(P, fr.p(u + w / 2 - 0.2, y + 0.035, 0.065), fr.U, [(0.06, 0.0), (0.06, 0.02)], 8, IRON,
             cap_top=True, cap_bot=True)
        for q in range(n):
            xq = u - w / 2 + w * (q + 0.5) / n
            fbox(P, fr, xq - 0.022, xq + 0.022, y + 0.013, y + 0.057, 0.08, 0.1, IRON)
    tube(P, fr.p(u + w * 0.28, v0 + hs * 0.52, 0.05), fr.N, [(0.08, 0.0), (0.08, 0.04)], 8, IRON, cap_top=True)
    ring = circle(0.0, -0.12, 0.09, 8)
    for q in range(8):
        a, b = ring[q], ring[(q + 1) % 8]
        fbeam(P, fr, (u + w * 0.28 + a[0], v0 + hs * 0.52 + a[1]), (u + w * 0.28 + b[0], v0 + hs * 0.52 + b[1]),
              0.02, 0.1, 0.12, IRON)
    fring(P, fr, out, t, 0.04, depth, frame_mat, w_out=0.0)
    fring(P, fr, out, 0.07, 0.04, depth - 0.08, frame_mat, w_out=0.04)
    if hood and kind != "rect":
        arc = shift(arch_curve(w + 2 * t + 0.10, hs, kind, k, rise), u, v0)
        fring(P, fr, arc, 0.11, 0.0, depth + 0.07, frame_mat, closed=False)
    if step and v0 < 0.01:
        fbox(P, fr, u - w / 2 - t - 0.15, u + w / 2 + t + 0.15, 0.0, 0.16, 0.0, 0.55, STONE_D)
        fbox(P, fr, u - w / 2 - t, u + w / 2 + t, 0.16, 0.30, 0.0, 0.28, STONE_D)
    if lamp and v0 < 0.01 and LIT.random() < 0.7:
        wall_lantern(P, fr, u + (w / 2 + t + 0.45) * (1 if LIT.random() < 0.5 else -1), hs + 0.3)


def wall_lantern(P, fr, u, v):
    hole(fr, u - 0.2, u + 0.2, v - 0.55, v + 0.25)
    fbox(P, fr, u - 0.06, u + 0.06, v - 0.2, v + 0.2, 0.0, 0.04, IRON)
    fbeam(P, fr, (u, v + 0.1), (u, v + 0.1), 0.03, 0.0, 0.45, IRON)
    fbox(P, fr, u - 0.02, u + 0.02, v - 0.05, v + 0.14, 0.03, 0.45, IRON)
    fbox(P, fr, u - 0.13, u + 0.13, v - 0.45, v - 0.1, 0.32, 0.58, LANTERN)
    for a in (-0.13, 0.13):
        for b in (0.32, 0.58):
            fbox(P, fr, u + a - 0.015, u + a + 0.015, v - 0.47, v - 0.08, b - 0.015, b + 0.015, IRON)
    c = fr.p(u, v - 0.08, 0.45)
    tube(P, c, fr.V, [(0.21, 0.0), (0.03, 0.18)], 4, IRON, smooth=False, a0=math.pi / 4)
    fbox(P, fr, u - 0.15, u + 0.15, v - 0.5, v - 0.45, 0.3, 0.6, IRON)


def gutter(P, a, b, drop_at=(), z_ground=0.0, wall_out=None):
    """Lead gutter from a to b (on the eave line), downpipes at the given points down to the ground."""
    a, b = Vector(a), Vector(b)
    tube(P, a, b - a, [(0.11, 0.0), (0.11, (b - a).length)], 8, IRON, cap_top=True, cap_bot=True)
    for p in drop_at:
        p = Vector(p)
        top = Vector((p.x, p.y, a.z))
        rod(P, top, top - Vector((0, 0, 0.5)), 0.055, 8, IRON)
        w = Vector(wall_out) if wall_out is not None else Vector((0, 0, 0))
        mid = top - Vector((0, 0, 0.5)) - w * 0.25
        rod(P, top - Vector((0, 0, 0.5)), mid, 0.055, 8, IRON)
        bot = Vector((mid.x, mid.y, z_ground + 0.35))
        rod(P, mid, bot, 0.055, 8, IRON)
        rod(P, bot, bot + w * 0.25 - Vector((0, 0, 0.25)), 0.055, 8, IRON)
        zz = bot.z + 0.6
        while zz < mid.z - 0.2:
            boxr(P, mid.x - 0.08, mid.x + 0.08, mid.y - 0.08, mid.y + 0.08, zz, zz + 0.05, IRON)
            zz += 1.8


def ivy(P, fr, u, height, spread, seed, w=0.08):
    """A patch of ivy climbing a wall from the ground: stems and overlapping leaves."""
    rnd = random.Random(seed)
    stems = []
    for s_ in range(rnd.randint(3, 5)):
        x, y = u + rnd.uniform(-spread * 0.3, spread * 0.3), 0.0
        pts = [(x, y)]
        top = height * rnd.uniform(0.55, 1.0)
        while y < top:
            x += rnd.uniform(-0.35, 0.35)
            x = max(u - spread / 2, min(u + spread / 2, x))
            y += rnd.uniform(0.3, 0.5)
            pts.append((x, y))
        stems.append(pts)
        for i in range(len(pts) - 1):
            fbeam(P, fr, pts[i], pts[i + 1], 0.04, w, w + 0.03, TIMBER)
    for pts in stems:
        for i in range(len(pts) - 1):
            (x0, y0), (x1, y1) = pts[i], pts[i + 1]
            for _ in range(int(42 * (1.0 - 0.5 * y0 / max(height, 1.0)))):
                t = rnd.random()
                cx = x0 + (x1 - x0) * t + rnd.gauss(0, 0.28)
                cy = y0 + (y1 - y0) * t + rnd.gauss(0, 0.12)
                if cy < 0.05:
                    continue
                sz = rnd.uniform(0.11, 0.2)
                a = rnd.uniform(0, 2 * math.pi)
                tilt = rnd.uniform(0.02, 0.12)
                c = fr.p(cx, cy, w + 0.02 + rnd.uniform(0, 0.12))
                du = fr.U * math.cos(a) + fr.V * math.sin(a)
                dv = fr.U * -math.sin(a) + fr.V * math.cos(a)
                n_off = fr.N * tilt
                P.face([c - du * sz, c - dv * sz * 0.8 + n_off, c + du * sz, c + dv * sz * 0.8 + n_off], IVY,
                       want=fr.N)


def barrel(P, x, y, z=0.0, r=0.32, h=0.85):
    tube(P, (x, y, z), Z, [(r, 0.0), (r * 1.13, h * 0.5), (r, h)], 12, TIMBER, cap_top=True)
    for hz in (0.08, 0.3, h - 0.38, h - 0.14):
        rr = r + (r * 0.13) * math.sin(math.pi * (hz + 0.03) / h) + 0.012
        tube(P, (x, y, z + hz), Z, [(rr, 0.0), (rr, 0.06)], 12, IRON)


def crate(P, x, y, z, s, rot=0.0):
    A = Vector((math.cos(rot), math.sin(rot), 0))
    B = Vector((-math.sin(rot), math.cos(rot), 0))
    c = Vector((x, y, z + s / 2))
    obox(P, c, A, B, Z, s / 2, s / 2, s / 2, TIMBER)
    for e in (-1, 1):
        for f in (-1, 1):
            obox(P, c + A * e * (s / 2 - 0.03) + B * f * (s / 2 - 0.03), A, B, Z, 0.035, 0.035, s / 2 + 0.01,
                 TIMBER)
    for e in (-1, 1):
        obox(P, c + Z * e * (s / 2 - 0.03), A, B, Z, s / 2 + 0.01, s / 2 + 0.01, 0.03, TIMBER)


def bench(P, fr, u, w=1.6):
    fbox(P, fr, u - w / 2, u + w / 2, 0.42, 0.48, 0.05, 0.42, TIMBER)
    for e in (-1, 1):
        fbox(P, fr, u + e * (w / 2 - 0.12) - 0.04, u + e * (w / 2 - 0.12) + 0.04, 0.0, 0.42, 0.1, 0.38, TIMBER)


def cart(P, x, y, rot=0.0):
    A = Vector((math.cos(rot), math.sin(rot), 0))
    B = Vector((-math.sin(rot), math.cos(rot), 0))
    c = Vector((x, y, 0.0))
    obox(P, c + Z * 0.75, A, B, Z, 1.1, 0.6, 0.04, TIMBER)
    for e in (-1, 1):
        obox(P, c + Z * 0.95 + B * e * 0.6, A, B, Z, 1.1, 0.03, 0.2, TIMBER)
        obox(P, c + Z * 0.95 + A * e * 1.1, A, B, Z, 0.03, 0.6, 0.2, TIMBER)
        hub = c + Z * 0.55 + B * e * 0.7
        tube(P, hub - B * 0.05, B, [(0.55, 0.0), (0.55, 0.1)], 16, TIMBER, cap_top=True, cap_bot=True)
        tube(P, hub - B * 0.06, B, [(0.58, 0.0), (0.58, 0.12)], 16, IRON)
    obox(P, c + Z * 0.55, B, A, Z, 0.8, 0.04, 0.04, IRON)
    for e in (-1, 1):
        beam(P, c + A * 1.0 + B * e * 0.4 + Z * 0.7, c + A * 2.6 + B * e * 0.35 + Z * 0.35, 0.06, 0.06, TIMBER)
    for q in range(3):
        crate(P, *(c + A * (-0.6 + q * 0.55)).xy, 0.79, 0.42, rot + q * 0.2)


def banner(P, fr, u, v, w=1.0, h=3.0, mat=CLOTH):
    rod(P, fr.p(u, v, 0.0), fr.p(u, v, 0.9), 0.025, 6, IRON)
    tube(P, fr.p(u - w / 2 - 0.08, v, 0.8), fr.U, [(0.025, 0.0), (0.025, w + 0.16)], 6, GILT, cap_top=True,
         cap_bot=True)
    pts = [(u - w / 2, v), (u + w / 2, v), (u + w / 2, v - h), (u, v - h - 0.35), (u - w / 2, v - h)]
    fpoly(P, Fr(fr.p(0, 0, 0.8), fr.U), shift(pts, 0, 0), -0.01, 0.01, mat)
    for k in range(3):
        fbox(P, Fr(fr.p(0, 0, 0.8), fr.U), u - w / 2 + 0.08, u + w / 2 - 0.08, v - 0.4 - k * 0.12,
             v - 0.36 - k * 0.12, 0.0, 0.016, GILT)
    fbox(P, Fr(fr.p(0, 0, 0.8), fr.U), u - 0.18, u + 0.18, v - h * 0.55 - 0.2, v - h * 0.55 + 0.2, 0.0, 0.016, GILT)


# ---------------------------------------------------------------- roofs
def roof_rows(P, R, A, B, L, halflen, mat, row=0.27, th=0.05, kick=math.radians(5.0), s_start=0.0):
    """Tile rows on a roof plane. R: centre of the ridge line, A: along the ridge, B: down the slope
    (unit), L: slope length to the eave edge, halflen(s): half length of the row at slope distance s."""
    R, A, B = Vector(R), Vector(A).normalized(), Vector(B).normalized()
    Cn = A.cross(B)
    if Cn.z < 0:
        Cn = -Cn
    Bk = B * math.cos(kick) + Cn * math.sin(kick)
    Ck = Cn * math.cos(kick) - B * math.sin(kick)
    n = max(1, int(math.ceil((L - s_start) / row)))
    for i in range(n):
        s_bot = L - i * row
        s_top = max(s_start, s_bot - row)
        s_ext = max(s_start, s_top - row * 0.35)
        ln = s_bot - s_ext
        hl = halflen(s_top)
        if hl <= 0.05:
            continue
        v0 = 0.5 * (i % 2)
        # each row laid in short runs, each a little askew, as hand-laid tiles are
        nseg = max(1, int(round(2 * hl / 1.6)))
        sl = 2 * hl / nseg
        for k in range(nseg):
            kk = kick + math.radians(ROOFRND.uniform(-1.6, 1.6))
            Bj = B * math.cos(kk) + Cn * math.sin(kk)
            Cj = Cn * math.cos(kk) - B * math.sin(kk)
            a_off = -hl + sl * (k + 0.5)
            c = R + A * a_off + B * s_ext + Bj * (ln / 2) + Cj * (th / 2 + ROOFRND.uniform(0.0, 0.012))
            obox(P, c, A, Bj, Cj, sl / 2 + 0.004, ln / 2, th / 2, mat,
                 rowmap=(A, 1.0, Bj, (R + B * s_ext).dot(Bj), ln, v0, v0 + 0.5))
    # underlay, seen from below at the eaves
    under = Cn * -0.01
    p = [R + A * -halflen(s_start) + B * s_start, R + A * halflen(s_start) + B * s_start,
         R + A * halflen(L) + B * L, R + A * -halflen(L) + B * L]
    P.face([q + under for q in p], TIMBER, want=-Cn)


def ridge_tiles(P, a, b, r, mat, seg=0.42):
    """Ridge or hip capped by separate half-round tiles, each overlapping the next."""
    a, b = Vector(a), Vector(b)
    d = b - a
    n = max(1, int(d.length / seg))
    step = d / n
    for i in range(n):
        p = a + step * i
        tube(P, p, d, [(r * 0.92, 0.0), (r, 0.03), (r, step.length + 0.04)], 8, mat, cap_top=True)


def gable_roof(P, cx, cy, axis, half_len, half_w, z_eave, rise, mat=TILE, ov=0.4, row=0.27,
               barge=True, cap=True, sides=(-1, 1)):
    A = X if axis == "x" else Y
    Wd = Y if axis == "x" else X
    pitch = math.atan2(rise, half_w)
    R = Vector((cx, cy, z_eave + rise))
    for sg in sides:
        B = Wd * (sg * math.cos(pitch)) - Z * math.sin(pitch)
        L = (half_w + ov) / math.cos(pitch)
        roof_rows(P, R, A, B, L, lambda s: half_len, mat, row)
        if barge:
            for e in (-1, 1):
                p0 = R + A * (e * (half_len - 0.06)) + Z * 0.02
                p1 = p0 + B * L
                beam(P, p0 + B * 0.0 - Vector(B.cross(A)).normalized() * 0.0, p1, 0.08, 0.30, TIMBER,
                     C=(Wd * sg * math.sin(pitch) + Z * math.cos(pitch)).cross(B).normalized())
    if cap:
        ridge_tiles(P, R + Z * 0.08 - A * half_len, R + Z * 0.08 + A * half_len, 0.15, mat)
    return pitch


def hip_roof(P, cx, cy, hx, hy, z_eave, pitch, mat=TILE, row=0.27, cap=True):
    """Hipped roof whose eave edge is the rectangle +-hx, +-hy at z_eave (hx >= hy)."""
    swap = hy > hx
    if swap:
        hx, hy = hy, hx
    Al = Y if swap else X
    Ws = X if swap else Y
    rise = hy * math.tan(pitch)
    R0 = Vector((cx, cy, z_eave + rise))
    rx = hx - hy
    L = hy / math.cos(pitch)
    cp = math.cos(pitch)
    for sg in (-1, 1):
        B = Ws * (sg * cp) - Z * math.sin(pitch)
        roof_rows(P, R0, Al, B, L, lambda s: rx + s * cp + 0.05, mat, row)
        B2 = Al * (sg * cp) - Z * math.sin(pitch)
        roof_rows(P, R0 + Al * (sg * rx), Ws, B2, L, lambda s: s * cp + 0.05, mat, row)
    if cap:
        top = R0 + Z * 0.08
        if rx > 0.05:
            ridge_tiles(P, top - Al * rx, top + Al * rx, 0.15, mat)
        for sa in (-1, 1):
            for sb in (-1, 1):
                ridge_tiles(P, top + Al * (sa * rx),
                            Vector((cx, cy, z_eave)) + Al * (sa * hx) + Ws * (sb * hy) + Z * 0.1, 0.13, mat)
    return R0.z


def cone_roof(P, cx, cy, z0, r0, h, mat=SLATE, segs=20, row=0.30, a0=0.0, smooth=True):
    L = math.hypot(r0, h)
    n = max(2, int(math.ceil(L / row)))
    for i in range(n):
        f0 = i / n
        f1 = min(1.0, (i + 1.35) / n)
        ra, za = r0 * (1 - f0), z0 + h * f0
        rb, zb = r0 * (1 - f1), z0 + h * f1
        lip = 0.04
        v0 = 0.5 * (i % 2)
        tube(P, (cx, cy, 0.0), Z, [(ra + lip, za - lip * 0.6), (rb, zb)], segs, mat, smooth=smooth, a0=a0,
             vmap=[v0 + 0.5, v0], su=1.0)
    tube(P, (cx, cy, 0.0), Z, [(r0 * 0.995, z0 - 0.02), (0.0, z0 - 0.02)], segs, TIMBER, smooth=False, a0=a0)
    return z0 + h


def dormer_y(P, x, y_wall, sy, ze, pitch, inset=1.2, w=1.0, h=1.2, wall=STONE):
    """Small gabled dormer on a roof slope that faces sy (-1 front, +1 back); y_wall is the eave wall."""
    tp = math.tan(pitch)
    yf = y_wall - sy * inset
    zb = ze + inset * tp
    y0, y1 = sorted((yf, yf - sy * 2.6))
    boxr(P, x - w / 2 - 0.15, x + w / 2 + 0.15, y0, y1, zb - 0.5, zb + h + 0.3, wall)
    frd = Fr((x, yf, zb), X * -sy)
    casement(P, frd, 0.0, 0.1, w * 0.75, h - 0.1)
    dr = (w / 2 + 0.15) * math.tan(math.radians(50))
    gable_roof(P, x, yf - sy * 1.2, "y", 1.5, w / 2 + 0.15, zb + h + 0.3, dr, TILE, ov=0.15, barge=True)
    fpoly(P, frd, [(-w / 2 - 0.15, h + 0.3), (w / 2 + 0.15, h + 0.3), (0.0, h + 0.3 + dr)], -0.3, 0.0, wall)


def quoins(P, cx, cy, sx, sy, z0, z1, mat=STONE, proj=0.045):
    """Long-and-short corner stones on the corner (cx, cy) whose outward sides are sx, sy."""
    z = z0
    k = 0
    while z + 0.3 < z1:
        hgt = 0.38 if k % 2 == 0 else 0.32
        la, lb = (0.75, 0.42) if k % 2 == 0 else (0.42, 0.75)
        x0, x1 = sorted((cx, cx + sx * proj))
        y0, y1 = sorted((cy + sy * proj, cy - sy * la))
        boxr(P, x0, x1, y0, y1, z + 0.012, z + hgt - 0.012, mat)
        x0, x1 = sorted((cx + sx * proj, cx - sx * lb))
        y0, y1 = sorted((cy, cy + sy * proj))
        boxr(P, x0, x1, y0, y1, z + 0.012, z + hgt - 0.012, mat)
        z += hgt
        k += 1


def curved_bracket(P, fr, u, v_top, reach, drop, w=0.16, d=0.18):
    """A carved curved brace in the plane (fr.N, up) at u: from the wall up and out to the jetty."""
    side = Fr(fr.p(u, 0.0, 0.0), fr.N, Z)
    pts = []
    for k in range(7):
        a = math.pi / 2 * k / 6
        pts.append((reach * (1 - math.cos(a)), v_top - drop + drop * math.sin(a)))
    for k in range(6):
        fbeam(P, side, pts[k], pts[k + 1], 0.15, -d / 2, d / 2, TIMBER)
    tube(P, side.p(0.06, v_top - drop - 0.05, -d / 2), side.N, [(0.09, 0.0), (0.09, d)], 8, TIMBER,
         cap_top=True, cap_bot=True)
    fbox(P, side, 0.0, 0.08, v_top - drop - 0.35, v_top - drop + 0.05, -d / 2 - 0.02, d / 2 + 0.02, TIMBER)


def statue(P, fr, u, v, w):
    """A robed figure on a corbel, in a canopied niche."""
    out, hs = opening(0.8, 2.3, "pointed", 0.9)
    out = shift(out, u, v)
    hole(fr, u - 0.6, u + 0.6, v - 0.4, v + 3.0)
    fface(P, fr, out, w + 0.005, STONE_D)
    fring(P, fr, out, 0.1, w, w + 0.18, STONE, w_out=w)
    fbox(P, fr, u - 0.35, u + 0.35, v - 0.3, v, w, w + 0.4, STONE)
    tube(P, fr.p(u, v - 0.3, w + 0.2), -fr.V, [(0.32, 0.0), (0.1, 0.35)], 8, STONE, smooth=False)
    base = fr.p(u, v, w + 0.22)
    tube(P, base, fr.V, [(0.22, 0.0), (0.2, 0.25), (0.15, 1.15), (0.17, 1.3), (0.06, 1.42)], 10, STONE)
    tube(P, base + fr.V * 1.42, fr.V, [(0.0, 0.0), (0.1, 0.06), (0.11, 0.17), (0.0, 0.29)], 8, STONE)
    for sg in (-1, 1):
        beam(P, base + fr.V * 1.22 + fr.U * sg * 0.15, base + fr.V * 0.85 + fr.U * sg * 0.06 + fr.N * 0.14,
             0.08, 0.08, STONE, C=fr.U)
    c = shift([(-0.48, 2.3), (0.48, 2.3), (0.0, 3.0)], u, v)
    fpoly(P, fr, c, w, w + 0.35, STONE)
    pinnacle(P, *fr.p(u + 0.52, v + 2.1, w + 0.2).xy, fr.O.z + v + 2.1, 0.16, 0.8)
    pinnacle(P, *fr.p(u - 0.52, v + 2.1, w + 0.2).xy, fr.O.z + v + 2.1, 0.16, 0.8)


def cresting(P, a, b, step=0.45, h=0.45):
    """Lead cresting along a ridge: a rail with fleur-de-lis cut from sheet."""
    a, b = Vector(a), Vector(b)
    d = b - a
    rod(P, a, b, 0.025, 6, IRON)
    n = int(d.length / step)
    A = d.normalized()
    for k in range(n + 1):
        p = a + d * (k / max(n, 1))
        fr = Fr(p, A)
        fpoly(P, fr, [(-0.03, 0.0), (0.03, 0.0), (0.03, h * 0.55), (0.12, h * 0.75), (0.04, h * 0.7), (0.0, h),
                      (-0.04, h * 0.7), (-0.12, h * 0.75), (-0.03, h * 0.55)], -0.012, 0.012, IRON)


def flagstones(P, x0, x1, y0, y1, z, seed, size=0.75):
    rnd = random.Random(seed)
    y = y0
    while y < y1 - 0.1:
        hh = min(size * rnd.uniform(0.75, 1.2), y1 - y)
        x = x0 - rnd.uniform(0, size)
        while x < x1:
            ww = size * rnd.uniform(0.8, 1.5)
            a, b = max(x, x0), min(x + ww, x1)
            if b - a > 0.15:
                t = z + rnd.uniform(0.03, 0.06)
                f_before = len(P.bm.faces)
                tbox(P, (a + b) / 2, y + hh / 2, z, t, (b - a) / 2 - 0.012, hh / 2 - 0.012, (b - a) / 2 - 0.03,
                     hh / 2 - 0.03, STONE_D)
                tone = rnd.randint(1, 1000)
                P.bm.faces.ensure_lookup_table()
                for f in list(P.bm.faces)[f_before:]:
                    f[P.tone] = tone
            x += ww
        y += hh


def finial(P, x, y, z, h=1.6, mat=GILT, cross=False):
    rod(P, (x, y, z), (x, y, z + h), 0.04, 6, IRON)
    tube(P, (x, y, z + h * 0.45), Z, [(0.0, -0.12), (0.12, 0.0), (0.0, 0.12)], 10, mat)
    if cross:
        boxr(P, x - 0.03, x + 0.03, y - 0.03, y + 0.03, z + h, z + h + 0.9, mat)
        boxr(P, x - 0.3, x + 0.3, y - 0.03, y + 0.03, z + h + 0.5, z + h + 0.58, mat)


def pinnacle(P, x, y, z, s=0.5, h=2.4, mat=STONE):
    """Pinnacle: panelled shaft with gablets, crocketed spirelet and a finial."""
    hs = h * 0.45
    boxr(P, x - s / 2 - 0.04, x + s / 2 + 0.04, y - s / 2 - 0.04, y + s / 2 + 0.04, z, z + 0.12, mat)
    boxr(P, x - s / 2, x + s / 2, y - s / 2, y + s / 2, z + 0.12, z + hs, mat)
    for k in range(4):                                               # blind tracery panel and gablet per face
        a = k * math.pi / 2
        n = Vector((math.cos(a), math.sin(a), 0.0))
        fr = Fr(Vector((x, y, z)) + n * (s / 2), Vector((-n.y, n.x, 0.0)))
        if fr.N.dot(n) < 0:
            fr = Fr(Vector((x, y, z)) + n * (s / 2), Vector((n.y, -n.x, 0.0)))
        pw = s * 0.6
        out, hsp = opening(pw, hs * 0.7, "pointed", 0.9, n=5)
        fface(P, fr, shift(out, 0.0, 0.2), 0.005, STONE_D)
        fring(P, fr, shift(out, 0.0, 0.2), 0.035, 0.0, 0.03, mat, w_out=0.0)
        fpoly(P, fr, [(-s / 2 - 0.02, hs - 0.02), (s / 2 + 0.02, hs - 0.02), (0.0, hs + s * 0.55)], -s / 2, 0.04, mat)
    tube(P, (x, y, z + hs), Z, [(s * 0.72, 0.0), (0.0, h * 0.55)], 4, mat, smooth=False, a0=math.pi / 4)
    for k in range(4):                                               # crockets up the four arrises
        a = math.pi / 4 + k * math.pi / 2
        for q in range(1, 4):
            f = q / 4.2
            r = s * 0.72 * (1 - f) + 0.05
            c = Vector((x + math.cos(a) * r, y + math.sin(a) * r, z + hs + h * 0.55 * f))
            A = Vector((math.cos(a), math.sin(a), 0.0))
            obox(P, c, A, Vector((-A.y, A.x, 0.0)), Z, 0.07, 0.05, 0.05, mat)
            obox(P, c + A * 0.04 + Z * 0.06, A, Vector((-A.y, A.x, 0.0)), Z, 0.035, 0.04, 0.04, mat)
    tube(P, (x, y, z + hs + h * 0.55 - 0.05), Z, [(0.0, 0.0), (0.09, 0.06), (0.05, 0.14), (0.1, 0.2),
                                                  (0.0, 0.32)], 6, mat, smooth=False)


def chimney(P, x, y, z0, z1, w=0.9, d=0.7):
    boxr(P, x - w / 2, x + w / 2, y - d / 2, y + d / 2, z0, z1, STONE)
    boxr(P, x - w / 2 - 0.06, x + w / 2 + 0.06, y - d / 2 - 0.06, y + d / 2 + 0.06, z1 - 0.9, z1 - 0.78, STONE)
    boxr(P, x - w / 2 - 0.08, x + w / 2 + 0.08, y - d / 2 - 0.08, y + d / 2 + 0.08, z1, z1 + 0.15, STONE)
    boxr(P, x - w / 2 - 0.04, x + w / 2 + 0.04, y - d / 2 - 0.04, y + d / 2 + 0.04, z1 + 0.15, z1 + 0.22, STONE)
    npots = 2 if w > 0.85 else 1
    for i in range(npots):
        px = x + (i - (npots - 1) / 2) * w * 0.45
        tube(P, (px, y, z1 + 0.22), Z, [(0.15, 0.0), (0.12, 0.38), (0.15, 0.42), (0.15, 0.48), (0.11, 0.48),
                                        (0.11, 0.2)], 10, TILE)


def merlons(P, fr, u0, u1, v0, h, thick, mat=STONE, mw=1.0, gap=0.7, slits=True):
    n = max(1, int((u1 - u0 + gap) // (mw + gap)))
    span = n * mw + (n - 1) * gap
    start = (u0 + u1) / 2 - span / 2
    for i in range(n):
        a = start + i * (mw + gap)
        fbox(P, fr, a, a + mw, v0, v0 + h, -thick, 0.0, mat)
        fbox(P, fr, a - 0.05, a + mw + 0.05, v0 + h, v0 + h + 0.12, -thick - 0.05, 0.06, mat)
        if slits and mw >= 0.9:
            fbox(P, fr, a + mw / 2 - 0.05, a + mw / 2 + 0.05, v0 + 0.25, v0 + h - 0.3, 0.0, 0.005, DARK)
            for sg in (-1, 1):                                       # splay of the merlon's slit
                fbeam(P, fr, (a + mw / 2 + sg * 0.09, v0 + 0.22), (a + mw / 2 + sg * 0.09, v0 + h - 0.27), 0.06,
                      0.0, 0.05, mat)
        if i < n - 1:                                                # sloped sill of the embrasure
            g0, g1 = a + mw, a + mw + gap
            P.face([fr.p(g0, v0 + 0.02, 0.06), fr.p(g1, v0 + 0.02, 0.06), fr.p(g1, v0 + 0.1, -thick),
                    fr.p(g0, v0 + 0.1, -thick)], mat, want=fr.V + fr.N * 0.2)
            fbox(P, fr, g0, g1, v0 - 0.04, v0 + 0.02, -thick, 0.1, mat)


def corbel_table(P, fr, u0, u1, v, step=0.9, mat=STONE, proj=0.25):
    n = int((u1 - u0) // step)
    off = ((u1 - u0) - n * step) / 2
    for i in range(n + 1):
        a = u0 + off + i * step
        fbox(P, fr, a - 0.12, a + 0.12, v - 0.30, v, 0.0, proj * 0.6, mat)
        fbox(P, fr, a - 0.12, a + 0.12, v - 0.12, v, 0.0, proj, mat)
    fbox(P, fr, u0, u1, v, v + 0.22, 0.0, proj + 0.05, mat)


def buttress(P, fr, u, tiers, width, mat=STONE, slope=1.3):
    """Buttress against a wall: tiers [(z_top, projection)] from the bottom, set-offs sloped."""
    side = Fr(fr.O + fr.U * u, fr.N, Z)            # u' out of the wall, v up
    pts = [(0.0, 0.0), (tiers[0][1], 0.0)]
    for i, (zt, pr) in enumerate(tiers):
        nxt = tiers[i + 1][1] if i + 1 < len(tiers) else 0.0
        pts.append((pr, zt))
        pts.append((nxt, zt + (pr - nxt) * slope))
    fpoly(P, side, pts, -width / 2, width / 2, mat)
    for i, (zt, pr) in enumerate(tiers):                              # weathering caps with a drip at each set-off
        nxt = tiers[i + 1][1] if i + 1 < len(tiers) else 0.0
        e = 0.06
        cap = [(nxt - 0.02, zt + (pr - nxt) * slope + 0.02), (nxt, zt + (pr - nxt) * slope + 0.1),
               (pr + e, zt + 0.08), (pr + e, zt - 0.06), (pr, zt - 0.06)]
        fpoly(P, side, [(pr + e, zt - 0.06), (pr + e, zt + 0.08), (nxt, zt + (pr - nxt) * slope + 0.1),
                        (nxt, zt + (pr - nxt) * slope - 0.02), (pr, zt - 0.06)], -width / 2 - e, width / 2 + e, mat)
        z0 = tiers[i - 1][0] + 0.15 if i else 0.0
        zz = z0 + 0.42                                               # coursing joints on the buttress face
        while zz < zt - 0.2:
            fbox(P, side, pr - 0.004, pr + 0.012, zz, zz + 0.02, -width / 2 - 0.004, width / 2 + 0.004, STONE_D)
            zz += 0.42
    return side


# =============================================================================
# 4. THE BUILDINGS
# =============================================================================
def timber_facade(P, fr, hw, H, rnd, kids_shutters=None, windows=None, end_bays_braced=True, flowers=None,
                  pattern="cross"):
    """Close-studded / braced timber frame on plaster, with casements."""
    T, D = 0.22, 0.09
    fbox(P, fr, -hw, hw, 0.0, 0.26, -0.02, D + 0.03, TIMBER)           # sill beam
    fbox(P, fr, -hw, hw, H - 0.22, H, -0.02, D, TIMBER)                 # head plate
    nb = max(2, int(round(2 * hw / 2.1)))
    us = [-hw + 2 * hw * k / nb for k in range(nb + 1)]
    for k, uk in enumerate(us):
        a = max(-hw, uk - T / 2)
        b = min(hw, uk + T / 2)
        fbox(P, fr, a, b, 0.26, H - 0.22, -0.02, D, TIMBER)
        for vv in (0.13, H - 0.11, 1.01):                             # oak pegs at the joints
            fbox(P, fr, (a + b) / 2 - 0.025, (a + b) / 2 + 0.025, vv - 0.025, vv + 0.025, D, D + 0.025, TIMBER)
        if 0 < k < nb:                                                # carved post heads
            fbox(P, fr, a - 0.04, b + 0.04, H - 0.5, H - 0.22, -0.02, D + 0.04, TIMBER)
    fbox(P, fr, -hw, hw, 0.92, 1.10, -0.02, D * 0.9, TIMBER)            # sill rail
    for k in range(nb):
        ua, ub = us[k] + T / 2, us[k + 1] - T / 2
        bw = ub - ua
        is_end = k in (0, nb - 1)
        win = windows(k, nb) if windows is not None else (not (is_end and end_bays_braced and nb >= 3))
        if win:
            ww = min(1.35, bw - 0.25)
            uc = (ua + ub) / 2
            casement(P, fr, uc, 1.22, ww, min(1.45, H - 1.62), flowers=flowers)
            if pattern == "cross":                                   # St Andrew's cross below the window
                fbeam(P, fr, (ua, 0.26), (ub, 0.92), 0.13, -0.01, D * 0.8, TIMBER)
                fbeam(P, fr, (ua, 0.92), (ub, 0.26), 0.13, -0.01, D * 0.8, TIMBER)
            elif pattern == "lozenge":                               # lozenge with a cross inside
                m, mv = (ua + ub) / 2, 0.59
                for p0, p1 in (((ua, mv), (m, 0.26)), ((m, 0.26), (ub, mv)), ((ub, mv), (m, 0.92)),
                               ((m, 0.92), (ua, mv))):
                    fbeam(P, fr, p0, p1, 0.11, -0.01, D * 0.8, TIMBER)
                fbox(P, fr, m - 0.05, m + 0.05, 0.26, 0.92, -0.01, D * 0.6, TIMBER)
            elif pattern == "close":                                 # close studding
                n_ = max(2, int(bw / 0.42))
                for q in range(1, n_):
                    x = ua + bw * q / n_
                    fbox(P, fr, x - 0.06, x + 0.06, 0.26, 0.92, -0.01, D * 0.8, TIMBER)
            else:                                                    # fan of curved braces
                m = (ua + ub) / 2
                for q in range(4):
                    a = math.pi * (q + 0.5) / 4
                    fbeam(P, fr, (m, 0.28), (m + math.cos(a) * bw * 0.5, 0.28 + math.sin(a) * 0.62), 0.09, -0.01,
                          D * 0.8, TIMBER)
            for sg in (-1, 1):                                       # carved window posts
                fbox(P, fr, uc + sg * (ww / 2 + 0.11) - 0.05, uc + sg * (ww / 2 + 0.11) + 0.05, 1.12,
                     1.22 + min(1.45, H - 1.62), -0.01, D * 0.9, TIMBER)
            if kids_shutters is not None:
                sw = min(ww / 2, (bw - ww) / 2 - 0.02)
                if sw > 0.22:
                    for sgn in (-1, 1):
                        x0 = uc + sgn * (ww / 2 + 0.07)
                        fbox(kids_shutters, fr, min(x0, x0 + sgn * sw), max(x0, x0 + sgn * sw),
                             1.22, 1.22 + min(1.45, H - 1.62), 0.02, 0.06, PAINT)
        else:
            # a 'man' figure: curved-looking braces rising to the post
            sgn = -1 if k == 0 else 1
            if sgn < 0:
                fbeam(P, fr, (ua, 0.26), (ub, H * 0.62), 0.16, -0.01, D * 0.85, TIMBER)
                fbeam(P, fr, (ua, H - 0.22), (ub, H * 0.40), 0.14, -0.01, D * 0.85, TIMBER)
            else:
                fbeam(P, fr, (ub, 0.26), (ua, H * 0.62), 0.16, -0.01, D * 0.85, TIMBER)
                fbeam(P, fr, (ub, H - 0.22), (ua, H * 0.40), 0.14, -0.01, D * 0.85, TIMBER)
            fbox(P, fr, ua, ub, H * 0.5 - 0.08, H * 0.5 + 0.08, -0.02, D * 0.7, TIMBER)
            um = (ua + ub) / 2
            fbox(P, fr, um - 0.07, um + 0.07, 0.26, H - 0.22, -0.02, D * 0.6, TIMBER)
            if pattern in ("close", "lozenge"):
                for q in (0.25, 0.75):
                    x = ua + (ub - ua) * q
                    fbox(P, fr, x - 0.05, x + 0.05, 0.26, H - 0.22, -0.015, D * 0.55, TIMBER)


def timber_gable(P, fr, hw, rise, rnd):
    """Timber frame and windows on a gable triangle (v from 0 at the eaves)."""
    T, D = 0.2, 0.09
    fbox(P, fr, -hw, hw, 0.0, 0.24, -0.02, D + 0.03, TIMBER)
    fpoly(P, fr, [(-hw, 0.0), (hw, 0.0), (0.0, rise)], -0.30, 0.0, PLASTER, back=False)
    slope = rise / hw

    def top(u):
        return rise - abs(u) * slope

    collar = rise * 0.46
    cw = hw * (1 - 0.46) - 0.1
    fbox(P, fr, -cw, cw, collar - 0.09, collar + 0.09, -0.02, D, TIMBER)
    for uu in (-0.85, 0.85):
        fbox(P, fr, uu - T / 2, uu + T / 2, 0.24, top(abs(uu)) - 0.1, -0.02, D, TIMBER)
    for sgn in (-1, 1):
        x = sgn * hw * 0.62
        fbox(P, fr, x - T / 2, x + T / 2, 0.24, top(abs(x) + T / 2) - 0.05, -0.02, D, TIMBER)
        fbeam(P, fr, (sgn * (hw - 0.2), 0.24), (sgn * 0.95, collar - 0.05), 0.14, -0.01, D * 0.85, TIMBER)
    casement(P, fr, 0.0, 0.62, 1.15, min(1.3, collar - 0.95))
    if rise - collar > 2.0:
        casement(P, fr, 0.0, collar + 0.35, 0.55, min(0.9, rise - collar - 1.5))
    # edge rafters along the slopes
    for sgn in (-1, 1):
        fbeam(P, fr, (sgn * hw, 0.1), (0.0, rise - 0.05), 0.22, -0.02, D, TIMBER)


def oriel(P, fr, u, v0, H, w=2.2, d=0.75):
    """A three-sided timber oriel window on a carved corbel, under its own tiled roof."""
    hw = w / 2
    sides = [((-hw, 0.0), (-hw + 0.35, d)), ((-hw + 0.35, d), (hw - 0.35, d)), ((hw - 0.35, d), (hw, 0.0))]
    hh = H - 0.75
    for (a0, b0), (a1, b1) in sides:
        p0 = fr.p(u + a0, 0.0, b0)
        p1 = fr.p(u + a1, 0.0, b1)
        U = (p1 - p0).normalized()
        f2 = Fr(Vector((p0.x, p0.y, fr.O.z)), U)
        ln = (p1 - p0).length
        fbox(P, f2, 0.0, ln, v0, v0 + 0.55, -0.05, 0.06, PLASTER)
        fbeam(P, f2, (0.0, v0 + 0.05), (ln, v0 + 0.5), 0.08, 0.0, 0.08, TIMBER)
        fbeam(P, f2, (0.0, v0 + 0.5), (ln, v0 + 0.05), 0.08, 0.0, 0.08, TIMBER)
        fbox(P, f2, 0.0, ln, v0 + 0.55, v0 + 0.65, -0.05, 0.1, TIMBER)
        fbox(P, f2, 0.0, ln, v0 + 0.65, v0 + hh, -0.08, -0.04, PLASTER)
        casement(P, f2, ln / 2, v0 + 0.72, max(0.4, ln - 0.25), hh - 0.85, depth=0.07)
        for e in (0.0, ln):
            fbox(P, f2, e - 0.07, e + 0.07, v0, v0 + hh + 0.1, -0.05, 0.1, TIMBER)
    # floor, corbel and roof
    poly = [(u - hw, 0.0), (u + hw, 0.0), (u + hw - 0.35, d), (u - hw + 0.35, d)]
    hfr = Fr(Vector((fr.O.x, fr.O.y, fr.O.z + v0)), fr.U, fr.N)
    fpoly(P, hfr, poly, -0.12, 0.0, TIMBER)
    for k in range(4):
        f = k / 4
        sc = 1 - f * 0.8
        pk = [(u + (x - u) * sc, y * sc) for x, y in poly]
        fpoly(P, Fr(Vector((fr.O.x, fr.O.y, fr.O.z + v0 - 0.12 - 0.18 * (k + 1))), fr.U, fr.N), pk, 0.0, 0.18,
              TIMBER)
    tfr = Fr(Vector((fr.O.x, fr.O.y, fr.O.z + v0 + hh)), fr.U, fr.N)
    fpoly(P, tfr, [(x, y + (0.08 if y > 0 else 0.0)) for x, y in poly], 0.0, 0.12, TIMBER)
    apex = fr.p(u, v0 + hh + 0.9, 0.05)
    base = [fr.p(x, v0 + hh + 0.12, y + 0.12) for x, y in [(u - hw - 0.1, 0.0), (u + hw + 0.1, 0.0),
                                                            (u + hw - 0.3, d + 0.12), (u - hw + 0.3, d + 0.12)]]
    for j in (1, 2, 3):
        j2 = (j + 1) % 4
        P.face([base[j], base[j2], apex], TILE, want=fr.N + fr.V)
        for k in range(1, 7):                                        # tile courses
            t = k / 7.5
            q0 = base[j] + (apex - base[j]) * t
            q1 = base[j2] + (apex - base[j2]) * t
            nrm = (q1 - q0).cross(apex - (q0 + q1) * 0.5)
            if nrm.dot(fr.N + fr.V) < 0:
                nrm = -nrm
            beam(P, q0 + nrm.normalized() * 0.02, q1 + nrm.normalized() * 0.02, 0.05, 0.04, TILE, C=nrm)
    finial(P, apex.x, apex.y, apex.z, 0.5, GILT)


def build_townhouses():
    widths = [7.2, 7.8, 7.0]
    floors = [2, 3, 2]
    D0, J, GH, FH = 7.6, 0.5, 3.8, 3.0
    washes = [(1.0, 0.93, 0.80), (0.98, 0.84, 0.74), (0.93, 0.94, 0.90)]
    edges_x = [-sum(widths) / 2 + sum(widths[:k + 1]) for k in range(3)]

    def wash(co):
        for k, e in enumerate(edges_x):
            if co.x <= e + 1e-3:
                return washes[k]
        return washes[-1]

    P = Part("medieval_townhouses", tints={PLASTER: wash, STONE: (1.0, 0.97, 0.92)})
    kids = []
    rnd = random.Random(31)
    street = Part("opt_street_p70")
    flowers = Part("opt_flowers_p60")
    ivy_p = Part("opt_ivy_p40")
    kids += [street, flowers, ivy_p]
    x = -sum(widths) / 2
    for i, (w, n) in enumerate(zip(widths, floors)):
        xa, xb = x, x + w
        x = xb
        cx, hw = (xa + xb) / 2, w / 2
        shut = Part(f"opt_shutters{i}_p60")
        kids.append(shut)
        # ground floor in stone
        boxr(P, xa, xb, -D0, D0, 0.0, GH, STONE)
        tbox(P, cx, 0.0, 0.0, 0.45, hw, D0 + 0.14, hw, D0 + 0.08, STONE_D)
        for sy in (-1, 1):
            fr = Fr((cx, sy * D0, 0.0), X * -sy)
            for e in (-1, 1):                                        # pilaster strips at the party walls
                fbox(P, fr, e * hw - 0.22, e * hw + 0.22, 0.45, GH - 0.1, 0.0, 0.12, STONE)
            if sy < 0:
                dw = 1.2
                du = hw - 1.35 if i != 1 else -hw + 1.35
                plank_door(P, fr, du, 0.0, dw, 2.65, "pointed", k=0.9)
                sw = w - 4.0
                su = -1.0 if i != 1 else 1.0
                stone_window(P, fr, su, 0.85, sw, 2.25, "seg", lights=3, rise=0.45, t=0.24, depth=0.22,
                             hood=False)
                fbox(P, fr, su - sw / 2, su + sw / 2, 0.75, 0.85, 0.0, 0.55, TIMBER)       # shop counter
                for bk in (-1, 1):
                    fbeam(P, fr, (su + bk * sw * 0.35, 0.3), (su + bk * sw * 0.35, 0.75), 0.08, 0.1, 0.5, TIMBER)
            else:
                plank_door(P, fr, -hw + 1.3, 0.0, 1.0, 2.4, "seg", rise=0.3, hood=False)
                cross_window(P, fr, 1.0, 1.2, 1.2, 1.6)
        # upper floors, each jettied out over the one below
        for k in range(1, n + 1):
            d = D0 + J * k
            dp = D0 + J * (k - 1)
            z0 = GH + FH * (k - 1)
            boxr(P, xa, xb, -d, d, z0, z0 + FH, PLASTER)
            for sy in (-1, 1):
                for jx in np.arange(xa + 0.3, xb - 0.15, 0.55):
                    boxr(P, jx - 0.08, jx + 0.08, sy * (dp - 0.05), sy * (d + 0.03), z0 - 0.20, z0, TIMBER)
                boxr(P, xa, xb, sy * (dp - 0.02), sy * (dp + 0.2), z0 - 0.32, z0 - 0.18, TIMBER)
                fr = Fr((cx, sy * d, z0), X * -sy)
                pat = ("cross", "lozenge", "close", "fan")[(i * 3 + k * 2 + (sy > 0)) % 4]
                oriel_here = (i == 1 and k == 1 and sy < 0)
                timber_facade(P, fr, hw, FH, rnd, kids_shutters=shut if sy < 0 else None,
                              flowers=flowers if sy < 0 else None, pattern=pat,
                              windows=(lambda b, nb: b != nb // 2 and not (b in (0, nb - 1) and nb >= 3))
                              if oriel_here else None)
                frj = Fr((cx, sy * dp, z0), X * -sy)
                for bu in (-hw + 0.18, -hw / 3, hw / 3, hw - 0.18):      # carved curved jetty brackets
                    curved_bracket(P, frj, bu, -0.2, J - 0.08, 0.95)
                fbox(P, frj, -hw, hw, -0.55, -0.32, J - 0.05, J + 0.12, TIMBER)    # moulded bressummer
                fbox(P, frj, -hw, hw, -0.62, -0.55, J - 0.02, J + 0.06, TIMBER)
                if oriel_here:
                    oriel(P, fr, 0.0, 0.35, FH)
            for side in (-1, 1):
                nb_i = i + side
                exposed = nb_i < 0 or nb_i >= len(widths) or k > floors[nb_i]
                if exposed:
                    fr = Fr((cx + side * hw, 0.0, z0), Y * side)
                    timber_facade(P, fr, d, FH, rnd, windows=lambda b, nb: b in (1, nb - 2))
        # gables and roof
        ze = GH + FH * n
        dg = D0 + J * n + 0.25
        rise = hw * math.tan(math.radians(56))
        boxr(P, xa, xb, -dg, dg, ze - 0.02, ze + 0.25, TIMBER)
        for sy in (-1, 1):
            timber_gable(P, Fr((cx, sy * dg, ze), X * -sy), hw, rise, rnd)
        gable_roof(P, cx, 0.0, "y", dg + 0.45, hw, ze, rise, TILE, ov=0.38)
        if i in (0, len(widths) - 1):
            side = -1 if i == 0 else 1
            xe = cx + side * hw
            tp = math.tan(math.radians(56))
            for dy in (-3.2, 2.6):                                   # dormers on the outer slope
                inset = 1.0
                xf = xe - side * inset
                zb = ze + inset * tp
                x0, x1 = sorted((xf, cx))
                boxr(P, x0, x1, dy - 0.8, dy + 0.8, zb - 0.4, zb + 1.45, PLASTER)
                frd = Fr((xf, dy, zb), Y * side)
                fbox(P, frd, -0.8, 0.8, -0.4, -0.2, -0.02, 0.1, TIMBER)
                for uu in (-0.8, 0.8):
                    fbox(P, frd, uu - 0.1, uu + 0.1, -0.4, 1.45, -0.02, 0.1, TIMBER)
                casement(P, frd, 0.0, 0.05, 0.85, 1.05)
                dr = 0.95 * math.tan(math.radians(50))
                gable_roof(P, (xf + cx) / 2 - side * 0.2, dy, "x", abs(cx - xf) / 2 + 0.2, 0.8, zb + 1.45, dr,
                           TILE, ov=0.15, barge=True)
                fpoly(P, frd, [(-0.8, 1.45), (0.8, 1.45), (0.0, 1.45 + dr)], -0.3, 0.0, PLASTER)
                fbeam(P, frd, (0.0, 1.45), (0.0, 1.45 + dr - 0.1), 0.12, -0.02, 0.08, TIMBER)
            zg = ze - 0.38 * tp + 0.05
            xg = xe + side * 0.32
            gutter(P, (xg, -dg - 0.4, zg), (xg, dg + 0.4, zg), drop_at=[(xg, -dg + 1.0, zg), (xg, dg - 1.0, zg)],
                   wall_out=(side, 0, 0))
            for yy in np.arange(-dg, dg, 0.75):                          # rafter feet under the eaves
                beam(P, (xe - side * 0.05, yy, ze - 0.12), (xe + side * 0.34, yy, ze - 0.12 - 0.34 * tp * 0.9),
                     0.1, 0.12, TIMBER, C=Y)
            ivy(ivy_p, Fr((xe, 0.0, 0.0), Y * side), -side * 3.0, 3.6, 2.6, 11 + i)
        ch = Part(f"opt_chimney{i}_p70")
        kids.append(ch)
        chx = cx + hw * 0.45 * (1 if i % 2 == 0 else -1)
        chy = dg * 0.35
        zr = ze + rise * (1 - 0.45)
        chimney(ch, chx, chy, zr - 1.0, ze + rise + 1.1)
        for sy in (-1, 1):                                           # dressed stone of the ground floor
            fr = Fr((cx, sy * D0, 0.0), X * -sy)
            ashlar(P, fr, -hw + 0.22, hw - 0.22, 0.45, GH - 0.25, 300 + i * 7 + sy, BLOCK, rough_to=1.3)
            fbox(P, fr, -hw, hw, GH - 0.25, GH, 0.0, 0.16, STONE)
        for side in (-1, 1):
            if (i == 0 and side < 0) or (i == len(widths) - 1 and side > 0):
                fr = Fr((cx + side * hw, 0.0, 0.0), Y * side)
                ashlar(P, fr, -D0, D0, 0.45, GH - 0.25, 330 + i, BLOCK, rough_to=1.3)
                fbox(P, fr, -D0, D0, GH - 0.25, GH, 0.0, 0.16, STONE)
        # life in the street under the jetty
        fy = -D0 - 0.05
        frs = Fr((cx, fy, 0.0), X)
        if i == 0:
            barrel(street, xa + 1.0, fy - 0.5)
            barrel(street, xa + 1.7, fy - 0.45)
            barrel(street, xa + 1.35, fy - 0.55, 0.85)
        elif i == 1:
            bench(street, frs, -2.2)
            crate(street, cx + 1.6, fy - 0.45, 0.0, 0.55, 0.2)
            crate(street, cx + 2.15, fy - 0.4, 0.0, 0.5, -0.1)
            crate(street, cx + 1.85, fy - 0.45, 0.55, 0.45, 0.4)
        else:
            cart(street, cx - 0.8, fy - 1.2, 0.0)
        sg = Part(f"opt_sign{i}_p50")
        kids.append(sg)
        sx = xa + 0.6 if i != 1 else xb - 0.6
        sy0 = -(D0 + J)
        zz = GH + 2.2
        beam(sg, (sx, sy0, zz), (sx, sy0 - 1.25, zz), 0.05, 0.05, IRON)
        beam(sg, (sx, sy0, zz - 0.55), (sx, sy0 - 0.9, zz - 0.02), 0.04, 0.04, IRON)
        for yy in (sy0 - 0.35, sy0 - 1.1):
            beam(sg, (sx, yy, zz), (sx, yy, zz - 0.25), 0.02, 0.02, IRON)
        boxr(sg, sx - 0.03, sx + 0.03, sy0 - 1.2, sy0 - 0.25, zz - 1.05, zz - 0.25, PAINT)
        boxr(sg, sx - 0.045, sx + 0.045, sy0 - 1.12, sy0 - 0.33, zz - 0.97, zz - 0.33, GILT)
    return P, kids, (24.0, -30.0, 8.0), (0.0, 0.0, 8.5)


def build_guildhall():
    P = Part("medieval_guildhall", tints={STONE: (1.0, 0.95, 0.86), STONE_D: (0.95, 0.92, 0.86)})
    kids = []
    HX, HY = 13.0, 8.0
    AD = 3.4                       # depth of the arcade
    Z1, Z2, ZE = 6.0, 10.2, 14.2   # first floor, second floor, eaves
    # body
    boxr(P, -HX, HX, -HY + AD, HY, 0.0, Z1, STONE)                       # ground floor behind the arcade
    boxr(P, -HX, HX, -HY, HY, Z1, ZE, STONE)
    boxr(P, -HX - 0.1, HX + 0.1, -HY + AD - 0.1, HY + 0.1, 0.0, 0.5, STONE_D)
    boxr(P, -HX, HX, -HY, -HY + AD, 0.0, 0.15, STONE_D)                  # arcade floor
    boxr(P, -HX, HX, -HY, -HY + AD, Z1 - 0.45, Z1, STONE_D)              # arcade ceiling
    # front arcade: 5 bays on octagonal piers
    nb = 5
    pitch = 2 * HX / nb
    fr = Fr((0.0, -HY, 0.0), X)
    for b in range(nb + 1):
        u = -HX + b * pitch
        u = max(-HX + 0.55, min(HX - 0.55, u))
        for yy in (-HY + 0.55, -HY + AD - 0.45):
            if b in (0, nb) and yy > -HY + 1:
                continue
            tube(P, (u, yy, 0.0), Z, [(0.62, 0.0), (0.62, 0.45), (0.5, 0.55), (0.5, 3.0), (0.66, 3.2),
                                      (0.66, 3.45)], 8, STONE, smooth=False, a0=math.pi / 8, cap_top=True)
        if b in (0, nb):
            boxr(P, u - 0.55, u + 0.55, -HY, -HY + AD, 0.0, Z1 - 0.4, STONE)
    for b in range(nb):
        ua = max(-HX + 1.1, -HX + b * pitch + 0.5)
        ub = min(HX - 1.1, -HX + (b + 1) * pitch - 0.5)
        uc, w = (ua + ub) / 2, ub - ua
        hs = 3.45
        arc = shift(arch_curve(w, hs, "pointed", 0.75), uc, 0.0)
        span = [(ub, hs), (ub, Z1), (ua, Z1), (ua, hs)] + list(reversed(arc))[1:-1]
        fpoly(P, fr, span, -0.0, 0.7, STONE)
        fring(P, fr, arc, 0.18, -0.0, 0.8, STONE, closed=False, w_out=0.0)
        # back wall of the arcade: shop window and door
        fr2 = Fr((0.0, -HY + AD, 0.0), X)
        if b % 2 == 0:
            plank_door(P, fr2, uc - 1.2, 0.0, 1.3, 2.9, "pointed", k=0.9)
            stone_window(P, fr2, uc + 1.0, 1.0, 1.6, 2.2, "pointed", lights=2, k=0.9)
        else:
            stone_window(P, fr2, uc, 0.9, 2.8, 2.6, "seg", lights=3, rise=0.45, hood=False)
    fbox(P, fr, -HX, HX, Z1, Z1 + 0.22, -0.0, 0.18, STONE)               # string courses
    fbox(P, fr, -HX, HX, Z2, Z2 + 0.18, -0.0, 0.14, STONE)
    for side in ("r", "l", "b"):
        f2 = wall_frame(side, HX, HY)
        hw2 = HY if side in "rl" else HX
        fbox(P, f2, -hw2, hw2, Z1, Z1 + 0.22, 0.0, 0.18, STONE)
        fbox(P, f2, -hw2, hw2, Z2, Z2 + 0.18, 0.0, 0.14, STONE)
    # upper floors: pilasters and windows
    for b in range(nb + 1):
        u = -HX + b * pitch
        a, c = max(-HX, u - 0.35), min(HX, u + 0.35)
        fbox(P, fr, a, c, Z1 + 0.22, ZE, 0.0, 0.16, STONE)
    for b in range(nb):
        uc = -HX + (b + 0.5) * pitch
        if b == 2:
            stone_window(P, fr, uc, Z1 + 0.6, 2.4, 3.3, "pointed", lights=3, k=0.85)
            continue
        stone_window(P, fr, uc, Z1 + 0.6, 1.9, 3.2, "pointed", lights=2, k=0.85)
        cross_window(P, fr, uc, Z2 + 0.7, 1.5, 2.3)
    fr_b = wall_frame("b", HX, HY)
    for b in range(nb):
        uc = -HX + (b + 0.5) * pitch
        stone_window(P, fr_b, uc, 1.2, 1.4, 2.4, "pointed", lights=1, k=0.9)
        stone_window(P, fr_b, uc, Z1 + 0.6, 1.7, 3.0, "pointed", lights=2, k=0.85)
        cross_window(P, fr_b, uc, Z2 + 0.7, 1.4, 2.2)
    for side in ("r", "l"):
        f2 = wall_frame(side, HX, HY)
        for uc in (-4.0, 0.0, 4.0):
            stone_window(P, f2, uc, Z1 + 0.6, 1.6, 3.0, "pointed", lights=2, k=0.85)
            cross_window(P, f2, uc, Z2 + 0.7, 1.3, 2.2)
        stone_window(P, f2, 2.5 if side == "r" else -2.5, 1.0, 1.3, 2.3, "pointed", lights=1, k=0.9)
    for side in ("f", "b"):
        corbel_table(P, wall_frame(side, HX, HY), -HX, HX, ZE - 0.05, step=0.85)
    # roof
    rise = HY * math.tan(math.radians(52))
    gable_roof(P, 0.0, 0.0, "x", HX - 0.2, HY, ZE + 0.2, rise, TILE, ov=0.5, barge=False)
    # stepped gables at both ends
    nst = 6
    for side in ("r", "l"):
        f2 = wall_frame(side, HX, HY, z0=ZE)
        hwg = HY + 0.3
        pts = [(-hwg, -0.3), (hwg, -0.3)]
        stepw = hwg / (nst + 0.5)
        right = []
        for s in range(nst):
            u_out = hwg - s * stepw
            u_in = hwg - (s + 1) * stepw
            vtop = rise * (1 - max(0.0, u_in) / HY) + 1.0
            right += [(u_out, vtop), (u_in, vtop)]
        right[0] = (hwg, right[0][1])
        left = [(-uu, vv) for uu, vv in reversed(right)]
        poly = pts + right + left
        fpoly(P, f2, poly, -0.7, 0.05, STONE)
        for s in range(nst):
            u_out = hwg - s * stepw
            u_in = hwg - (s + 1) * stepw
            vtop = rise * (1 - max(0.0, u_in) / HY) + 1.0
            for sg in (-1, 1):
                a, c = sorted((sg * u_out, sg * u_in))
                if s == nst - 1:
                    a, c = -u_out, u_out
                fbox(P, f2, a - 0.06, c + 0.06, vtop, vtop + 0.14, -0.8, 0.12, STONE)
        top_v = rise * (1 - max(0.0, hwg - nst * stepw) / HY) + 1.14
        pinnacle(P, *(f2.p(0.0, top_v, -0.35).xy), f2.O.z + top_v, s=0.45, h=1.8)
        stone_window(P, f2, -2.4, 1.2, 1.2, 2.2, "pointed", lights=1, k=0.9)
        stone_window(P, f2, 2.4, 1.2, 1.2, 2.2, "pointed", lights=1, k=0.9)
        stone_window(P, f2, 0.0, 4.6, 1.0, 1.9, "pointed", lights=1, k=0.9)
        fring(P, f2, circle(0.0, 7.6, 0.45, 16), 0.14, 0.02, 0.2, STONE)
        fface(P, f2, circle(0.0, 7.6, 0.45, 16), 0.03, glass())
    # central wall dormer with stepped gable and clock
    dw, dd = 3.0, 3.8
    zt = ZE
    boxr(P, -dw, dw, -HY, -HY + dd, zt - 0.1, zt + 3.6, STONE)
    drise = dw * math.tan(math.radians(52))
    fr_d = Fr((0.0, -HY, zt), X)
    steps = 4
    hwd = dw + 0.25
    sw = hwd / (steps + 0.5)
    right = []
    for s in range(steps):
        u_out = hwd - s * sw
        u_in = hwd - (s + 1) * sw
        vtop = 3.6 + drise * (1 - max(0.0, u_in) / dw) + 0.8
        right += [(u_out, vtop), (u_in, vtop)]
        for sg in (-1, 1):
            a, c = sorted((sg * u_out, sg * u_in))
            if s == steps - 1:
                a, c = -u_out, u_out
            fbox(P, fr_d, a - 0.06, c + 0.06, vtop, vtop + 0.14, -0.75, 0.12, STONE)
    left = [(-uu, vv) for uu, vv in reversed(right)]
    fpoly(P, fr_d, [(-hwd, 0.0), (hwd, 0.0)] + right + left, -0.65, 0.0, STONE)
    fbox(P, fr_d, -hwd, hwd, -0.2, 0.05, 0.0, 0.2, STONE)
    gable_roof(P, 0.0, -HY + dd / 2 + 0.6, "y", dd / 2 + 0.6, dw, zt + 3.6, drise, TILE, ov=0.3, barge=False)
    stone_window(P, fr_d, 0.0, 0.5, 1.5, 2.4, "pointed", lights=2, k=0.85)
    cv = 3.6 + drise * 0.42
    tube(P, fr_d.p(0.0, cv, 0.0), fr_d.N, [(0.95, 0.0), (0.95, 0.12), (0.0, 0.12)], 24, STONE, smooth=False)
    tube(P, fr_d.p(0.0, cv, 0.12), fr_d.N, [(0.78, 0.0), (0.78, 0.02), (0.0, 0.02)], 24, PAINT, smooth=False)
    for hh in range(12):
        a = 2 * math.pi * hh / 12
        fbox(P, fr_d, 0.68 * math.cos(a) - 0.035, 0.68 * math.cos(a) + 0.035, cv + 0.68 * math.sin(a) - 0.035,
             cv + 0.68 * math.sin(a) + 0.035, 0.14, 0.17, GILT)
    fbeam(P, fr_d, (0.0, cv), (0.32, cv + 0.35), 0.06, 0.15, 0.18, GILT)
    fbeam(P, fr_d, (0.0, cv), (-0.05, cv - 0.6), 0.05, 0.18, 0.21, GILT)
    # chimneys
    for xx in (-8.0, 7.5):
        chimney(P, xx, 3.0, ZE + 3.0, ZE + rise + 1.4, 1.0, 0.8)
    # bell turret on the ridge
    bt = Part("opt_belfry_p60")
    kids.append(bt)
    zr = ZE + 0.2 + rise
    zb = zr - 1.0
    tube(bt, (0, 0, zb), Z, [(1.05, 0.0), (1.05, 1.2)], 8, PAINT, smooth=False, a0=math.pi / 8, cap_top=True)
    for k in range(8):
        a = math.pi / 8 + k * math.pi / 4
        p = Vector((math.cos(a) * 1.0, math.sin(a) * 1.0, 0))
        boxr(bt, p.x - 0.08, p.x + 0.08, p.y - 0.08, p.y + 0.08, zb + 1.2, zb + 3.0, TIMBER)
    cyl(bt, 0, 0, zb + 1.2, zb + 3.0, 0.55, 12, DARK)
    tube(bt, (0, 0, zb + 2.0), Z, [(0.0, 0.0), (0.32, 0.1), (0.4, 0.55), (0.12, 0.7)], 12, GILT)
    tube(bt, (0, 0, zb + 3.0), Z, [(1.15, 0.0), (1.15, 0.15), (0.0, 0.15)], 8, TIMBER, smooth=False,
         a0=math.pi / 8)
    cone_roof(bt, 0, 0, zb + 3.15, 1.25, 4.2, SLATE, segs=8, a0=math.pi / 8, smooth=False, row=0.28)
    finial(bt, 0, 0, zb + 7.3, 1.4, GILT)
    for sx in (-1, 1):
        for sy in (-1, 1):
            quoins(P, sx * HX, sy * HY, sx, sy, Z1 + 0.22, ZE)
    ashlar(P, wall_frame("r", HX, HY), -HY + AD, HY, 0.5, Z1, 700, BLOCK, rough_to=1.4)
    ashlar(P, wall_frame("l", HX, HY), -HY, HY - AD, 0.5, Z1, 701, BLOCK, rough_to=1.4)
    ashlar(P, wall_frame("b", HX, HY), -HX, HX, 0.5, Z1, 702, BLOCK, rough_to=1.4)
    ashlar(P, Fr((0.0, -HY + AD, 0.0), X), -HX + 1.1, HX - 1.1, 0.5, Z1 - 0.45, 703, BLOCK)
    # guild banners, lanterns, gutters, dormers on the back slope, life in the arcade
    frb = Fr((0.0, -HY, 0.0), X)
    for b in range(1, nb):
        u = -HX + b * pitch
        banner(P, Fr(frb.p(0, 0, 0.16), X), u, ZE - 0.5, 0.9, 2.6, CLOTH if b % 2 else CLOTH2)
        wall_lantern(P, Fr(frb.p(0, 0, 0.7), X), u, 4.6)
    pr = math.radians(52)
    zg = ZE + 0.2 - 0.5 * math.tan(pr) + 0.05
    for sy in (-1, 1):
        yg = sy * (HY + 0.42)
        if sy < 0:
            for a, b2 in ((-HX - 0.2, -3.3), (3.3, HX + 0.2)):
                gutter(P, (a, yg, zg), (b2, yg, zg), drop_at=[((a + b2) / 2 + (b2 - a) / 2 * (1 if a < 0 else -1) *
                                                                0.0 + (-HX + 0.6 if a < 0 else HX - 0.6) -
                                                                (a + b2) / 2, yg, zg)], wall_out=(0, sy, 0))
        else:
            gutter(P, (-HX - 0.2, yg, zg), (HX + 0.2, yg, zg), drop_at=[(-HX + 0.6, yg, zg), (HX - 0.6, yg, zg)],
                   wall_out=(0, sy, 0))
    for x in (-7.8, 0.0, 7.8):
        dormer_y(P, x, HY, 1, ZE + 0.2, pr, inset=2.0, w=1.2, h=1.4)
    for x in (-7.8, 7.8):
        dormer_y(P, x, -HY, -1, ZE + 0.2, pr, inset=2.4, w=1.0, h=1.2)
    st = Part("opt_market_p70")
    kids.append(st)
    fra = Fr((0.0, -HY + AD, 0.0), -X)
    for b in range(nb):
        uc = -HX + (b + 0.5) * pitch
        if b % 2:
            boxr(st, uc - 1.2, uc + 1.2, -HY + AD - 1.3, -HY + AD - 0.4, 0.85, 0.92, TIMBER)
            for lx in (-1.1, 1.1):
                for ly in (-1.2, -0.5):
                    boxr(st, uc + lx - 0.04, uc + lx + 0.04, -HY + AD + ly - 0.04, -HY + AD + ly + 0.04, 0.15,
                         0.85, TIMBER)
            for q in range(7):
                crate(st, uc - 1.0 + q * 0.33, -HY + AD - 0.85, 0.92, 0.28, 0.1 * q)
                fbox(st, Fr((uc - 1.0 + q * 0.33, -HY + AD - 0.85, 1.2), X), -0.11, 0.11, 0.0, 0.08, -0.11, 0.11,
                     FLOWER if q % 3 == 0 else (IVY if q % 3 == 1 else CLOTH2))
        else:
            barrel(st, uc + 1.9, -HY + AD - 0.6, 0.15)
            barrel(st, uc + 2.0, -HY + AD - 1.3, 0.15)
            bench(st, Fr((0.0, -HY + AD, 0.15), X), uc - 0.2, 1.8)
    iv = Part("opt_ivy_p50")
    kids.append(iv)
    ivy(iv, wall_frame("r", HX, HY), 4.8, 9.0, 3.5, 21)
    ivy(iv, wall_frame("l", HX, HY), -5.5, 7.0, 3.0, 22)
    return P, kids, (30.0, -36.0, 7.0), (0.0, 0.0, 10.5)


def build_merchant_house():
    P = Part("medieval_merchant_house", tints={STONE: (0.97, 0.93, 0.86)})
    kids = []
    HX, HY = 10.0, 8.0
    GH, F1, ZE = 4.5, 8.3, 12.0
    boxr(P, -HX, HX, -HY, HY, 0.0, ZE, STONE)
    boxr(P, -HX - 0.1, HX + 0.1, -HY - 0.1, HY + 0.1, 0.0, 0.5, STONE_D)
    # corner tower at the front left
    tx0, tx1, ty0, ty1 = -HX - 0.3, -HX + 5.6, -HY - 0.6, -HY + 5.3
    ZT = 25.0
    boxr(P, tx0, tx1, ty0, ty1, 0.0, ZT, STONE)
    boxr(P, tx0 - 0.1, tx1 + 0.1, ty0 - 0.1, ty1 + 0.1, 0.0, 0.6, STONE_D)
    tcx, tcy = (tx0 + tx1) / 2, (ty0 + ty1) / 2
    thx, thy = (tx1 - tx0) / 2, (ty1 - ty0) / 2
    for side in ("f", "l", "r", "b"):
        f2 = wall_frame(side, thx, thy, cx=tcx, cy=tcy)
        hw2 = thx if side in "fb" else thy
        for zz in (GH, F1, ZE + 0.3, 16.5, 20.5):
            fbox(P, f2, -hw2 - 0.12, hw2 + 0.12, zz, zz + 0.2, 0.0, 0.14, STONE)
        if side in ("f", "l"):
            slit(P, f2, 0.0, 1.4, 1.7)
            stone_window(P, f2, 0.0, GH + 0.8, 1.1, 2.2, "pointed", lights=1, k=0.9)
            cross_window(P, f2, 0.0, F1 + 0.8, 1.2, 2.0)
            stone_window(P, f2, 0.0, ZE + 1.2, 1.0, 2.0, "pointed", lights=1, k=0.9)
            stone_window(P, f2, 0.0, 17.2, 1.6, 2.3, "pointed", lights=2, k=0.85)
        elif side == "r":
            stone_window(P, f2, -0.5, 13.3, 1.0, 2.0, "pointed", lights=1, k=0.9)
            stone_window(P, f2, 0.0, 17.2, 1.6, 2.3, "pointed", lights=2, k=0.85)
        else:
            stone_window(P, f2, 0.0, 17.2, 1.6, 2.3, "pointed", lights=2, k=0.85)
            slit(P, f2, 0.0, 13.0, 1.6)
        stone_window(P, f2, 0.0, 21.3, 0.9, 1.9, "round", lights=1)
    # tops of the tower: crenellated or roofed
    t1 = Part("one_towertop_crenel")
    t2 = Part("one_towertop_roof_w2")
    kids += [t1, t2]
    for side in ("f", "l", "r", "b"):
        f2 = wall_frame(side, thx, thy, ZT, cx=tcx, cy=tcy)
        hw2 = thx if side in "fb" else thy
        corbel_table(t2, f2, -hw2, hw2, 0.0, step=0.8, proj=0.2)
        n = int((2 * hw2 - 0.4) // 0.95)
        for c in range(n + 1):
            a = -hw2 + 0.2 + c * (2 * hw2 - 0.4) / n
            for st, (zz0, zz1, pr) in enumerate(((-0.9, -0.55, 0.25), (-0.55, -0.25, 0.5), (-0.25, 0.0, 0.72))):
                fbox(t1, f2, a - 0.16, a + 0.16, zz0, zz1, 0.0, pr, STONE)
        fbox(t1, f2, -hw2 - 0.75, hw2 + 0.75, 0.0, 1.1, 0.0, 0.75, STONE)
        fbox(t1, f2, -hw2 - 0.05, hw2 + 0.05, -0.02, 0.0, 0.05, 0.7, DARK)
        merlons(t1, Fr(f2.p(0, 0, 0.75), f2.U), -hw2 - 0.75, hw2 + 0.75, 1.1, 1.3, 0.6, mw=0.9, gap=0.65)
    boxr(t1, tx0 + 0.2, tx1 - 0.2, ty0 + 0.2, ty1 - 0.2, ZT, ZT + 0.5, IRON)
    rod(t1, (tcx, tcy, ZT + 0.5), (tcx, tcy, ZT + 7.0), 0.06, 8, IRON)
    boxr(t1, tcx + 0.06, tcx + 2.2, tcy - 0.02, tcy + 0.02, ZT + 5.4, ZT + 6.8, CLOTH)
    hip_roof(t2, tcx, tcy, thx + 0.45, thy + 0.45, ZT + 0.1, math.radians(58), TILE, row=0.27)
    finial(t2, tcx, tcy, ZT + 0.1 + (thx + 0.45) * math.tan(math.radians(58)), 1.8, GILT)
    # main facade
    fr = Fr((0.0, -HY, 0.0), X)
    u_free0 = tx1
    for zz in (GH, F1):
        fbox(P, fr, u_free0, HX + 0.12, zz, zz + 0.2, 0.0, 0.14, STONE)
    for uc in (u_free0 + 2.3, u_free0 + 5.7):
        hole(fr, uc - 1.75, uc + 1.75, 0.0, 4.2)
        out, hs = opening(2.7, 3.7, "pointed", 0.8)
        out = shift(out, uc, 0.0)
        fface(P, fr, out, 0.02, DARK)
        fring(P, fr, out, 0.3, 0.02, 0.35, STONE, w_out=0.0)
        fbox(P, fr, uc - 1.35, uc + 1.35, 0.0, 0.95, 0.02, 0.18, TIMBER)
        fface(P, fr, shift(opening(2.4, 2.65, "pointed", 0.8)[0], uc, 0.95), 0.05, glass())
        fbox(P, fr, uc - 0.05, uc + 0.05, 0.95, 2.6, 0.05, 0.12, TIMBER)
        fbox(P, fr, uc - 1.35, uc + 1.35, 1.75, 1.82, 0.05, 0.12, TIMBER)
    plank_door(P, fr, HX - 1.6, 0.0, 1.4, 3.0, "pointed", k=0.85, t=0.28)
    for uc in (u_free0 + 2.0, u_free0 + 5.2, HX - 1.6):
        cross_window(P, fr, uc, GH + 0.9, 1.5, 2.3)
        cross_window(P, fr, uc, F1 + 0.8, 1.4, 2.2)
    corbel_table(P, fr, -HX, HX, ZE - 0.05, step=0.85)
    # sides and back
    for side in ("r", "l", "b"):
        f2 = wall_frame(side, HX, HY)
        hw2 = HY if side in "rl" else HX
        a = -hw2
        b = hw2
        if side == "l":
            b = hw2 - (ty1 - ty0) + 0.3 - 0.6
        for zz in (GH, F1):
            fbox(P, f2, a, b, zz, zz + 0.2, 0.0, 0.14, STONE)
        if side == "b":
            corbel_table(P, f2, -hw2, hw2, ZE - 0.05, step=0.85)
            for uc in (-6.0, -2.0, 2.0, 6.0):
                cross_window(P, f2, uc, GH + 0.9, 1.3, 2.2)
                cross_window(P, f2, uc, F1 + 0.8, 1.3, 2.1)
            plank_door(P, f2, -4.0, 0.0, 1.2, 2.6, "seg", rise=0.35, hood=False)
            stone_window(P, f2, 2.0, 1.2, 1.3, 2.1, "seg", rise=0.3, lights=2, hood=False)
        else:
            for uc in ((-4.5, 0.5, 4.8) if side == "r" else (-5.0, -0.5)):
                cross_window(P, f2, uc, GH + 0.9, 1.3, 2.2)
                cross_window(P, f2, uc, F1 + 0.8, 1.3, 2.1)
            if side == "r":
                stone_window(P, f2, -2.0, 1.0, 1.2, 2.3, "pointed", lights=1, k=0.9)
    # roof: ridge along X, stone gable ends with coping
    rise = HY * math.tan(math.radians(40))
    gable_roof(P, 0.0, 0.0, "x", HX + 0.25, HY, ZE + 0.2, rise, TILE, ov=0.45, barge=False)
    for side in ("r", "l"):
        f2 = wall_frame(side, HX, HY, z0=ZE + 0.2)
        fpoly(P, f2, [(-HY - 0.45, -0.38), (HY + 0.45, -0.38), (0.0, rise + 0.35)], -0.6, 0.0, STONE)
        for sg in (-1, 1):
            fbeam(P, f2, (sg * (HY + 0.5), -0.3), (0.0, rise + 0.42), 0.32, -0.65, 0.1, STONE)
        if side == "r":
            fring(P, f2, circle(0.0, rise * 0.45, 0.5, 16), 0.15, 0.02, 0.2, STONE)
            fface(P, f2, circle(0.0, rise * 0.45, 0.5, 16), 0.03, glass())
    chimney(P, HX - 0.6, 2.2, ZE + 1.5, ZE + rise + 1.6, 1.1, 0.8)
    chimney(P, -3.0, 3.5, ZE + 1.5, ZE + rise + 1.0, 0.9, 0.7)
    # dormers on the front slope
    pitch = math.radians(40)
    for dx in (0.8, 5.6):
        y0 = -HY + 1.2
        zb = ZE + 0.2 + (HY - abs(y0)) * math.tan(pitch)
        boxr(P, dx - 0.9, dx + 0.9, y0, y0 + 2.4, zb - 0.6, zb + 1.7, STONE)
        frd = Fr((dx, y0, zb), X)
        casement(P, frd, 0.0, 0.0, 0.9, 1.2)
        gable_roof(P, dx, y0 + 1.1, "y", 1.45, 0.9, zb + 1.7, 0.9 * math.tan(math.radians(50)), TILE,
                   ov=0.2, row=0.3, barge=False)
        fpoly(P, frd, [(-0.9, 1.7), (0.9, 1.7), (0.0, 1.7 + 0.9 * math.tan(math.radians(50)))], -0.3, 0.0, STONE)
    # optional pent roof over the shop arches
    aw = Part("opt_awning_p50")
    kids.append(aw)
    a0, a1 = u_free0 + 0.2, HX - 0.2
    Rr = Vector(((a0 + a1) / 2, -HY, 4.25))
    Bv = (Vector((0, -1, 0)) * math.cos(math.radians(30)) - Z * math.sin(math.radians(30)))
    roof_rows(aw, Rr, X, Bv, 1.6, lambda s: (a1 - a0) / 2, TILE, row=0.3)
    for bx in np.linspace(a0 + 0.2, a1 - 0.2, 5):
        beam(aw, (bx, -HY, 3.2), (bx, -HY - 1.25, 4.15 - 0.62), 0.12, 0.12, TIMBER)
    for sx, sy in ((1, -1), (1, 1), (-1, 1)):
        quoins(P, sx * HX, sy * HY, sx, sy, GH + 0.2, ZE)
    for sx, sy in ((-1, -1), (1, -1), (-1, 1)):
        quoins(P, tcx + sx * thx, tcy + sy * thy, sx, sy, 12.0, ZT)
    ashlar(P, Fr((0.0, -HY, 0.0), X), tx1, HX, 0.5, GH, 600, BLOCK, rough_to=1.4)
    ashlar(P, wall_frame("r", HX, HY), -HY, HY, 0.5, GH, 601, BLOCK, rough_to=1.4)
    ashlar(P, wall_frame("b", HX, HY), -HX, HX, 0.5, GH, 602, BLOCK, rough_to=1.4)
    ashlar(P, wall_frame("l", HX, HY), -HY, -ty1, 0.5, GH, 603, BLOCK, rough_to=1.4)
    for k, side in enumerate(("f", "l")):
        f2 = wall_frame(side, thx, thy, cx=tcx, cy=tcy)
        ashlar(P, f2, -thx if side == "f" else -thy, thx if side == "f" else thy, 0.6, 12.0, 610 + k, BLOCK,
               rough_to=1.4)
        putlogs(P, f2, -thx + 0.4, thx - 0.4, 12.6, 24.0, 615 + k, step_u=1.2, step_v=1.5)
    # gutters, banner on the tower, goods at the door, ivy
    zg = ZE + 0.2 - 0.45 * math.tan(math.radians(40)) + 0.05
    gutter(P, (tx1, -HY - 0.4, zg), (HX + 0.3, -HY - 0.4, zg), drop_at=[(HX - 0.4, -HY - 0.4, zg)],
           wall_out=(0, -1, 0))
    gutter(P, (-HX - 0.3, HY + 0.4, zg), (HX + 0.3, HY + 0.4, zg), drop_at=[(-HX + 0.5, HY + 0.4, zg),
                                                                      (HX - 0.5, HY + 0.4, zg)], wall_out=(0, 1, 0))
    banner(P, Fr((tcx, ty0, 0.0), X), 0.0, 16.2, 1.1, 3.4, CLOTH)
    sd = Part("opt_goods_p70")
    kids.append(sd)
    fy = -HY - 0.3
    for q, (xx, yy) in enumerate(((HX - 3.3, fy - 0.4), (HX - 3.9, fy - 0.45), (HX - 3.6, fy - 1.05))):
        barrel(sd, xx, yy)
    crate(sd, tx1 + 0.8, fy - 0.5, 0.0, 0.6, 0.15)
    crate(sd, tx1 + 1.45, fy - 0.45, 0.0, 0.55, -0.2)
    crate(sd, tx1 + 1.1, fy - 0.5, 0.6, 0.5, 0.5)
    for q in range(4):
        tube(sd, (tx1 + 2.4 + q * 0.5, fy - 0.45, 0.0), Z, [(0.2, 0.0), (0.26, 0.25), (0.22, 0.55), (0.1, 0.68)],
             10, CLOTH2, cap_top=True)
    ct = Part("opt_cart_p40")
    kids.append(ct)
    cart(ct, 1.0, -HY - 1.9, math.radians(8))
    iv = Part("opt_ivy_p60")
    kids.append(iv)
    ivy(iv, wall_frame("r", HX, HY), -1.8, 7.5, 3.2, 31)
    ivy(iv, wall_frame("f", thx, thy, cx=tcx, cy=tcy), 1.6, 10.0, 2.2, 32)
    return P, kids, (24.0, -32.0, 7.0), (0.0, 0.0, 9.5)


def build_market_hall():
    P = Part("medieval_market_hall")
    kids = []
    PX = [-8.4, -2.8, 2.8, 8.4]
    PY = [-12.0 + 4.0 * k for k in range(7)]
    ZP = 4.8                          # top of the posts
    boxr(P, -9.4, 9.4, -13.0, 13.0, 0.0, 0.08, DARK)
    flagstones(P, -9.4, 9.4, -13.0, 13.0, 0.06, 61)
    for sx in (-1, 1):                                              # kerb round the floor
        boxr(P, sx * 9.4 - 0.15, sx * 9.4 + 0.15, -13.15, 13.15, 0.0, 0.2, STONE)
    for sy in (-1, 1):
        boxr(P, -9.55, 9.55, sy * 13.0 - 0.15, sy * 13.0 + 0.15, 0.0, 0.2, STONE)
    for x in PX:
        for y in PY:
            boxr(P, x - 0.4, x + 0.4, y - 0.4, y + 0.4, 0.12, 0.5, STONE)
            tbox(P, x, y, 0.5, 0.62, 0.4, 0.4, 0.26, 0.26, STONE)
            # chamfered oak post with stops, a moulded head
            tube(P, (x, y, 0.0), Z, [(0.27, 0.62), (0.27, 0.95), (0.24, 1.05), (0.24, ZP - 0.7), (0.27, ZP - 0.6),
                                     (0.27, ZP - 0.3), (0.32, ZP - 0.18), (0.32, ZP)], 8, TIMBER, smooth=False,
                 a0=math.pi / 8)
            # knee braces
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                if not (-9 < x + dx * 1.2 < 9) or not (-12.5 < y + dy * 1.2 < 12.5):
                    continue
                beam(P, (x + dx * 0.15, y + dy * 0.15, ZP - 1.3), (x + dx * 1.2, y + dy * 1.2, ZP - 0.05),
                     0.15, 0.15, TIMBER, C=Vector((dy, -dx, 0)) if dx or dy else Z)
                for (px, py, pz) in ((x + dx * 0.3, y + dy * 0.3, ZP - 1.15), (x + dx * 1.05, y + dy * 1.05, ZP - 0.1)):
                    rod(P, (px - dy * 0.1, py + dx * 0.1, pz), (px + dy * 0.1, py - dx * 0.1, pz), 0.025, 6, TIMBER)
    for y in PY:
        boxr(P, -8.75, 8.75, y - 0.18, y + 0.18, ZP, ZP + 0.42, TIMBER)      # tie beams
    for x in PX:
        boxr(P, x - 0.2, x + 0.2, -12.6, 12.6, ZP + 0.42, ZP + 0.75, TIMBER)  # plates
    pitch = math.radians(46)
    ov = 1.3
    hx, hy = 8.6 + ov, 12.2 + ov
    tp = math.tan(pitch)
    ze = ZP + 0.85 - ov * tp
    ztop = hip_roof(P, 0.0, 0.0, hx, hy, ze, pitch, TILE, row=0.27)

    def under_roof(x, y):
        return ze + min(hx - abs(x), hy - abs(y)) * tp - 0.25

    # inner roof frame: queen posts, collar, struts and king post on the tie beams under the ridge
    zc = ZP + 0.75 + (hx - 3.0) * tp * 0.5
    for y in (-4.0, 0.0, 4.0):
        for x in (-2.8, 2.8):
            boxr(P, x - 0.15, x + 0.15, y - 0.15, y + 0.15, ZP + 0.42, zc, TIMBER)
            beam(P, (x * 2.4, y, ZP + 0.6), (x, y, zc - 1.0), 0.14, 0.14, TIMBER, C=Y)
        boxr(P, -3.4, 3.4, y - 0.15, y + 0.15, zc, zc + 0.3, TIMBER)
        boxr(P, -0.12, 0.12, y - 0.12, y + 0.12, zc + 0.3, under_roof(0.0, y), TIMBER)
    for x in (-2.8, 2.8):
        boxr(P, x - 0.16, x + 0.16, -4.6, 4.6, zc, zc + 0.3, TIMBER)
    # common and jack rafters under the tiles, with purlins
    for sx in (-1, 1):
        y = -hy + 0.4
        while y < hy - 0.3:
            xe = sx * (hx - 0.15)
            lim = hy - abs(y)
            xi = sx * max(0.25, hx - lim + 0.3)
            if abs(xe) - abs(xi) > 0.4:
                beam(P, (xe, y, under_roof(xe, y) + 0.06), (xi, y, under_roof(xi, y) + 0.06), 0.1, 0.14, TIMBER,
                     C=Y)
            y += 0.62
    for sy in (-1, 1):
        x = -hx + 0.4
        while x < hx - 0.3:
            ye = sy * (hy - 0.15)
            yi = sy * max(hy - hx + 0.3, hy - (hx - abs(x)) + 0.3)
            if abs(ye) - abs(yi) > 0.4:
                beam(P, (x, ye, under_roof(x, ye) + 0.06), (x, yi, under_roof(x, yi) + 0.06), 0.1, 0.14, TIMBER,
                     C=X)
            x += 0.62
    for f in (0.35, 0.7):
        dx = hx * (1 - f)
        zz = under_roof(hx - dx, 0.0) - 0.08
        for sx in (-1, 1):
            boxr(P, sx * (hx - dx) - 0.1, sx * (hx - dx) + 0.1, -(hy - dx) + 0.3, (hy - dx) - 0.3, zz - 0.18, zz,
                 TIMBER)
    # carved brackets at the post heads, under the tie beams
    for x in PX:
        for y in PY:
            for dy in (-1, 1):
                if not (-12.5 < y + dy * 0.6 < 12.5):
                    continue
                side = Fr((x, y, 0.0), Y * dy, Z)
                pts = [(0.3, ZP - 0.05)]
                for k in range(6):
                    a_ = math.pi / 2 * k / 5
                    pts.append((0.3 + 0.55 * math.cos(a_) ** 1.0, ZP - 0.05 - 0.5 * math.sin(a_)))
                pts = [(0.3, ZP - 0.05), (0.85, ZP - 0.05)] + [(0.3 + 0.55 * (1 - math.sin(math.pi / 2 * k / 5)),
                                                                ZP - 0.05 - 0.5 * (1 - math.cos(math.pi / 2 * k / 5)))
                                                               for k in range(1, 6)]
                fpoly(P, side, pts, -0.09, 0.09, TIMBER)
    # lanterns hanging from the tie beams
    for y in (-8.0, 0.0, 8.0):
        for x in (-5.6, 5.6):
            rod(P, (x, y, ZP), (x, y, ZP - 0.9), 0.015, 4, IRON, cap=False)
            boxr(P, x - 0.14, x + 0.14, y - 0.14, y + 0.14, ZP - 1.35, ZP - 0.95, LANTERN)
            tube(P, (x, y, ZP - 0.95), Z, [(0.22, 0.0), (0.0, 0.2)], 4, IRON, smooth=False, a0=math.pi / 4)
            boxr(P, x - 0.17, x + 0.17, y - 0.17, y + 0.17, ZP - 1.4, ZP - 1.35, IRON)
    # stalls, crates and barrels
    st = Part("opt_stalls_p70")
    kids.append(st)
    rnd = random.Random(7)
    for y in (-10.0, -6.0, -2.0, 2.0, 6.0, 10.0):
        for x in (-5.6, 0.0, 5.6):
            if rnd.random() < 0.3:
                continue
            boxr(st, x - 1.3, x + 1.3, y - 0.55, y + 0.55, 0.85, 0.92, TIMBER)
            for lx in (-1.15, 1.15):
                for ly in (-0.45, 0.45):
                    boxr(st, x + lx - 0.04, x + lx + 0.04, y + ly - 0.04, y + ly + 0.04, 0.12, 0.85, TIMBER)
            for c in range(rnd.randint(1, 3)):
                cx = x + rnd.uniform(-1.0, 1.0)
                cy = y + rnd.choice((-1.0, 1.0))
                s = rnd.uniform(0.35, 0.5)
                boxr(st, cx - s / 2, cx + s / 2, cy - s / 2, cy + s / 2, 0.12, 0.12 + s * 0.8, TIMBER)
            if rnd.random() < 0.6:
                bx, by = x + rnd.uniform(-1.0, 1.0), y + rnd.choice((-1.1, 1.1))
                tube(st, (bx, by, 0.12), Z, [(0.30, 0.0), (0.36, 0.42), (0.30, 0.84)], 12, TIMBER, cap_top=True)
                for hz in (0.1, 0.74):
                    tube(st, (bx, by, 0.12 + hz), Z, [(0.315 + 0.03 * (hz < 0.5), 0.0),
                                                      (0.33 + 0.03 * (hz < 0.5), 0.06)], 12, IRON)
    for y in (-10.0, -6.0, -2.0, 2.0, 6.0, 10.0):                   # produce, sacks and baskets
        for x in (-5.6, 0.0, 5.6):
            if rnd.random() < 0.35:
                continue
            for q in range(rnd.randint(3, 7)):
                px, py = x + rnd.uniform(-1.1, 1.1), y + rnd.uniform(-0.4, 0.4)
                tube(st, (px, py, 0.92), Z, [(0.16, 0.0), (0.2, 0.16), (0.0, 0.16)], 8, TIMBER, smooth=False)
                m = rnd.choice((FLOWER, IVY, CLOTH2, TILE))
                tube(st, (px, py, 1.0), Z, [(0.0, 0.0), (0.15, 0.04), (0.15, 0.1), (0.0, 0.16)], 8, m)
            for q in range(rnd.randint(0, 3)):
                tube(st, (x + rnd.uniform(-1.2, 1.2), y + rnd.choice((-0.9, 0.9)), 0.12), Z,
                     [(0.2, 0.0), (0.26, 0.25), (0.22, 0.55), (0.1, 0.68)], 10, CLOTH2, cap_top=True)
    for y in (-10.0, -6.0, -2.0, 2.0, 6.0, 10.0):                   # baskets of apples, cheeses, cloth, herbs
        for x in (-5.6, 0.0, 5.6):
            if rnd.random() < 0.3:
                continue
            for q in range(rnd.randint(1, 3)):
                bx, by = x + rnd.uniform(-0.9, 0.9), y + rnd.uniform(-0.25, 0.25)
                tube(st, (bx, by, 0.92), Z, [(0.17, 0.0), (0.24, 0.2)], 10, TIMBER, cap_bot=True)
                fm = rnd.choice((FLOWER, IVY, GILT))
                for a in range(9):
                    r = 0.0 if a == 0 else 0.13
                    t = a * 2 * math.pi / 8
                    tube(st, (bx + math.cos(t) * r, by + math.sin(t) * r, 1.06 + (0.06 if a == 0 else 0.0)), Z,
                         [(0.0, 0.0), (0.05, 0.015), (0.06, 0.05), (0.05, 0.085), (0.0, 0.1)], 6, fm)
            if rnd.random() < 0.5:
                for q in range(rnd.randint(2, 4)):
                    cx_ = x + rnd.uniform(-1.0, 1.0)
                    tube(st, (cx_, y - 0.2, 0.92 + q * 0.0), Z, [(0.22, 0.0), (0.23, 0.04), (0.23, 0.1), (0.22, 0.14)],
                         14, GILT, cap_top=True)
            if rnd.random() < 0.5:
                for q in range(rnd.randint(2, 5)):
                    cy_ = y + rnd.uniform(-0.4, 0.4)
                    tube(st, (x - 0.5 + q * 0.25, cy_ - 0.3, 1.06), Y, [(0.1, 0.0), (0.1, 0.6)], 8,
                         rnd.choice((CLOTH, CLOTH2, PAINT)), cap_top=True, cap_bot=True)
    for y in PY[1:-1]:                                              # herbs and sausages hung from the tie beams
        for x in (-4.2, -1.4, 1.4, 4.2):
            if rnd.random() < 0.45:
                continue
            for q in range(rnd.randint(3, 6)):
                hx_ = x + q * 0.18 - 0.4
                ln = rnd.uniform(0.35, 0.7)
                rod(st, (hx_, y, ZP), (hx_, y, ZP - 0.25), 0.008, 3, CLOTH2, cap=False)
                tube(st, (hx_, y, ZP - 0.25 - ln), Z, [(0.0, 0.0), (0.06, 0.05), (0.07, ln * 0.6), (0.03, ln)], 6,
                     rnd.choice((IVY, TIMBER, FLOWER)))
    sign = Part("opt_sign_p70")
    kids.append(sign)
    frs = Fr((0.0, -12.0, 0.0), X)
    fbox(sign, frs, -1.6, 1.6, ZP - 1.3, ZP - 0.3, -0.25, -0.2, PAINT)
    fbox(sign, frs, -1.45, 1.45, ZP - 1.18, ZP - 0.42, -0.2, -0.18, GILT)
    for e in (-1.2, 1.2):
        rod(sign, frs.p(e, ZP - 0.3, -0.22), frs.p(e, ZP, -0.22), 0.015, 4, IRON)
    lt = Part("opt_lantern_p50")
    kids.append(lt)
    zl = ztop - 0.25
    boxr(lt, -0.8, 0.8, -0.8, 0.8, zl, zl + 0.5, TIMBER)
    for sx in (-1, 1):
        for sy in (-1, 1):
            boxr(lt, sx * 0.7 - 0.07, sx * 0.7 + 0.07, sy * 0.7 - 0.07, sy * 0.7 + 0.07, zl + 0.5, zl + 1.8, TIMBER)
    for k in range(5):
        zz = zl + 0.6 + k * 0.24
        for fr in (Fr((0, -0.62, 0), X), Fr((0, 0.62, 0), -X), Fr((0.62, 0, 0), Y), Fr((-0.62, 0, 0), -Y)):
            fbeam(lt, fr, (-0.6, zz), (0.6, zz), 0.05, -0.0, 0.18, TIMBER)
    boxr(lt, -0.6, 0.6, -0.6, 0.6, zl + 0.5, zl + 1.8, DARK)
    hip_roof(lt, 0, 0, 1.05, 1.05, zl + 1.75, math.radians(55), SLATE, row=0.25)
    zt = zl + 1.75 + 1.05 * math.tan(math.radians(55))
    finial(lt, 0, 0, zt, 1.2, GILT)
    rod(lt, (0, 0, zt + 0.9), (0, 0, zt + 1.9), 0.03, 6, IRON)                 # weathervane
    fpoly(lt, Fr((0.0, 0.0, zt + 1.75), X), [(-0.55, 0.0), (0.45, 0.0), (0.7, 0.18), (0.45, 0.36), (-0.55, 0.36),
                                              (-0.35, 0.18)], -0.01, 0.01, GILT)
    for a in range(4):
        dx, dy = math.cos(a * math.pi / 2), math.sin(a * math.pi / 2)
        rod(lt, (0, 0, zt + 1.3), (dx * 0.45, dy * 0.45, zt + 1.3), 0.012, 4, IRON)
    return P, kids, (26.0, -34.0, 6.0), (0.0, 0.0, 6.0)


def turret(P, cx, cy, z0, z1, r, segs=20):
    tube(P, (cx, cy, 0.0), Z, [(0.25, z0 - 2.4), (0.9, z0 - 1.6), (0.9, z0 - 1.4), (1.6, z0 - 0.75),
                               (1.6, z0 - 0.55), (r, z0)], segs, STONE_D)
    tube(P, (cx, cy, 0.0), Z, [(r, z0), (r, z1)], segs, STONE_D, cap_top=True)
    tube(P, (cx, cy, 0.0), Z, [(r + 0.08, z0 + 3.5), (r + 0.08, z0 + 3.7)], segs, STONE_D, cap_top=False)


def build_keep():
    P = Part("medieval_keep", tints={STONE_D: (0.98, 0.97, 0.95)})
    kids = []
    H = 8.0
    ZW = 25.0
    tbox(P, 0, 0, 0.0, 3.5, H + 0.9, H + 0.9, H, H, STONE_D)
    boxr(P, -H, H, -H, H, 3.5, ZW, STONE_D)
    for side in ("f", "b", "r", "l"):
        fr = wall_frame(side, H, H)
        fbox(P, fr, -1.0, 1.0, 3.5, ZW - 1.8, 0.0, 0.38, STONE_D)            # pilaster buttress
        for zz in (11.0, 17.0):
            fbox(P, fr, -H, H, zz, zz + 0.22, 0.0, 0.14, STONE_D)
        for uc in (-4.6, 4.6):
            if not (side == "f" and uc < 0):
                slit(P, fr, uc, 4.5, 2.2, STONE_D, cross=True)
            stone_window(P, fr, uc, 12.0, 1.5, 2.5, "round", lights=2, mat=STONE_D, tracery=False)
            stone_window(P, fr, uc, 18.2, 1.5, 2.6, "round", lights=2, mat=STONE_D, tracery=False)
        if side != "f":
            slit(P, fr, -2.4, 8.0, 1.8, STONE_D)
        # machicolations and parapet
        n = 13
        for c in range(n):
            a = -H + 1.6 + c * (2 * H - 3.2) / (n - 1)
            for (zz0, zz1, pr) in ((ZW - 1.6, ZW - 1.05, 0.3), (ZW - 1.05, ZW - 0.5, 0.58), (ZW - 0.5, ZW, 0.85)):
                fbox(P, fr, a - 0.2, a + 0.2, zz0, zz1, 0.0, pr, STONE_D)
                P.face([fr.p(a - 0.2, zz0, pr), fr.p(a + 0.2, zz0, pr), fr.p(a + 0.2, zz0 - 0.12, pr - 0.12),
                        fr.p(a - 0.2, zz0 - 0.12, pr - 0.12)], STONE_D, want=fr.N - fr.V)    # rounded under-edge
            if c < n - 1:                                            # little arches between the corbels
                b2 = -H + 1.6 + (c + 1) * (2 * H - 3.2) / (n - 1)
                wa = (b2 - a) - 0.4
                hs_ = ZW - 0.5 - wa / 2
                arc = shift(arch_curve(wa, hs_, "round", n=6), (a + b2) / 2, 0.0)
                span = [(b2 - 0.2, hs_), (b2 - 0.2, ZW), (a + 0.2, ZW), (a + 0.2, hs_)] + list(reversed(arc))[1:-1]
                fpoly(P, fr, span, 0.6, 0.85, STONE_D)
        fbox(P, fr, -H + 1.4, H - 1.4, ZW - 0.03, ZW, 0.05, 0.82, DARK)
        fbox(P, fr, -H - 0.85, H + 0.85, ZW, ZW + 1.4, -0.0, 0.85, STONE_D)
        fbox(P, fr, -H - 0.9, H + 0.9, ZW, ZW + 0.12, 0.0, 0.92, STONE_D)
        fbox(P, fr, -H, H, ZW, ZW + 0.9, -0.2, 0.0, STONE_D)
        ashlar(P, Fr(fr.p(0, 0, 0.85), fr.U), -H - 0.85, H + 0.85, ZW + 0.12, ZW + 1.4, 470 + len(side), BLOCK_D,
               proj=0.04, ch=0.025)
        merlons(P, Fr(fr.p(0, 0, 0.85), fr.U), -H + 1.6, H - 1.6, ZW + 1.4, 1.55, 0.65, STONE_D)
    # entrance on the first floor and its stair
    fr = wall_frame("f", H, H)
    plank_door(P, fr, -4.6, 7.0, 1.5, 2.9, "round", frame_mat=STONE_D, t=0.3)
    steps = [(-6.6, 0.0), (7.6, 0.0)]
    run = (7.6 - (-3.4)) / 28
    for s in range(28):
        xx = 7.6 - s * run
        steps += [(xx, (s + 1) * 0.25), (xx - run, (s + 1) * 0.25)]
    steps[-1] = (-6.6, 7.0)
    sfr = Fr((0.0, -H - 1.9, 0.0), X)
    fpoly(P, sfr, steps, -0.0, 1.9 - 0.9, STONE_D)       # stair mass against the plinth
    fpoly(P, Fr((0.0, -H - 2.2, 0.0), X), [(-6.6, 7.0), (-3.4, 7.0), (7.9, 0.0), (7.9, 0.9), (-3.4, 7.9),
                                            (-6.6, 7.9)], -0.0, 0.3, STONE_D)
    # corner turrets
    for sx in (-1, 1):
        for sy in (-1, 1):
            turret(P, sx * H, sy * H, 18.0, 28.0, 2.2)
            for k in range(3):
                a = math.atan2(sy, sx) + (k - 1) * 0.7
                f2 = Fr((sx * H + math.cos(a) * 2.2, sy * H + math.sin(a) * 2.2, 0.0),
                        Vector((-math.sin(a), math.cos(a), 0.0)))
                slit(P, f2, 0.0, 21.0 + (k % 2) * 3.0, 1.5, STONE_D)
    # tops: flat roof with battlements, or slate roofs
    ta = Part("one_top_battlements")
    tb = Part("one_top_roofs_w2")
    kids += [ta, tb]
    boxr(ta, -H, H, -H, H, ZW - 0.2, ZW + 0.3, IRON)
    tbox(ta, -3.5, 3.5, ZW + 0.3, ZW + 4.6, 1.5, 1.5, 1.5, 1.5, STONE_D)
    cone_roof(ta, -3.5, 3.5, ZW + 4.6, 1.9, 2.6, SLATE, segs=4, a0=math.pi / 4, smooth=False, row=0.28)
    for sx in (-1, 1):
        for sy in (-1, 1):
            cx, cy = sx * H, sy * H
            segs = 20
            for k in range(segs):
                a = 2 * math.pi * k / segs
                p = Vector((cx + math.cos(a) * 2.35, cy + math.sin(a) * 2.35, 27.0))
                obox(ta, p, Vector((math.cos(a), math.sin(a), 0)), Vector((-math.sin(a), math.cos(a), 0)), Z,
                     0.3 + 0.15 * (k % 2 == 0), 0.18, 0.5, STONE_D)
            tube(ta, (cx, cy, 0.0), Z, [(2.2, 27.5), (2.75, 28.0), (2.75, 29.2), (2.25, 29.2), (2.25, 28.1)],
                 segs, STONE_D)
            for k in range(8):
                a = 2 * math.pi * (k + 0.5) / 8
                p = Vector((cx + math.cos(a) * 2.5, cy + math.sin(a) * 2.5, 29.2 + 0.65))
                obox(ta, p, Vector((math.cos(a), math.sin(a), 0)), Vector((-math.sin(a), math.cos(a), 0)), Z,
                     0.25, 0.48, 0.65, STONE_D)
            tube(ta, (cx, cy, 28.05), Z, [(2.25, 0.0), (0.0, 0.0)], segs, IRON, smooth=False)
            # roofed variant: cone roofs on the turrets
            tube(tb, (cx, cy, 0.0), Z, [(2.2, 27.9), (2.45, 28.1)], segs, STONE_D)
            cone_roof(tb, cx, cy, 28.05, 2.75, 7.2, SLATE, segs=segs)
            finial(tb, cx, cy, 35.2, 1.5, GILT)
    hip_roof(tb, 0, 0, H + 0.15, H + 0.15, ZW + 0.95, math.radians(50), SLATE, row=0.27)
    rz = ZW + 0.95 + (H + 0.15) * math.tan(math.radians(50))
    finial(tb, 0, 0, rz, 2.2, GILT)
    for side in ("f", "b", "r", "l"):
        fr = wall_frame(side, H, H)
        # small dormers on the slate roof
        zz = ZW + 3.0
        p0 = fr.p(0.0, 0.0, -(H - (H + 0.15 - 2.0 / math.tan(math.radians(50)))))
        cxx, cyy = p0.x, p0.y
        frd = Fr((cxx, cyy, zz), fr.U)
        fbox(tb, frd, -0.7, 0.7, -0.6, 1.6, -2.0, 0.0, STONE_D)
        fface(tb, frd, [(-0.4, 0.0), (0.4, 0.0), (0.4, 1.2), (-0.4, 1.2)], 0.02, DARK)
        fpoly(tb, frd, [(-0.8, 1.6), (0.8, 1.6), (0.0, 2.5)], -2.0, 0.1, SLATE)
    fl = Part("opt_flag_p60")
    kids.append(fl)
    rod(fl, (H, -H, 29.2), (H, -H, 38.5), 0.06, 8, IRON)
    boxr(fl, H + 0.06, H + 2.6, -H - 0.02, -H + 0.02, 36.8, 38.3, CLOTH)
    for k, side in enumerate(("f", "b", "r", "l")):                # dressed stone, rock-faced below
        fr = wall_frame(side, H, H)
        ashlar(P, fr, -H, H, 3.5, ZW - 1.6, 400 + k, BLOCK_D, rough_to=7.5, proj=0.06)
        putlogs(P, fr, -H + 0.4, H - 0.4, 8.6, 22.5, 450 + k)
        fbox(P, fr, -H - 0.06, H + 0.06, 3.38, 3.62, 0.0, 0.2, STONE_D)       # chamfered plinth course
        P.face([fr.p(-H - 0.06, 3.62, 0.2), fr.p(H + 0.06, 3.62, 0.2), fr.p(H, 3.78, 0.06), fr.p(-H, 3.78, 0.06)],
               STONE_D, want=fr.N + fr.V)
        frb = Fr((fr.O.x + fr.N.x * 0.9, fr.O.y + fr.N.y * 0.9, 0.0), fr.U)      # footing course
        ashlar(P, frb, -H - 0.9, H + 0.9, 0.0, 0.42, 480 + k, BLOCK_D, rough_to=1.0, proj=0.06,
               course=(0.42, 0.42))
    # banners hung from the parapet, ivy, a cart and stores at the foot of the stair
    frf = wall_frame("f", H, H)
    for u in (-2.6, 2.6):
        banner(P, Fr(frf.p(0, 0, 0.85), X), u, ZW - 0.2, 1.4, 5.0, CLOTH)
    for side, u in (("r", 3.0), ("b", -2.0)):
        f2 = wall_frame(side, H, H)
        banner(P, Fr(f2.p(0, 0, 0.85), f2.U), u, ZW - 0.2, 1.4, 5.0, CLOTH)
    iv = Part("opt_ivy_p50")
    kids.append(iv)
    ivy(iv, wall_frame("r", H + 0.6, H + 0.6), -4.0, 12.0, 4.0, 41)
    ivy(iv, wall_frame("l", H + 0.6, H + 0.6), 3.5, 9.0, 3.5, 42)
    ivy(iv, wall_frame("b", H + 0.6, H + 0.6), 0.0, 14.0, 5.0, 43)
    sd = Part("opt_stores_p70")
    kids.append(sd)
    cart(sd, -1.5, -H - 4.0, math.radians(-12))
    for xx, yy in ((-7.5, -H - 1.4), (-8.1, -H - 1.0), (-7.8, -H - 2.0)):
        barrel(sd, xx, yy)
    crate(sd, 8.6, -H - 1.5, 0.0, 0.7, 0.2)
    crate(sd, 9.2, -H - 0.9, 0.0, 0.6, -0.3)
    for q in range(6):                                              # a woodpile against the plinth
        for r_ in range(3 - q // 3):
            rod(sd, (-8.6 + q * 0.0, -H - 0.6 - q * 0.22, 0.12 + r_ * 0.22), (-8.6 + 1.6, -H - 0.6 - q * 0.22,
                                                                                 0.12 + r_ * 0.22), 0.11, 7, TIMBER)
    return P, kids, (34.0, -44.0, 8.0), (0.0, 0.0, 17.0)


def build_church():
    P = Part("medieval_church", tints={STONE: (1.0, 0.96, 0.88)})
    kids = []
    TW = 3.3                           # half width of the tower
    yT0, yT1 = -14.4, -7.8
    yN0, yN1 = -7.8, 7.4
    NW, AW = 4.6, 7.8                  # nave and aisle half widths
    ZA, ZN = 8.0, 16.0
    yC1, yA = 10.4, 10.4               # chancel end and apse centre
    CW = 4.0
    ycn = (yN0 + yN1) / 2
    # aisles and nave
    boxr(P, -AW, AW, yN0, yN1, 0.0, ZA, STONE)
    boxr(P, -NW, NW, yN0, yN1, ZA, ZN, STONE)
    boxr(P, -AW - 0.1, AW + 0.1, yN0 - 0.1, yN1 + 0.1, 0.0, 0.6, STONE_D)
    nbay = 4
    bay = (yN1 - yN0) / nbay
    for sx in (-1, 1):
        fr = Fr((sx * AW, 0.0, 0.0), Y * sx)
        frn = Fr((sx * NW, 0.0, 0.0), Y * sx)
        for b in range(nbay + 1):
            yb = yN0 + b * bay
            u = yb * sx
            side = buttress(P, fr, u, [(3.5, 1.3), (6.8, 0.9)], 0.8)
            # pinnacle on top of the buttress and flying buttress to the clerestory
            if 0 < b < nbay:
                px = sx * (AW + 0.45)
                pinnacle(P, px, yb, 8.0, 0.55, 3.4)
                fb = Fr((0.0, yb - 0.25, 0.0), X)
                xo, xi = sx * (AW + 0.2), sx * NW
                arc = []
                for k in range(9):
                    t = k / 8
                    a = math.pi / 2 * t
                    arc.append((xi + (xo - xi) * (1 - math.cos(a)), 12.6 - (12.6 - 8.6) * math.sin(a) ** 1.0))
                pts = [(xo, 8.6), (xo, 10.0), (xi, 14.8)] + list(reversed(arc))[:-1]
                fpoly(P, fb, pts, -0.5, 0.0, STONE)
        for b in range(nbay):
            yc = yN0 + (b + 0.5) * bay
            stone_window(P, fr, yc * sx, 2.0, 1.7, 4.8, "pointed", lights=2, k=0.8)
            stone_window(P, frn, yc * sx, ZA + 3.6, 1.5, 3.4, "pointed", lights=2, k=0.8)
        corbel_table(P, fr, yN0 * sx if sx > 0 else -yN1, yN1 if sx > 0 else -yN0, ZA - 0.1, step=0.8)
        corbel_table(P, frn, yN0 if sx > 0 else -yN1, yN1 if sx > 0 else -yN0, ZN - 0.1, step=0.8)
        # aisle lean-to roof
        R = Vector((sx * NW, ycn, ZA + 3.4))
        pitch = math.atan2(3.4, AW - NW)
        B = X * (sx * math.cos(pitch)) - Z * math.sin(pitch)
        roof_rows(P, R, Y, B, (AW - NW + 0.45) / math.cos(pitch), lambda s: (yN1 - yN0) / 2 + 0.3, SLATE)
    # west ends of the aisles
    for sx in (-1, 1):
        fw = Fr((0.0, yN0, 0.0), X)
        xa, xb = sorted((sx * TW, sx * AW))
        fpoly(P, fw, [(xa, ZA), (xb, ZA), (sx * NW, ZA + 3.5), (sx * TW, ZA + 3.5)] if sx > 0 else
              [(xa, ZA), (xb, ZA), (sx * TW, ZA + 3.5), (sx * NW, ZA + 3.5)], -0.3, 0.0, STONE)
        stone_window(P, fw, sx * (AW + TW) / 2, 2.2, 1.5, 4.2, "pointed", lights=2, k=0.8, fill=GLASS_BRIGHT)
        lattice(P, fw, shift(opening(1.5, 4.2, "pointed", 0.8)[0], sx * (AW + TW) / 2, 2.2), 0.032)
        buttress(P, fw, sx * (AW - 0.4), [(3.5, 1.2), (6.8, 0.8)], 0.8)
    # nave roof and gables
    rise = NW * math.tan(math.radians(55))
    gable_roof(P, 0.0, ycn + 0.2, "y", (yN1 - yN0) / 2 + 0.2, NW, ZN, rise, SLATE, ov=0.4, barge=False)
    for yy, U in ((yN0, X), (yN1, -X)):
        fg = Fr((0.0, yy, ZN), U)
        fpoly(P, fg, [(-NW - 0.3, 0.0), (NW + 0.3, 0.0), (0.0, rise + 0.3)], -0.4, 0.0, STONE)
        for sg in (-1, 1):
            fbeam(P, fg, (sg * (NW + 0.4), 0.1), (0.0, rise + 0.45), 0.3, -0.5, 0.1, STONE)
    finial(P, 0.0, yN1, ZN + rise + 0.4, 0.6, IRON, cross=True)
    # chancel and apse
    boxr(P, -CW, CW, yN1, yC1, 0.0, 14.0, STONE)
    boxr(P, -CW - 0.1, CW + 0.1, yN1, yC1, 0.0, 0.6, STONE_D)
    for sx in (-1, 1):
        fr = Fr((sx * CW, 0.0, 0.0), Y * sx)
        stone_window(P, fr, (yN1 + yC1) / 2 * sx, 3.0, 1.6, 7.5, "pointed", lights=2, k=0.8)
        corbel_table(P, fr, yN1 if sx > 0 else -yC1, yC1 if sx > 0 else -yN1, 13.9, step=0.8)
    apse = [(CW * math.cos(math.pi * k / 4), CW * math.sin(math.pi * k / 4)) for k in range(5)]
    hfr = Fr((0.0, yA, 0.0), X, Y)
    fpoly(P, hfr, [(0.0, 0.0)] + apse, 0.0, 14.0, STONE, front=True, back=False)
    for k in range(4):
        (ua, va), (ub, vb) = apse[k], apse[k + 1]
        mid = ((ua + ub) / 2, (va + vb) / 2)
        U = Vector((ub - ua, vb - va, 0.0)).normalized()
        fr = Fr((mid[0], yA + mid[1], 0.0), U)
        stone_window(P, fr, 0.0, 3.0, 1.35, 7.6, "pointed", lights=2, k=0.8)
    for k in range(5):
        a = math.pi * k / 4
        p = Vector((CW * math.cos(a), yA + CW * math.sin(a), 0.0))
        out = Vector((math.cos(a), math.sin(a), 0.0))
        buttress(P, Fr(p, -out.cross(Z)), 0.0, [(5.0, 1.4), (10.0, 0.9), (12.6, 0.5)], 0.7)
    crise = CW * math.tan(math.radians(55))
    gable_roof(P, 0.0, (yN1 + yC1) / 2, "y", (yC1 - yN1) / 2, CW, 14.0, crise, SLATE, ov=0.4, barge=False)
    cone_roof(P, 0.0, yA, 14.0 - 0.4 * math.tan(math.radians(55)), CW + 0.45, crise + 0.4 *
              math.tan(math.radians(55)) - 0.05, SLATE, segs=8, a0=0.0, smooth=False)
    # west tower
    tcy = (yT0 + yT1) / 2
    ZT = 30.0
    boxr(P, -TW, TW, yT0, yT1, 0.0, ZT, STONE)
    boxr(P, -TW - 0.1, TW + 0.1, yT0 - 0.1, yT1, 0.0, 0.6, STONE_D)
    for side in ("f", "r", "l", "b"):
        f2 = wall_frame(side, TW, TW, cx=0.0, cy=tcy)
        for zz in (11.0, 20.0):
            fbox(P, f2, -TW, TW, zz, zz + 0.25, 0.0, 0.16, STONE)
        # belfry openings with louvres
        for uc in (-1.25, 1.25):
            out, hs = opening(1.3, 5.2, "pointed", 0.8)
            out = shift(out, uc, 22.0)
            fface(P, f2, out, 0.02, DARK)
            fring(P, f2, out, 0.22, 0.02, 0.28, STONE, w_out=0.0)
            for k in range(9):
                vv = 22.3 + k * 0.42
                if vv > 22.0 + hs:
                    break
                obox(P, f2.p(uc, vv, 0.12), f2.U, (f2.V * 0.7 + f2.N * 0.7), (f2.N * 0.7 - f2.V * 0.7),
                     0.62, 0.16, 0.02, TIMBER)
        fring(P, f2, shift(arch_curve(3.9, 26.0, "pointed", 0.8), 0, 0), 0.16, 0.0, 0.3, STONE, closed=False)
        if side in ("r", "l"):
            stone_window(P, f2, 0.0, 13.0, 1.3, 4.2, "pointed", lights=2, k=0.8)
            slit(P, f2, 0.0, 4.0, 2.5)
        corbel_table(P, f2, -TW, TW, ZT - 0.05, step=0.8)
        fbox(P, f2, -TW - 0.3, TW + 0.3, ZT + 0.17, ZT + 1.0, -0.3, 0.3, STONE)
        merlons(P, Fr(f2.p(0, 0, 0.3), f2.U), -TW + 0.4, TW - 0.4, ZT + 1.0, 0.9, 0.35, STONE, mw=0.7, gap=0.5,
                slits=False)
    # tower corner buttresses
    for sx in (-1, 1):
        for fside, u in (("f", sx * (TW - 0.45)), ("r" if sx > 0 else "l", -(TW - 0.45) * 1)):
            f2 = wall_frame(fside, TW, TW, cx=0.0, cy=tcy)
            uu = u if fside == "f" else (-(TW - 0.45) if fside == "r" else (TW - 0.45))
            buttress(P, f2, uu, [(11.0, 1.4), (20.0, 0.9), (27.0, 0.45)], 0.9)
    # west portal in a gabled porch
    fr = Fr((0.0, yT0, 0.0), X)
    PW, PH = 3.2, 6.0
    hs0 = PH - arch_rise(PW, "pointed", 0.8)
    arc0 = arch_curve(PW, hs0, "pointed", 0.8)
    porch = [(-3.0, 0.0), (-PW / 2, 0.0), (-PW / 2, hs0)] + list(reversed(arc0))[1:-1] + \
            [(PW / 2, hs0), (PW / 2, 0.0), (3.0, 0.0), (3.0, 7.0), (0.0, 10.0), (-3.0, 7.0)]
    fpoly(P, fr, porch, 0.0, 1.3, STONE)
    for sg in (-1, 1):
        fbeam(P, fr, (sg * 3.15, 6.9), (0.0, 10.15), 0.3, -0.05, 1.45, STONE)
        pinnacle(P, sg * 3.0, yT0 - 0.7, 6.8, 0.5, 2.6)
    finial(P, 0.0, yT0 - 0.7, 10.2, 0.8, STONE, cross=False)
    fring(P, fr, circle(0.0, 7.7, 0.55, 16), 0.12, 1.25, 1.42, STONE)
    fface(P, fr, circle(0.0, 7.7, 0.55, 16), 1.31, GLASS_BRIGHT)
    for q in range(6):
        a = q * math.pi / 3
        fbeam(P, fr, (0.0, 7.7), (math.cos(a) * 0.55, 7.7 + math.sin(a) * 0.55), 0.05, 1.31, 1.38, STONE)
    for k in range(4):
        wk = PW - 0.5 * (k + 1)
        hk = PH - 0.45 * (k + 1)
        hk_s = hk - arch_rise(wk, "pointed", 0.8)
        out = [(-wk / 2, 0.0), (wk / 2, 0.0)] + arch_curve(wk, hk_s, "pointed", 0.8)
        fring(P, fr, out, 0.25, 0.0, 1.3 - 0.25 * (k + 1), STONE, w_out=0.0)
        for sg in (-1, 1):                                          # jamb shafts with base and capital
            tube(P, fr.p(sg * (wk / 2 + 0.12), 0.0, 1.3 - 0.25 * (k + 1) - 0.12), Z,
                 [(0.16, 0.0), (0.16, 0.35), (0.12, 0.42), (0.1, 0.5), (0.1, hk_s - 0.4), (0.14, hk_s - 0.3),
                  (0.17, hk_s - 0.1), (0.17, hk_s)], 10, STONE, cap_top=True)
    wd = PW - 2.0
    hd = PH - 1.8
    out, hsd = opening(wd, hd, "pointed", 0.8)
    fpoly(P, fr, [(-wd / 2, 0.0), (wd / 2, 0.0), (wd / 2, 2.9), (-wd / 2, 2.9)], 0.0, 0.02, GLOW, back=False)
    for sg in (-1, 1):                                              # the two leaves stand open
        hinge = fr.p(sg * wd / 2, 0.0, 0.03)
        leaf_dir = (fr.N * 0.95 + fr.U * sg * 0.3).normalized()
        lf = Fr(hinge, leaf_dir)
        ln = wd / 2 - 0.02
        fbox(P, lf, 0.0, ln, 0.02, 2.88, -0.04, 0.04, TIMBER)
        for vv in (0.6, 1.6, 2.5):
            fbox(P, lf, 0.05, ln, vv, vv + 0.07, -0.06, 0.06, IRON)
    fpoly(P, fr, [(-wd / 2, 2.9), (wd / 2, 2.9), (wd / 2, hsd)] + arch_curve(wd, hsd, "pointed", 0.8)[1:-1] +
          [(-wd / 2, hsd)], 0.0, 0.1, STONE, back=False)
    fbox(P, fr, -wd / 2, wd / 2, 2.9, 3.05, 0.0, 0.2, STONE)
    # steps before the portal
    for s in range(3):
        boxr(P, -3.4 + s * 0.15, 3.4 - s * 0.15, yT0 - 1.6 + s * 0.3, yT0, s * 0.15, (s + 1) * 0.15, STONE_D)
    # great west window and clock
    stone_window(P, fr, 0.0, 12.4, 2.6, 6.0, "pointed", lights=3, k=0.8, fill=GLASS_BRIGHT)
    lattice(P, fr, shift(opening(2.6, 6.0, "pointed", 0.8)[0], 0.0, 12.4), 0.032)
    cv = 20.0 - 1.4
    tube(P, fr.p(0.0, cv, 0.0), fr.N, [(1.05, 0.0), (1.05, 0.14), (0.0, 0.14)], 24, STONE, smooth=False)
    tube(P, fr.p(0.0, cv, 0.14), fr.N, [(0.86, 0.0), (0.86, 0.02), (0.0, 0.02)], 24, PAINT, smooth=False)
    for hh in range(12):
        a = 2 * math.pi * hh / 12
        fbox(P, fr, 0.75 * math.cos(a) - 0.04, 0.75 * math.cos(a) + 0.04, cv + 0.75 * math.sin(a) - 0.04,
             cv + 0.75 * math.sin(a) + 0.04, 0.16, 0.19, GILT)
    fbeam(P, fr, (0.0, cv), (0.35, cv + 0.4), 0.07, 0.17, 0.2, GILT)
    fbeam(P, fr, (0.0, cv), (-0.55, cv - 0.25), 0.06, 0.2, 0.23, GILT)
    # tower pinnacles
    for sx in (-1, 1):
        for sy in (-1, 1):
            pinnacle(P, sx * (TW - 0.15), tcy + sy * (TW - 0.15), ZT + 1.0, 0.75, 4.6)
    # spires
    sa = Part("one_spire_stone")
    sb = Part("one_spire_slate")
    kids += [sa, sb]
    zs = ZT + 0.2
    rs = 2.95
    hspire = 28.0
    prof = []
    nseg = 6
    for k in range(nseg + 1):
        f = k / nseg
        r = rs * (1 - f)
        prof.append((r, hspire * f))
        if 0 < k < nseg:
            prof.insert(len(prof) - 1, (r + 0.12 * (1 - f) + 0.04, hspire * f - 0.25))
            prof.insert(len(prof) - 1, (r + 0.12 * (1 - f) + 0.04, hspire * f - 0.05))
    tube(sa, (0, tcy, zs), Z, prof, 8, STONE, smooth=False, a0=math.pi / 8)
    for e in range(8):
        a = math.pi / 8 + e * math.pi / 4
        for k in range(1, 12):
            f = k / 12.5
            r = rs * (1 - f)
            p = Vector((math.cos(a) * (r + 0.12), tcy + math.sin(a) * (r + 0.12), zs + hspire * f))
            obox(sa, p, Vector((math.cos(a), math.sin(a), 0)), Vector((-math.sin(a), math.cos(a), 0)), Z,
                 0.22, 0.09, 0.14, STONE)
    tube(sa, (0, tcy, zs + hspire - 1.0), Z, [(0.0, 0.0), (0.45, 0.5), (0.0, 1.2)], 8, STONE, smooth=False)
    finial(sa, 0, tcy, zs + hspire + 0.1, 1.4, GILT, cross=True)
    cone_roof(sb, 0, tcy, zs, 3.2, 26.5, SLATE, segs=8, a0=math.pi / 8, smooth=False, row=0.26)
    rod(sb, (0, tcy, zs + 26.5), (0, tcy, zs + 29.5), 0.05, 6, IRON)
    tube(sb, (0, tcy, zs + 28.2), Z, [(0.0, -0.18), (0.18, 0.0), (0.0, 0.18)], 10, GILT)
    boxr(sb, -0.5, 0.4, tcy - 0.02, tcy + 0.02, zs + 29.0, zs + 29.5, GILT)
    # lucarnes at the foot of both spires
    for P2, rr in ((sa, 2.45), (sb, 2.7)):
        for k in range(4):
            a = -math.pi / 2 + k * math.pi / 2
            out = Vector((math.cos(a), math.sin(a), 0.0))
            fr = Fr(Vector((0, tcy, zs)) + out * rr, Vector((-out.y, out.x, 0.0)) * -1)
            if fr.N.dot(out) < 0:
                fr = Fr(Vector((0, tcy, zs)) + out * rr, Vector((out.y, -out.x, 0.0)))
            fbox(P2, fr, -0.75, 0.75, 0.0, 2.4, -1.8, 0.0, STONE)
            fface(P2, fr, shift(opening(0.8, 1.9, "pointed", 0.8)[0], 0.0, 0.2), 0.02, DARK)
            fpoly(P2, fr, [(-0.95, 2.4), (0.95, 2.4), (0.0, 3.9)], -1.8, 0.1, STONE)
            fbeam(P2, fr, (-1.0, 2.35), (0.0, 4.0), 0.16, -1.85, 0.15, STONE)
            fbeam(P2, fr, (1.0, 2.35), (0.0, 4.0), 0.16, -1.85, 0.15, STONE)
    # dressed stone on every wall, plinth, putlog holes on the tower
    for k, side in enumerate(("f", "r", "l")):
        f2 = wall_frame(side, TW, TW, cx=0.0, cy=tcy)
        if side == "f":
            hole(f2, -3.05, 3.05, -1.0, 10.3)                           # the porch stands there
        ashlar(P, f2, -TW, TW, 0.6, ZT, 500 + k, BLOCK, rough_to=2.5)
        putlogs(P, f2, -TW + 0.4, TW - 0.4, 3.5, 27.0, 520 + k, step_u=1.4, step_v=1.6)
    for sx in (-1, 1):
        fr = Fr((sx * AW, 0.0, 0.0), Y * sx)
        ashlar(P, fr, min(yN0 * sx, yN1 * sx), max(yN0 * sx, yN1 * sx), 0.6, ZA, 530 + sx, BLOCK, rough_to=1.5)
        frn = Fr((sx * NW, 0.0, 0.0), Y * sx)
        ashlar(P, frn, min(yN0 * sx, yN1 * sx), max(yN0 * sx, yN1 * sx), ZA + 0.1, ZN, 540 + sx, BLOCK)
        frc = Fr((sx * CW, 0.0, 0.0), Y * sx)
        ashlar(P, frc, min(yN1 * sx, yC1 * sx), max(yN1 * sx, yC1 * sx), 0.6, 14.0, 550 + sx, BLOCK, rough_to=1.5)
        fw = Fr((0.0, yN0, 0.0), X)
        xa, xb = sorted((sx * TW, sx * AW))
        ashlar(P, fw, xa, xb, 0.6, ZA, 560 + sx, BLOCK, rough_to=1.5)
    for k in range(4):
        (ua, va), (ub, vb) = apse[k], apse[k + 1]
        mid = ((ua + ub) / 2, (va + vb) / 2)
        U = Vector((ub - ua, vb - va, 0.0)).normalized()
        fr = Fr((mid[0], yA + mid[1], 0.0), U)
        ln = math.hypot(ub - ua, vb - va) / 2
        ashlar(P, fr, -ln, ln, 0.6, 14.0, 570 + k, BLOCK, rough_to=1.5)
    for sx in (-1, 1):                                              # chamfered plinth along the aisles
        fr = Fr((sx * AW, 0.0, 0.0), Y * sx)
        a, b = sorted((yN0 * sx, yN1 * sx))
        P.face([fr.p(a, 0.6, 0.1), fr.p(b, 0.6, 0.1), fr.p(b, 0.78, 0.0), fr.p(a, 0.78, 0.0)], STONE_D,
               want=fr.N + fr.V)
    # statues in niches beside the portal, cresting on the nave ridge
    frp0 = Fr((0.0, yT0, 0.0), X)
    for u in (-2.3, 2.3):
        statue(P, frp0, u, 1.5, 1.3)
    cresting(P, (0.0, yN0 + 0.3, ZN + rise + 0.25), (0.0, yN1, ZN + rise + 0.25))
    cresting(P, (0.0, yN1 + 0.2, 14.0 + crise + 0.25), (0.0, yC1, 14.0 + crise + 0.25), h=0.35)
    # lanterns at the portal, gutters on the aisles, ivy, graves along the aisles
    frp = Fr((0.0, yT0, 0.0), X)
    for u in (-3.9, 3.9):                                           # lantern posts before the steps
        x, y = u, yT0 - 1.9
        tube(P, (x, y, 0.0), Z, [(0.22, 0.0), (0.22, 0.3), (0.1, 0.45), (0.07, 2.6), (0.12, 2.7)], 8, IRON)
        boxr(P, x - 0.2, x + 0.2, y - 0.2, y + 0.2, 2.7, 3.3, LANTERN)
        for a in (-0.2, 0.2):
            for b in (-0.2, 0.2):
                boxr(P, x + a - 0.02, x + a + 0.02, y + b - 0.02, y + b + 0.02, 2.68, 3.32, IRON)
        tube(P, (x, y, 3.3), Z, [(0.32, 0.0), (0.04, 0.3)], 4, IRON, smooth=False, a0=math.pi / 4)
        finial(P, x, y, 3.6, 0.3, IRON)
    for sx in (-1, 1):
        zg = ZA - 0.45 * 3.4 / (AW - NW) + 0.05
        xg = sx * (AW + 0.42)
        gutter(P, (xg, yN0 - 0.3, zg), (xg, yN1 + 0.3, zg), drop_at=[(xg, yN0 + 0.3, zg), (xg, yN1 - 0.3, zg)],
               wall_out=(sx, 0, 0))
    iv = Part("opt_ivy_p50")
    kids.append(iv)
    ivy(iv, Fr((AW, 0.0, 0.0), Y), 3.6, 6.5, 2.4, 51)
    ivy(iv, Fr((0.0, yT0, 0.0), X), -2.6, 9.0, 1.6, 52)
    gv = Part("opt_graves_p60")
    kids.append(gv)
    grnd = random.Random(5)
    for sx in (-1, 1):
        for b in range(nbay):
            yc = yN0 + (b + 0.5) * bay + grnd.uniform(-0.6, 0.6)
            x = sx * (AW + 0.8)
            A = Vector((1, 0, 0))
            B = Vector((0, 1, 0))
            if grnd.random() < 0.5:
                obox(gv, (x, yc, 0.45), A, B, Z, 0.08, 0.32, 0.45, STONE_D)
                obox(gv, (x, yc, 0.95), A, B, Z, 0.08, 0.12, 0.08, STONE_D)
                tube(gv, (x, yc, 0.9), A, [(0.32, -0.08), (0.32, 0.08)], 12, STONE_D, cap_top=True, cap_bot=True)
            else:
                obox(gv, (x, yc, 0.55), A, B, Z, 0.06, 0.06, 0.55, STONE_D)
                obox(gv, (x, yc, 0.8), A, B, Z, 0.06, 0.3, 0.06, STONE_D)
            obox(gv, (x + sx * 0.0, yc, 0.06), A, B, Z, 0.45, 0.4, 0.06, STONE_D)
    return P, kids, (38.0, -56.0, 10.0), (0.0, -2.0, 22.0)


BUILDERS = {
    "townhouses": build_townhouses,
    "guildhall": build_guildhall,
    "merchant_house": build_merchant_house,
    "market_hall": build_market_hall,
    "keep": build_keep,
    "church": build_church,
}


# =============================================================================
# 5. EXPORT AND PREVIEW
# =============================================================================
def part_object(part, mats):
    part.finish()
    me = bpy.data.meshes.new(part.name + "_mesh")
    part.bm.to_mesh(me)
    part.bm.free()
    if "Col" in me.color_attributes:
        me.color_attributes.active_color_name = "Col"
        me.color_attributes.render_color_index = me.color_attributes.find("Col")
    for m in mats:
        me.materials.append(m)
    ob = bpy.data.objects.new(part.name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def setup_preview(out_png, cam_loc, target):
    scene = bpy.context.scene
    try:
        scene.render.engine = "BLENDER_EEVEE"
    except TypeError:
        scene.render.engine = "BLENDER_EEVEE_NEXT"
    try:
        scene.eevee.taa_render_samples = 32
    except AttributeError:
        pass
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 960
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.exposure = -0.4
    world = bpy.data.worlds.new("Daylight")
    scene.world = world
    nt = world.node_tree
    nt.nodes.clear()
    out_node = nt.nodes.new("ShaderNodeOutputWorld")
    bg = nt.nodes.new("ShaderNodeBackground")
    sky = nt.nodes.new("ShaderNodeTexSky")
    sky.sky_type = "MULTIPLE_SCATTERING"
    sky.sun_disc = False
    sky.sun_elevation = math.radians(32)
    sky.sun_rotation = math.radians(125)
    bg.inputs["Strength"].default_value = 0.35
    nt.links.new(sky.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out_node.inputs["Surface"])
    sun_d = bpy.data.lights.new("Sun", "SUN")
    sun_d.energy = 4.0
    sun_d.angle = math.radians(1.0)
    sun = bpy.data.objects.new("Sun", sun_d)
    scene.collection.objects.link(sun)
    sun.rotation_euler = (math.radians(58), 0.0, math.radians(-35))
    bpy.ops.mesh.primitive_plane_add(size=400.0, location=(0.0, 0.0, -0.005))
    ground = bpy.context.active_object
    ground.name = "preview_ground"
    ground.data.materials.append(make_flat("preview_plaza", (0.42, 0.40, 0.37), roughness=0.85))
    cam_d = bpy.data.cameras.new("Camera")
    cam_d.lens = 35.0
    cam_d.clip_end = 1000.0
    cam = bpy.data.objects.new("Camera", cam_d)
    scene.collection.objects.link(cam)
    scene.camera = cam
    cam.location = Vector(cam_loc)
    cam.rotation_euler = (Vector(target) - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = out_png
    bpy.ops.render.render(write_still=True)


def build_one(key, out_dir, tex_dir, preview=True):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    OPENINGS.clear()
    LIT.seed(sum(map(ord, key)))
    LIT_SHARE[0] = 0.66 if key == "church" else 0.42
    ROOFRND.seed(len(key))
    mats = create_materials(tex_dir)
    main, kids, cam_loc, target = BUILDERS[key]()
    ob = part_object(main, mats)
    kobs = []
    for k in kids:
        if not k.bm.faces:
            k.bm.free()
            continue
        ko = part_object(k, mats)
        ko.parent = ob
        kobs.append(ko)
    bpy.ops.object.select_all(action="DESELECT")
    for o in [ob] + kobs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = ob
    glb = os.path.join(out_dir, f"{main.name}.gltf")
    try:
        bpy.ops.export_scene.gltf(filepath=glb, export_format="GLTF_SEPARATE", export_texture_dir="_textures",
                                  use_selection=True, export_yup=True, export_apply=True,
                                  export_image_format="AUTO", export_vertex_color="ACTIVE")
    except TypeError:
        bpy.ops.export_scene.gltf(filepath=glb, export_format="GLTF_SEPARATE", export_texture_dir="_textures",
                                  use_selection=True, export_yup=True, export_apply=True,
                                  export_image_format="AUTO", export_colors=True)
    tris = 0
    for o in [ob] + kobs:
        o.data.calc_loop_triangles()
        tris += len(o.data.loop_triangles)
    print(f"BUILT {main.name}: {tris} triangles, {len(kobs)} variant parts -> {glb}")
    if preview:
        for m in mats:                        # the preview shows the weathering too
            nt = m.node_tree
            bsdf = nt.nodes.get("Principled BSDF")
            src = bsdf.inputs["Base Color"].links[0].from_socket if bsdf.inputs["Base Color"].links else None
            vc = nt.nodes.new("ShaderNodeVertexColor")
            vc.layer_name = "Col"
            mix = nt.nodes.new("ShaderNodeMix")
            mix.data_type = "RGBA"
            mix.blend_type = "MULTIPLY"
            mix.inputs["Factor"].default_value = 1.0
            if src is not None:
                nt.links.new(src, mix.inputs["A"])
            else:
                mix.inputs["A"].default_value = bsdf.inputs["Base Color"].default_value
            nt.links.new(vc.outputs["Color"], mix.inputs["B"])
            nt.links.new(mix.outputs["Result"], bsdf.inputs["Base Color"])
        seen = set()
        for ko in kobs:                       # show one option of each one_ group, as the game would
            if ko.name.startswith("one_"):
                grp = ko.name.split("_")[1]
                ko.hide_render = grp in seen
                seen.add(grp)
        setup_preview(os.path.join(out_dir, f"preview_{main.name}.png"), cam_loc, target)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not argv:
        print("usage: blender -b --python build_medieval_buildings.py -- OUT_DIR [model ...] [--no-preview]")
        sys.exit(1)
    out_dir = os.path.abspath(argv[0])
    preview = "--no-preview" not in argv
    which = [a for a in argv[1:] if not a.startswith("--")] or list(BUILDERS)
    os.makedirs(out_dir, exist_ok=True)
    tex_dir = os.path.join(out_dir, "_textures", "src")
    generate_textures(tex_dir)
    for key in which:
        build_one(key, out_dir, tex_dir, preview)


if __name__ == "__main__":
    main()
