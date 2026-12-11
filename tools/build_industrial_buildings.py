"""Build the HD buildings of the industrial era (1880-1930) for the cities, in Blender.

Six models, each a .gltf with its own .bin and a studio preview:
  industrial_factory    red-brick mill: office front, sawtooth north-light roof, tall chimney, yard
  industrial_apartment  brick tenement: shopfronts, oriel bays, corner turret, slate mansard, fire escape
  industrial_station    domed railway station: giant iron-and-glass arch, clock, wings, trussed train shed
  industrial_gasometer  column-guided gasholder: riveted bell, cast-iron frame, galleries and stairs
  industrial_warehouse  dock warehouse: stepped gable, lucam, stacked loading doors, hoists, yard clutter
  industrial_office     early steel-frame office tower: terracotta piers, Chicago windows, big cornice

Everything is generated here. Textures are made with numpy (albedo, roughness, metallic, normal
from height), written once in OUT_DIR/_textures and shared by the six models through relative URIs.
Relief that reads from the street is real geometry: deep window reveals with frames, sash bars and
glazing bars, sills and lintels proud of the wall, panelled doors with steps, string courses,
cornices with dentils and brackets, quoins, rustication, slates laid in rows, gutters and downpipes,
fire escapes, railings, signs, lamps and street clutter. Weathering (grime at the base, rain streaks
under sills, soot, rust, ivy, painted wall signs) is laid as thin decals in front of the walls.

Night: the window panes carry a smooth clearcoat and a roughness picture that is smooth all over, so
the game lights rooms behind them (docs/models.md, section 6). Frames and bars are separate geometry
and stay dark.

Usage:
  blender -b --python tools/build_industrial_buildings.py -- OUT_DIR [name ...] [--no-preview]
"""
import math
import os
import random
import sys

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector
from PIL import Image, ImageDraw, ImageFont

UP = Vector((0.0, 0.0, 1.0))
RNG = random.Random(0)
TEX_DIR_NAME = "_textures"


# =============================================================================
# 1. PROCEDURAL TEXTURES
# =============================================================================
def tnoise(n, sx, sy=None, seed=0, m=None):
    """Tileable gaussian-filtered noise of unit variance, n x m pixels (sx, sy: blur in pixels)."""
    sy = sx if sy is None else sy
    m = n if m is None else m
    rng = np.random.default_rng(seed)
    w = rng.standard_normal((n, m))
    f = np.fft.fft2(w)
    fy = np.fft.fftfreq(n)[:, None]
    fx = np.fft.fftfreq(m)[None, :]
    g = np.exp(-((fx * 2 * np.pi * sx) ** 2 + (fy * 2 * np.pi * sy) ** 2) / 2)
    r = np.real(np.fft.ifft2(f * g))
    r /= r.std() + 1e-9
    return r.astype(np.float32)


def height_to_normal(h, strength):
    gy, gx = np.gradient(h)
    nx = -gx * strength
    ny = gy * strength
    nz = np.ones_like(h)
    norm = np.sqrt(nx * nx + ny * ny + nz * nz)
    rgb = np.stack([nx / norm, ny / norm, nz / norm], axis=-1) * 0.5 + 0.5
    return np.clip(rgb * 255.0, 0, 255).astype(np.uint8)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def save_rgb(arr, path, size=None):
    img = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGB")
    if size and size != img.size[0]:
        img = img.resize((size, size * img.size[1] // img.size[0]), Image.LANCZOS)
    img.save(path, optimize=True)


def save_rgba(arr, path):
    Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), "RGBA").save(path, optimize=True)


def save_l(arr01, path, size=None):
    img = Image.fromarray(np.clip(arr01 * 255.0, 0, 255).astype(np.uint8), "L")
    if size and size != img.size[0]:
        img = img.resize((size, size), Image.LANCZOS)
    img.save(path, optimize=True)


def save_normal(h, strength, path, size=None):
    save_rgb(height_to_normal(h, strength).astype(np.float32), path, size)


def quantize(a, step):
    """Coarser value steps keep the PNG files small without visible banding."""
    return np.round(a / step) * step


def tex_brick(d):
    """Red brick, running bond with a header course every sixth (tile 2.25 m x 2.4 m)."""
    N, CH, NB = 2048, 64, 10
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    course = (yy // CH).astype(np.int32)
    header = (course % 6) == 5
    bw = np.where(header, N / (NB * 2), N / NB)
    off = np.where(course % 2 == 1, bw * 0.5, 0.0) + np.where(header, bw * 0.25, 0.0)
    xs = (xx + off) % N
    idx = np.floor(xs / bw).astype(np.int32)
    lx = xs - idx * bw
    ly = yy - course * CH
    J = 8.0
    mortar = (lx < J) | (ly < J)
    rng = np.random.default_rng(11)
    rid = course * 32 + idx
    tone = rng.normal(0.0, 1.0, 4096)[rid]
    kind = rng.random(4096)[rid]
    pal = np.array([[150, 60, 44], [128, 48, 36], [168, 82, 56], [140, 66, 50], [116, 52, 42]], np.float32)
    pick = (rng.random(4096) * 5).astype(np.int32)[rid]
    col = pal[pick] * (1.0 + 0.08 * tone)[..., None]
    clinker = kind < 0.07
    col[clinker] = np.array([78, 42, 36], np.float32) * (1.0 + 0.1 * tone[clinker])[..., None]
    fine = tnoise(N, 1.2, seed=1)
    med = tnoise(N, 7.0, seed=2)
    col *= (1.0 + 0.04 * fine + 0.06 * med)[..., None]
    de = np.minimum(np.minimum(lx - J, bw - lx), np.minimum(ly - J, CH - ly))
    edge = smoothstep(0.0, 6.0, de)
    chip = (tnoise(N, 2.0, seed=20) > 2.2) & (de < 6)
    col *= (0.84 + 0.16 * edge)[..., None]
    mcol = np.array([172, 164, 150], np.float32) * (1.0 + 0.06 * fine)[..., None]
    col = np.where(mortar[..., None], mcol, col)
    soot = np.clip(tnoise(N, 140, seed=3), -1, 2.5)
    streak = np.clip(tnoise(N, 4, 90, seed=4), 0, 3)
    efflo = np.clip(tnoise(N, 40, seed=21) - 1.6, 0, 1)
    dark = 1.0 - 0.10 * np.clip(soot, 0, None) - 0.06 * streak
    col *= dark[..., None]
    col += (efflo * 40.0)[..., None]
    h = np.where(mortar, 0.15 + 0.03 * fine, 0.85 * edge + 0.15 + 0.03 * med + 0.015 * fine)
    h = np.where(chip, h - 0.3, h)
    rough = np.where(mortar, 0.93, np.where(clinker, 0.62, 0.80 + 0.04 * med))
    save_rgb(quantize(col, 2.0), os.path.join(d, "brick_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "brick_rough.png"), 1024)
    save_normal(h, 6.0, os.path.join(d, "brick_normal.png"), 1024)


def tex_stone(d):
    """Dressed limestone ashlar, 4 courses of 0.3 m, blocks of 0.6 m (tile 1.2 m)."""
    N, CH, BW = 1024, 256, 512
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    course = (yy // CH).astype(np.int32)
    off = np.where(course % 2 == 1, BW * 0.5, 0.0)
    xs = (xx + off) % N
    idx = np.floor(xs / BW).astype(np.int32)
    lx = xs - idx * BW
    ly = yy - course * CH
    J = 4.0
    joint = (lx < J) | (ly < J)
    rng = np.random.default_rng(21)
    rid = course * 4 + idx
    tone = rng.normal(0, 1, 64)[rid]
    fine = tnoise(N, 1.0, seed=5)
    med = tnoise(N, 10.0, seed=6)
    big = tnoise(N, 90.0, seed=7)
    base = np.array([198, 188, 164], np.float32)
    col = base * (1.0 + 0.03 * tone + 0.025 * fine + 0.03 * med)[..., None]
    pores = fine > 2.6
    col[pores] *= 0.82
    de = np.minimum(np.minimum(lx - J, BW - lx), np.minimum(ly - J, CH - ly))
    edge = smoothstep(0.0, 6.0, de)
    col *= (0.96 + 0.04 * edge)[..., None]
    col = np.where(joint[..., None], np.array([160, 154, 140], np.float32), col)
    col *= (1.0 - 0.10 * np.clip(big, 0, None))[..., None]
    h = np.where(joint, 0.25, 0.75 + 0.25 * edge + 0.015 * med - 0.06 * pores)
    rough = np.where(joint, 0.9, 0.74 + 0.04 * med)
    save_rgb(quantize(col, 2.0), os.path.join(d, "stone_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "stone_rough.png"), 512)
    save_normal(h, 2.0, os.path.join(d, "stone_normal.png"))


def tex_slate(d):
    """Blue-grey roofing slates, 4 rows of 0.25 m exposure, 4 slates per row (tile 1 m)."""
    N, RH, SW = 1024, 256, 256
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    row = (yy // RH).astype(np.int32)
    off = np.where(row % 2 == 1, SW * 0.5, 0.0)
    xs = (xx + off) % N
    idx = np.floor(xs / SW).astype(np.int32)
    lx = xs - idx * SW
    ly = yy - row * RH
    rng = np.random.default_rng(31)
    rid = row * 8 + idx
    tone = rng.normal(0, 1, 64)[rid]
    hue = rng.integers(0, 3, 64)[rid]
    pal = np.array([[62, 66, 76], [70, 62, 72], [60, 68, 66]], np.float32)
    fine = tnoise(N, 1.0, seed=8)
    lam = tnoise(N, 30.0, 2.0, seed=9)
    col = pal[hue] * (1.0 + 0.08 * tone + 0.04 * fine + 0.05 * lam)[..., None]
    gap = lx < 4
    t = ly / RH
    col *= (0.85 + 0.2 * t)[..., None]
    col[gap] *= 0.35
    lichen = tnoise(N, 40, seed=10) > 1.9
    col[lichen] = col[lichen] * 0.5 + np.array([95, 98, 70], np.float32) * 0.5
    h = 0.4 + 0.3 * t + 0.03 * lam
    h = np.where(gap, 0.1, h)
    rough = 0.58 + 0.06 * lam
    save_rgb(quantize(col, 2.0), os.path.join(d, "slate_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "slate_rough.png"), 512)
    save_normal(h, 3.0, os.path.join(d, "slate_normal.png"))


def tex_plate(d):
    """Riveted steel plates, painted light (tinted per material), 1 m x 0.5 m (tile 2 m)."""
    N, PW, PH = 1024, 512, 256
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    row = (yy // PH).astype(np.int32)
    off = np.where(row % 2 == 1, PW * 0.5, 0.0)
    xs = (xx + off) % N
    lx = xs % PW
    ly = yy - row * PH
    fine = tnoise(N, 1.0, seed=12)
    med = tnoise(N, 12.0, seed=13)
    col = np.array([196, 194, 186], np.float32) * (1.0 + 0.02 * fine + 0.04 * med)[..., None]
    h = 0.5 + 0.25 * (ly / PH) + 0.01 * med
    seam = (ly < 3) | (lx < 3)
    h = np.where(seam, 0.35, h)
    col[seam] *= 0.6
    riv = np.zeros((N, N), np.float32)
    for cy in (10.0, 24.0):
        dy = ly - cy
        dx = (lx % 32.0) - 16.0
        riv = np.maximum(riv, np.clip(1.0 - (dx * dx + dy * dy) / 30.0, 0, 1))
    for cx in (10.0, PW - 10.0):
        dx = lx - cx
        dy = (ly % 32.0) - 16.0
        riv = np.maximum(riv, np.clip(1.0 - (dx * dx + dy * dy) / 30.0, 0, 1))
    h = h + 0.5 * np.sqrt(riv)
    col *= (1.0 + 0.05 * riv)[..., None]
    rust_n = tnoise(N, 30.0, seed=14) + 0.25 * tnoise(N, 4.0, seed=15)
    rust = smoothstep(2.1, 2.7, rust_n + 0.3 * riv)
    run = np.clip(tnoise(N, 3, 60, seed=16), 0, None) * 0.08
    rc = np.array([112, 64, 38], np.float32)
    col = col * (1 - rust[..., None]) + rc * rust[..., None]
    col *= (1.0 - run)[..., None]
    rough = 0.42 + 0.4 * rust + 0.03 * med
    save_rgb(quantize(col, 2.0), os.path.join(d, "plate_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "plate_rough.png"), 512)
    save_normal(h, 2.0, os.path.join(d, "plate_normal.png"))


def tex_corrugated(d):
    """Galvanised corrugated iron, 16 corrugations per metre (tile 1 m)."""
    N = 1024
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    wave = 0.5 + 0.5 * np.sin(xx / N * 2 * np.pi * 16)
    med = tnoise(N, 14.0, seed=17)
    streak = np.clip(tnoise(N, 5, 120, seed=18), 0, None)
    col = np.array([148, 150, 148], np.float32) * (0.85 + 0.15 * wave + 0.05 * med)[..., None]
    col *= (1.0 - 0.12 * streak)[..., None]
    rust = smoothstep(1.6, 2.2, tnoise(N, 25, seed=19) + 0.5 * streak)
    col = col * (1 - rust[..., None]) + np.array([120, 70, 44], np.float32) * rust[..., None]
    lap = yy < 6
    col[lap] *= 0.7
    h = wave * 0.9 + np.where(lap, -0.1, 0)
    rough = 0.42 + 0.4 * rust + 0.05 * med
    metal = 0.75 * (1 - rust)
    save_rgb(quantize(col, 2.0), os.path.join(d, "corrugated_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "corrugated_rough.png"), 512)
    save_l(quantize(metal, 0.05), os.path.join(d, "corrugated_metal.png"), 512)
    save_normal(h, 5.0, os.path.join(d, "corrugated_normal.png"))


def tex_wood(d):
    """Painted boards, 8 per tile (tile 1.2 m), light paint worn to the grain; tinted per material."""
    N, PW = 1024, 128
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    lx = xx % PW
    plank = (xx // PW).astype(np.int32)
    grain = tnoise(N, 0.8, 40, seed=50)
    knots = tnoise(N, 6, 6, seed=51)
    wear = smoothstep(1.2, 1.9, tnoise(N, 14, 30, seed=52) + 0.3 * grain)
    paint = np.array([214, 210, 198], np.float32) * (1.0 + 0.03 * tnoise(N, 3, seed=53))[..., None]
    wood = np.array([120, 86, 58], np.float32) * (1.0 + 0.12 * grain + 0.1 * np.clip(knots - 2, 0, 2))[..., None]
    col = paint * (1 - wear[..., None]) + wood * wear[..., None]
    gap = (lx < 4) | (lx > PW - 3)
    col[gap] *= 0.35
    rng = np.random.default_rng(54)
    col *= (1.0 + 0.04 * rng.normal(0, 1, 16)[plank % 16])[..., None]
    h = np.where(gap, 0.1, 0.8 + 0.02 * grain - 0.08 * wear)
    rough = 0.48 + 0.3 * wear
    save_rgb(quantize(col, 2.0), os.path.join(d, "wood_albedo.png"))
    save_l(quantize(rough, 0.02), os.path.join(d, "wood_rough.png"), 512)
    save_normal(h, 4.0, os.path.join(d, "wood_normal.png"), 512)


def tex_awning(d):
    """Striped awning canvas (tile 1 m)."""
    N = 512
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    stripe = ((xx // 64) % 2) == 0
    col = np.where(stripe[..., None], np.array([168, 42, 36], np.float32), np.array([226, 214, 186], np.float32))
    col = col * (0.9 + 0.1 * np.sin(xx / N * 2 * np.pi * 4))[..., None]
    col *= (1.0 - 0.12 * np.clip(tnoise(N, 20, seed=55), 0, None))[..., None]
    save_rgb(quantize(col, 2.0), os.path.join(d, "awning_albedo.png"))
    save_l(np.full((64, 64), 0.85, np.float32), os.path.join(d, "awning_rough.png"))


def tex_windows(d):
    """Sixteen room interiors seen through old glass, 4 x 4 tiles of 512 px. No frames: they are
    geometry. Tiles 0-11 are homes and offices (curtains, blinds, nets), 12-15 workshops."""
    S, N = 512, 2048
    rng = np.random.default_rng(41)
    col = np.zeros((N, N, 3), np.float32)
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    v, u = yy / S, xx / S
    walls = [(170, 150, 112), (128, 140, 110), (160, 125, 95), (115, 120, 135), (176, 165, 140), (135, 100, 84)]
    curt = [(130, 32, 30), (44, 78, 50), (160, 128, 62), (66, 54, 98), (184, 172, 150), (100, 66, 44),
            (30, 50, 80), (150, 90, 100)]
    for t in range(16):
        r, c = divmod(t, 4)
        img = np.zeros((S, S, 3), np.float32)
        if t < 12:
            wc = np.array(walls[rng.integers(len(walls))], np.float32)
            img[:] = wc
            img *= (0.7 + 0.3 * np.sin(np.pi * u)[..., None]) * (0.75 + 0.25 * v[..., None])
            fl = v > 0.78
            img[fl] = np.array([82, 58, 40], np.float32) * (0.8 + 0.2 * u[fl][..., None])
            if rng.random() < 0.7:     # picture or mirror on the back wall
                x0, y0 = rng.uniform(0.3, 0.55), rng.uniform(0.25, 0.4)
                img[int(y0 * S):int((y0 + 0.18) * S), int(x0 * S):int((x0 + 0.16) * S)] = (60, 44, 30)
                img[int(y0 * S) + 8:int((y0 + 0.18) * S) - 8, int(x0 * S) + 8:int((x0 + 0.16) * S) - 8] = \
                    np.array(curt[rng.integers(len(curt))], np.float32) * 0.8
            if rng.random() < 0.6:     # pendant lamp
                img[0:int(0.12 * S), int(0.495 * S):int(0.505 * S)] = 30
                m = ((u - 0.5) ** 2 / 0.006 + (v - 0.14) ** 2 / 0.0012) < 1
                img[m] = np.array([230, 205, 150], np.float32)
            if rng.random() < 0.6:     # furniture
                x0 = rng.uniform(0.15, 0.6)
                img[int(0.6 * S):int(0.8 * S), int(x0 * S):int((x0 + 0.25) * S)] = (56, 38, 28)
            style = t % 4
            cc = np.array(curt[rng.integers(len(curt))], np.float32)
            folds = (0.7 + 0.3 * np.sin(xx * 0.22))[..., None]
            if style == 0:             # curtains drawn to the sides
                wl, wr = rng.uniform(0.15, 0.3), rng.uniform(0.15, 0.3)
                m = (u < wl) | (u > 1 - wr)
                img[m] = (cc * folds)[m]
                img[(v < 0.06)] = cc * 0.7
            elif style == 1:           # venetian blind part way down
                lo = rng.uniform(0.3, 0.75)
                m = v < lo
                slat = ((yy % 12) < 8)
                img[m & slat] = (196, 186, 160)
                img[m & ~slat] = (120, 110, 92)
                img[(v > lo) & (v < lo + 0.02)] = (90, 80, 60)
            elif style == 2:           # lace net curtain and side drapes
                lace = 0.5 + 0.5 * np.clip(tnoise(S, 1.5, seed=60 + t), -1, 1)
                img = img * 0.45 + (np.array([215, 212, 200], np.float32) * (0.75 + 0.25 * lace[..., None])) * 0.55
                m = (u < 0.12) | (u > 0.88)
                img[m] = (cc * folds)[m]
            else:                      # roller blind
                lo = rng.uniform(0.2, 0.6)
                bc = np.array([(200, 180, 130), (90, 110, 80), (190, 170, 150)][rng.integers(3)], np.float32)
                m = v < lo
                img[m] = bc * (0.9 + 0.1 * u[m][..., None])
                img[(v >= lo) & (v < lo + 0.025)] = (70, 60, 50)
        else:
            img[:] = np.array([150, 150, 140], np.float32) * (0.6 + 0.4 * v[..., None])
            for k in range(3):         # line shafting and belts
                y0 = int((0.08 + 0.05 * k) * S)
                img[y0:y0 + 6, :] = 40
                x0 = rng.uniform(0.1, 0.9)
                belt = np.abs(u - x0 - (v - 0.1) * 0.1) < 0.008
                img[belt & (v > 0.1)] = 35
            for k in range(rng.integers(2, 4)):
                x0, w0, h0 = rng.uniform(0, 0.8), rng.uniform(0.12, 0.3), rng.uniform(0.25, 0.5)
                img[int((1 - h0) * S):, int(x0 * S):int((x0 + w0) * S)] = (45, 52, 50)
            img *= (1.0 - 0.25 * np.clip(tnoise(S, 30, seed=70 + t), 0, None))[..., None]
        # Old glass over the room: darker, a sky sheen at the top, a soft diagonal glint.
        refl = np.clip(1 - v, 0, 1) ** 1.6
        img = img * 0.46 + np.array([150, 170, 190], np.float32) * refl[..., None] * 0.3
        diag = np.clip(1 - np.abs(((xx - yy * 0.6) % (S * 0.9)) - S * 0.25) / (S * 0.04), 0, 1)
        img += 14.0 * diag[..., None]
        if t >= 12:
            img = img * 0.8 + np.array([120, 110, 90], np.float32) * 0.2
        col[r * S:(r + 1) * S, c * S:(c + 1) * S] = img
    save_rgb(quantize(col, 2.0), os.path.join(d, "window_albedo.png"))
    save_l(np.full((64, 64), 0.03, np.float32), os.path.join(d, "window_rough.png"))


def _font(size):
    try:
        return ImageFont.load_default(size=size)
    except Exception:
        return ImageFont.load_default()


SIGN_WORDS = ["GROCER & PROVISIONS", "IRONMONGERY", "TAILOR & OUTFITTER", "BAKER", "CHEMIST",
              "CENTRAL STATION", "MERCANTILE BUILDING", "BONDED STORES"]


def tex_signs(d):
    """Eight painted sign boards with gilt lettering, 1024 x 128 each."""
    img = Image.new("RGB", (1024, 1024))
    dr = ImageDraw.Draw(img)
    bgs = [(22, 52, 34), (92, 20, 22), (18, 18, 20), (20, 30, 62), (60, 30, 20), (24, 46, 40), (40, 20, 30),
           (30, 30, 34)]
    f = _font(68)
    for i, word in enumerate(SIGN_WORDS):
        y0 = i * 128
        dr.rectangle([0, y0, 1023, y0 + 127], fill=bgs[i])
        dr.rectangle([10, y0 + 10, 1013, y0 + 117], outline=(196, 160, 72), width=5)
        dr.rectangle([20, y0 + 20, 1003, y0 + 107], outline=(120, 96, 40), width=2)
        tw = dr.textlength(word, font=f)
        x = (1024 - tw) / 2
        dr.text((x + 3, y0 + 26), word, font=f, fill=(20, 14, 6))
        dr.text((x, y0 + 23), word, font=f, fill=(222, 186, 92))
    a = np.asarray(img).astype(np.float32)
    a *= (1.0 - 0.15 * np.clip(tnoise(1024, 25, seed=80), 0, None))[..., None]
    save_rgb(a, os.path.join(d, "sign_albedo.png"))
    save_l(np.full((64, 64), 0.45, np.float32), os.path.join(d, "sign_rough.png"))


def tex_decals(d):
    """Weathering decals with alpha, 4 x 2 tiles of 512 px: 0 grime at the base, 1 rain streaks,
    2 ivy, 3 rust run, 4 soot under a cornice, 5 painted wall sign, 6 moss, 7 damp stain."""
    S = 512
    out = np.zeros((2 * S, 4 * S, 4), np.float32)
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    v, u = yy / S, xx / S                 # v = 0 at the top of the tile
    rng = np.random.default_rng(90)

    def put(i, rgb, a):
        r, c = divmod(i, 4)
        out[r * S:(r + 1) * S, c * S:(c + 1) * S, :3] = rgb
        out[r * S:(r + 1) * S, c * S:(c + 1) * S, 3] = np.clip(a, 0, 1) * 255

    n1 = tnoise(S, 6, seed=91)
    n2 = tnoise(S, 2, 30, seed=92)
    rgb = np.array([52, 45, 38], np.float32) * (1 + 0.1 * n1)[..., None] * np.ones((S, S, 1))
    put(0, rgb, (v ** 1.6) * (0.75 + 0.2 * n1 + 0.15 * n2) * 0.9)
    st = np.zeros((S, S), np.float32)
    for k in range(9):
        x0 = rng.uniform(0.08, 0.92)
        wd = rng.uniform(0.008, 0.03)
        ln = rng.uniform(0.4, 1.0)
        st = np.maximum(st, np.exp(-((u - x0) / wd) ** 2) * np.clip(1 - v / ln, 0, 1) ** 1.3)
    put(1, np.full((S, S, 3), (42, 40, 36), np.float32), st * (0.6 + 0.2 * n2) + 0.12 * (1 - v) ** 3)
    leaf = np.zeros((S, S), np.float32)
    lc = np.zeros((S, S, 3), np.float32)
    for k in range(900):
        cy = S * (1 - rng.random() ** 0.7)
        cx = S * (0.5 + (rng.random() - 0.5) * (0.4 + 0.6 * cy / S))
        rr = rng.uniform(5, 11)
        m = ((xx - cx) ** 2 + (yy - cy) ** 2) < rr * rr
        leaf[m] = 1.0
        lc[m] = np.array([40 + rng.integers(0, 40), 70 + rng.integers(0, 50), 30 + rng.integers(0, 20)], np.float32)
    put(2, lc, leaf)
    rr = np.exp(-((u - 0.5) / (0.05 + 0.12 * v)) ** 2) * (1 - v) ** 0.9
    put(3, np.full((S, S, 3), (110, 58, 30), np.float32), rr * 0.8 * (0.8 + 0.2 * n2))
    put(4, np.full((S, S, 3), (28, 26, 24), np.float32), ((1 - v) ** 1.8) * (0.7 + 0.2 * n1 + 0.2 * n2) * 0.85)
    sign = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    dr = ImageDraw.Draw(sign)
    dr.rectangle([10, 120, 502, 392], fill=(36, 54, 70, 210))
    f = _font(64)
    for k, word in enumerate(("COAL & COKE", "MERCHANTS")):
        tw = dr.textlength(word, font=f)
        dr.text(((S - tw) / 2, 150 + k * 110), word, font=f, fill=(228, 222, 200, 230))
    sa = np.asarray(sign).astype(np.float32)
    erosion = np.clip(0.55 + 0.35 * tnoise(S, 3, seed=93), 0, 1)
    put(5, sa[..., :3], sa[..., 3] / 255 * erosion)
    put(6, np.array([60, 82, 40], np.float32) * (1 + 0.2 * n1)[..., None] * np.ones((S, S, 1)),
        (v ** 2.5) * np.clip(0.5 + n1, 0, 1))
    put(7, np.full((S, S, 3), (40, 40, 38), np.float32),
        np.clip(1 - ((u - 0.5) ** 2 + (v - 0.45) ** 2) * 5, 0, 1) * (0.4 + 0.2 * n1))
    out[..., :3] = quantize(out[..., :3], 2.0)
    save_rgba(out, os.path.join(d, "decal_albedo.png"))
    save_l(np.full((64, 64), 0.9, np.float32), os.path.join(d, "decal_rough.png"))


def generate_textures(d):
    os.makedirs(d, exist_ok=True)
    for fn in (tex_brick, tex_stone, tex_slate, tex_plate, tex_corrugated, tex_wood, tex_awning, tex_windows,
               tex_signs, tex_decals):
        fn(d)


# =============================================================================
# 2. MATERIALS
# =============================================================================
(BRICK, BRICK_DARK, STONE, TERRA, SLATE, COPPER, WINDOW, IRON, STEEL_RED, CORR, WOOD, CLOCK, BLACK, CANVAS,
 TAR, STEEL_GREY, DECAL, INTERIOR, SIGN, BRASS, WOOD_RED, WOOD_RAW, FRAME, BRONZE, LAMP, FOLIAGE, SACKCLOTH) = range(27)

# Texture scale of each material in metres per tile (u, v).
TILE_M = {
    BRICK: (2.25, 2.4), BRICK_DARK: (2.25, 2.4), STONE: (1.2, 1.2), TERRA: (1.2, 1.2),
    SLATE: (1.0, 1.0), COPPER: (2.0, 2.0), IRON: (2.0, 2.0), STEEL_RED: (2.0, 2.0),
    CORR: (1.0, 1.0), STEEL_GREY: (2.0, 2.0), WOOD: (1.2, 1.2), WOOD_RED: (1.2, 1.2), WOOD_RAW: (1.2, 1.2),
    CANVAS: (1.0, 1.0),
}


def load_image(path, colorspace):
    img = bpy.data.images.load(path, check_existing=True)
    img.colorspace_settings.name = colorspace
    return img


def mat_tex(name, t, prefix, tint=None, metal_tex=False, metallic=0.0, normal=True, nstr=1.0, coat=False,
            alpha=False):
    mat = bpy.data.materials.new(name=name)
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    tc = nt.nodes.new("ShaderNodeTexImage")
    tc.image = load_image(os.path.join(t, prefix + "_albedo.png"), "sRGB")
    if tint is not None:
        mix = nt.nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.blend_type = "MULTIPLY"
        mix.inputs[0].default_value = 1.0
        nt.links.new(tc.outputs["Color"], mix.inputs[6])
        mix.inputs[7].default_value = (*tint, 1.0)
        nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])
    else:
        nt.links.new(tc.outputs["Color"], bsdf.inputs["Base Color"])
    if alpha:
        nt.links.new(tc.outputs["Alpha"], bsdf.inputs["Alpha"])
        mat.surface_render_method = "BLENDED"
    tr = nt.nodes.new("ShaderNodeTexImage")
    tr.image = load_image(os.path.join(t, prefix + "_rough.png"), "Non-Color")
    nt.links.new(tr.outputs["Color"], bsdf.inputs["Roughness"])
    if metal_tex:
        tm = nt.nodes.new("ShaderNodeTexImage")
        tm.image = load_image(os.path.join(t, prefix + "_metal.png"), "Non-Color")
        nt.links.new(tm.outputs["Color"], bsdf.inputs["Metallic"])
    else:
        bsdf.inputs["Metallic"].default_value = metallic
    if normal:
        tn = nt.nodes.new("ShaderNodeTexImage")
        tn.image = load_image(os.path.join(t, prefix + "_normal.png"), "Non-Color")
        nm = nt.nodes.new("ShaderNodeNormalMap")
        nm.inputs["Strength"].default_value = nstr
        nt.links.new(tn.outputs["Color"], nm.inputs["Color"])
        nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    if coat:
        bsdf.inputs["Coat Weight"].default_value = 1.0
        bsdf.inputs["Coat Roughness"].default_value = 0.03
    return mat


def mat_simple(name, color, metallic=0.0, roughness=0.5):
    mat = bpy.data.materials.new(name=name)
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    return mat


def create_materials(t):
    return [
        mat_tex("tint_brick", t, "brick"),
        mat_tex("industrial_brick_dark", t, "brick", tint=(0.58, 0.5, 0.46)),
        mat_tex("industrial_stone", t, "stone", nstr=0.8),
        mat_tex("industrial_terracotta", t, "stone", tint=(1.0, 0.84, 0.68), nstr=0.8),
        mat_tex("industrial_slate", t, "slate"),
        mat_tex("industrial_copper", t, "plate", tint=(0.36, 0.6, 0.52), metallic=0.2),
        mat_tex("industrial_window", t, "window", normal=False, coat=True),
        mat_tex("industrial_iron", t, "plate", tint=(0.17, 0.22, 0.2), metallic=0.3),
        mat_tex("industrial_steel_red", t, "plate", tint=(0.55, 0.24, 0.17), metallic=0.1),
        mat_tex("industrial_corrugated", t, "corrugated", metal_tex=True),
        mat_tex("industrial_wood_green", t, "wood", tint=(0.3, 0.55, 0.38)),
        mat_simple("industrial_clock_face", (0.86, 0.83, 0.74), roughness=0.35),
        mat_simple("industrial_black_iron", (0.035, 0.038, 0.036), metallic=0.7, roughness=0.45),
        mat_tex("industrial_awning", t, "awning", normal=False),
        mat_simple("industrial_roof_tar", (0.085, 0.085, 0.085), roughness=0.92),
        mat_tex("industrial_steel_grey", t, "plate", tint=(0.42, 0.45, 0.44), metallic=0.2),
        mat_tex("industrial_weathering", t, "decal", normal=False, alpha=True),
        mat_simple("industrial_room_dark", (0.03, 0.025, 0.02), roughness=0.9),
        mat_tex("industrial_sign", t, "sign", normal=False),
        mat_simple("industrial_brass", (0.62, 0.46, 0.2), metallic=0.9, roughness=0.35),
        mat_tex("industrial_wood_red", t, "wood", tint=(0.6, 0.22, 0.18)),
        mat_tex("industrial_wood_raw", t, "wood", tint=(0.62, 0.48, 0.34)),
        mat_simple("industrial_window_frame", (0.8, 0.78, 0.71), roughness=0.5),
        mat_simple("industrial_bronze", (0.22, 0.16, 0.1), metallic=0.75, roughness=0.4),
        mat_simple("industrial_lamp_glass", (0.85, 0.82, 0.7), roughness=0.2),
        mat_simple("industrial_foliage", (0.07, 0.16, 0.05), roughness=0.8),
        mat_simple("industrial_sackcloth", (0.42, 0.34, 0.24), roughness=0.95),
    ]


# =============================================================================
# 3. GEOMETRY
# =============================================================================
class MB:
    """Mesh builder: faces with per-material world-projected UVs."""

    def __init__(self):
        self.bm = bmesh.new()
        self.uv = self.bm.loops.layers.uv.verify()

    def project(self, f):
        su, sv = TILE_M.get(f.material_index, (1.0, 1.0))
        n = f.normal
        t = Vector((1.0, 0.0, 0.0)) if abs(n.z) > 0.999 else UP.cross(n).normalized()
        b = n.cross(t)
        for lp in f.loops:
            co = lp.vert.co
            lp[self.uv].uv = (co.dot(t) / su, co.dot(b) / sv)

    def poly(self, pts, mat, normal=None, uvs=None, smooth=False):
        pts = [Vector(p) for p in pts]
        keep = [i for i, p in enumerate(pts) if (p - pts[i - 1]).length > 1e-5]
        if len(keep) < len(pts):
            pts = [pts[i] for i in keep]
            if uvs is not None:
                uvs = [uvs[i] for i in keep]
        if len(pts) < 3:
            return None
        vs = [self.bm.verts.new(p) for p in pts]
        try:
            f = self.bm.faces.new(vs)
        except ValueError:
            return None
        f.normal_update()
        if f.normal.length < 0.5:
            self.bm.faces.remove(f)
            for v in vs:
                self.bm.verts.remove(v)
            return None
        if normal is not None and f.normal.dot(Vector(normal)) < 0:
            f.normal_flip()
            if uvs is not None:
                uvs = [uvs[0]] + list(reversed(uvs[1:]))
        f.material_index = mat
        f.smooth = smooth
        if uvs is not None:
            for lp, uv in zip(f.loops, uvs):
                lp[self.uv].uv = uv
        else:
            self.project(f)
        return f

    def _cube(self, m, mat):
        ret = bmesh.ops.create_cube(self.bm, size=1.0, matrix=m)
        faces = list({f for v in ret["verts"] for f in v.link_faces})
        if m.to_3x3().determinant() < 0:
            for f in faces:
                f.normal_flip()
        for f in faces:
            f.material_index = mat
            f.smooth = False
            f.normal_update()
            self.project(f)
        return faces

    def box(self, c, s, mat):
        self._cube(Matrix.Translation(Vector(c)) @ Matrix.Diagonal((s[0], s[1], s[2], 1.0)), mat)

    def obox(self, c, ax, ay, az, mat):
        """Box centred on c whose full edges are the vectors ax, ay, az."""
        self._cube(Matrix(((ax.x, ay.x, az.x, c.x), (ax.y, ay.y, az.y, c.y), (ax.z, ay.z, az.z, c.z),
                           (0, 0, 0, 1))), mat)

    def box_mm(self, x0, x1, y0, y1, z0, z1, mat):
        self.box(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), (abs(x1 - x0), abs(y1 - y0), abs(z1 - z0)), mat)

    def lathe(self, cx, cy, prof, segs, mat, smooth=True, a0=0.0, a1=2 * math.pi):
        """Surface of revolution of the (r, z) profile, listed along the surface."""
        su, sv = TILE_M.get(mat, (1.0, 1.0))
        rings = []
        for r, z in prof:
            ring = []
            for i in range(segs + 1):
                a = a0 + (a1 - a0) * i / segs
                ring.append(self.bm.verts.new((cx + r * math.cos(a), cy + r * math.sin(a), z)))
            rings.append(ring)
        acc = [0.0]
        for k in range(1, len(prof)):
            acc.append(acc[-1] + math.hypot(prof[k][0] - prof[k - 1][0], prof[k][1] - prof[k - 1][1]))
        for k in range(len(prof) - 1):
            if abs(prof[k][0] - prof[k + 1][0]) < 1e-7 and abs(prof[k][1] - prof[k + 1][1]) < 1e-7:
                continue
            rm = max(0.3, (prof[k][0] + prof[k + 1][0]) * 0.5)
            for i in range(segs):
                q = [rings[k][i], rings[k][i + 1], rings[k + 1][i + 1], rings[k + 1][i]]
                ua, ub = (a0 + (a1 - a0) * i / segs) * rm / su, (a0 + (a1 - a0) * (i + 1) / segs) * rm / su
                uvq = [(ua, acc[k] / sv), (ub, acc[k] / sv), (ub, acc[k + 1] / sv), (ua, acc[k + 1] / sv)]
                if prof[k][0] < 1e-6:
                    q, uvq = [q[0], q[2], q[3]], [uvq[0], uvq[2], uvq[3]]
                elif prof[k + 1][0] < 1e-6:
                    q, uvq = q[:3], uvq[:3]
                try:
                    f = self.bm.faces.new(q)
                except ValueError:
                    continue
                f.material_index = mat
                f.smooth = smooth
                for lp, uv in zip(f.loops, uvq):
                    lp[self.uv].uv = uv

    def beam(self, p0, p1, w, h, mat):
        """Square bar from p0 to p1 (any direction)."""
        p0, p1 = Vector(p0), Vector(p1)
        d = p1 - p0
        L = d.length
        if L < 1e-4:
            return
        z = d / L
        x = z.cross(UP) if abs(z.z) < 0.99 else z.cross(Vector((1, 0, 0)))
        x.normalize()
        y = z.cross(x)
        self.obox((p0 + p1) * 0.5, x * w, y * h, z * L, mat)

    def tube(self, p0, p1, r, segs=8, mat=BLACK, caps=False):
        p0, p1 = Vector(p0), Vector(p1)
        d = p1 - p0
        L = d.length
        if L < 1e-4:
            return
        z = d / L
        x = z.cross(UP) if abs(z.z) < 0.99 else z.cross(Vector((1, 0, 0)))
        x.normalize()
        y = z.cross(x)
        su, sv = TILE_M.get(mat, (1.0, 1.0))
        r0, r1 = [], []
        for i in range(segs + 1):
            a = 2 * math.pi * i / segs
            o = (x * math.cos(a) + y * math.sin(a)) * r
            r0.append(self.bm.verts.new(p0 + o))
            r1.append(self.bm.verts.new(p1 + o))
        for i in range(segs):
            f = self.bm.faces.new((r0[i], r0[i + 1], r1[i + 1], r1[i]))
            f.material_index = mat
            f.smooth = True
            uu0, uu1 = 2 * math.pi * r * i / segs / su, 2 * math.pi * r * (i + 1) / segs / su
            for lp, uv in zip(f.loops, [(uu0, 0), (uu1, 0), (uu1, L / sv), (uu0, L / sv)]):
                lp[self.uv].uv = uv
        if caps:
            for ring, nrm in ((r0, -z), (r1, z)):
                self.poly([v.co.copy() for v in ring[:-1]], mat, nrm)

    def disc(self, c, nrm, r, segs, mat, ring=0.0):
        """Flat disc (or ring of width `ring`) facing nrm."""
        c, nrm = Vector(c), Vector(nrm).normalized()
        x = nrm.cross(UP) if abs(nrm.z) < 0.99 else Vector((1, 0, 0))
        x.normalize()
        y = nrm.cross(x)
        pts = [c + (x * math.cos(2 * math.pi * i / segs) + y * math.sin(2 * math.pi * i / segs)) * r
               for i in range(segs)]
        if ring <= 0:
            self.poly(pts, mat, nrm)
        else:
            inn = [c + (p - c) * ((r - ring) / r) for p in pts]
            for i in range(segs):
                j = (i + 1) % segs
                self.poly([inn[i], inn[j], pts[j], pts[i]], mat, nrm)


# ---- Walls -------------------------------------------------------------------
class Wall:
    """A vertical plane: u along ud, z up, offset o along the outward normal n = ud x UP."""

    def __init__(self, x0, y0, ud, length, off=0.0):
        self.ud = Vector((ud[0], ud[1], 0.0)).normalized()
        self.n = self.ud.cross(UP)
        self.base = Vector((x0, y0, 0.0)) + self.n * off
        self.L = length

    @staticmethod
    def through(base, ud, length):
        w = Wall(0.0, 0.0, (1, 0), length)
        w.ud = Vector((ud[0], ud[1], 0.0)).normalized()
        w.n = w.ud.cross(UP)
        w.base = Vector((base[0], base[1], 0.0))
        return w

    def P(self, u, z, o=0.0):
        return self.base + self.ud * u + UP * z + self.n * o

    def box(self, mb, u0, u1, z0, z1, o0, o1, mat):
        u0, u1 = min(u0, u1), max(u0, u1)
        z0, z1 = min(z0, z1), max(z0, z1)
        o0, o1 = min(o0, o1), max(o0, o1)
        if u1 - u0 < 1e-5 or z1 - z0 < 1e-5 or o1 - o0 < 1e-5:
            return
        c = self.P((u0 + u1) / 2, (z0 + z1) / 2, (o0 + o1) / 2)
        mb.obox(c, self.ud * (u1 - u0), self.n * (o1 - o0), UP * (z1 - z0), mat)

    def sub(self, u0, length, off=0.0):
        """A wall in the same plane starting at u0 (or pushed out by off)."""
        return Wall.through(self.P(u0, 0, off), self.ud, length)


def rect_walls(hx, hy, cx=0.0, cy=0.0):
    return {
        "front": Wall(cx - hx, cy - hy, (1, 0), 2 * hx),
        "right": Wall(cx + hx, cy - hy, (0, 1), 2 * hy),
        "back": Wall(cx + hx, cy + hy, (-1, 0), 2 * hx),
        "left": Wall(cx - hx, cy + hy, (0, -1), 2 * hy),
    }


def W(u0, u1, z0, z1, **kw):
    o = dict(u0=u0, u1=u1, z0=z0, z1=z1, kind="win", tile="sash", rise=0.0, depth=0.4,
             sill=True, lintel="flat", panes=(1, 1), mull=0.0, steps=0, style="panel", streak=True)
    o.update(kw)
    return o


def arch_pts(u0, u1, zs, rise, n):
    a = (u1 - u0) * 0.5
    rise = min(rise, a)
    R = (a * a + rise * rise) / (2 * rise)
    um = (u0 + u1) * 0.5
    zc = zs + rise - R
    th = math.asin(min(1.0, a / R))
    pts = []
    for k in range(n + 1):
        ph = -th + 2 * th * k / n
        pts.append((um + R * math.sin(ph), zc + R * math.cos(ph)))
    pts[0] = (u0, zs)
    pts[-1] = (u1, zs)
    return pts, (um, zc), R


def free_spans(L, z0, z1, ops, margin=0.08):
    """Parts of [0, L] not crossed by an opening that overlaps the height band z0..z1."""
    cuts = sorted((o["u0"] - margin, o["u1"] + margin) for o in ops if o["z0"] < z1 and o["z1"] > z0)
    spans, u = [], 0.0
    for a, b in cuts:
        if a > u:
            spans.append((u, min(a, L)))
        u = max(u, b)
    if u < L:
        spans.append((u, L))
    return [(a, b) for a, b in spans if b - a > 0.05]


def decal(mb, w, u0, u1, z0, z1, tile, off=0.015):
    c, r = tile % 4, tile // 4
    ua, va = c * 0.25 + 0.002, 1.0 - (r + 1) * 0.5 + 0.002
    ub, vb = ua + 0.246, va + 0.496
    mb.poly([w.P(u0, z0, off), w.P(u1, z0, off), w.P(u1, z1, off), w.P(u0, z1, off)], DECAL, w.n,
            uvs=[(ua, va), (ub, va), (ub, vb), (ua, vb)])


def decal_band(mb, w, z0, z1, tile, ops, chunk=3.0, off=0.015):
    for a, b in free_spans(w.L, z0, z1, ops):
        n = max(1, int(math.ceil((b - a) / chunk)))
        for i in range(n):
            decal(mb, w, a + (b - a) * i / n, a + (b - a) * (i + 1) / n, z0, z1, tile, off)


def build_wall(mb, w, z0, z1, ops, mat, grime=True, soot=False):
    """A wall with openings: wall grid, reveals, windows or doors, dressings, weathering."""
    us = {0.0, w.L}
    zs = {z0, z1}
    for o in ops:
        us |= {o["u0"], o["u1"]}
        zs |= {o["z0"], o["z1"]}
    us = sorted(u for u in us if -1e-6 <= u <= w.L + 1e-6)
    zs = sorted(z for z in zs if z0 - 1e-6 <= z <= z1 + 1e-6)
    for i in range(len(us) - 1):
        for j in range(len(zs) - 1):
            cu, cz = (us[i] + us[i + 1]) / 2, (zs[j] + zs[j + 1]) / 2
            if any(o["u0"] < cu < o["u1"] and o["z0"] < cz < o["z1"] for o in ops):
                continue
            mb.poly([w.P(us[i], zs[j]), w.P(us[i + 1], zs[j]), w.P(us[i + 1], zs[j + 1]),
                     w.P(us[i], zs[j + 1])], mat, w.n)
    for o in ops:
        opening(mb, w, o, mat)
    if grime and z0 < 0.6:
        decal_band(mb, w, z0, z0 + 1.6, 0, ops)
    if soot:
        decal_band(mb, w, z1 - 1.3, z1, 4, ops)


def dogtooth(mb, w, z, ops=(), mat=BRICK_DARK, step=0.23):
    """Brick course laid diagonally (dogtooth), with plain courses above and below."""
    w.box(mb, 0.0, w.L, z - 0.08, z, 0.0, 0.06, mat)
    w.box(mb, 0.0, w.L, z + 0.2, z + 0.28, 0.0, 0.06, mat)
    s = 0.16
    for a, b in free_spans(w.L, z, z + 0.2, ops, 0.0):
        n = int((b - a) / step)
        for i in range(n):
            c = w.P(a + (i + 0.5) * (b - a) / n, z + 0.1, 0.0)
            d1 = (w.ud + w.n) * (s / 2)
            d2 = (w.ud - w.n) * (s / 2)
            mb.obox(c, d1 * 1.414, d2 * 1.414, UP * 0.18, mat)


def rustication(mb, w, z0, z1, ops, step=0.5, mat=STONE, proud=0.05):
    """Banded stone courses proud of the wall, broken round the openings."""
    z = z0
    while z + step <= z1 + 1e-6:
        for a, b in free_spans(w.L, z, z + step, ops, 0.0):
            w.box(mb, a, b, z + 0.04, z + step - 0.04, 0.0, proud, mat)
        z += step


# ---- Windows and doors ----------------------------------------------------------
FRAME_MAT = {"sash": FRAME, "small": FRAME, "steel": BLACK, "chicago": BRONZE, "shop": WOOD}


def win_uv(t):
    c, r = t % 4, t // 4
    e = 0.004
    u0, v0 = c * 0.25, 1.0 - (r + 1) * 0.25
    return [(u0 + e, v0 + e), (u0 + 0.25 - e, v0 + e), (u0 + 0.25 - e, v0 + 0.25 - e), (u0 + e, v0 + 0.25 - e)]


def pick_interior(kind):
    return RNG.randrange(12, 16) if kind == "steel" else RNG.randrange(0, 12)


def pane(mb, w, a0, a1, b0, b1, o, tile):
    mb.poly([w.P(a0, b0, o), w.P(a1, b0, o), w.P(a1, b1, o), w.P(a0, b1, o)], WINDOW, w.n, uvs=win_uv(tile))


def glazing(mb, w, a0, a1, b0, b1, gz, kind, tile=None, can_open=True):
    """Glass, glazing bars and rails of one window light, in the plane gz (negative: inside the wall)."""
    tile = pick_interior(kind) if tile is None else tile
    fm = FRAME_MAT[kind]
    wd, ht = a1 - a0, b1 - b0
    bar = 0.032 if kind != "steel" else 0.028
    f0, f1 = gz - 0.01, gz + 0.055
    open_low = kind in ("sash", "small") and can_open and ht > 1.3 and RNG.random() < 0.09
    bo = b0 + 0.38 * ht if open_low else b0
    if open_low:
        # Lower sash pushed up: a dark room shows below, the sash sits proud of the top one.
        mb.poly([w.P(a0, b0, gz - 0.25), w.P(a1, b0, gz - 0.25), w.P(a1, bo, gz - 0.25), w.P(a0, bo, gz - 0.25)],
                INTERIOR, w.n)
        w.box(mb, a0, a1, bo - 0.07, bo, gz + 0.05, gz + 0.11, fm)
        w.box(mb, a0, a0 + 0.06, bo, b1, gz + 0.05, gz + 0.11, fm)
        w.box(mb, a1 - 0.06, a1, bo, b1, gz + 0.05, gz + 0.11, fm)
    pane(mb, w, a0, a1, bo, b1, gz, tile)
    if kind in ("sash", "small"):
        zm = b0 + ht * 0.5
        w.box(mb, a0, a1, zm - 0.035, zm + 0.035, f0, f1 + 0.02, fm)
        cols = (1 if wd > 0.75 else 0) if kind == "sash" else 2
        for i in range(1, cols + 1):
            uu = a0 + wd * i / (cols + 1)
            w.box(mb, uu - bar / 2, uu + bar / 2, b0, b1, f0, f1, fm)
        if kind == "small":
            for zz in (b0 + ht * 0.25, b0 + ht * 0.75):
                w.box(mb, a0, a1, zz - bar / 2, zz + bar / 2, f0, f1, fm)
    elif kind == "steel":
        cols = max(2, int(round(wd / 0.42)))
        rows = max(2, int(round(ht / 0.45)))
        for i in range(1, cols):
            uu = a0 + wd * i / cols
            w.box(mb, uu - bar / 2, uu + bar / 2, b0, b1, f0, f1, fm)
        for j in range(1, rows):
            zz = b0 + ht * j / rows
            w.box(mb, a0, a1, zz - bar / 2, zz + bar / 2, f0, f1, fm)
        if can_open and RNG.random() < 0.3 and rows > 2:
            # One hopper light tipped open.
            i, j = RNG.randrange(cols), RNG.randrange(1, rows - 1)
            ca0, ca1 = a0 + wd * i / cols + 0.02, a0 + wd * (i + 1) / cols - 0.02
            cb0, cb1 = b0 + ht * j / rows + 0.02, b0 + ht * (j + 1) / rows - 0.02
            mb.poly([w.P(ca0, cb0, gz + 0.003), w.P(ca1, cb0, gz + 0.003), w.P(ca1, cb1, gz + 0.003),
                     w.P(ca0, cb1, gz + 0.003)], INTERIOR, w.n)
            q = [w.P(ca0, cb0, gz + 0.01), w.P(ca1, cb0, gz + 0.01), w.P(ca1, cb1, gz + 0.2), w.P(ca0, cb1, gz + 0.2)]
            mb.poly(q, WINDOW, w.n + UP * 0.4, uvs=win_uv(tile))
            for p0, p1 in ((q[0], q[1]), (q[1], q[2]), (q[2], q[3]), (q[3], q[0])):
                mb.beam(p0, p1, 0.03, 0.03, fm)
    elif kind == "chicago":
        for fr in (0.24, 0.76):
            uu = a0 + wd * fr
            w.box(mb, uu - 0.05, uu + 0.05, b0, b1, f0, f1 + 0.02, fm)
        zt = b0 + ht * 0.8
        w.box(mb, a0, a1, zt - 0.04, zt + 0.04, f0, f1 + 0.02, fm)
        for (x0, x1) in ((a0, a0 + wd * 0.24), (a0 + wd * 0.76, a1)):
            zz = b0 + ht * 0.4
            w.box(mb, x0, x1, zz - 0.03, zz + 0.03, f0, f1, fm)
    elif kind == "shop":
        n = max(1, int(round(wd / 1.3)))
        for i in range(1, n):
            uu = a0 + wd * i / n
            w.box(mb, uu - 0.04, uu + 0.04, b0, b1, f0, f1 + 0.03, fm)
        zt = b1 - 0.5
        w.box(mb, a0, a1, zt - 0.05, zt + 0.05, f0, f1 + 0.03, fm)
        m = max(2, int(round(wd / 0.35)))
        for i in range(1, m):
            uu = a0 + wd * i / m
            w.box(mb, uu - 0.015, uu + 0.015, zt, b1, f0, f1, fm)


def window_unit(mb, w, o):
    u0, u1, z0, z1, rise, d = o["u0"], o["u1"], o["z0"], o["z1"], o["rise"], o["depth"]
    kind = o["tile"]
    zs = z1 - rise
    gz = -d + 0.08
    fm = FRAME_MAT[kind]
    ft = 0.06 if kind == "steel" else 0.09
    fa, fb = gz - 0.03, gz + 0.1
    nu, nv = o["panes"]
    tile = pick_interior(kind)
    # Casing round the light.
    w.box(mb, u0, u0 + ft, z0, zs, fa, fb, fm)
    w.box(mb, u1 - ft, u1, z0, zs, fa, fb, fm)
    w.box(mb, u0, u1, z0, z0 + ft * 1.3, fa, fb + 0.02, fm)
    if rise <= 0:
        w.box(mb, u0, u1, z1 - ft, z1, fa, fb, fm)
    else:
        pts, (cu, cz), R = arch_pts(u0, u1, zs, rise, 12)
        inner = []
        for (a, b) in pts:
            v = Vector((a - cu, b - cz)).normalized()
            inner.append((a - v.x * ft, b - v.y * ft))
        for k in range(len(pts) - 1):
            mb.poly([w.P(*pts[k], fb), w.P(*pts[k + 1], fb), w.P(*inner[k + 1], fb), w.P(*inner[k], fb)], fm, w.n)
            mb.poly([w.P(*inner[k], fa), w.P(*inner[k + 1], fa), w.P(*inner[k + 1], fb), w.P(*inner[k], fb)], fm,
                    w.P(cu, cz) - w.P(*inner[k]))
        if kind != "steel":
            w.box(mb, u0, u1, zs - 0.04, zs + 0.04, gz - 0.01, gz + 0.06, fm)
    a0, a1, b0, b1 = u0 + ft, u1 - ft, z0 + ft * 1.3, (z1 - ft if rise <= 0 else z1)
    if (nu, nv) == (1, 1):
        if rise > 0 and kind != "steel":
            glazing(mb, w, a0, a1, b0, zs - 0.04, gz, kind, tile)
            glazing(mb, w, a0, a1, zs + 0.04, b1, gz, "small", tile, False)
        else:
            glazing(mb, w, a0, a1, b0, b1, gz, kind, tile)
        return
    mull = max(o["mull"], 0.08)
    for i in range(nu):
        for j in range(nv):
            sa0 = a0 + (a1 - a0) * i / nu + (mull / 2 if i > 0 else 0)
            sa1 = a0 + (a1 - a0) * (i + 1) / nu - (mull / 2 if i < nu - 1 else 0)
            sb0 = b0 + (b1 - b0) * j / nv + (mull / 2 if j > 0 else 0)
            sb1 = b0 + (b1 - b0) * (j + 1) / nv - (mull / 2 if j < nv - 1 else 0)
            glazing(mb, w, sa0, sa1, sb0, sb1, gz, kind, tile if RNG.random() < 0.6 else None)
    for i in range(1, nu):
        a = a0 + (a1 - a0) * i / nu
        w.box(mb, a - mull / 2, a + mull / 2, b0, b1, gz - 0.04, gz + 0.14, BLACK)
    for j in range(1, nv):
        b = b0 + (b1 - b0) * j / nv
        w.box(mb, a0, a1, b - mull / 2, b + mull / 2, gz - 0.04, gz + 0.14, BLACK)


def door_unit(mb, w, u0, u1, z0, zt, d, style):
    """Panelled, glazed or boarded (cart) doors with casing, handles and plates."""
    dz = -d + 0.08
    mat = WOOD_RED if style == "glazed_red" else WOOD
    style = "glazed" if style == "glazed_red" else style
    cw = 0.1
    w.box(mb, u0, u0 + cw, z0, zt, dz - 0.03, dz + 0.12, mat)
    w.box(mb, u1 - cw, u1, z0, zt, dz - 0.03, dz + 0.12, mat)
    w.box(mb, u0, u1, zt - cw, zt, dz - 0.03, dz + 0.12, mat)
    a0, a1, b0, b1 = u0 + cw, u1 - cw, z0, zt - cw
    mb.poly([w.P(a0, b0, dz), w.P(a1, b0, dz), w.P(a1, b1, dz), w.P(a0, b1, dz)], mat, w.n)
    leaves = 2 if (a1 - a0) > 1.25 else 1
    lw = (a1 - a0) / leaves
    for k in range(leaves):
        la, lb = a0 + k * lw, a0 + (k + 1) * lw
        h = b1 - b0
        if style == "cart":
            # Ledged and braced boards with strap hinges.
            for zz in (b0 + 0.35, b0 + h * 0.5, b1 - 0.4):
                w.box(mb, la + 0.05, lb - 0.05, zz - 0.04, zz + 0.04, dz, dz + 0.05, BLACK)
                for xx in (la + 0.15, lb - 0.15):
                    w.box(mb, xx - 0.025, xx + 0.025, zz - 0.025, zz + 0.025, dz + 0.05, dz + 0.07, BLACK)
            w.box(mb, la, lb, b0, b0 + 0.15, dz, dz + 0.04, mat)
            w.box(mb, la, la + 0.08, b0, b1, dz, dz + 0.04, mat)
            w.box(mb, lb - 0.08, lb, b0, b1, dz, dz + 0.04, mat)
            mb.beam(w.P(la + 0.15, b0 + 0.3, dz + 0.03), w.P(lb - 0.15, b0 + h * 0.48, dz + 0.03), 0.03, 0.12, mat)
            continue
        st = 0.12
        w.box(mb, la, la + st, b0, b1, dz, dz + 0.045, mat)
        w.box(mb, lb - st, lb, b0, b1, dz, dz + 0.045, mat)
        w.box(mb, la, lb, b0, b0 + 0.24, dz, dz + 0.045, mat)
        w.box(mb, la, lb, b1 - st, b1, dz, dz + 0.045, mat)
        zl = b0 + h * 0.45
        w.box(mb, la, lb, zl - 0.06, zl + 0.06, dz, dz + 0.045, mat)
        if style == "glazed":
            pane(mb, w, la + st, lb - st, zl + 0.06, b1 - st, dz + 0.01, RNG.randrange(0, 12))
            mid = (la + lb) / 2
            w.box(mb, mid - 0.02, mid + 0.02, zl + 0.06, b1 - st, dz, dz + 0.04, mat)
            panels = [(b0 + 0.24, zl - 0.06)]
        else:
            panels = [(b0 + 0.24, zl - 0.06), (zl + 0.06, b1 - st)]
        for (pa, pb) in panels:
            w.box(mb, la + st + 0.05, lb - st - 0.05, pa + 0.05, pb - 0.05, dz, dz + 0.03, mat)
        # Brass: handle on the meeting edge, kick plate, letter plate.
        hx = lb - 0.1 if k == 0 else la + 0.1
        w.box(mb, hx - 0.03, hx + 0.03, b0 + 0.98, b0 + 1.1, dz + 0.04, dz + 0.1, BRASS)
        w.box(mb, la + 0.04, lb - 0.04, b0 + 0.02, b0 + 0.2, dz + 0.045, dz + 0.055, BRASS)
        if k == 0 and style != "glazed":
            w.box(mb, la + lw * 0.35, la + lw * 0.65, zl - 0.04, zl + 0.04, dz + 0.045, dz + 0.06, BRASS)


def shop_unit(mb, w, o):
    """Shopfront: panelled stall riser, display glass with mullions, transom lights."""
    u0, u1, z0, z1, d = o["u0"], o["u1"], o["z0"], o["z1"], o["depth"]
    gz = -d + 0.08
    riser = z0 + 0.6
    w.box(mb, u0, u1, z0, riser, gz - 0.05, gz + 0.12, WOOD)
    n = max(1, int(round((u1 - u0) / 0.8)))
    for i in range(n):
        a = u0 + (u1 - u0) * i / n + 0.08
        b = u0 + (u1 - u0) * (i + 1) / n - 0.08
        w.box(mb, a, b, z0 + 0.1, riser - 0.1, gz + 0.12, gz + 0.15, WOOD)
    w.box(mb, u0, u1, riser, riser + 0.08, gz - 0.02, gz + 0.2, WOOD)
    w.box(mb, u0, u0 + 0.1, riser, z1, gz - 0.03, gz + 0.12, WOOD)
    w.box(mb, u1 - 0.1, u1, riser, z1, gz - 0.03, gz + 0.12, WOOD)
    w.box(mb, u0, u1, z1 - 0.1, z1, gz - 0.03, gz + 0.12, WOOD)
    glazing(mb, w, u0 + 0.1, u1 - 0.1, riser + 0.08, z1 - 0.1, gz, "shop")


def opening(mb, w, o, mat):
    u0, u1, z0, z1 = o["u0"], o["u1"], o["z0"], o["z1"]
    d = o["depth"]
    rise = o["rise"]
    zs = z1 - rise
    um = (u0 + u1) * 0.5
    # Reveals.
    mb.poly([w.P(u0, z0, 0), w.P(u0, z0, -d), w.P(u0, zs, -d), w.P(u0, zs, 0)], mat, w.ud)
    mb.poly([w.P(u1, z0, 0), w.P(u1, z0, -d), w.P(u1, zs, -d), w.P(u1, zs, 0)], mat, -w.ud)
    mb.poly([w.P(u0, z0, 0), w.P(u1, z0, 0), w.P(u1, z0, -d), w.P(u0, z0, -d)], mat, UP)
    if rise > 0:
        pts, (cu, cz), R = arch_pts(u0, u1, zs, rise, 12)
        for k in range(len(pts) - 1):
            (a0, b0), (a1, b1) = pts[k], pts[k + 1]
            mid = w.P((a0 + a1) / 2, (b0 + b1) / 2)
            mb.poly([w.P(a0, b0, 0), w.P(a1, b1, 0), w.P(a1, b1, -d), w.P(a0, b0, -d)], mat, w.P(cu, cz) - mid)
            mb.poly([w.P(a0, b0), w.P(a1, b1), w.P(a1, z1), w.P(a0, z1)], mat, w.n)
    else:
        mb.poly([w.P(u0, z1, 0), w.P(u1, z1, 0), w.P(u1, z1, -d), w.P(u0, z1, -d)], mat, -UP)
    k = o["kind"]
    if k == "win":
        window_unit(mb, w, o)
    elif k == "shop":
        shop_unit(mb, w, o)
    elif k == "door":
        if rise > 0:
            door_unit(mb, w, u0, u1, z0, zs + 0.05, d, o["style"])
            pane(mb, w, u0, u1, zs, z1, -d + 0.06, RNG.randrange(0, 12))
            for fr in (0.25, 0.5, 0.75):
                uu = u0 + (u1 - u0) * fr
                w.box(mb, uu - 0.02, uu + 0.02, zs, z1, -d + 0.06, -d + 0.1, WOOD)
        else:
            door_unit(mb, w, u0, u1, z0, z1, d, o["style"])
        n = o["steps"]
        for i in range(n):
            w.box(mb, u0 - 0.3 - 0.1 * (n - i), u1 + 0.3 + 0.1 * (n - i),
                  z0 - 0.16 * (i + 1), z0 - 0.16 * i, -d, 0.34 * (n - i), STONE)
    # Dressings.
    wd = u1 - u0
    if o["sill"]:
        w.box(mb, u0 - 0.14, u1 + 0.14, z0 - 0.17, z0, -0.08, 0.15, STONE)
        w.box(mb, u0 - 0.1, u1 + 0.1, z0 - 0.22, z0 - 0.17, -0.05, 0.11, STONE)
        if o["streak"] and RNG.random() < 0.55:
            decal(mb, w, u0 - 0.1, u1 + 0.1, max(0.05, z0 - 1.25), z0 - 0.22, 1, 0.012)
    lt = o["lintel"]
    if rise > 0 and lt in ("arch_stone", "arch_brick", "flat", "key"):
        t = 0.42 if lt == "arch_stone" else 0.34
        p = 0.06 if lt == "arch_stone" else 0.03
        lm = STONE if lt == "arch_stone" else BRICK_DARK
        # Voussoirs one by one: brick ones alternate in relief, stone ones alternate long and short.
        nv = max(9, int(round(math.pi * (u1 - u0) / 2 / 0.2))) | 1
        pts, (cu, cz), R = arch_pts(u0, u1, zs, rise, nv)
        ctr = w.P(cu, cz)
        for k2 in range(len(pts) - 1):
            ia, ib = pts[k2], pts[k2 + 1]
            tk = t * (1.25 if (lt == "arch_stone" and k2 % 2 == 0) else 1.0)
            pk = p + (0.025 if k2 % 2 else 0.0)
            va = Vector((ia[0] - cu, ia[1] - cz)).normalized()
            vb = Vector((ib[0] - cu, ib[1] - cz)).normalized()
            oa, ob = (ia[0] + va.x * tk, ia[1] + va.y * tk), (ib[0] + vb.x * tk, ib[1] + vb.y * tk)
            mid = w.P((ia[0] + ib[0]) / 2, (ia[1] + ib[1]) / 2)
            mb.poly([w.P(*ia, pk), w.P(*ib, pk), w.P(*ob, pk), w.P(*oa, pk)], lm, w.n)
            mb.poly([w.P(*ia, 0), w.P(*ib, 0), w.P(*ib, pk), w.P(*ia, pk)], lm, ctr - mid)
            mb.poly([w.P(*oa, 0), w.P(*ob, 0), w.P(*ob, pk), w.P(*oa, pk)], lm, mid - ctr)
            tang = w.P(*ib) - w.P(*ia)
            mb.poly([w.P(*ia, 0), w.P(*oa, 0), w.P(*oa, pk), w.P(*ia, pk)], lm, -tang)
            mb.poly([w.P(*ib, 0), w.P(*ob, 0), w.P(*ob, pk), w.P(*ib, pk)], lm, tang)
        if lt in ("arch_stone", "key"):
            kw = max(0.28, wd * 0.12)
            w.box(mb, um - kw / 2, um + kw / 2, z1 - 0.06, z1 + t + 0.14, 0, p + 0.06, STONE)
            w.box(mb, um - kw / 2 - 0.04, um + kw / 2 + 0.04, z1 + t + 0.08, z1 + t + 0.16, 0, p + 0.09, STONE)
    elif lt == "flat":
        w.box(mb, u0 - 0.16, u1 + 0.16, z1, z1 + 0.3, -0.05, 0.06, STONE)
    elif lt == "key":
        w.box(mb, u0 - 0.2, u1 + 0.2, z1, z1 + 0.32, -0.05, 0.07, STONE)
        w.box(mb, um - 0.17, um + 0.17, z1 - 0.05, z1 + 0.44, -0.05, 0.13, STONE)
        w.box(mb, u0 - 0.24, u1 + 0.24, z1 + 0.32, z1 + 0.4, -0.05, 0.1, STONE)
    elif lt == "pediment":
        w.box(mb, u0 - 0.2, u1 + 0.2, z1, z1 + 0.24, -0.05, 0.12, STONE)
        for xx in (u0 - 0.12, u1 + 0.12):
            w.box(mb, xx - 0.1, xx + 0.1, z1 - 0.4, z1 + 0.05, -0.05, 0.16, STONE)
        a, b, c = w.P(u0 - 0.3, z1 + 0.24, 0.16), w.P(u1 + 0.3, z1 + 0.24, 0.16), w.P(um, z1 + 0.8, 0.16)
        mb.poly([a, b, c], STONE, w.n)
        a0, b0, c0 = w.P(u0 - 0.3, z1 + 0.24, 0), w.P(u1 + 0.3, z1 + 0.24, 0), w.P(um, z1 + 0.8, 0)
        mb.poly([a0, c0, c, a], STONE, w.n + UP - w.ud)
        mb.poly([c0, b0, b, c], STONE, w.n + UP + w.ud)
        mb.poly([a0, b0, b, a], STONE, -UP)
    elif lt == "brick":
        w.box(mb, u0 - 0.1, u1 + 0.1, z1, z1 + 0.24, 0, 0.03, BRICK_DARK)


# ---- Bands, cornices, roofs ---------------------------------------------------------
def ring_box(mb, hx, hy, z0, z1, out, mat, cx=0.0, cy=0.0):
    """A band all round a rectangular block (string course, cornice step, plinth)."""
    mb.box_mm(cx - hx - out, cx + hx + out, cy - hy - out, cy + hy + out, z0, z1, mat)


def cornice(mb, hx, hy, z, scale=1.0, mat=STONE, dentils=True, brackets=0.0):
    """Classical cornice: frieze, bed moulding, dentils, modillions, corona, cyma (real steps)."""
    s = scale
    ring_box(mb, hx, hy, z, z + 0.35 * s, 0.06 * s, mat)
    ring_box(mb, hx, hy, z + 0.35 * s, z + 0.43 * s, 0.1 * s, mat)
    ring_box(mb, hx, hy, z + 0.43 * s, z + 0.5 * s, 0.15 * s, mat)
    zc = z + 0.5 * s
    for side, L, w in (("x", hx, hy), ("y", hy, hx)):
        if dentils:
            step = 0.3 * s
            n = int((2 * L + 0.2 * s) / step)
            for i in range(n):
                c = -L - 0.1 * s + (i + 0.5) * step + ((2 * L + 0.2 * s) - n * step) / 2
                for sg in (-1, 1):
                    if side == "x":
                        mb.box((c, sg * (w + 0.22 * s), zc + 0.1 * s), (0.15 * s, 0.14 * s, 0.2 * s), mat)
                    else:
                        mb.box((sg * (w + 0.22 * s), c, zc + 0.1 * s), (0.14 * s, 0.15 * s, 0.2 * s), mat)
        if brackets > 0:
            n = max(2, int(2 * L / brackets))
            for i in range(n + 1):
                c = -L + 2 * L * i / n
                for sg in (-1, 1):
                    if side == "x":
                        mb.box((c, sg * (w + 0.42 * s), zc + 0.3 * s), (0.2 * s, 0.7 * s, 0.2 * s), mat)
                        mb.box((c, sg * (w + 0.3 * s), zc + 0.14 * s), (0.16 * s, 0.46 * s, 0.2 * s), mat)
                    else:
                        mb.box((sg * (w + 0.42 * s), c, zc + 0.3 * s), (0.7 * s, 0.2 * s, 0.2 * s), mat)
                        mb.box((sg * (w + 0.3 * s), c, zc + 0.14 * s), (0.46 * s, 0.16 * s, 0.2 * s), mat)
    ring_box(mb, hx, hy, zc + 0.4 * s, zc + 0.55 * s, 0.6 * s, mat)
    ring_box(mb, hx, hy, zc + 0.55 * s, zc + 0.62 * s, 0.75 * s, mat)
    ring_box(mb, hx, hy, zc + 0.62 * s, zc + 0.74 * s, 0.82 * s, mat)
    ring_box(mb, hx, hy, zc + 0.74 * s, zc + 0.8 * s, 0.86 * s, mat)
    return zc + 0.8 * s


def quoins(mb, hx, hy, z0, z1, mat=STONE, h=0.35, long=0.9, short=0.5, corners=None):
    n = int((z1 - z0) / h)
    corners = corners or [(1, 1), (1, -1), (-1, 1), (-1, -1)]
    for i in range(n):
        za, zb = z0 + i * h + 0.025, z0 + (i + 1) * h - 0.025
        a, b = (long, short) if i % 2 == 0 else (short, long)
        for sx, sy in corners:
            x0, x1 = sorted((sx * (hx - a), sx * (hx + 0.06)))
            y0, y1 = sorted((sy * (hy - 0.06), sy * (hy + 0.06)))
            mb.box_mm(x0, x1, y0, y1, za, zb, mat)
            x0, x1 = sorted((sx * (hx - 0.06), sx * (hx + 0.06)))
            y0, y1 = sorted((sy * (hy - b), sy * (hy + 0.06)))
            mb.box_mm(x0, x1, y0, y1, za, zb, mat)


def slates(mb, p0, p1, p2, p3, hint, row=0.27, lip=0.035, mat=SLATE):
    """Roof slope laid as rows of slates: p0-p1 at the eave, p3-p2 at the top."""
    p0, p1, p2, p3 = (Vector(p) for p in (p0, p1, p2, p3))
    n = (p1 - p0).cross(p3 - p0)
    if n.length < 1e-6:
        n = (p2 - p1).cross(p3 - p1)
    n.normalize()
    if n.dot(Vector(hint)) < 0:
        n = -n
    length = ((p3 + p2) / 2 - (p0 + p1) / 2).length
    N = max(1, int(round(length / row)))
    for i in range(N):
        t0, t1 = i / N, (i + 1) / N
        a0, b0 = p0.lerp(p3, t0), p1.lerp(p2, t0)
        a1, b1 = p0.lerp(p3, t1), p1.lerp(p2, t1)
        down = a0 - a1
        if down.length < 1e-6:
            continue
        dn = down.normalized()
        width = max((b0 - a0).length, (b1 - a1).length)
        if width < 1e-4:
            continue
        # Each slate on its own: its tail sits a little lower or higher and lifts off the course below
        # by its own amount, so the courses read as rows of separate slates with a ragged edge.
        m = max(1, int(round(width / 0.32)))
        sh = 0.5 / m if i % 2 else 0.0
        cuts = sorted({0.0, 1.0} | {min(1.0, max(0.0, (j + sh) / m)) for j in range(1, m + 1)})
        for s0, s1 in zip(cuts, cuts[1:]):
            if s1 - s0 < 1e-4:
                continue
            lp = lip * RNG.uniform(0.6, 1.5)
            dr = RNG.uniform(-0.015, 0.03)
            l0, l1 = a0.lerp(b0, s0) + dn * dr, a0.lerp(b0, s1) + dn * dr
            u0, u1 = a1.lerp(b1, s0), a1.lerp(b1, s1)
            mb.poly([l0 + n * lp, l1 + n * lp, u1, u0], mat, n)
            mb.poly([l0, l1, l1 + n * lp, l0 + n * lp], mat, down)


def slate_cone(mb, cx, cy, r0, z0, z1, segs, a0=0.0, row=0.27, lip=0.04, mat=SLATE):
    """Conical or pyramidal roof whose courses step out as rows."""
    N = max(2, int(round(math.hypot(r0, z1 - z0) / row)))
    prof = []
    for i in range(N):
        t0, t1 = i / N, (i + 1) / N
        prof.append((r0 * (1 - t0) + lip, z0 + (z1 - z0) * t0))
        prof.append((r0 * (1 - t1), z0 + (z1 - z0) * t1))
    mb.lathe(cx, cy, prof, segs, mat, smooth=False, a0=a0, a1=a0 + 2 * math.pi)


def hip_roof(mb, x0, x1, y0, y1, z, rise, mat=SLATE):
    """Hipped (or pyramid) roof over a rectangle, slated in rows, with lead rolls."""
    hx, hy = (x1 - x0) / 2, (y1 - y0) / 2
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    r = min(hx, hy)
    c00, c10 = Vector((x0, y0, z)), Vector((x1, y0, z))
    c11, c01 = Vector((x1, y1, z)), Vector((x0, y1, z))
    if hx >= hy:
        a = Vector((cx - (hx - r), cy, z + rise))
        b = Vector((cx + (hx - r), cy, z + rise))
        slates(mb, c00, c10, b, a, (0, -1, 1), mat=mat)
        slates(mb, c11, c01, a, b, (0, 1, 1), mat=mat)
        slates(mb, c10, c11, b, b, (1, 0, 1), mat=mat)
        slates(mb, c01, c00, a, a, (-1, 0, 1), mat=mat)
        hips = ((c00, a), (c10, b), (c11, b), (c01, a))
    else:
        a = Vector((cx, cy - (hy - r), z + rise))
        b = Vector((cx, cy + (hy - r), z + rise))
        slates(mb, c00, c10, a, a, (0, -1, 1), mat=mat)
        slates(mb, c11, c01, b, b, (0, 1, 1), mat=mat)
        slates(mb, c10, c11, b, a, (1, 0, 1), mat=mat)
        slates(mb, c01, c00, a, b, (-1, 0, 1), mat=mat)
        hips = ((c00, a), (c10, a), (c11, b), (c01, b))
    lift = Vector((0, 0, 0.05))
    if (a - b).length > 0.01:
        mb.tube(a + lift, b + lift, 0.09, 8, BLACK)
    for c, e in hips:
        mb.tube(c + lift, e + lift, 0.07, 6, BLACK)
    return a, b


def gutter(mb, w, u0, u1, z, out=0.0):
    w.box(mb, u0, u1, z - 0.16, z, out, out + 0.18, BLACK)
    w.box(mb, u0, u1, z - 0.02, z + 0.02, out + 0.16, out + 0.2, BLACK)


def downpipe(mb, w, u, z_top, z_bot=0.0, out=0.0):
    """Rainwater head, pipe on holdfasts, shoe at the foot, and a damp stain behind it."""
    x = w.P(u, 0, out + 0.13)
    w.box(mb, u - 0.17, u + 0.17, z_top - 0.38, z_top - 0.02, out, out + 0.3, BLACK)
    mb.tube((x.x, x.y, z_bot + 0.35), (x.x, x.y, z_top - 0.38), 0.065, 8, BLACK)
    z = z_bot + 1.2
    while z < z_top - 0.6:
        w.box(mb, u - 0.06, u + 0.06, z - 0.05, z + 0.05, out, out + 0.2, BLACK)
        w.box(mb, u - 0.09, u + 0.09, z - 0.02, z + 0.02, out + 0.06, out + 0.2, BLACK)
        z += 1.8
    shoe = w.P(u, z_bot + 0.08, out + 0.38)
    mb.tube((x.x, x.y, z_bot + 0.38), shoe, 0.065, 8, BLACK)
    decal(mb, w, u - 0.5, u + 0.5, z_bot, z_bot + 1.4, 7, out + 0.01)


def railing(mb, p0, p1, z, h=1.0, gap=0.14, mat=BLACK, finials=False):
    p0, p1 = Vector((p0[0], p0[1], z)), Vector((p1[0], p1[1], z))
    mb.beam(p0 + UP * h, p1 + UP * h, 0.05, 0.05, mat)
    mb.beam(p0 + UP * 0.1, p1 + UP * 0.1, 0.035, 0.035, mat)
    L = (p1 - p0).length
    n = max(1, int(L / gap))
    for i in range(n + 1):
        p = p0 + (p1 - p0) * (i / n)
        top = h + (0.12 if finials else 0.0)
        mb.beam(p, p + UP * top, 0.022, 0.022, mat)
        if finials:
            mb.box(p + UP * (top + 0.03), (0.05, 0.05, 0.08), mat)


def balusters(mb, p0, p1, z, h=1.0, mat=STONE):
    """Stone balustrade: plinth, turned balusters, rail."""
    p0, p1 = Vector((p0[0], p0[1], z)), Vector((p1[0], p1[1], z))
    d = (p1 - p0)
    L = d.length
    t = d / L
    side = t.cross(UP)
    mb.obox((p0 + p1) / 2 + UP * 0.1, t * L, side * 0.4, UP * 0.2, mat)
    mb.obox((p0 + p1) / 2 + UP * (h - 0.08), t * (L + 0.1), side * 0.44, UP * 0.16, mat)
    n = int(L / 0.32)
    for i in range(n):
        p = p0 + t * ((i + 0.5) * L / n)
        mb.lathe(p.x, p.y, [(0.08, z + 0.2), (0.12, z + 0.32), (0.13, z + 0.45), (0.07, z + 0.62), (0.06, z + 0.72),
                             (0.09, z + h - 0.16)], 6, mat)


def roof_chimney(mb, x, y, z, h, w=1.0, d=0.6, pots=None):
    mb.box_mm(x - w / 2, x + w / 2, y - d / 2, y + d / 2, z - 1.5, z + h, BRICK_DARK)
    mb.box_mm(x - w / 2 - 0.07, x + w / 2 + 0.07, y - d / 2 - 0.07, y + d / 2 + 0.07, z + h - 0.5, z + h - 0.38,
              BRICK_DARK)
    mb.box_mm(x - w / 2 - 0.1, x + w / 2 + 0.1, y - d / 2 - 0.1, y + d / 2 + 0.1, z + h, z + h + 0.18, STONE)
    n = pots or max(1, int(w / 0.42))
    for i in range(n):
        cx = x - w / 2 + (i + 0.5) * w / n
        hh = RNG.uniform(0.45, 0.8)
        mb.lathe(cx, y, [(0.15, z + h + 0.18), (0.13, z + h + 0.28), (0.11, z + h + 0.18 + hh),
                         (0.14, z + h + 0.24 + hh), (0.1, z + h + 0.24 + hh)], 8, STEEL_RED)


def flag(mb, base, h, color_mat=WOOD_RED, along=(1, 0)):
    base = Vector(base)
    mb.tube(base, base + UP * h, 0.05, 8, BLACK)
    mb.lathe(base.x, base.y, [(0.0, base.z + h), (0.09, base.z + h + 0.05), (0.0, base.z + h + 0.18)], 8, BRASS)
    a = Vector((along[0], along[1], 0))
    side = a.cross(UP)
    top, bot = base.z + h - 0.15, base.z + h - 1.35
    pts = [base + a * (0.06 + 1.9 * i / 3) + side * (0.15 * math.sin(i / 3 * 5.0)) for i in range(4)]
    for i in range(3):
        mb.poly([Vector((pts[i].x, pts[i].y, bot)), Vector((pts[i + 1].x, pts[i + 1].y, bot)),
                 Vector((pts[i + 1].x, pts[i + 1].y, top)), Vector((pts[i].x, pts[i].y, top))], color_mat, side)


def weathervane(mb, x, y, z):
    mb.tube((x, y, z), (x, y, z + 2.2), 0.035, 6, BLACK)
    for dx, dy in ((1, 0), (0, 1)):
        mb.beam((x - 0.4 * dx, y - 0.4 * dy, z + 1.2), (x + 0.4 * dx, y + 0.4 * dy, z + 1.2), 0.03, 0.03, BLACK)
    mb.beam((x - 0.6, y, z + 1.8), (x + 0.5, y, z + 1.8), 0.03, 0.04, BLACK)
    mb.poly([(x + 0.5, y, z + 1.7), (x + 0.75, y, z + 1.8), (x + 0.5, y, z + 1.9)], BLACK, (0, -1, 0))
    mb.poly([(x - 0.6, y, z + 1.65), (x - 0.35, y, z + 1.8), (x - 0.6, y, z + 2.0)], BLACK, (0, -1, 0))
    mb.lathe(x, y, [(0.0, z + 2.2), (0.06, z + 2.25), (0.0, z + 2.35)], 6, BRASS)


def ventilator(mb, x, y, z, r=0.35, h=1.6):
    mb.tube((x, y, z - 0.3), (x, y, z + h), r * 0.55, 10, CORR)
    mb.lathe(x, y, [(r * 0.55, z + h), (r, z + h + 0.2), (r * 1.05, z + h + 0.55), (r * 0.6, z + h + 0.75),
                    (0.0, z + h + 0.8)], 10, CORR)
    for k in range(6):
        a = math.pi * 2 * k / 6
        mb.beam((x + r * math.cos(a), y + r * math.sin(a), z + h + 0.2),
                (x + r * 1.02 * math.cos(a), y + r * 1.02 * math.sin(a), z + h + 0.6), 0.03, 0.03, BLACK)


def skylight(mb, x0, x1, y0, y1, z, h=0.7):
    mb.box_mm(x0, x1, y0, y1, z, z + 0.35, BRICK_DARK)
    zt = z + 0.35
    ym = (y0 + y1) / 2
    for (ya, nrm) in ((y0, (0, -1, 1)), (y1, (0, 1, 1))):
        n = max(1, int((x1 - x0) / 0.9))
        for i in range(n):
            xa, xb = x0 + (x1 - x0) * i / n, x0 + (x1 - x0) * (i + 1) / n
            mb.poly([(xa, ya, zt), (xb, ya, zt), (xb, ym, zt + h), (xa, ym, zt + h)], WINDOW, nrm, uvs=win_uv(13))
            mb.beam((xa, ya, zt), (xa, ym, zt + h), 0.05, 0.05, BLACK)
    mb.beam((x0, ym, zt + h), (x1, ym, zt + h), 0.08, 0.08, BLACK)
    for x in (x0, x1):
        mb.poly([(x, y0, zt), (x, y1, zt), (x, ym, zt + h)], BLACK, (1 if x == x1 else -1, 0, 0))


def fire_escape(mb, w, u0, u1, levels, depth=1.2, ladder=True):
    """Iron fire escape: landings with railings at each level, stairs between them, drop ladder."""
    for z in levels:
        w.box(mb, u0, u1, z - 0.07, z, 0.08, depth, BLACK)
        for k in range(int((u1 - u0) / 0.12)):
            uu = u0 + 0.06 + k * 0.12
            w.box(mb, uu - 0.015, uu + 0.015, z - 0.12, z - 0.07, 0.1, depth - 0.02, BLACK)
        railing(mb, w.P(u0, 0, depth - 0.03), w.P(u1, 0, depth - 0.03), z, 1.0, 0.12)
        for uu in (u0 + 0.02, u1 - 0.02):
            railing(mb, w.P(uu, 0, 0.1), w.P(uu, 0, depth - 0.03), z, 1.0, 0.12)
        for uu in (u0 + 0.3, u1 - 0.3):
            mb.beam(w.P(uu, z - 0.07, depth - 0.1), w.P(uu, z - 1.0, 0.02), 0.06, 0.06, BLACK)
    for k in range(len(levels) - 1):
        za, zb = levels[k], levels[k + 1]
        run = (zb - za) / 1.0
        if k % 2 == 0:
            ua, ub = u0 + 0.3, min(u1 - 0.3, u0 + 0.3 + run)
        else:
            ua, ub = u1 - 0.3, max(u0 + 0.3, u1 - 0.3 - run)
        for oo in (0.3, depth - 0.25):
            mb.beam(w.P(ua, za, oo), w.P(ub, zb, oo), 0.04, 0.16, BLACK)
        n = int((zb - za) / 0.21)
        for i in range(1, n):
            t = i / n
            uu, zz = ua + (ub - ua) * t, za + (zb - za) * t
            w.box(mb, uu - 0.11, uu + 0.11, zz - 0.03, zz, 0.3, depth - 0.25, BLACK)
        mb.beam(w.P(ua, za + 0.9, depth - 0.25), w.P(ub, zb + 0.9, depth - 0.25), 0.04, 0.04, BLACK)
    if ladder and levels:
        z0 = levels[0]
        uu = u1 - 0.55
        zl = max(2.4, z0 - 2.4)
        for oo in (depth - 0.25, depth - 0.7):
            mb.beam(w.P(uu, z0, oo), w.P(uu, zl, oo), 0.04, 0.04, BLACK)
        z = z0 - 0.3
        while z > zl:
            mb.beam(w.P(uu, z, depth - 0.25), w.P(uu, z, depth - 0.7), 0.025, 0.025, BLACK)
            z -= 0.3
    decal(mb, w, u0 + 0.2, u1 - 0.2, max(0.0, levels[0] - 3.0), levels[-1], 3, 0.02)


def sign_board(mb, w, u0, u1, z0, z1, off, row, frame=True):
    v0, v1 = 1.0 - (row + 1) / 8 + 0.003, 1.0 - row / 8 - 0.003
    w.box(mb, u0 - 0.05, u1 + 0.05, z0 - 0.05, z1 + 0.05, off - 0.08, off, WOOD)
    mb.poly([w.P(u0, z0, off + 0.002), w.P(u1, z0, off + 0.002), w.P(u1, z1, off + 0.002), w.P(u0, z1, off + 0.002)],
            SIGN, w.n, uvs=[(0.0, v0), (1.0, v0), (1.0, v1), (0.0, v1)])
    if frame:
        w.box(mb, u0 - 0.08, u1 + 0.08, z1 + 0.05, z1 + 0.13, off - 0.08, off + 0.06, WOOD)
        w.box(mb, u0 - 0.06, u1 + 0.06, z0 - 0.11, z0 - 0.05, off - 0.08, off + 0.04, WOOD)


def hanging_sign(mb, w, u, z, row):
    mb.beam(w.P(u, z, 0.0), w.P(u, z, 1.3), 0.05, 0.05, BLACK)
    mb.beam(w.P(u, z - 0.5, 0.0), w.P(u, z - 0.03, 0.9), 0.03, 0.03, BLACK)
    w.box(mb, u - 0.08, u + 0.08, z - 0.1, z + 0.1, -0.02, 0.06, BLACK)
    v0, v1 = 1.0 - (row + 1) / 8 + 0.003, 1.0 - row / 8 - 0.003
    for s in (1, -1):
        q = [w.P(u + s * 0.02, z - 0.75, 0.3), w.P(u + s * 0.02, z - 0.75, 1.2), w.P(u + s * 0.02, z - 0.1, 1.2),
             w.P(u + s * 0.02, z - 0.1, 0.3)]
        mb.poly(q, SIGN, w.ud * s, uvs=[(0.1, v0), (0.45, v0), (0.45, v1), (0.1, v1)])
    w.box(mb, u - 0.018, u + 0.018, z - 0.8, z - 0.05, 0.25, 1.25, WOOD)


def window_dressing(mb, w, ops, rows, rail=0.4, box=0.3):
    """Iron guard rails and flower boxes on some of the windows whose sill is at one of `rows`."""
    for o in ops:
        if o["kind"] != "win" or not any(abs(o["z0"] - r) < 0.05 for r in rows):
            continue
        u0, u1, z0 = o["u0"], o["u1"], o["z0"]
        x = RNG.random()
        if x < rail:
            p0, p1 = w.P(u0 - 0.05, 0, 0.2), w.P(u1 + 0.05, 0, 0.2)
            railing(mb, p0, p1, z0 + 0.05, 0.6, 0.1)
            for uu in (u0 - 0.05, u1 + 0.05):
                mb.beam(w.P(uu, z0 + 0.6, 0.2), w.P(uu, z0 + 0.6, 0.0), 0.03, 0.03, BLACK)
        elif x < rail + box:
            w.box(mb, u0 + 0.02, u1 - 0.02, z0 + 0.0, z0 + 0.22, 0.05, 0.3, WOOD)
            n = int((u1 - u0) / 0.16)
            for i in range(n):
                c = w.P(u0 + 0.08 + i * (u1 - u0 - 0.16) / max(1, n - 1), z0 + 0.22, 0.18)
                r = RNG.uniform(0.08, 0.13)
                mb.lathe(c.x, c.y, [(0.0, c.z - 0.02), (r, c.z + r * 0.6), (r * 0.7, c.z + r * 1.4),
                                    (0.0, c.z + r * 1.7)], 6, FOLIAGE)
                if RNG.random() < 0.5:
                    mb.box(c + UP * (r * 1.5) + w.n * 0.05, (0.06, 0.06, 0.06), WOOD_RED)


def shutters(mb, w, ops, chance=0.5, closed=0.15, mat=IRON):
    """Iron fire shutters of a warehouse: folded back against the wall, or shut in the reveal."""
    for o in ops:
        if o["kind"] != "win" or o["z0"] < 3.0:
            continue
        x = RNG.random()
        u0, u1, z0, z1 = o["u0"], o["u1"], o["z0"], o["z1"] - o["rise"]
        hw = (u1 - u0) / 2
        if x < closed:
            for a, b in ((u0, u0 + hw), (u0 + hw, u1)):
                w.box(mb, a + 0.01, b - 0.01, z0 + 0.01, z1, -0.12, -0.06, mat)
                for zz in (z0 + 0.4, z1 - 0.4):
                    w.box(mb, a + 0.05, b - 0.05, zz - 0.04, zz + 0.04, -0.06, -0.03, BLACK)
        elif x < chance:
            fw = hw * 0.45          # each shutter folds in two leaves against the wall
            for a, b in ((u0 - fw - 0.04, u0 - 0.04), (u1 + 0.04, u1 + fw + 0.04)):
                w.box(mb, a, b, z0, z1, 0.02, 0.07, mat)
                w.box(mb, a + 0.02, b - 0.02, z0 + 0.02, z1 - 0.02, 0.07, 0.11, mat)
                for zz in (z0 + 0.4, z1 - 0.4):
                    w.box(mb, a + 0.04, b - 0.04, zz - 0.04, zz + 0.04, 0.11, 0.13, BLACK)
                    hinge = a if a > u1 else b
                    w.box(mb, hinge - 0.05, hinge + 0.05, zz - 0.05, zz + 0.05, 0.0, 0.1, BLACK)


def wall_lamp(mb, w, u, z):
    w.box(mb, u - 0.08, u + 0.08, z - 0.15, z + 0.15, 0.0, 0.05, BLACK)
    mb.beam(w.P(u, z, 0.05), w.P(u, z + 0.1, 0.55), 0.04, 0.04, BLACK)
    p = w.P(u, z - 0.2, 0.6)
    mb.lathe(p.x, p.y, [(0.08, p.z - 0.05), (0.16, p.z + 0.25), (0.18, p.z + 0.32)], 4, LAMP, smooth=False,
             a0=math.pi / 4, a1=math.pi / 4 + 2 * math.pi)
    mb.lathe(p.x, p.y, [(0.2, p.z + 0.32), (0.05, p.z + 0.5), (0.0, p.z + 0.55)], 4, BLACK, smooth=False,
             a0=math.pi / 4, a1=math.pi / 4 + 2 * math.pi)


# ---- Props --------------------------------------------------------------------
def lamp_post(mb, x, y, h=3.8):
    mb.lathe(x, y, [(0.24, 0.0), (0.24, 0.3), (0.18, 0.4), (0.15, 0.8), (0.1, 0.9)], 10, BLACK)
    mb.tube((x, y, 0.9), (x, y, h), 0.06, 8, BLACK)
    mb.beam((x - 0.35, y, h - 0.6), (x + 0.35, y, h - 0.6), 0.05, 0.05, BLACK)
    q = math.pi / 4
    mb.lathe(x, y, [(0.05, h), (0.18, h + 0.1), (0.24, h + 0.55), (0.28, h + 0.6)], 4, LAMP, smooth=False,
             a0=q, a1=q + 2 * math.pi)
    mb.lathe(x, y, [(0.32, h + 0.6), (0.06, h + 0.85), (0.0, h + 0.95)], 4, BLACK, smooth=False, a0=q,
             a1=q + 2 * math.pi)
    for k in range(4):
        a = q + k * math.pi / 2
        mb.beam((x + 0.18 * math.cos(a), y + 0.18 * math.sin(a), h + 0.1),
                (x + 0.27 * math.cos(a), y + 0.27 * math.sin(a), h + 0.6), 0.025, 0.025, BLACK)


def bench(mb, x, y, along_x=True):
    ax = Vector((1, 0, 0)) if along_x else Vector((0, 1, 0))
    sd = ax.cross(UP)
    c = Vector((x, y, 0))
    for s in (-0.8, 0.8):
        p = c + ax * s
        mb.obox(p + UP * 0.22, ax * 0.06, sd * 0.5, UP * 0.44, BLACK)
        mb.obox(p + UP * 0.65 - sd * 0.25, ax * 0.06, sd * 0.06, UP * 0.5, BLACK)
    for i in range(4):
        mb.obox(c + UP * 0.46 + sd * (-0.18 + i * 0.12), ax * 1.8, sd * 0.09, UP * 0.04, WOOD_RAW)
    for i in range(2):
        mb.obox(c + UP * (0.62 + i * 0.14) - sd * 0.27, ax * 1.8, sd * 0.03, UP * 0.1, WOOD_RAW)


def barrel(mb, x, y, z=0.0, s=1.0):
    h, r = 0.9 * s, 0.3 * s
    mb.lathe(x, y, [(0.0, z), (r * 0.85, z), (r, z + h * 0.5), (r * 0.85, z + h), (0.0, z + h)], 12, WOOD_RAW)
    for t in (0.12, 0.35, 0.65, 0.88):
        rr = r * (0.85 + 0.15 * math.sin(t * math.pi)) + 0.008
        mb.lathe(x, y, [(rr, z + h * t - 0.025), (rr, z + h * t + 0.025)], 12, BLACK)


def crate(mb, x, y, z=0.0, s=0.8):
    mb.box((x, y, z + s / 2), (s, s, s), WOOD_RAW)
    for zz in (0.06, s - 0.06):
        mb.box((x, y, z + zz), (s + 0.03, s + 0.03, 0.09), WOOD_RAW)
    for sx in (-1, 1):
        for sy in (-1, 1):
            mb.box((x + sx * (s / 2 - 0.03), y + sy * (s / 2 - 0.03), z + s / 2), (0.1, 0.1, s), WOOD_RAW)


def sack(mb, x, y, z=0.0):
    mb.lathe(x, y, [(0.0, z), (0.28, z + 0.04), (0.3, z + 0.25), (0.22, z + 0.42), (0.0, z + 0.46)], 8, SACKCLOTH)


def cart(mb, x, y, along_x=True):
    ax = Vector((1, 0, 0)) if along_x else Vector((0, 1, 0))
    sd = ax.cross(UP)
    c = Vector((x, y, 0))
    mb.obox(c + UP * 0.85, ax * 2.4, sd * 1.4, UP * 0.1, WOOD_RAW)
    for s in (-1, 1):
        mb.obox(c + UP * 1.1 + sd * s * 0.68, ax * 2.4, sd * 0.05, UP * 0.4, WOOD_RAW)
        mb.obox(c + UP * 1.1 + ax * s * 1.18, ax * 0.05, sd * 1.4, UP * 0.4, WOOD_RAW)
    for s in (-1, 1):
        hub = c + sd * s * 0.8 + UP * 0.6
        for k in range(10):
            a = 2 * math.pi * k / 10
            mb.beam(hub, hub + (ax * math.cos(a) + UP * math.sin(a)) * 0.56, 0.035, 0.035, WOOD_RAW)
        for k in range(16):
            a0, a1 = 2 * math.pi * k / 16, 2 * math.pi * (k + 1) / 16
            mb.beam(hub + (ax * math.cos(a0) + UP * math.sin(a0)) * 0.6,
                    hub + (ax * math.cos(a1) + UP * math.sin(a1)) * 0.6, 0.06, 0.08, BLACK)
        mb.tube(hub - sd * s * 0.1, hub + sd * s * 0.1, 0.08, 8, BLACK)
    for s in (-0.45, 0.45):
        mb.beam(c + ax * 1.2 + sd * s + UP * 0.85, c + ax * 3.4 + sd * s * 0.8 + UP * 0.6, 0.06, 0.06, WOOD_RAW)


def handcart(mb, x, y, along_x=True):
    ax = Vector((1, 0, 0)) if along_x else Vector((0, 1, 0))
    sd = ax.cross(UP)
    c = Vector((x, y, 0))
    mb.obox(c + UP * 0.55, ax * 1.3, sd * 0.8, UP * 0.06, WOOD_RAW)
    for s in (-1, 1):
        mb.obox(c + UP * 0.7 + sd * s * 0.38, ax * 1.3, sd * 0.04, UP * 0.28, WOOD_RAW)
        hub = c + sd * s * 0.48 + UP * 0.45
        for k in range(12):
            a0, a1 = 2 * math.pi * k / 12, 2 * math.pi * (k + 1) / 12
            mb.beam(hub + (ax * math.cos(a0) + UP * math.sin(a0)) * 0.43,
                    hub + (ax * math.cos(a1) + UP * math.sin(a1)) * 0.43, 0.05, 0.06, BLACK)
        for k in range(3):
            a = math.pi * k / 3
            d = (ax * math.cos(a) + UP * math.sin(a)) * 0.42
            mb.beam(hub - d, hub + d, 0.03, 0.03, WOOD_RAW)
        mb.beam(c - ax * 0.6 + sd * s * 0.3 + UP * 0.55, c - ax * 1.6 + sd * s * 0.3 + UP * 0.9, 0.05, 0.05, WOOD_RAW)


def pillar_box(mb, x, y):
    mb.lathe(x, y, [(0.0, 0.0), (0.3, 0.0), (0.3, 0.12), (0.26, 0.15), (0.26, 1.3), (0.3, 1.35), (0.28, 1.45),
                    (0.0, 1.6)], 14, WOOD_RED)
    mb.box((x, y - 0.25, 1.15), (0.3, 0.04, 0.05), BLACK)


def bollard(mb, x, y):
    mb.lathe(x, y, [(0.0, 0.0), (0.16, 0.0), (0.13, 0.6), (0.17, 0.7), (0.12, 0.85), (0.0, 0.9)], 10, BLACK)


# =============================================================================
# 4. BUILDINGS
# =============================================================================
def bay_centres(L, pitch, margin):
    n = int(round((L - 2 * margin) / pitch))
    start = (L - n * pitch) / 2
    return [start + (i + 0.5) * pitch for i in range(n)]


# ---- Factory ---------------------------------------------------------------
def build_factory():
    mb = MB()
    HX, HY = 20.0, 16.0
    FY0, FY1, FH = -HY, -7.0, 12.0
    ws = {
        "front": Wall(-HX, FY0, (1, 0), 2 * HX),
        "right": Wall(HX, FY0, (0, 1), FY1 - FY0),
        "left": Wall(-HX, FY1, (0, -1), FY1 - FY0),
    }
    floors = [(0.95, 3.05), (4.65, 7.0), (8.35, 10.45)]
    cents = bay_centres(2 * HX, 3.0, 1.0)
    ops = []
    for c in cents:
        if abs(c - HX) < 2.0:
            continue
        for (a, b) in floors:
            ops.append(W(c - 0.78, c + 0.78, a, b, tile="small", rise=0.3, lintel="arch_brick"))
    ops.append(W(HX - 2.2, HX + 2.2, 0.0, 5.6, kind="door", rise=2.2, depth=0.55, sill=False, lintel="arch_stone",
                 style="cart"))
    ops.append(W(HX - 0.9, HX + 0.9, 7.0, 10.45, tile="sash", rise=0.9, lintel="arch_stone"))
    build_wall(mb, ws["front"], 0.0, FH, ops, BRICK, soot=True)
    for side in ("right", "left"):
        w = ws[side]
        so = [W(c - 0.78, c + 0.78, a, b, tile="small", rise=0.3, lintel="arch_brick")
              for c in bay_centres(w.L, 3.0, 1.0) for (a, b) in floors]
        build_wall(mb, w, 0.0, FH, so, BRICK, soot=True)
        dogtooth(mb, w, FH - 1.15, so)
    w = ws["front"]
    dogtooth(mb, w, FH - 1.15, ops)
    # Pilasters with stone bases and impost blocks, gate piers.
    for c in [0.0, 2 * HX] + [cents[i] + 1.5 for i in range(0, len(cents) - 1, 2)]:
        if abs(c - HX) < 3.0:
            continue
        w.box(mb, c - 0.42, c + 0.42, 0.0, FH, -0.01, 0.24, BRICK_DARK)
        w.box(mb, c - 0.5, c + 0.5, 0.0, 0.9, -0.01, 0.3, STONE)
        for z in (3.9, 7.6):
            w.box(mb, c - 0.48, c + 0.48, z, z + 0.2, -0.01, 0.3, STONE)
    for dx in (-2.9, 2.9):
        w.box(mb, HX + dx - 0.45, HX + dx + 0.45, 0.0, 6.4, -0.01, 0.4, STONE)
        w.box(mb, HX + dx - 0.55, HX + dx + 0.55, 6.4, 6.8, -0.01, 0.5, STONE)
        p = w.P(HX + dx, 6.8, 0.0)
        mb.lathe(p.x, p.y - 0.0, [(0.0, 6.8), (0.35, 6.8), (0.38, 7.1), (0.0, 7.5)], 10, STONE)
    mb.box_mm(-HX - 0.15, HX + 0.15, FY0 - 0.15, FY1, 0.0, 0.85, STONE)
    for z in (4.15, 7.85):
        mb.box_mm(-HX - 0.08, HX + 0.08, FY0 - 0.08, FY1, z - 0.1, z + 0.1, STONE)
    # Corbel table under the parapet.
    for x in np.arange(-HX + 0.3, HX, 0.6):
        mb.box_mm(x - 0.12, x + 0.12, FY0 - 0.2, FY0, FH - 0.6, FH - 0.28, BRICK_DARK)
        mb.box_mm(x - 0.06, x + 0.06, FY0 - 0.12, FY0, FH - 0.8, FH - 0.6, BRICK_DARK)
    for y in np.arange(FY0 + 0.3, FY1, 0.6):
        mb.box_mm(HX, HX + 0.2, y - 0.12, y + 0.12, FH - 0.6, FH - 0.28, BRICK_DARK)
        mb.box_mm(-HX - 0.2, -HX, y - 0.12, y + 0.12, FH - 0.6, FH - 0.28, BRICK_DARK)
    mb.box_mm(-HX - 0.24, HX + 0.24, FY0 - 0.24, FY1, FH - 0.28, FH, BRICK_DARK)
    mb.poly([(-HX, FY0, FH), (HX, FY0, FH), (HX, FY1, FH), (-HX, FY1, FH)], TAR, UP)
    for (x0, x1, y0, y1) in ((-HX, HX, FY0, FY0 + 0.35), (-HX, -HX + 0.35, FY0, FY1), (HX - 0.35, HX, FY0, FY1),
                             (-HX, HX, FY1 - 0.35, FY1)):
        mb.box_mm(x0, x1, y0, y1, FH, FH + 1.1, BRICK)
    for (x0, x1, y0, y1) in ((-HX - 0.06, HX + 0.06, FY0 - 0.06, FY0 + 0.41), (-HX - 0.06, -HX + 0.41, FY0, FY1),
                             (HX - 0.41, HX + 0.06, FY0, FY1)):
        mb.box_mm(x0, x1, y0, y1, FH + 1.1, FH + 1.25, STONE)
    # Centre gable: stone copings, name board, oculus, flagpole.
    g = Wall(-5.0, FY0 - 0.3, (1, 0), 10.0)
    mb.poly([g.P(0, FH), g.P(10, FH), g.P(5, FH + 4.2)], BRICK, g.n)
    mb.poly([g.P(0, FH, -0.6), g.P(10, FH, -0.6), g.P(5, FH + 4.2, -0.6)], BRICK, -g.n)
    mb.poly([g.P(0, FH, 0), g.P(0, FH, -0.6), g.P(5, FH + 4.2, -0.6), g.P(5, FH + 4.2, 0)], BRICK, -g.ud + UP)
    mb.poly([g.P(10, FH, 0), g.P(10, FH, -0.6), g.P(5, FH + 4.2, -0.6), g.P(5, FH + 4.2, 0)], BRICK, g.ud + UP)
    for sg in (-1, 1):
        mb.beam(Vector((sg * 5.3, FY0 - 0.45, FH)), Vector((0, FY0 - 0.45, FH + 4.45)), 0.34, 0.32, STONE)
        mb.box((sg * 5.3, FY0 - 0.45, FH + 0.3), (0.6, 0.6, 0.6), STONE)
    mb.box((0, FY0 - 0.45, FH + 4.6), (0.5, 0.5, 0.4), STONE)
    sign_board(mb, g, 2.4, 7.6, FH + 0.35, FH + 1.25, 0.08, 7)
    oc = g.P(5, FH + 2.45, 0.08)
    mb.disc(oc, g.n, 0.78, 20, STONE, ring=0.22)
    mb.disc(oc - g.n * 0.12, g.n, 0.57, 20, WINDOW)
    for k in range(4):
        a = math.pi * k / 4
        d = Vector((math.cos(a), 0, math.sin(a))) * 0.56
        mb.beam(oc - d - g.n * 0.08, oc + d - g.n * 0.08, 0.04, 0.04, BLACK)
    flag(mb, (0, FY0 - 0.45, FH + 4.8), 4.5)
    for u in (1.5, 2 * HX - 1.5):
        downpipe(mb, w, u, FH + 0.9)
    decal(mb, ws["left"], 1.5, 5.0, 0.0, 5.0, 2, 0.03)

    # Weaving shed: brick walls with tall arched steel windows and buttresses.
    SY0, SY1, SH = FY1, HY, 7.0
    sw = {
        "right": Wall(HX, SY0, (0, 1), SY1 - SY0),
        "back": Wall(HX, SY1, (-1, 0), 2 * HX),
        "left": Wall(-HX, SY1, (0, -1), SY1 - SY0),
    }
    for side, w in sw.items():
        cs = bay_centres(w.L, 4.0, 0.6)
        so = []
        for i, c in enumerate(cs):
            if side == "back" and i == len(cs) // 2:
                so.append(W(c - 1.8, c + 1.8, 1.1, 5.6, kind="door", rise=0.5, depth=0.45, sill=False,
                            lintel="arch_brick", style="cart"))
            else:
                so.append(W(c - 1.15, c + 1.15, 1.2, 5.9, tile="steel", rise=0.45, lintel="arch_brick",
                            panes=(1, 2), mull=0.08))
        build_wall(mb, w, 0.0, SH, so, BRICK, soot=True)
        dogtooth(mb, w, SH - 0.72, so)
        for j, c in enumerate([0.0, w.L] + [(cs[i] + cs[i + 1]) / 2 for i in range(len(cs) - 1)]):
            w.box(mb, c - 0.36, c + 0.36, 0.0, SH - 0.4, -0.01, 0.46, BRICK_DARK)
            w.box(mb, c - 0.4, c + 0.4, 0.0, 0.8, -0.01, 0.62, STONE)
            w.box(mb, c - 0.36, c + 0.36, 2.2, 2.4, -0.01, 0.56, STONE)
            mb.poly([w.P(c - 0.36, SH - 0.4, 0.46), w.P(c + 0.36, SH - 0.4, 0.46), w.P(c + 0.36, SH, 0.0),
                     w.P(c - 0.36, SH, 0.0)], STONE, w.n + UP)
            if j % 3 == 2:
                downpipe(mb, w, c + 0.55, SH)
        w.box(mb, 0.0, w.L, 0.0, 0.6, -0.01, 0.12, STONE)
        w.box(mb, 0.0, w.L, SH - 0.2, SH, -0.01, 0.2, STONE)
        gutter(mb, w, 0.0, w.L, SH + 0.05, 0.15)
        if side == "right":
            decal(mb, w, 9.0, 15.0, 2.6, 6.4, 5, 0.02)
        if side == "left":
            decal(mb, w, 3.0, 6.0, 0.0, 4.5, 2, 0.03)
    # Loading dock at the back door.
    w = sw["back"]
    m = w.L / 2
    w.box(mb, m - 3.0, m + 3.0, 0.0, 1.1, 0.0, 2.2, STONE)
    for i in range(4):
        w.box(mb, m + 3.0, m + 3.0 + 0.3 * (4 - i), 0.0, 0.275 * (i + 1), 0.6, 2.0, STONE)
    railing(mb, w.P(m - 3.0, 0, 2.15), w.P(m + 3.0, 0, 2.15), 1.1, 1.0, 0.5)
    # Sawtooth roof: slated slopes rising towards the back, north-light glazing facing the back.
    teeth = 6
    p = (SY1 - SY0) / teeth
    th = 4.0
    for k in range(teeth):
        ya, yb = SY0 + k * p, SY0 + (k + 1) * p
        z0, z1 = SH, SH + th
        gw = Wall(HX - 0.4, yb, (-1, 0), 2 * HX - 0.8)
        nb = 10
        for i in range(nb):
            u0 = gw.L * i / nb + 0.14
            u1 = gw.L * (i + 1) / nb - 0.14
            glazing(mb, gw, u0, u1, z0 + 0.35, z1 - 0.35, 0.0, "steel")
            gw.box(mb, u1, u1 + 0.28, z0, z1, -0.14, 0.14, IRON)
        gw.box(mb, -0.4, gw.L + 0.4, z0, z0 + 0.35, -0.16, 0.16, IRON)
        gw.box(mb, -0.4, gw.L + 0.4, z1 - 0.35, z1, -0.16, 0.16, IRON)
        slates(mb, (-HX, ya, z0), (HX, ya, z0), (HX, yb, z1), (-HX, yb, z1), (0, -1, 1))
        mb.tube((-HX, yb, z1 + 0.04), (HX, yb, z1 + 0.04), 0.1, 8, BLACK)
        for sx in (-1, 1):
            mb.poly([(sx * HX, ya, z0), (sx * HX, yb, z0), (sx * HX, yb, z1)], BRICK, (sx, 0, 0))
            mb.beam((sx * (HX + 0.05), ya, z0 + 0.1), (sx * (HX + 0.05), yb, z1 + 0.1), 0.35, 0.18, STONE)
        if k > 0:
            mb.box_mm(-HX, HX, ya - 0.25, ya + 0.25, z0 - 0.15, z0 + 0.1, BLACK)
        if k % 2 == 0:
            for x in (-12.0, 0.0, 12.0):
                ventilator(mb, x, ya + p * 0.45, z0 + th * 0.45, 0.4, 1.4)

    # Chimney at the back right: panelled square base, tapering round shaft, corbelled crown.
    cx, cy = 15.5, 12.0
    mb.box_mm(cx - 2.4, cx + 2.4, cy - 2.4, cy + 2.4, 0.0, 8.0, BRICK_DARK)
    mb.box_mm(cx - 2.65, cx + 2.65, cy - 2.65, cy + 2.65, 0.0, 1.0, STONE)
    mb.box_mm(cx - 2.6, cx + 2.6, cy - 2.6, cy + 2.6, 7.4, 7.7, STONE)
    mb.box_mm(cx - 2.7, cx + 2.7, cy - 2.7, cy + 2.7, 7.7, 8.2, STONE)
    for sx, sy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        for t in (-1.4, 0.0, 1.4):
            px = cx + sx * 2.4 + (t if sx == 0 else 0)
            py = cy + sy * 2.4 + (t if sy == 0 else 0)
            mb.box((px, py, 4.4), (0.5 if sx == 0 else 0.2, 0.5 if sy == 0 else 0.2, 5.6), BRICK)
    prof = [(2.1, 8.2), (1.35, 44.0), (1.45, 44.0), (1.45, 44.3), (1.6, 44.3), (1.6, 44.7), (1.75, 44.7),
            (1.75, 45.2), (1.9, 45.2), (1.9, 45.9), (1.7, 45.9), (1.7, 46.4), (1.2, 46.4), (1.2, 45.0)]
    mb.lathe(cx, cy, prof, 32, BRICK, smooth=True)
    mb.lathe(cx, cy, [(0.0, 45.0), (1.2, 45.0)], 32, BLACK)
    for z in range(12, 44, 4):
        r = 2.1 + (1.35 - 2.1) * (z - 8.2) / (44.0 - 8.2) + 0.03
        mb.lathe(cx, cy, [(r, z), (r + 0.02, z + 0.04), (r + 0.02, z + 0.16), (r, z + 0.2)], 32, BLACK)
    mb.tube((cx, cy - 1.45, 8.2), (cx, cy - 1.42, 47.5), 0.03, 6, BRASS)
    for z in np.arange(8.6, 43.8, 0.35):
        r = 2.1 + (1.35 - 2.1) * (z - 8.2) / (44.0 - 8.2)
        mb.beam((cx - 0.2, cy - r - 0.12, z), (cx + 0.2, cy - r - 0.12, z), 0.025, 0.025, BLACK)
    for sg in (-0.22, 0.22):
        mb.beam((cx + sg, cy - 2.1 - 0.12, 8.6), (cx + sg, cy - 1.35 - 0.12, 43.8), 0.04, 0.04, BLACK)
    decal(mb, Wall(cx - 2.4, cy - 2.4, (1, 0), 4.8), 0.0, 4.8, 0.0, 1.6, 0, 0.02)

    parts = {"": mb}
    # Optional riveted water tank on iron legs above the office block.
    t = MB()
    tx, ty, tz = -13.0, -11.5, FH
    for sx in (-1, 1):
        for sy in (-1, 1):
            t.beam((tx + sx * 1.6, ty + sy * 1.6, tz), (tx + sx * 1.4, ty + sy * 1.4, tz + 4.0), 0.22, 0.22, IRON)
    for z0_, z1_ in ((tz + 0.3, tz + 2.0), (tz + 2.0, tz + 3.8)):
        for (ax, ay), (bx, by) in (((-1, -1), (1, -1)), ((1, -1), (1, 1)), ((1, 1), (-1, 1)), ((-1, 1), (-1, -1))):
            t.beam((tx + ax * 1.55, ty + ay * 1.55, z0_), (tx + bx * 1.5, ty + by * 1.5, z1_), 0.06, 0.06, BLACK)
            t.beam((tx + bx * 1.55, ty + by * 1.55, z0_), (tx + ax * 1.5, ty + ay * 1.5, z1_), 0.06, 0.06, BLACK)
    t.box_mm(tx - 2.0, tx + 2.0, ty - 2.0, ty + 2.0, tz + 4.0, tz + 4.3, IRON)
    t.lathe(tx, ty, [(1.9, tz + 4.3), (1.9, tz + 7.3), (1.95, tz + 7.35), (0.4, tz + 8.0), (0.0, tz + 8.05)], 32,
            STEEL_RED)
    for z in (tz + 5.3, tz + 6.3):
        t.lathe(tx, ty, [(1.93, z), (1.93, z + 0.08)], 32, BLACK)
    t.tube((tx + 1.5, ty, tz), (tx + 1.5, ty, tz + 4.3), 0.12, 8, BLACK)
    for z in np.arange(tz + 4.6, tz + 7.3, 0.3):
        t.beam((tx - 0.2, ty - 1.98, z), (tx + 0.2, ty - 1.98, z), 0.025, 0.025, BLACK)
    railing(t, (tx - 2.0, ty - 2.0), (tx + 2.0, ty - 2.0), tz + 4.3, 0.9, 0.3)
    parts["opt_water_tank_p60"] = t
    # Engine-house lantern on the shed roof, one time in two.
    v = MB()
    v.box_mm(-6.0, 6.0, 9.0, 11.0, SH + 1.0, SH + 5.3, BRICK)
    for side, ww in rect_walls(6.0, 1.0, 0.0, 10.0).items():
        if side in ("front", "back"):
            for i in range(6):
                glazing(v, ww, 0.5 + i * 2.0, 1.5 + i * 2.0, SH + 3.0, SH + 4.8, 0.02, "steel")
    hip_roof(v, -6.3, 6.3, 8.7, 11.3, SH + 5.3, 1.4)
    parts["opt_engine_lantern"] = v
    # Yard clutter and the gate lamps.
    y = MB()
    w = sw["back"]
    for i in range(5):
        p = w.P(w.L / 2 - 6.0 + i * 0.7, 0, 0.6)
        barrel(y, p.x, p.y)
    for i in range(3):
        p = w.P(w.L / 2 + 4.2 + i * 0.9, 0, 0.7)
        crate(y, p.x, p.y, 0.0, 0.8)
        if i < 2:
            crate(y, p.x + 0.4, p.y, 0.8, 0.7)
    p = w.P(w.L / 2 - 9.0, 0, 1.4)
    handcart(y, p.x, p.y, True)
    for dx in (-2.9, 2.9):
        wall_lamp(y, ws["front"], HX + dx, 4.8)
    for u in (6.0, 34.0):
        p = ws["front"].P(u, 0, 1.3)
        lamp_post(y, p.x, p.y)
    p = ws["front"].P(12.0, 0, 0.9)
    bench(y, p.x, p.y, True)
    parts["opt_yard_p80"] = y
    return parts, dict(cam=(36.0, -60.0, 10.0), target=(0.0, 0.0, 12.0))


# ---- Apartment block ---------------------------------------------------------
def build_apartment():
    mb = MB()
    HX, HY = 17.0, 12.0
    FL = 3.5
    TOP = 4 * FL + 3.3
    ws = rect_walls(HX, HY)
    win_rows = [(FL * k + 0.95, FL * k + 3.05) for k in range(1, 5)]
    lint = ["pediment", "key", "key", "flat"]
    TX, TY, TR = HX - 1.1, -HY + 1.1, 2.3       # corner turret
    bay_cols = (2, 7)                            # oriel bays on the front

    def in_turret(side, c, L):
        return (side == "front" and c > L - 3.6) or (side == "right" and c < 3.6)

    shop_cols = {}
    for side, w in ws.items():
        cs = bay_centres(w.L, 3.0, 2.0)
        shop_cols[side] = cs
        ops = []
        for i, c in enumerate(cs):
            if in_turret(side, c, w.L) or (side == "front" and i in bay_cols):
                continue
            for k, (a, b) in enumerate(win_rows):
                ops.append(W(c - 0.66, c + 0.66, a, b, tile="sash", lintel=lint[k]))
        for i, c in enumerate(cs):
            if side in ("front", "right"):
                if in_turret(side, c, w.L):
                    continue
                if i % 3 == 1:
                    ops.append(W(c - 0.62, c + 0.62, 0.32, 2.95, kind="door", depth=0.5, sill=False, lintel=None,
                                 style="glazed_red" if i % 2 else "glazed", steps=2))
                else:
                    ops.append(W(c - 1.3, c + 1.3, 0.15, 2.95, kind="shop", depth=0.35, sill=False, lintel=None))
            elif side == "back" and i == len(cs) // 2:
                ops.append(W(c - 0.7, c + 0.7, 0.32, 2.7, kind="door", rise=0.7, depth=0.5, sill=False,
                             lintel="key", steps=2))
            else:
                ops.append(W(c - 0.6, c + 0.6, 0.9, 2.8, tile="small", lintel="flat"))
        build_wall(mb, w, 0.0, TOP, ops, BRICK, soot=True)
        window_dressing(mb, w, ops, [FL * 2 + 0.95, FL * 3 + 0.95], 0.35, 0.3)
        if side in ("front", "right"):
            # Shopfront fascia boards with signs, pilasters and console caps, lamps between shops.
            groups = [c for c in cs if not in_turret(side, c, w.L)]
            for gi, j in enumerate(range(0, len(groups), 3)):
                g = groups[j:j + 3]
                a, b = g[0] - 1.45, g[-1] + 1.45
                sign_board(mb, w, a + 0.35, b - 0.35, 3.08, 3.48, 0.22, (gi + (0 if side == "front" else 3)) % 5)
                w.box(mb, a, b, 3.58, 3.72, 0.0, 0.34, WOOD)
                for x in (a, b):
                    w.box(mb, x - 0.2, x + 0.2, 0.0, 3.0, 0.0, 0.16, WOOD)
                    w.box(mb, x - 0.24, x + 0.24, 2.95, 3.6, 0.0, 0.34, WOOD)
                    w.box(mb, x - 0.26, x + 0.26, 0.0, 0.3, 0.0, 0.2, STONE)
                wall_lamp(mb, w, b, 4.4)
            hanging_sign(mb, w, groups[0] - 1.45, 5.0, 3 if side == "front" else 4)
    ring_box(mb, HX, HY, 0.0, 0.32, 0.12, STONE)
    ring_box(mb, HX, HY, 3.72, 3.92, 0.12, STONE)
    ring_box(mb, HX, HY, 3.92, 4.08, 0.06, STONE)
    for k in (2, 3):
        ring_box(mb, HX, HY, FL * k + 0.38, FL * k + 0.56, 0.08, STONE)
    ring_box(mb, HX, HY, FL * 4 + 0.6, FL * 4 + 0.78, 0.08, STONE)
    quoins(mb, HX, HY, 4.08, TOP, corners=[(-1, -1), (-1, 1), (1, 1)])
    zc = cornice(mb, HX, HY, TOP, 1.0, STONE, dentils=True, brackets=1.5)
    # Oriel bays on the front, floors 1 to 4.
    w = ws["front"]
    cs = shop_cols["front"]
    for i in bay_cols:
        c = cs[i]
        bw, bd = 2.8, 0.9
        z0b, z1b = 3.95, TOP
        fw = w.sub(c - bw / 2, bw, bd)
        bops = []
        for k, (a, b) in enumerate(win_rows):
            bops += [W(0.28, 1.28, a, b, tile="sash", lintel="flat" if k else "key", depth=0.3),
                     W(1.52, 2.52, a, b, tile="sash", lintel="flat" if k else "key", depth=0.3)]
        build_wall(mb, fw, z0b, z1b, bops, BRICK, grime=False)
        lw = Wall.through(w.P(c - bw / 2, 0, 0), w.n, bd)
        rw = Wall.through(w.P(c + bw / 2, 0, bd), -w.n, bd)
        for sw_ in (lw, rw):
            build_wall(mb, sw_, z0b, z1b, [W(0.25, 0.65, a, b, tile="sash", lintel=None, depth=0.25, sill=False,
                                              streak=False) for (a, b) in win_rows], BRICK, grime=False)
        mb.poly([w.P(c - bw / 2, z0b, 0), w.P(c + bw / 2, z0b, 0), w.P(c + bw / 2, z0b, bd),
                 w.P(c - bw / 2, z0b, bd)], STONE, -UP)
        for j, (dz, ext) in enumerate(((0.0, bd + 0.12), (-0.25, bd - 0.1), (-0.5, bd - 0.35))):
            w.box(mb, c - bw / 2 - 0.1 + 0.15 * j, c + bw / 2 + 0.1 - 0.15 * j, z0b + dz - 0.25, z0b + dz, 0.0, ext,
                  STONE)
        for k in range(1, 5):
            z = FL * k + 0.62
            w.box(mb, c - bw / 2 - 0.06, c + bw / 2 + 0.06, z - 0.08, z + 0.08, 0.0, bd + 0.07, STONE)
        for u in (c - bw / 2, c + bw / 2):
            w.box(mb, u - 0.12, u + 0.12, z0b, z1b, bd - 0.12, bd + 0.05, STONE)
    # Corner turret: octagonal, on corbels, rising through the mansard to a slated spire.
    seg = 2 * TR * math.tan(math.pi / 8)
    for k in range(8):
        a = math.pi / 4 * k - math.pi / 2
        nrm = Vector((math.cos(a), math.sin(a), 0))
        ud = Vector((-nrm.y, nrm.x, 0))
        tw = Wall.through(Vector((TX, TY, 0)) + nrm * TR - ud * (seg / 2), ud, seg)
        ops = []
        if nrm.x > 0.3 or nrm.y < -0.3:
            ops = [W(seg / 2 - 0.42, seg / 2 + 0.42, a_, b_, tile="sash", lintel="flat", depth=0.3)
                   for (a_, b_) in win_rows] + [W(seg / 2 - 0.4, seg / 2 + 0.4, zc + 0.9, zc + 2.8, tile="sash",
                                                  rise=0.4, lintel="arch_stone", depth=0.3)]
        build_wall(mb, tw, 3.95, zc + 3.6, ops, BRICK, grime=False)
        for k2 in range(1, 5):
            z = FL * k2 + 0.62
            tw.box(mb, -0.02, seg + 0.02, z - 0.08, z + 0.08, 0.0, 0.08, STONE)
        tw.box(mb, -0.02, seg + 0.02, zc - 0.3, zc + 0.25, 0.0, 0.25, STONE)
        tw.box(mb, -0.05, seg + 0.05, zc + 3.6, zc + 3.85, 0.0, 0.3, STONE)
    vr = TR / math.cos(math.pi / 8)
    a8 = math.pi / 8 - math.pi / 2
    mb.lathe(TX, TY, [(0.4, 2.6), (vr * 0.6, 3.1), (vr * 0.6, 3.3), (vr * 0.85, 3.5), (vr * 0.85, 3.7),
                      (vr + 0.05, 3.85), (vr + 0.05, 3.95)], 8, STONE, smooth=False, a0=a8, a1=a8 + 2 * math.pi)
    slate_cone(mb, TX, TY, vr + 0.3, zc + 3.85, zc + 9.0, 8, a0=a8)
    mb.lathe(TX, TY, [(0.0, zc + 9.0), (0.14, zc + 9.1), (0.08, zc + 9.6), (0.16, zc + 9.8), (0.0, zc + 10.1)], 8,
             BRASS)
    weathervane(mb, TX, TY, zc + 10.1)
    # Slate mansard laid in rows, iron cresting, a low slated top.
    zm0, zm1 = zc, zc + 4.2
    inset = 1.4
    a = [(-HX, -HY), (HX, -HY), (HX, HY), (-HX, HY)]
    b = [(-HX + inset, -HY + inset), (HX - inset, -HY + inset), (HX - inset, HY - inset),
         (-HX + inset, HY - inset)]
    nrm = [(0, -1, 0.3), (1, 0, 0.3), (0, 1, 0.3), (-1, 0, 0.3)]
    for i in range(4):
        j = (i + 1) % 4
        slates(mb, (a[i][0], a[i][1], zm0), (a[j][0], a[j][1], zm0), (b[j][0], b[j][1], zm1),
               (b[i][0], b[i][1], zm1), nrm[i])
        mb.tube((a[i][0], a[i][1], zm0 + 0.03), (b[i][0], b[i][1], zm1 + 0.03), 0.08, 6, BLACK)
    ring_box(mb, HX - inset, HY - inset, zm1 - 0.1, zm1 + 0.12, 0.14, BLACK)
    hip_roof(mb, -HX + inset, HX - inset, -HY + inset, HY - inset, zm1 + 0.12, 1.6)
    for (x0, y0), (x1, y1) in zip(b, b[1:] + b[:1]):
        L = math.hypot(x1 - x0, y1 - y0)
        n = int(L / 0.25)
        for i in range(n + 1):
            t = i / n
            x, y = x0 + (x1 - x0) * t, y0 + (y1 - y0) * t
            mb.beam((x, y, zm1 + 0.12), (x, y, zm1 + 0.5 + (0.12 if i % 4 == 0 else 0)), 0.025, 0.025, BLACK)
        mb.beam((x0, y0, zm1 + 0.42), (x1, y1, zm1 + 0.42), 0.03, 0.03, BLACK)
    # Dormers on every second bay: stone cheeks and pediment, slated cheeks roof.
    for side, w in ws.items():
        cs = bay_centres(w.L, 3.0, 2.0)
        for i, c in enumerate(cs):
            if i % 2 == 1 or (side == "front" and c > w.L - 3.8) or (side == "right" and c < 3.8):
                continue
            dz0, dz1 = zm0 + 0.6, zm0 + 2.8
            dw = 1.8
            o = 0.15 - (inset * (0.6 / 4.2))
            dd = 2.0
            w.box(mb, c - dw / 2, c - dw / 2 + 0.16, dz0 - 0.2, dz1, -dd, o, STONE)
            w.box(mb, c + dw / 2 - 0.16, c + dw / 2, dz0 - 0.2, dz1, -dd, o, STONE)
            fw = w.sub(c - dw / 2, dw, o)
            build_wall(mb, fw, dz0 - 0.2, dz1, [W(0.36, dw - 0.36, dz0 + 0.05, dz1 - 0.15, tile="sash",
                                                   depth=0.16, lintel=None, streak=False)], STONE, grime=False)
            for u in (-0.05, dw + 0.05):
                fw.box(mb, u - 0.1, u + 0.1, dz0 - 0.2, dz1, 0.0, 0.12, STONE)
            pa = fw.P(-0.22, dz1, 0.16)
            pb = fw.P(dw + 0.22, dz1, 0.16)
            pc = fw.P(dw / 2, dz1 + 0.8, 0.16)
            mb.poly([pa, pb, pc], STONE, w.n)
            back = -w.n * (dd + 0.1)
            slates(mb, pa + back, pa, pc, pc + back, -w.ud + UP * 1.2, row=0.22)
            slates(mb, pb, pb + back, pc + back, pc, w.ud + UP * 1.2, row=0.22)
            mb.poly([pa, pb, pb + back, pa + back], STONE, -UP)
            fw.box(mb, -0.28, dw + 0.28, dz1 - 0.02, dz1 + 0.12, 0.0, 0.26, STONE)
    for (x, y) in ((-9.0, 0.0), (9.0, 0.0), (0.0, 0.0), (-4.5, -5.0)):
        roof_chimney(mb, x, y, zm1 + 1.0, 2.0, 1.9, 0.75)
    for side in ("left", "back"):
        w = ws[side]
        for u in (0.5, w.L - 0.5):
            downpipe(mb, w, u, TOP - 0.1)
    downpipe(mb, ws["front"], 0.5, 3.6)
    # Fire escape on the left side, ivy and moss on the back.
    fire_escape(mb, ws["left"], 7.0, 12.5, [FL * k + 0.75 for k in range(1, 5)])
    decal(mb, ws["back"], 22.0, 26.0, 0.0, 5.5, 2, 0.03)
    decal(mb, ws["back"], 4.0, 8.0, 0.0, 1.4, 6, 0.02)

    parts = {"": mb}
    bal = MB()
    w = ws["front"]
    cs = shop_cols["front"]
    for c in cs[3:7]:
        w.box(bal, c - 1.0, c + 1.0, FL + 0.7, FL + 0.9, 0.0, 0.9, STONE)
        w.box(bal, c - 1.04, c + 1.04, FL + 0.66, FL + 0.72, 0.0, 0.94, STONE)
        for dx in (-0.8, 0.8):
            w.box(bal, c + dx - 0.1, c + dx + 0.1, FL + 0.2, FL + 0.7, 0.0, 0.75, STONE)
            w.box(bal, c + dx - 0.1, c + dx + 0.1, FL + 0.2, FL + 0.4, 0.0, 0.3, STONE)
        p0, p1 = w.P(c - 0.95, 0, 0.85), w.P(c + 0.95, 0, 0.85)
        railing(bal, p0, p1, FL + 0.9, 0.95, 0.11, finials=True)
        railing(bal, w.P(c - 0.95, 0, 0.05), p0, FL + 0.9, 0.95, 0.11)
        railing(bal, w.P(c + 0.95, 0, 0.05), p1, FL + 0.9, 0.95, 0.11)
        for k in range(3):
            pp = w.P(c - 0.5 + k * 0.5, FL + 0.9, 0.7)
            bal.lathe(pp.x, pp.y, [(0.0, pp.z), (0.14, pp.z), (0.18, pp.z + 0.3), (0.0, pp.z + 0.3)], 8, STEEL_RED)
            bal.lathe(pp.x, pp.y, [(0.0, pp.z + 0.3), (0.2, pp.z + 0.4), (0.0, pp.z + 0.5)], 8, WOOD)
    parts["opt_balconies"] = bal
    aw = MB()
    for side in ("front", "right"):
        w = ws[side]
        for i, c in enumerate(shop_cols[side]):
            if i % 3 == 1 or in_turret(side, c, w.L):
                continue
            p0, p1 = w.P(c - 1.35, 3.0, 0.25), w.P(c + 1.35, 3.0, 0.25)
            q0, q1 = w.P(c - 1.35, 2.35, 1.6), w.P(c + 1.35, 2.35, 1.6)
            aw.poly([p0, p1, q1, q0], CANVAS, w.n + UP)
            aw.poly([q0, q1, q1 - UP * 0.25, q0 - UP * 0.25], CANVAS, w.n)
            for k in range(9):
                t0, t1 = k / 9, (k + 1) / 9
                e0, e1 = q0.lerp(q1, t0) - UP * 0.25, q0.lerp(q1, t1) - UP * 0.25
                aw.poly([e0, e1, (e0 + e1) / 2 - UP * 0.12], CANVAS, w.n)
            for s, (pp, q) in enumerate(((p0, q0), (p1, q1))):
                aw.poly([pp, q, q - UP * 0.25], CANVAS, -w.ud if s == 0 else w.ud)
            aw.beam(q0, q1, 0.04, 0.04, BLACK)
            for q, pp in ((q0, p0), (q1, p1)):
                aw.beam(q, pp - UP * 0.5, 0.03, 0.03, BLACK)
    parts["opt_awnings_p70"] = aw
    st = MB()
    w = ws["front"]
    for u, kind in ((1.0, "lamp"), (8.4, "box"), (14.0, "goods"), (23.0, "bench")):
        p = w.P(u, 0, 1.2)
        if kind == "lamp":
            lamp_post(st, p.x, p.y)
        elif kind == "box":
            pillar_box(st, p.x, p.y + 0.3)
        elif kind == "goods":
            for k in range(3):
                crate(st, p.x + k * 0.75, p.y + 0.4, 0.0, 0.6)
                if k == 1:
                    crate(st, p.x + k * 0.75, p.y + 0.4, 0.6, 0.55)
            barrel(st, p.x + 2.4, p.y + 0.3, 0.0, 0.9)
            sack(st, p.x - 0.7, p.y + 0.4)
        else:
            bench(st, p.x, p.y, True)
    p = ws["right"].P(ws["right"].L - 1.0, 0, 1.2)
    lamp_post(st, p.x, p.y)
    parts["opt_street_p80"] = st
    return parts, dict(cam=(32.0, -48.0, 8.0), target=(0.0, 0.0, 12.0))


# ---- Railway station ---------------------------------------------------------
def build_station():
    mb = MB()
    HX, HY = 22.0, 15.0
    PX, PY0, PY1, PH = 8.5, -HY, 3.0, 19.0
    pw = {
        "front": Wall(-PX, PY0, (1, 0), 2 * PX),
        "right": Wall(PX, PY0, (0, 1), PY1 - PY0),
        "left": Wall(-PX, PY1, (0, -1), PY1 - PY0),
    }
    ops = []
    for c in (PX - 4.6, PX, PX + 4.6):
        ops.append(W(c - 1.3, c + 1.3, 0.48, 4.8, kind="door", rise=1.3, depth=0.7, sill=False,
                     lintel="arch_stone", style="glazed"))
    ops.append(W(PX - 6.2, PX + 6.2, 6.2, 16.2, tile="steel", rise=6.2, depth=0.7, sill=True,
                 lintel="arch_stone", panes=(6, 4), mull=0.16))
    build_wall(mb, pw["front"], 0.0, PH, ops, STONE, soot=True)
    rustication(mb, pw["front"], 0.5, 5.0, ops)
    for side in ("right", "left"):
        w = pw[side]
        build_wall(mb, w, 0.0, PH, [W(w.L / 2 - 1.4, w.L / 2 + 1.4, 11.6, 16.4, tile="steel", rise=1.4,
                                      lintel="arch_stone", panes=(2, 2), mull=0.1)], STONE)
    w = pw["front"]
    for i in range(4):
        w.box(mb, -0.6 - 0.1 * i, 2 * PX + 0.6 + 0.1 * i, 0.48 - 0.12 * (i + 1), 0.48 - 0.12 * i,
              0.0, 0.4 * (4 - i) + 0.5, STONE)
    for u in (0.35, 2 * PX - 0.35):
        w.box(mb, u - 0.6, u + 0.6, 0.0, PH - 1.2, 0.0, 0.55, STONE)
        w.box(mb, u - 0.75, u + 0.75, 0.0, 1.0, 0.0, 0.75, STONE)
        w.box(mb, u - 0.68, u + 0.68, 1.0, 1.2, 0.0, 0.68, STONE)
        for z in np.arange(1.6, PH - 1.6, 0.7):
            w.box(mb, u - 0.62, u + 0.62, z, z + 0.06, 0.0, 0.6, STONE)
        w.box(mb, u - 0.8, u + 0.8, PH - 1.7, PH - 1.45, 0.0, 0.75, STONE)
        w.box(mb, u - 0.7, u + 0.7, PH - 1.45, PH - 1.2, 0.0, 0.68, STONE)
    w.box(mb, -0.3, 2 * PX + 0.3, 5.0, 5.7, 0.0, 0.4, STONE)
    w.box(mb, -0.3, 2 * PX + 0.3, 5.7, 5.85, 0.0, 0.5, STONE)
    for (z0, z1, o) in ((PH - 1.0, PH - 0.3, 0.3), (PH - 0.3, PH, 0.8)):
        mb.box_mm(-PX - o, PX + o, PY0 - o, PY1, z0, z1, STONE)
    for x in np.arange(-PX - 0.2, PX + 0.2, 0.3):
        mb.box((x, PY0 - 0.42, PH - 0.42), (0.14, 0.2, 0.18), STONE)
    pz = PH
    ped = Wall(-PX - 0.6, PY0 - 0.6, (1, 0), 2 * PX + 1.2)
    a, b, c = ped.P(0, pz), ped.P(ped.L, pz), ped.P(ped.L / 2, pz + 4.6)
    mb.poly([a, b, c], STONE, ped.n)
    back = Vector((0, 3.0, 0))
    slates(mb, a + back, a, c, c + back, (-1, 0, 1))
    slates(mb, b, b + back, c + back, c, (1, 0, 1))
    mb.poly([a + back, b + back, c + back], STONE, -ped.n)
    for p0, p1 in ((a, c), (c, b)):
        mb.beam(p0 + Vector((0, -0.2, 0.15)), p1 + Vector((0, -0.2, 0.15)), 0.55, 0.38, STONE)
        mb.beam(p0 + Vector((0, -0.25, 0.42)), p1 + Vector((0, -0.25, 0.42)), 0.6, 0.12, STONE)
    for k in range(1, 12):
        t = k / 12
        mb.box(a.lerp(c, t) + Vector((0, -0.42, -0.08)), (0.14, 0.2, 0.14), STONE)
        mb.box(c.lerp(b, t) + Vector((0, -0.42, -0.08)), (0.14, 0.2, 0.14), STONE)
    mb.box(c + Vector((0, -0.2, 0.7)), (0.9, 0.7, 0.9), STONE)
    for pp in (a, b):
        mb.box(pp + Vector((0, -0.2, 0.55)), (0.8, 0.7, 0.8), STONE)
        mb.lathe(pp.x, pp.y - 0.2, [(0.0, pp.z + 0.95), (0.25, pp.z + 1.0), (0.3, pp.z + 1.3), (0.0, pp.z + 1.7)],
                 10, STONE)
    # Clock: moulded stone ring, cream face, minute ticks, hour marks and hands.
    ccx, ccz, cr = 0.0, pz + 1.75, 1.3
    yc = PY0 - 0.7
    for k in range(32):
        a0, a1 = 2 * math.pi * k / 32, 2 * math.pi * (k + 1) / 32
        for (r0, r1, yy) in ((cr, cr + 0.32, yc), (cr + 0.32, cr + 0.45, yc + 0.1)):
            o0 = Vector((ccx + r1 * math.cos(a0), yy, ccz + r1 * math.sin(a0)))
            o1 = Vector((ccx + r1 * math.cos(a1), yy, ccz + r1 * math.sin(a1)))
            i0 = Vector((ccx + r0 * math.cos(a0), yy, ccz + r0 * math.sin(a0)))
            i1 = Vector((ccx + r0 * math.cos(a1), yy, ccz + r0 * math.sin(a1)))
            mb.poly([i0, i1, o1, o0], STONE, (0, -1, 0))
            mb.poly([o0, o1, o1 + Vector((0, 0.3, 0)), o0 + Vector((0, 0.3, 0))], STONE,
                    ((o0 + o1) / 2 - Vector((ccx, yy, ccz))))
    mb.poly([Vector((ccx + cr * math.cos(2 * math.pi * k / 32), yc + 0.08, ccz + cr * math.sin(2 * math.pi * k / 32)))
             for k in range(32)], CLOCK, (0, -1, 0))
    for m in range(60):
        a0 = 2 * math.pi * m / 60
        big = m % 5 == 0
        r0 = cr * (0.74 if big else 0.84)
        p0 = Vector((ccx + r0 * math.cos(a0), yc + 0.05, ccz + r0 * math.sin(a0)))
        p1 = Vector((ccx + cr * 0.92 * math.cos(a0), yc + 0.05, ccz + cr * 0.92 * math.sin(a0)))
        mb.beam(p0, p1, 0.02, 0.07 if big else 0.025, BLACK)
    mb.beam((ccx, yc + 0.02, ccz), (ccx + 0.5, yc + 0.02, ccz + 0.55), 0.03, 0.08, BLACK)
    mb.beam((ccx, yc, ccz), (ccx - 0.12, yc, ccz + 1.05), 0.03, 0.05, BLACK)
    mb.disc((ccx, yc - 0.01, ccz), (0, -1, 0), 0.08, 10, BRASS)
    # Pavilion roof, dome on a colonnaded drum, lantern, weathervane.
    mb.poly([(-PX, PY0 + 2.4, pz), (PX, PY0 + 2.4, pz), (PX, PY1, pz), (-PX, PY1, pz)], TAR, UP)
    dcx, dcy = 0.0, -6.5
    mb.box_mm(-5.6, 5.6, dcy - 4.6, dcy + 4.6, pz, pz + 1.6, STONE)
    mb.box_mm(-5.75, 5.75, dcy - 4.75, dcy + 4.75, pz + 1.45, pz + 1.65, STONE)
    mb.lathe(dcx, dcy, [(4.5, pz + 1.6), (4.5, pz + 4.2), (4.95, pz + 4.2), (4.95, pz + 4.45), (5.1, pz + 4.45),
                        (5.1, pz + 4.65), (4.6, pz + 4.65)], 40, STONE)
    for k in range(20):
        a0 = 2 * math.pi * (k + 0.5) / 20
        cx_, cy_ = dcx + 4.85 * math.cos(a0), dcy + 4.85 * math.sin(a0)
        mb.lathe(cx_, cy_, [(0.24, pz + 1.65), (0.24, pz + 1.85), (0.17, pz + 1.95), (0.15, pz + 3.95),
                            (0.24, pz + 4.05), (0.24, pz + 4.2)], 8, STONE)
    for k in range(10):
        a0 = 2 * math.pi * (k + 0.25) / 10
        p = Vector((dcx + 4.52 * math.cos(a0), dcy + 4.52 * math.sin(a0), pz + 2.9))
        nrm = Vector((math.cos(a0), math.sin(a0), 0))
        side = nrm.cross(UP)
        q = [p - side * 0.45 - UP * 0.9, p + side * 0.45 - UP * 0.9, p + side * 0.45 + UP * 0.9,
             p - side * 0.45 + UP * 0.9]
        mb.poly(q, WINDOW, nrm, uvs=win_uv(RNG.randrange(12)))
    prof = []
    for k in range(17):
        t = k / 16 * math.pi / 2
        prof.append((4.6 * math.cos(t), pz + 4.65 + 4.4 * math.sin(t)))
    mb.lathe(dcx, dcy, prof, 40, COPPER)
    for k in range(20):
        a0 = 2 * math.pi * k / 20
        rib = [(dcx + (r + 0.06) * math.cos(a0), dcy + (r + 0.06) * math.sin(a0), z) for r, z in prof]
        for i in range(len(rib) - 3):
            mb.beam(rib[i], rib[i + 1], 0.12, 0.1, COPPER)
    for k in range(10):
        a0 = 2 * math.pi * (k + 0.5) / 10
        r_, z_ = prof[4]
        p = Vector((dcx + (r_ + 0.1) * math.cos(a0), dcy + (r_ + 0.1) * math.sin(a0), z_ + 0.2))
        nrm = Vector((math.cos(a0), math.sin(a0), 0.6)).normalized()
        mb.disc(p, nrm, 0.42, 12, COPPER, ring=0.1)
        mb.disc(p - nrm * 0.05, nrm, 0.33, 12, WINDOW)
    lz = pz + 9.0
    mb.lathe(dcx, dcy, [(1.3, lz - 0.1), (1.3, lz + 0.15), (1.15, lz + 0.15), (1.15, lz + 1.8), (1.35, lz + 1.8),
                        (1.35, lz + 2.1), (0.0, lz + 3.2)], 16, COPPER)
    for k in range(8):
        a0 = 2 * math.pi * k / 8
        mb.box((dcx + 1.2 * math.cos(a0), dcy + 1.2 * math.sin(a0), lz + 0.95), (0.2, 0.2, 1.7), STONE)
    weathervane(mb, dcx, dcy, lz + 3.2)

    WH = 11.0
    WY0 = -HY + 1.5
    SY0, SY1 = 3.0, HY
    for sg in (-1, 1):
        x0, x1 = (PX, HX - 4.0) if sg > 0 else (-HX + 4.0, -PX)
        L = x1 - x0
        fw = Wall(x0, WY0, (1, 0), L)
        ops = []
        for c in bay_centres(L, 3.0, 0.2):
            ops.append(W(c - 0.85, c + 0.85, 0.6, 4.6, tile="small", rise=0.85, lintel="key", depth=0.4))
            ops.append(W(c - 0.7, c + 0.7, 6.4, 8.9, tile="sash", lintel="pediment"))
        build_wall(mb, fw, 0.0, WH, ops, BRICK, soot=True)
        rustication(mb, fw, 0.7, 5.2, ops, 0.45, STONE, 0.04)
        bx0, bx1 = (PX, HX) if sg > 0 else (-HX, -PX)
        bw = Wall(bx1, SY0, (-1, 0), bx1 - bx0)
        build_wall(mb, bw, 0.0, WH, [W(c - 0.7, c + 0.7, 6.4, 8.9, tile="sash")
                                     for c in bay_centres(bw.L, 3.0, 0.5)], BRICK)
        ew = Wall(HX, WY0 + 2.5, (0, 1), SY0 - WY0 - 2.5) if sg > 0 else Wall(-HX, SY0, (0, -1), SY0 - WY0 - 2.5)
        eops = [W(c - 0.85, c + 0.85, 0.6, 4.6, tile="small", rise=0.85, lintel="key")
                for c in bay_centres(ew.L, 3.0, 0.5)] + \
               [W(c - 0.7, c + 0.7, 6.4, 8.9, tile="sash") for c in bay_centres(ew.L, 3.0, 0.5)]
        build_wall(mb, ew, 0.0, WH, eops, BRICK)
        mb.poly([(bx0, WY0, WH), (bx1, WY0, WH), (bx1, SY0, WH), (bx0, SY0, WH)], TAR, UP)
        mb.box_mm(x0, x1, WY0 - 0.14, WY0 + 0.1, 0.0, 0.7, STONE)
        mb.box_mm(x0, x1, WY0 - 0.12, WY0 + 0.1, 5.2, 5.6, STONE)
        mb.box_mm(x0, x1, WY0 - 0.32, WY0 + 0.1, WH - 0.7, WH - 0.1, STONE)
        mb.box_mm(x0, x1, WY0 - 0.42, WY0 + 0.1, WH - 0.1, WH, STONE)
        for xx in np.arange(x0 + 0.3, x1 - 0.1, 0.6):
            mb.box_mm(xx - 0.08, xx + 0.08, WY0 - 0.3, WY0, WH - 1.05, WH - 0.7, STONE)
            mb.box_mm(xx - 0.07, xx + 0.07, WY0 - 0.14, WY0, WH - 1.3, WH - 1.05, STONE)
        for xx in np.arange(x0 + 0.15, x1, 0.3):
            mb.box_mm(xx - 0.06, xx + 0.06, WY0 - 0.42, WY0 - 0.3, WH - 0.7, WH - 0.55, STONE)
        mb.box_mm(bx0, bx1, SY0 - 0.1, SY0 + 0.3, WH - 0.7, WH + 0.6, STONE)
        ex = HX if sg > 0 else -HX
        mb.box_mm(min(ex, ex - sg * 0.3), max(ex, ex - sg * 0.3), WY0 + 2.5, SY0, WH - 0.7, WH + 0.6, STONE)
        balusters(mb, (x0, WY0 - 0.1), (x1, WY0 - 0.1), WH, 1.05)
        # Slated hipped roof behind the balustrade, with chimneys and lucarnes.
        rx0, rx1 = (x0 + 0.2, x1 - 0.4) if sg > 0 else (x0 + 0.4, x1 - 0.2)
        hip_roof(mb, rx0, rx1, WY0 + 0.6, SY0 - 0.2, WH, 4.0)
        for fx in (0.3, 0.7):
            roof_chimney(mb, rx0 + (rx1 - rx0) * fx, SY0 - 3.5, WH + 3.2, 2.0, 1.6, 0.7)
        for fx in (0.25, 0.5, 0.75):
            lx = rx0 + (rx1 - rx0) * fx
            ly = WY0 + 0.6 + 1.4
            lzw = WH + 4.0 * 1.4 / (min(rx1 - rx0, SY0 - 0.8 - WY0) / 2)
            lu = Wall(lx - 0.6, ly, (1, 0), 1.2)
            build_wall(mb, lu, WH + 0.6, lzw + 1.3, [W(0.25, 0.95, lzw + 0.05, lzw + 1.05, tile="sash", rise=0.35,
                                                       lintel=None, depth=0.15, sill=False, streak=False)],
                       STONE, grime=False)
            mb.lathe(lx, ly + 0.6, [(0.75, lzw + 1.3), (0.0, lzw + 2.0)], 4, COPPER, smooth=False,
                     a0=math.pi / 4, a1=math.pi / 4 + 2 * math.pi)
            for sxx in (-1, 1):
                mb.box_mm(lx + sxx * 0.6 - 0.06, lx + sxx * 0.6 + 0.06, ly, ly + 1.6, WH + 0.6, lzw + 1.3, STONE)
        downpipe(mb, bw, 0.6, WH)
        downpipe(mb, ew, ew.L - 0.6, WH)
        # Corner tower with quoins, a slated pyramid, a flag.
        cx0, cx1 = (HX - 4.0, HX) if sg > 0 else (-HX, -HX + 4.0)
        cxx, cyy = (cx0 + cx1) / 2, -HY + 2.0
        tw = rect_walls(2.0, 2.0, cxx, cyy)
        outer = "right" if sg > 0 else "left"
        for nm, w in tw.items():
            if nm == "front":
                ops = [W(1.2, 2.8, 0.6, 4.6, tile="small", rise=0.8, lintel="key", depth=0.4),
                       W(1.25, 2.75, 6.4, 9.0, tile="sash", lintel="pediment"),
                       W(1.35, 2.65, 10.6, 12.6, tile="sash", rise=0.65, lintel="arch_stone")]
            elif nm == outer:
                ops = [W(1.3, 2.7, 6.4, 8.9, tile="sash", lintel="flat"),
                       W(1.35, 2.65, 10.6, 12.6, tile="sash", rise=0.65, lintel="arch_stone")]
            else:
                ops = [W(1.35, 2.65, 11.4, 12.8, tile="sash", rise=0.65, lintel="arch_stone", sill=False)]
            build_wall(mb, w, 0.0, 14.0, ops, BRICK)
        for sx in (cx0, cx1):
            for sy in (-HY, -HY + 4.0):
                for i in range(20):
                    z0 = i * 0.7
                    e = 0.35 if i % 2 == 0 else 0.28
                    mb.box_mm(sx - e, sx + e, sy - e, sy + e, z0 + 0.02, z0 + 0.68, STONE)
        mb.box_mm(cx0 - 0.3, cx1 + 0.3, -HY - 0.3, -HY + 4.3, 0.0, 0.8, STONE)
        mb.box_mm(cx0 - 0.3, cx1 + 0.3, -HY - 0.3, -HY + 4.3, 13.3, 13.6, STONE)
        mb.box_mm(cx0 - 0.42, cx1 + 0.42, -HY - 0.42, -HY + 4.42, 13.6, 14.2, STONE)
        hip_roof(mb, cx0 - 0.2, cx1 + 0.2, -HY - 0.2, -HY + 4.2, 14.2, 3.6)
        flag(mb, (cxx, cyy, 17.8), 3.5, WOOD_RED if sg > 0 else WOOD, (1, 0))
    # Iron-and-glass marquee over the three doors, with a valance and the station board.
    my0, my1, mz = PY0 - 3.2, PY0, 4.9
    for x in np.linspace(-7.0, 7.0, 5):
        mb.lathe(x, my0 + 0.25, [(0.22, 0.0), (0.22, 0.4), (0.12, 0.55), (0.1, mz - 0.3), (0.18, mz - 0.15),
                                 (0.2, mz)], 10, IRON)
        mb.beam((x, my0 + 0.25, mz - 0.6), (x, my1, mz - 0.1), 0.08, 0.08, IRON)
        for k in range(5):
            t = k / 5
            mb.beam((x, my0 + 0.25 + t * 2.5, mz), (x, my0 + 0.25 + (t + 0.1) * 2.5, mz - 0.45 * (1 - t)), 0.03,
                    0.03, IRON)
    mb.beam((-7.4, my0 + 0.2, mz), (7.4, my0 + 0.2, mz), 0.2, 0.3, IRON)
    mb.beam((-7.4, my1 - 0.1, mz + 0.6), (7.4, my1 - 0.1, mz + 0.6), 0.2, 0.2, IRON)
    for i in range(12):
        xa, xb = -7.4 + 14.8 * i / 12, -7.4 + 14.8 * (i + 1) / 12
        mb.poly([(xa, my0 + 0.1, mz + 0.15), (xb, my0 + 0.1, mz + 0.15), (xb, my1, mz + 0.6), (xa, my1, mz + 0.6)],
                WINDOW, (0, -0.3, 1), uvs=win_uv(13))
        mb.beam((xa, my0 + 0.1, mz + 0.17), (xa, my1, mz + 0.62), 0.04, 0.05, IRON)
    for i in range(60):
        x = -7.35 + 14.7 * (i + 0.5) / 60
        mb.poly([(x - 0.11, my0 + 0.04, mz - 0.15), (x + 0.11, my0 + 0.04, mz - 0.15), (x, my0 + 0.04, mz - 0.45)],
                CORR, (0, -1, 0))
    mb.box_mm(-7.4, 7.4, my0 + 0.02, my0 + 0.06, mz - 0.15, mz + 0.15, CORR)
    sign_board(mb, Wall(-4.0, my0, (1, 0), 8.0), 0.0, 8.0, mz + 0.25, mz + 1.15, 0.0, 5)
    # Train shed: lattice-trussed iron arches, glazed crown, corrugated haunches.
    R = 12.5
    zsp = 6.0
    RZ = R * 0.75
    nseg = 24

    def arc(k, rr=0.0):
        a = math.pi * k / nseg
        return (R - rr) * math.cos(a), zsp + (RZ - rr) * math.sin(a)

    for y in np.linspace(SY0 + 0.4, SY1 - 0.4, 9):
        for k in range(nseg):
            (xa, za), (xb, zb) = arc(k), arc(k + 1)
            (xc, zc_), (xd, zd) = arc(k, 0.9), arc(k + 1, 0.9)
            mb.beam((xa, y, za), (xb, y, zb), 0.25, 0.2, IRON)
            mb.beam((xc, y, zc_), (xd, y, zd), 0.25, 0.2, IRON)
            if k % 2 == 0:
                mb.beam((xa, y, za), (xd, y, zd), 0.08, 0.06, IRON)
            else:
                mb.beam((xc, y, zc_), (xb, y, zb), 0.08, 0.06, IRON)
        for sx in (-1, 1):
            mb.lathe(sx * R, y, [(0.3, 0.0), (0.3, 0.8), (0.22, 1.0), (0.2, zsp - 0.4), (0.32, zsp - 0.2),
                                 (0.32, zsp)], 10, IRON)
            mb.box((sx * R, y, 0.4), (0.9, 0.9, 0.8), STONE)
    for k in range(nseg):
        (xa, za), (xb, zb) = arc(k), arc(k + 1)
        za += 0.15
        zb += 0.15
        nrm = ((xa + xb) / 2, 0, (za + zb) / 2 - zsp)
        if 8 <= k <= 15:
            for i in range(10):
                ya, yb = SY0 + (SY1 - SY0) * i / 10, SY0 + (SY1 - SY0) * (i + 1) / 10
                mb.poly([(xa, ya, za), (xa, yb, za), (xb, yb, zb), (xb, ya, zb)], WINDOW, nrm,
                        uvs=win_uv(12 + (i + k) % 4))
                mb.beam((xa, ya, za + 0.02), (xb, ya, zb + 0.02), 0.04, 0.05, BLACK)
            mb.beam((xa, SY0, za + 0.03), (xa, SY1, za + 0.03), 0.05, 0.06, BLACK)
        else:
            mb.poly([(xa, SY0, za), (xa, SY1, za), (xb, SY1, zb), (xb, SY0, zb)], CORR, nrm)
    mb.beam((0, SY0, zsp + RZ + 0.5), (0, SY1, zsp + RZ + 0.5), 0.6, 0.6, CORR)
    for k in range(1, nseg, 2):
        xa, za = arc(k, 0.2)
        mb.beam((xa, SY0, za), (xa, SY1, za), 0.12, 0.18, IRON)
    # Platforms with rails, cast-iron columns and lamps under the vault.
    for px in (-5.5, 5.5):
        mb.box_mm(px - 2.0, px + 2.0, SY0, SY1 - 0.6, 0.0, 0.95, STONE)
        mb.box_mm(px - 2.05, px + 2.05, SY0, SY1 - 0.6, 0.95, 1.0, STONE)
        for y in np.linspace(SY0 + 1.5, SY1 - 2.0, 3):
            bench(mb, px, y, False)
    for rx in (-9.8, -8.3, -0.75, 0.75, 8.3, 9.8):
        mb.beam((rx, SY0, 0.12), (rx, SY1 - 0.6, 0.12), 0.08, 0.14, STEEL_GREY)
    for y in np.arange(SY0 + 0.3, SY1 - 0.6, 0.65):
        for cxr in (-9.05, 0.0, 9.05):
            mb.box((cxr, y, 0.04), (2.4, 0.25, 0.08), WOOD_RAW)
    for y in np.linspace(SY0 + 1.0, SY1 - 1.0, 4):
        ventilator(mb, 0.0, y, zsp + RZ + 0.6, 0.35, 0.8)
    lw = Wall(R, SY1, (-1, 0), 2 * R)
    window_unit(mb, lw, W(0.3, 2 * R - 0.3, 0.0, zsp + RZ - 0.4, tile="steel", depth=0.3, panes=(8, 5), mull=0.14))
    for k in range(nseg):
        (xa, za), (xb, zb) = arc(k), arc(k + 1)
        top = zsp + RZ + 0.6
        mb.poly([(xa, SY1 - 0.28, za), (xb, SY1 - 0.28, zb), (xb, SY1 - 0.28, top), (xa, SY1 - 0.28, top)], CORR,
                (0, 1, 0))
        mb.poly([(xa, SY0, 0.0), (xb, SY0, 0.0), (xb, SY0, zb + 0.15), (xa, SY0, za + 0.15)], CORR, (0, -1, 0))
    for sx in (-1, 1):
        mb.box_mm(min(sx * R, sx * (R + 0.45)), max(sx * R, sx * (R + 0.45)), SY1 - 0.45, SY1, 0.0, zsp + RZ + 0.6,
                  STONE)
    mb.box_mm(-R, R, SY1 - 0.45, SY1, zsp + RZ - 0.4, zsp + RZ + 0.6, STONE)
    for sx in (-1, 1):
        sw = Wall(sx * HX, SY0 if sx > 0 else SY1, (0, sx), SY1 - SY0)
        sops = [W(c - 1.1, c + 1.1, 1.0, 5.2, tile="steel", rise=1.1, lintel="arch_brick", panes=(1, 2), mull=0.08)
                for c in bay_centres(sw.L, 3.6, 0.4)]
        build_wall(mb, sw, 0.0, 7.5, sops, BRICK, soot=True)
        xa, xb = sorted((sx * (R + 0.2), sx * HX))
        mb.poly([(xa, SY0, 7.5), (xb, SY0, 7.5), (xb, SY1, 7.5), (xa, SY1, 7.5)], CORR, UP)
        mb.box_mm(min(sx * HX, sx * (HX - 0.4)), max(sx * HX, sx * (HX - 0.4)), SY0, SY1, 7.5, 8.2, BRICK)
        mb.box_mm(min(sx * HX, sx * (HX - 0.45)) - 0.05, max(sx * HX, sx * (HX - 0.45)) + 0.05, SY0, SY1, 8.2, 8.35,
                  STONE)
        bwall = Wall(HX, SY1, (-1, 0), HX - R - 0.2) if sx > 0 else Wall(-R - 0.2, SY1, (-1, 0), HX - R - 0.2)
        build_wall(mb, bwall, 0.0, 7.5, [W(bwall.L / 2 - 1.2, bwall.L / 2 + 1.2, 1.0, 5.2, tile="steel", rise=1.0,
                                           lintel="arch_brick")], BRICK)
        mb.box_mm(xa, xb, SY1 - 0.3, SY1, 7.5, 8.2, BRICK)
        gutter(mb, sw, 0.0, sw.L, 7.55, 0.05)
        downpipe(mb, sw, 0.8, 7.5)
    parts = {"": mb}
    lamps = MB()
    for x in (-15.0, -11.0, 11.0, 15.0):
        lamp_post(lamps, x, -HY - 0.6)
    for x in (-13.0, 13.0):
        bench(lamps, x, -HY - 0.2, True)
    for x in (-20.5, 20.5):
        pillar_box(lamps, x, -HY - 0.8)
    handcart(lamps, 18.0, -HY - 1.6, True)
    for i in range(3):
        crate(lamps, -18.0 + i * 0.75, -HY - 0.9, 0.0, 0.6)
    parts["opt_lamps_p80"] = lamps
    return parts, dict(cam=(34.0, -60.0, 8.0), target=(0.0, -2.0, 11.0))


# ---- Gasometer ----------------------------------------------------------------
def build_gasometer():
    mb = MB()
    RF, NC, HF = 15.0, 16, 31.0
    RB = 13.4
    mb.lathe(0, 0, [(RB + 0.9, 0.0), (RB + 0.9, 3.0), (RB + 1.1, 3.0), (RB + 1.1, 3.35), (RB - 0.2, 3.35)], 96,
             BRICK)
    mb.lathe(0, 0, [(RB + 1.12, 2.95), (RB + 1.12, 3.38), (RB + 1.2, 3.38), (RB + 1.2, 3.5), (RB + 0.6, 3.5)], 96,
             STONE)
    mb.lathe(0, 0, [(RB + 1.05, 0.0), (RB + 1.05, 0.6), (RB + 0.92, 0.68)], 96, STONE)
    mb.lathe(0, 0, [(RB + 0.93, 1.9), (RB + 0.93, 2.05)], 96, STONE)
    # Tank wall: brick pilasters and blind roundels between them.
    for i in range(NC):
        a = 2 * math.pi * (i + 0.5) / NC
        nrm = Vector((math.cos(a), math.sin(a), 0))
        p = nrm * (RB + 0.9)
        side = UP.cross(nrm)
        mb.obox(p + nrm * 0.12 + UP * 1.5, side * 0.7, nrm * 0.26, UP * 3.0, BRICK_DARK)
        for k in range(3):
            t = (k + 0.5) / 3 - 0.5
            q = nrm * (RB + 0.91) + side * (t * 2.0) + UP * 1.3
            mb.disc(q, nrm, 0.3, 10, BRICK_DARK, ring=0.08)
        decal(mb, Wall.through(nrm * (RB + 0.92) - side * 2.6, side, 5.2), 0.0, 5.2, 0.0, 1.5, 0, 0.0)
    tiers = [10.5, 21.0, HF]
    # Cast-iron columns with bases, bands at the tiers and finials.
    for i in range(NC):
        a = 2 * math.pi * i / NC
        x, y = RF * math.cos(a), RF * math.sin(a)
        mb.box((x, y, 0.6), (1.4, 1.4, 1.2), STONE)
        mb.box((x, y, 1.25), (1.2, 1.2, 0.1), STONE)
        mb.lathe(x, y, [(0.58, 1.3), (0.58, 1.55), (0.48, 1.7), (0.44, 1.8), (0.4, 6.0), (0.37, HF - 0.9),
                        (0.42, HF - 0.75), (0.42, HF - 0.65), (0.52, HF - 0.4), (0.56, HF - 0.3),
                        (0.56, HF + 0.2), (0.0, HF + 0.2)], 16, IRON)
        for z in tiers[:-1]:
            mb.lathe(x, y, [(0.42, z - 0.4), (0.5, z - 0.3), (0.5, z + 0.3), (0.42, z + 0.4)], 16, IRON)
        mb.lathe(x, y, [(0.0, HF + 0.2), (0.2, HF + 0.3), (0.12, HF + 0.6), (0.18, HF + 0.8), (0.06, HF + 1.2),
                        (0.0, HF + 1.4)], 10, IRON)
    # Lattice girders between the columns at each tier.
    for z in tiers:
        for i in range(NC):
            a0, a1 = 2 * math.pi * i / NC, 2 * math.pi * (i + 1) / NC
            p0 = Vector((RF * math.cos(a0), RF * math.sin(a0), 0))
            p1 = Vector((RF * math.cos(a1), RF * math.sin(a1), 0))
            gh = 1.2
            for zz in (z - 0.06, z - gh):
                mb.beam(p0 + UP * zz, p1 + UP * zz, 0.32, 0.14, IRON)
            n = 10
            for k in range(n):
                q0 = p0 + (p1 - p0) * (k / n)
                q1 = p0 + (p1 - p0) * ((k + 1) / n)
                mb.beam(q0 + UP * (z - gh), q1 + UP * (z - 0.06), 0.06, 0.05, IRON)
                mb.beam(q0 + UP * (z - 0.06), q1 + UP * (z - gh), 0.06, 0.05, IRON)
    # Galleries round the frame at each tier, with railings and brackets.
    for z in tiers:
        mb.lathe(0, 0, [(RF - 0.9, z), (RF + 0.9, z), (RF + 0.9, z + 0.08), (RF - 0.9, z + 0.08)], 64, BLACK,
                 smooth=False)
        rails = (RF + 0.86, RF - 0.84) if z == tiers[-1] else (RF + 0.86,)
        for rr in rails:
            for zz in (1.05, 0.55):
                mb.lathe(0, 0, [(rr - 0.02, z + zz), (rr + 0.02, z + zz), (rr + 0.02, z + zz + 0.05),
                                (rr - 0.02, z + zz + 0.05)], 64, BLACK)
            for k in range(64):
                a = 2 * math.pi * (k + 0.5) / 64
                mb.beam((rr * math.cos(a), rr * math.sin(a), z + 0.08), (rr * math.cos(a), rr * math.sin(a), z + 1.1),
                        0.035, 0.035, BLACK)
        for k in range(32):
            a = 2 * math.pi * (k + 0.25) / 32
            mb.beam(((RF - 0.4) * math.cos(a), (RF - 0.4) * math.sin(a), z - 0.6),
                    ((RF + 0.85) * math.cos(a), (RF + 0.85) * math.sin(a), z - 0.02), 0.05, 0.05, IRON)
    # Diagonal tie rods with bosses in every bay.
    for i in range(NC):
        a0, a1 = 2 * math.pi * i / NC, 2 * math.pi * (i + 1) / NC
        p0 = Vector((RF * math.cos(a0), RF * math.sin(a0), 0))
        p1 = Vector((RF * math.cos(a1), RF * math.sin(a1), 0))
        for zb, zt in ((1.8, tiers[0] - 1.2), (tiers[0] + 0.4, tiers[1] - 1.2), (tiers[1] + 0.4, tiers[2] - 1.2)):
            mb.beam(p0 + UP * zb, p1 + UP * zt, 0.05, 0.05, BLACK)
            mb.beam(p1 + UP * zb, p0 + UP * zt, 0.05, 0.05, BLACK)
            mid = (p0 + p1) / 2 + UP * ((zb + zt) / 2)
            mb.disc(mid + (p0 + p1).normalized() * 0.05, (p0 + p1), 0.12, 8, BLACK)
    # Stairs up the outside of the frame, at the front.
    a0 = -math.pi / 2 - 2 * math.pi / NC * 0.5
    tang = Vector((-math.sin(a0), math.cos(a0), 0))
    rad = Vector((math.cos(a0), math.sin(a0), 0))
    ud = tang if tang.cross(UP).dot(rad) > 0 else -tang
    stw = Wall.through(rad * (RF + 0.9) - ud * 3.0, ud, 6.0)
    fire_escape(mb, stw, 0.0, 6.0, [3.8, 7.0, tiers[0], 14.0, 17.5, tiers[1], 24.5, 27.8, tiers[2]], depth=1.2,
                ladder=False)
    for i in range(4):
        stw.box(mb, 0.3, 1.3, 0.2 * i, 0.2 * (i + 1), 1.2 + 0.3 * (4 - i), 1.2 + 0.3 * (5 - i), STONE)
    # Gas mains out of the base, with flanges and valve wheels.
    for x in (-3.0, 3.0):
        y0 = -(RB + 1.0)
        mb.tube((x, y0 + 0.3, 1.0), (x, y0 - 2.0, 1.0), 0.45, 16, BLACK)
        mb.tube((x, y0 - 2.0, 1.0), (x, y0 - 2.0, -0.2), 0.45, 16, BLACK)
        for yy in (y0 - 0.2, y0 - 1.0, y0 - 1.8):
            mb.tube((x, yy - 0.05, 1.0), (x, yy + 0.05, 1.0), 0.58, 16, BLACK, caps=True)
        mb.box((x, y0 - 1.0, 1.6), (0.5, 0.5, 0.7), BLACK)
        mb.tube((x, y0 - 1.0, 1.9), (x, y0 - 1.0, 2.6), 0.05, 6, BLACK)
        for k in range(12):
            a0_, a1_ = 2 * math.pi * k / 12, 2 * math.pi * (k + 1) / 12
            mb.beam((x + 0.4 * math.cos(a0_), y0 - 1.0 + 0.4 * math.sin(a0_), 2.6),
                    (x + 0.4 * math.cos(a1_), y0 - 1.0 + 0.4 * math.sin(a1_), 2.6), 0.04, 0.04, STEEL_RED)
        for k in range(3):
            a_ = math.pi * k / 3
            mb.beam((x - 0.4 * math.cos(a_), y0 - 1.0 - 0.4 * math.sin(a_), 2.6),
                    (x + 0.4 * math.cos(a_), y0 - 1.0 + 0.4 * math.sin(a_), 2.6), 0.03, 0.03, STEEL_RED)
    parts = {"": mb}

    def bell(top):
        """Riveted bell rising to `top`: lap seams, guide carriages, crown ribs, rail, manhole, rust runs."""
        b = MB()
        prof = [(RB, 3.0)]
        z = 3.0
        while z + 1.5 < top - 0.5:
            prof += [(RB, z + 1.46), (RB + 0.025, z + 1.46), (RB + 0.025, z + 1.5), (RB, z + 1.5)]
            z += 1.5
        prof += [(RB, top - 0.5), (RB + 0.14, top - 0.5), (RB + 0.14, top - 0.1)]
        b.lathe(0, 0, prof, 96, STEEL_GREY)
        crown = [(RB * (1 - k / 10), top - 0.1 + 1.8 * math.sin(k / 10 * math.pi / 2)) for k in range(11)]
        b.lathe(0, 0, crown, 96, STEEL_GREY)
        b.lathe(0, 0, [(RB + 0.16, top - 0.45), (RB + 0.16, top - 0.15)], 96, BLACK)
        for i in range(32):
            a = 2 * math.pi * i / 32
            rib = [(r * math.cos(a), r * math.sin(a), zz + 0.04) for r, zz in crown]
            for k in range(len(rib) - 2):
                b.beam(rib[k], rib[k + 1], 0.1, 0.08, IRON)
        for i in range(NC):
            a = 2 * math.pi * i / NC
            x, y = (RB + 0.4) * math.cos(a), (RB + 0.4) * math.sin(a)
            b.box((x, y, top - 0.6), (0.6, 0.6, 1.0), IRON)
            b.beam(((RB + 0.1) * math.cos(a), (RB + 0.1) * math.sin(a), top - 0.6),
                   ((RF - 0.4) * math.cos(a), (RF - 0.4) * math.sin(a), top - 0.6), 0.25, 0.25, IRON)
            b.lathe((RF - 0.45) * math.cos(a), (RF - 0.45) * math.sin(a), [(0.0, top - 0.9), (0.22, top - 0.9),
                                                                          (0.22, top - 0.3), (0.0, top - 0.3)], 10,
                    BLACK)
            for da in (-0.04, 0.04):
                b.beam(((RB + 0.06) * math.cos(a + da), (RB + 0.06) * math.sin(a + da), 3.4),
                       ((RB + 0.06) * math.cos(a + da), (RB + 0.06) * math.sin(a + da), top - 0.5), 0.12, 0.1, IRON)
        for i in range(48):
            a0_, a1_ = 2 * math.pi * i / 48, 2 * math.pi * (i + 1) / 48
            r = RB - 0.5
            railing(b, (r * math.cos(a0_), r * math.sin(a0_)), (r * math.cos(a1_), r * math.sin(a1_)), top, 1.0, 0.4)
        b.lathe(0, 0, [(0.7, top + 1.6), (0.7, top + 2.8), (0.95, top + 2.9), (0.0, top + 3.3)], 16, IRON)
        for k in range(10):
            a = 2 * math.pi * RNG.random()
            nrm = Vector((math.cos(a), math.sin(a), 0))
            side = UP.cross(nrm)
            p = nrm * (RB + 0.03)
            z1 = top - 0.6 - RNG.uniform(0, 3)
            hh = RNG.uniform(2.0, 5.0)
            b.poly([p - side * 0.5 + UP * (z1 - hh), p + side * 0.5 + UP * (z1 - hh), p + side * 0.5 + UP * z1,
                    p - side * 0.5 + UP * z1], DECAL, nrm, uvs=[(0.752, 0.502), (0.998, 0.502), (0.998, 0.998),
                                                               (0.752, 0.998)])
        return b

    parts["one_bell_full_w2"] = bell(27.0)
    parts["one_bell_half_w2"] = bell(18.0)
    parts["one_bell_low"] = bell(9.0)
    v = MB()
    vx, vy = -9.0, -14.0
    vw = rect_walls(2.6, 1.8, vx, vy)
    for nm, w in vw.items():
        ops = []
        if nm == "front":
            ops = [W(1.8, 3.4, 0.3, 2.7, kind="door", rise=0.4, depth=0.35, sill=False, lintel="arch_brick",
                     steps=2)]
        elif nm in ("left", "right"):
            ops = [W(1.2, 2.4, 1.1, 2.8, tile="steel", rise=0.3, lintel="arch_brick")]
        build_wall(v, w, 0.0, 3.6, ops, BRICK, soot=True)
    ring_box(v, 2.6, 1.8, 0.0, 0.4, 0.06, STONE, vx, vy)
    ring_box(v, 2.6, 1.8, 3.6, 3.85, 0.12, STONE, vx, vy)
    hip_roof(v, vx - 2.85, vx + 2.85, vy - 2.05, vy + 2.05, 3.85, 1.4)
    roof_chimney(v, vx + 1.5, vy + 0.6, 4.6, 1.2, 0.7, 0.6)
    wall_lamp(v, vw["front"], 1.2, 2.6)
    parts["opt_valve_house_p60"] = v
    # Iron palisade round the holder, open at the stairs and the mains, with gate piers and lamps.
    fe = MB()
    RFn = RF + 2.6
    n = 72
    for i in range(n):
        a0_, a1_ = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
        am = (a0_ + a1_) / 2
        if abs(math.sin(am) + 1.0) < 0.06 or -2.4 < am - 2 * math.pi < -1.9:
            continue
        p0 = (RFn * math.cos(a0_), RFn * math.sin(a0_))
        p1 = (RFn * math.cos(a1_), RFn * math.sin(a1_))
        if i % 6 == 0:
            fe.box((p0[0], p0[1], 0.15), (0.5, 0.5, 0.3), STONE)
        railing(fe, p0, p1, 0.3, 1.5, 0.13, finials=True)
    for sg in (-1, 1):
        a_ = -math.pi / 2 + sg * 0.19
        x, y = RFn * math.cos(a_), RFn * math.sin(a_)
        fe.box((x, y, 1.1), (0.7, 0.7, 2.2), BRICK_DARK)
        fe.box((x, y, 2.3), (0.85, 0.85, 0.2), STONE)
        fe.lathe(x, y, [(0.0, 2.4), (0.28, 2.45), (0.3, 2.7), (0.0, 2.95)], 10, STONE)
        lamp_post(fe, x + sg * 1.2, y - 0.6)
    for i in range(4):
        barrel(fe, -6.0 + i * 0.7, -(RF + 1.6))
    parts["opt_palisade_p70"] = fe
    return parts, dict(cam=(38.0, -64.0, 9.0), target=(0.0, 0.0, 14.0))


# ---- Warehouse ----------------------------------------------------------------
def build_warehouse():
    mb = MB()
    HX, HY = 19.0, 14.0
    FL = 3.5
    NF = 6
    H = NF * FL
    ws = rect_walls(HX, HY)
    loads = {}
    for side, w in ws.items():
        cs = bay_centres(w.L, 3.0, 1.0)
        ops = []
        mid = len(cs) // 2
        load = ({mid, mid - 1} if len(cs) % 2 == 0 else {mid}) if side in ("front", "back") else set()
        side_bays = {1, len(cs) - 2} if side in ("front", "back") else set()
        loads[side] = (cs, load, side_bays)
        for i, c in enumerate(cs):
            for k in range(NF):
                z = FL * k
                if i in side_bays:
                    if k == 0:
                        ops.append(W(c - 1.3, c + 1.3, 0.0, 3.2, kind="door", rise=0.4, depth=0.5, sill=False,
                                     lintel="arch_brick", style="cart"))
                    else:
                        ops.append(W(c - 0.72, c + 0.72, z + 1.0, z + 2.9, tile="small", rise=0.25,
                                     lintel="arch_brick", depth=0.45))
                elif i in load:
                    ops.append(W(c - 1.2, c + 1.2, 0.0 if k == 0 else z + 0.25, 3.0 if k == 0 else z + 2.95,
                                 kind="door", depth=0.5, sill=False, lintel="flat", style="cart"))
                elif k == 0:
                    ops.append(W(c - 0.72, c + 0.72, 0.9, 2.9, tile="steel", rise=0.25, lintel="arch_brick",
                                 depth=0.45))
                else:
                    ops.append(W(c - 0.72, c + 0.72, z + 1.0, z + 2.9, tile="small", rise=0.25, lintel="arch_brick",
                                 depth=0.45))
        build_wall(mb, w, 0.0, H + 1.5, ops, BRICK, soot=True)
        shutters(mb, w, ops, 0.45, 0.12)
        for i in load:
            c = cs[i]
            for k in range(1, NF):
                railing(mb, w.P(c - 1.15, 0, 0.08), w.P(c + 1.15, 0, 0.08), FL * k + 0.25, 1.0, 1.15)
        # Pilasters with tie plates (anchor plates of the floor beams) and rust runs.
        for c in [0.0, w.L] + [cs[i] + 1.5 for i in range(0, len(cs) - 1, 2)]:
            if any(abs(c - cs[i]) < 1.4 for i in load):
                continue
            w.box(mb, c - 0.36, c + 0.36, 0.0, H + 0.6, -0.01, 0.22, BRICK_DARK)
            w.box(mb, c - 0.42, c + 0.42, 0.0, 1.0, -0.01, 0.3, STONE)
            for k in range(1, NF):
                p = w.P(c, FL * k + 0.2, 0.24)
                mb.beam(p - UP * 0.38, p + UP * 0.38, 0.08, 0.04, BLACK)
                mb.beam(p - w.ud * 0.38, p + w.ud * 0.38, 0.08, 0.04, BLACK)
                mb.box(p + w.n * 0.03, (0.13, 0.13, 0.13), BLACK)
                decal(mb, w, c - 0.25, c + 0.25, FL * k - 1.2, FL * k + 0.1, 3, 0.25)
        for k in range(2, NF):
            dogtooth(mb, w, FL * k - 0.1, ops)
        for u in (0.9, w.L - 0.9):
            downpipe(mb, w, u, H + 1.0)
        if side == "right":
            decal(mb, w, 4.0, 14.0, 12.5, 19.0, 5, 0.02)
            fire_escape(mb, w, 17.5, 23.0, [FL * k + 0.25 for k in range(1, NF)])
        if side == "left":
            decal(mb, w, 2.0, 7.0, 0.0, 6.0, 2, 0.03)
    ring_box(mb, HX, HY, 0.0, 0.9, 0.12, STONE)
    ring_box(mb, HX, HY, FL - 0.2, FL + 0.05, 0.08, STONE)
    for (z, o) in ((H + 0.6, 0.06), (H + 0.8, 0.14), (H + 1.0, 0.24)):
        ring_box(mb, HX, HY, z, z + 0.2, o, BRICK_DARK)
    for side, w in ws.items():
        n = int(w.L / 0.7)
        for i in range(n):
            c = (i + 0.5) * w.L / n
            w.box(mb, c - 0.16, c + 0.16, H + 0.25, H + 0.6, 0.0, 0.14, BRICK_DARK)
            w.box(mb, c - 0.08, c + 0.08, H + 0.05, H + 0.25, 0.0, 0.07, BRICK_DARK)
    ring_box(mb, HX, HY, H + 1.5, H + 1.68, 0.1, STONE)
    mb.poly([(-HX, -HY, H + 1.2), (HX, -HY, H + 1.2), (HX, HY, H + 1.2), (-HX, HY, H + 1.2)], TAR, UP)
    # Stepped gable over the central bays of the front, with an oculus, and the lucam below it.
    w = ws["front"]
    cs, load, side_bays = loads["front"]
    cmid = (cs[min(load)] + cs[max(load)]) / 2
    gz0 = H + 1.68
    z = gz0
    for hw, hh in ((5.6, 1.4), (4.4, 1.4), (3.2, 1.4), (2.0, 1.3), (0.9, 1.2)):
        w.box(mb, cmid - hw, cmid + hw, z, z + hh, -0.4, 0.0, BRICK)
        w.box(mb, cmid - hw - 0.08, cmid - hw + 1.12 if hw > 1 else cmid + hw + 0.08, z + hh, z + hh + 0.16,
              -0.48, 0.08, STONE)
        if hw > 1:
            w.box(mb, cmid + hw - 1.12, cmid + hw + 0.08, z + hh, z + hh + 0.16, -0.48, 0.08, STONE)
        z += hh
    w.box(mb, cmid - 0.3, cmid + 0.3, z, z + 0.6, -0.4, 0.05, STONE)
    tp = w.P(cmid, 0, -0.18)
    mb.lathe(tp.x, tp.y, [(0.0, z + 0.6), (0.2, z + 0.7), (0.0, z + 1.3)], 8, STONE)
    oc = w.P(cmid, gz0 + 3.6, 0.02)
    mb.disc(oc, w.n, 0.9, 20, STONE, ring=0.25)
    mb.disc(oc - w.n * 0.1, w.n, 0.66, 20, WINDOW)
    for k in range(4):
        a = math.pi * k / 4
        d = w.ud * math.cos(a) * 0.65 + UP * math.sin(a) * 0.65
        mb.beam(oc - d - w.n * 0.06, oc + d - w.n * 0.06, 0.04, 0.04, BLACK)
    sign_board(mb, w, cmid - 4.6, cmid + 4.6, H - 3.35, H - 2.65, 0.06, 7)
    lw = 3.8
    lz0, lz1 = H - 2.5, H + 2.9
    w.box(mb, cmid - lw / 2, cmid + lw / 2, lz0, lz1, 0.0, 1.5, WOOD)
    w.box(mb, cmid - lw / 2 - 0.12, cmid + lw / 2 + 0.12, lz0 - 0.32, lz0, 0.0, 1.62, STONE)
    for dx in (-1.0, 1.0):
        uu = cmid + dx * (lw / 2 - 0.4)
        mb.beam(w.P(uu, lz0 - 1.6, 0.12), w.P(uu, lz0 - 0.32, 1.4), 0.12, 0.12, BLACK)
    fw = w.sub(cmid - lw / 2, lw, 1.5)
    build_wall(mb, fw, lz0, lz1, [W(0.8, lw - 0.8, lz0 + 0.3, lz1 - 0.7, kind="door", depth=0.2, sill=False,
                                    lintel=None, style="cart")], WOOD, grime=False)
    for u in (0.0, lw):
        fw.box(mb, u - 0.1, u + 0.1, lz0, lz1, 0.0, 0.1, WOOD)
    pa, pb, pc = fw.P(-0.25, lz1, 0.18), fw.P(lw + 0.25, lz1, 0.18), fw.P(lw / 2, lz1 + 1.6, 0.18)
    mb.poly([pa, pb, pc], WOOD, w.n)
    bk = -w.n * 1.8
    slates(mb, pa + bk, pa, pc, pc + bk, -w.ud + UP, row=0.22)
    slates(mb, pb, pb + bk, pc + bk, pc, w.ud + UP, row=0.22)
    mb.poly([pa, pb, pb + bk, pa + bk], WOOD, -UP)
    for p0, p1 in ((pa, pc), (pc, pb)):
        mb.beam(p0 + w.n * 0.05, p1 + w.n * 0.05, 0.06, 0.22, WOOD)
    hb0, hb1 = fw.P(lw / 2, lz1 + 0.55, 0.0), fw.P(lw / 2, lz1 + 0.55, 1.3)
    mb.beam(hb0, hb1, 0.25, 0.3, IRON)
    mb.disc(hb1 - w.n * 0.1 - UP * 0.35 + w.ud * 0.03, w.ud, 0.25, 12, BLACK)
    mb.disc(hb1 - w.n * 0.1 - UP * 0.35 - w.ud * 0.03, -w.ud, 0.25, 12, BLACK)
    mb.tube(hb1 - w.n * 0.1 - UP * 0.6, hb1 - w.n * 0.1 - UP * 6.0, 0.03, 6, BLACK)
    # Iron hoist beams with pulleys and chains over the side loading bays.
    for side in ("front", "back"):
        w = ws[side]
        cs, load, side_bays = loads[side]
        for i in sorted(side_bays):
            c = cs[i]
            p0, p1 = w.P(c, H - 0.4, -0.2), w.P(c, H - 0.4, 1.9)
            mb.beam(p0, p1, 0.22, 0.32, IRON)
            mb.beam(w.P(c, H - 1.6, 0.0), w.P(c, H - 0.56, 1.3), 0.12, 0.12, IRON)
            for s in (1, -1):
                mb.disc(p1 - UP * 0.4 - w.n * 0.15 + w.ud * 0.06 * s, w.ud * s, 0.2, 12, BLACK)
            mb.tube(p1 - UP * 0.55 - w.n * 0.15, p1 - UP * 8.0 - w.n * 0.15, 0.03, 6, BLACK)
            mb.box(p1 - UP * 8.1 - w.n * 0.15, (0.16, 0.16, 0.25), BLACK)
            if side == "front" and i == min(side_bays):
                q = p1 - w.n * 0.15
                crate(mb, q.x, q.y, H - 9.4, 0.9)
                for s in (-1, 1):
                    mb.beam(p1 - UP * 8.2 - w.n * 0.15, q + w.ud * 0.4 * s + UP * (H - 8.5 - q.z), 0.02, 0.02,
                            BLACK)
        if side == "back":
            cmb = (cs[min(load)] + cs[max(load)]) / 2
            p0, p1 = w.P(cmb, H - 0.4, -0.2), w.P(cmb, H - 0.4, 1.9)
            mb.beam(p0, p1, 0.22, 0.32, IRON)
            mb.tube(p1 - UP * 0.5, p1 - UP * 5.0, 0.03, 6, BLACK)
    # Roof: skylights, ventilators, chimney stack.
    for x in (-10.0, 0.0, 10.0):
        skylight(mb, x - 2.5, x + 2.5, 3.0, 7.0, H + 1.2)
    for x in (-14.0, 14.0):
        ventilator(mb, x, -6.0, H + 1.2, 0.45, 1.2)
    roof_chimney(mb, -15.0, 10.0, H + 2.4, 1.8, 1.4, 0.7)
    parts = {"": mb}
    t = MB()
    tx, ty, tz = 12.0, 8.0, H + 1.2
    t.box_mm(tx - 2.4, tx + 2.4, ty - 2.4, ty + 2.4, tz, tz + 2.2, BRICK)
    t.box_mm(tx - 2.6, tx + 2.6, ty - 2.6, ty + 2.6, tz + 2.2, tz + 4.6, STEEL_RED)
    for z in (tz + 2.2, tz + 3.4, tz + 4.6):
        t.box_mm(tx - 2.65, tx + 2.65, ty - 2.65, ty + 2.65, z - 0.06, z + 0.06, BLACK)
    railing(t, (tx - 2.6, ty - 2.6), (tx + 2.6, ty - 2.6), tz + 4.6, 0.9, 0.3)
    for z in np.arange(tz + 0.3, tz + 4.6, 0.3):
        t.beam((tx - 0.2, ty - 2.7, z), (tx + 0.2, ty - 2.7, z), 0.025, 0.025, BLACK)
    parts["opt_roof_tank_p50"] = t
    s = MB()
    for x in (-9.0, -3.0):
        s.beam((x, HY - 1.0, H + 1.2), (x, HY - 1.0, H + 5.4), 0.2, 0.2, IRON)
        s.beam((x, HY - 1.0, H + 4.0), (x, HY - 3.5, H + 1.2), 0.15, 0.15, IRON)
    s.box_mm(-10.5, -1.5, HY - 1.2, HY - 1.05, H + 2.6, H + 5.2, STEEL_GREY)
    sign_board(s, Wall(-1.5, HY - 1.04, (-1, 0), 9.0), 0.3, 8.7, 2.8 + H, 5.0 + H, 0.0, 7, False)
    parts["opt_roof_sign_p40"] = s
    y = MB()
    w = ws["front"]
    cs, load, side_bays = loads["front"]
    for i in sorted(side_bays):
        c = cs[i]
        for j in range(4):
            p = w.P(c - 1.6 + j * 0.75, 0, 0.55)
            barrel(y, p.x, p.y)
        p = w.P(c + 1.8, 0, 0.6)
        for j in range(3):
            crate(y, p.x + j * 0.85, p.y, 0.0, 0.8)
        crate(y, p.x + 0.4, p.y, 0.8, 0.8)
        for j in range(4):
            sack(y, p.x + 3.0 + j * 0.5, p.y - 0.1, 0.0)
    p = w.P(cmid + 3.8, 0, 3.2)
    cart(y, p.x, p.y, True)
    for u in (3.0, w.L - 3.0):
        p = w.P(u, 0, 0.5)
        bollard(y, p.x, p.y)
    p = w.P(cmid - 3.5, 0, 1.4)
    handcart(y, p.x, p.y, True)
    wall_lamp(y, w, cmid - 2.2, 3.6)
    wall_lamp(y, w, cmid + 2.2, 3.6)
    parts["opt_yard_p80"] = y
    return parts, dict(cam=(34.0, -54.0, 7.0), target=(0.0, 0.0, 11.5))


# ---- Office tower ----------------------------------------------------------------
def build_office():
    mb = MB()
    HX, HY = 14.0, 13.0
    FL = 3.5
    NF = 15
    BASE = 2
    ATT = NF - 1
    H = NF * FL
    ws = rect_walls(HX, HY)
    for side, w in ws.items():
        cs = bay_centres(w.L, 3.0, 1.0)
        ops = []
        for i, c in enumerate(cs):
            for k in range(NF):
                z = FL * k
                if k == 0:
                    if side == "front" and abs(c - w.L / 2) < 2.0:
                        continue
                    if side in ("front", "right"):
                        ops.append(W(c - 1.2, c + 1.2, 0.45, 3.25, kind="shop", depth=0.45, sill=False, lintel=None))
                    else:
                        ops.append(W(c - 0.9, c + 0.9, 0.9, 3.1, tile="chicago", depth=0.45, lintel="flat"))
                elif k == 1:
                    ops.append(W(c - 0.92, c + 0.92, z + 0.6, z + 3.0, tile="small", rise=0.92, depth=0.45,
                                 lintel="arch_stone"))
                elif k == ATT:
                    ops.append(W(c - 0.8, c + 0.8, z + 0.6, z + 2.9, tile="sash", rise=0.8, depth=0.35,
                                 lintel=None, sill=False))
                elif side == "back":
                    ops.append(W(c - 0.75, c + 0.75, z + 0.9, z + 2.9, tile="sash", depth=0.35, lintel="brick"))
                else:
                    ops.append(W(c - 1.2, c + 1.2, z + 0.75, z + 3.05, tile="chicago", depth=0.35, sill=False,
                                 lintel=None, streak=False))
        if side == "front":
            m = w.L / 2
            ops = [o for o in ops if not (o["u0"] < m + 2.1 and o["u1"] > m - 2.1 and o["z0"] < 6.6)]
            ops.append(W(m - 2.1, m + 2.1, 0.48, 6.2, kind="door", rise=2.1, depth=1.0, sill=False,
                         lintel="arch_stone", style="glazed", steps=3))
        mat = BRICK if side == "back" else TERRA
        lo = [o for o in ops if o["z0"] < BASE * FL]
        hi = [o for o in ops if o["z0"] >= BASE * FL]
        build_wall(mb, w, 0.0, BASE * FL, lo, STONE)
        rustication(mb, w, 0.6, BASE * FL - 0.2, lo, 0.7, STONE, 0.06)
        build_wall(mb, w, BASE * FL, H, hi, mat, grime=False, soot=True)
        if side == "back":
            fire_escape(mb, w, 9.5, 18.5, [FL * k + 0.8 for k in range(BASE, ATT + 1)])
            for u in (0.6, w.L - 0.6):
                downpipe(mb, w, u, H + 0.5)
            continue
        # Terracotta piers (wide and slender), capitals, spandrel panels with rosettes.
        for i in range(len(cs) + 1):
            c = cs[0] - 1.5 + 3.0 * i
            wide = (i % 2 == 0)
            hw = 0.55 if wide else 0.22
            pr = 0.34 if wide else 0.17
            w.box(mb, c - hw, c + hw, BASE * FL + 0.55, ATT * FL, 0.0, pr, TERRA)
            w.box(mb, c - hw - 0.08, c + hw + 0.08, BASE * FL + 0.55, BASE * FL + 1.1, 0.0, pr + 0.08, TERRA)
            if wide:
                w.box(mb, c - hw - 0.12, c + hw + 0.12, ATT * FL - 0.7, ATT * FL - 0.5, 0.0, pr + 0.12, TERRA)
                w.box(mb, c - hw - 0.18, c + hw + 0.18, ATT * FL - 0.5, ATT * FL + 0.1, 0.0, pr + 0.16, TERRA)
                for z in np.arange(BASE * FL + 1.5, ATT * FL - 1.0, 1.75):
                    w.box(mb, c - 0.12, c + 0.12, z, z + 0.9, pr, pr + 0.05, TERRA)
        for i, c in enumerate(cs):
            for k in range(BASE, ATT):
                z = FL * k
                w.box(mb, c - 1.05, c + 1.05, z + 0.08, z + 0.62, 0.0, 0.06, TERRA)
                w.box(mb, c - 0.95, c + 0.95, z + 0.16, z + 0.54, 0.06, 0.09, TERRA)
                for dx in (-0.55, 0.0, 0.55):
                    mb.disc(w.P(c + dx, z + 0.35, 0.1), w.n, 0.13, 8, TERRA)
                    w.box(mb, c + dx - 0.06, c + dx + 0.06, z + 0.29, z + 0.41, 0.09, 0.14, TERRA)
                w.box(mb, c - 1.15, c + 1.15, z + 0.66, z + 0.75, 0.0, 0.12, TERRA)
    ring_box(mb, HX, HY, 0.0, 0.6, 0.16, STONE)
    ring_box(mb, HX, HY, BASE * FL - 0.1, BASE * FL + 0.4, 0.24, STONE)
    ring_box(mb, HX, HY, BASE * FL + 0.4, BASE * FL + 0.55, 0.12, STONE)
    quoins(mb, HX, HY, 0.6, BASE * FL - 0.1, STONE, h=0.7, long=1.1, short=0.6)
    ring_box(mb, HX, HY, ATT * FL + 0.1, ATT * FL + 0.45, 0.2, TERRA)
    zc = cornice(mb, HX, HY, H - 0.2, 1.5, TERRA, dentils=True, brackets=1.5)
    mb.poly([(-HX, -HY, zc - 0.4), (HX, -HY, zc - 0.4), (HX, HY, zc - 0.4), (-HX, HY, zc - 0.4)], TAR, UP)
    t = 0.35
    for (x0, x1, y0, y1) in ((-HX, HX, -HY, -HY + t), (-HX, HX, HY - t, HY), (-HX, -HX + t, -HY, HY),
                             (HX - t, HX, -HY, HY)):
        mb.box_mm(x0, x1, y0, y1, zc - 0.4, zc + 0.9, TERRA)
    ring_box(mb, HX, HY, zc + 0.9, zc + 1.05, 0.05, STONE)
    # Entrance: columns, entablature, bronze canopy and a gilt name board, lamp standards.
    w = ws["front"]
    m = w.L / 2
    for dx in (-2.7, 2.7):
        p = w.P(m + dx, 0, 0.55)
        mb.box((p.x, p.y, 0.3), (0.9, 0.9, 0.6), STONE)
        mb.lathe(p.x, p.y, [(0.38, 0.6), (0.38, 0.75), (0.32, 0.85), (0.3, 5.6), (0.38, 5.75), (0.42, 5.95)], 16,
                 STONE)
        mb.box((p.x, p.y, 6.1), (0.95, 0.95, 0.3), STONE)
    w.box(mb, m - 3.3, m + 3.3, 6.25, 6.9, 0.0, 1.05, STONE)
    w.box(mb, m - 3.4, m + 3.4, 6.9, 7.05, 0.0, 1.15, STONE)
    w.box(mb, m - 2.5, m + 2.5, 4.55, 4.75, 0.6, 2.4, BRONZE)
    w.box(mb, m - 2.5, m + 2.5, 4.75, 4.95, 2.3, 2.4, BRONZE)
    for dx in (-2.3, 2.3):
        mb.beam(w.P(m + dx, 6.0, 0.6), w.P(m + dx, 4.75, 2.3), 0.05, 0.05, BRONZE)
    sign_board(mb, w, m - 2.3, m + 2.3, 6.35, 6.8, 1.07, 6, False)
    for dx in (-3.6, 3.6):
        p = w.P(m + dx, 0, 1.6)
        lamp_post(mb, p.x, p.y, 3.2)
    for u in (0.6, ws["left"].L - 0.6):
        downpipe(mb, ws["left"], u, BASE * FL)
    hanging_sign(mb, ws["right"], 1.2, 9.0, 6)
    # Roof: lift house, chimneys, skylight.
    mb.box_mm(-4.0, 1.0, 3.0, 8.0, zc - 0.4, zc + 3.4, BRICK)
    for nm, ww in rect_walls(2.5, 2.5, -1.5, 5.5).items():
        if nm in ("front", "right"):
            glazing(mb, ww, 1.6, 3.4, zc + 1.0, zc + 2.6, 0.02, "steel")
    mb.box_mm(-4.2, 1.2, 2.8, 8.2, zc + 3.4, zc + 3.65, STONE)
    roof_chimney(mb, 8.0, 9.0, zc + 1.0, 2.2, 1.8, 0.8)
    roof_chimney(mb, -9.0, 9.0, zc + 1.0, 2.2, 1.8, 0.8)
    skylight(mb, 4.0, 9.0, -6.0, -2.0, zc - 0.4)
    parts = {"": mb}
    cu = MB()
    cz = zc - 0.4
    cu.box_mm(-3.0, 3.0, -3.0, 3.0, cz, cz + 0.6, TERRA)
    for nm, ww in rect_walls(3.0, 3.0).items():
        build_wall(cu, ww, cz + 0.6, cz + 3.8, [W(2.2, 3.8, cz + 1.0, cz + 3.1, tile="sash", rise=0.8, depth=0.3,
                                                  lintel="arch_stone")], TERRA, grime=False)
        for u in (0.3, 5.7):
            ww.box(cu, u - 0.3, u + 0.3, cz + 0.6, cz + 3.8, 0.0, 0.2, TERRA)
    ring_box(cu, 3.0, 3.0, cz + 3.8, cz + 4.1, 0.2, TERRA)
    ring_box(cu, 3.0, 3.0, cz + 4.1, cz + 4.35, 0.35, TERRA)
    prof = [(3.0 * math.cos(k / 14 * math.pi / 2), cz + 4.35 + 3.2 * math.sin(k / 14 * math.pi / 2)) for k in range(15)]
    cu.lathe(0, 0, prof, 40, COPPER)
    for k in range(16):
        a = 2 * math.pi * k / 16
        rib = [(r * 1.02 * math.cos(a), r * 1.02 * math.sin(a), z) for r, z in prof]
        for i in range(len(rib) - 3):
            cu.beam(rib[i], rib[i + 1], 0.1, 0.08, COPPER)
    cu.lathe(0, 0, [(0.6, cz + 7.4), (0.6, cz + 8.2), (0.75, cz + 8.3), (0.0, cz + 8.9)], 12, COPPER)
    flag(cu, (0, 0, cz + 8.9), 3.0)
    parts["one_crown_cupola_w2"] = cu
    wt = MB()
    tx, ty = 5.0, 5.0
    for sx in (-1, 1):
        for sy in (-1, 1):
            wt.beam((tx + sx * 1.8, ty + sy * 1.8, cz), (tx + sx * 1.6, ty + sy * 1.6, cz + 3.0), 0.2, 0.2, IRON)
    for (ax, ay), (bx, by) in (((-1, -1), (1, -1)), ((1, -1), (1, 1)), ((1, 1), (-1, 1)), ((-1, 1), (-1, -1))):
        wt.beam((tx + ax * 1.75, ty + ay * 1.75, cz + 0.2), (tx + bx * 1.65, ty + by * 1.65, cz + 2.8), 0.05, 0.05,
                BLACK)
    wt.box_mm(tx - 2.0, tx + 2.0, ty - 2.0, ty + 2.0, cz + 3.0, cz + 3.25, IRON)
    wt.lathe(tx, ty, [(1.85, cz + 3.25), (1.75, cz + 6.4), (2.0, cz + 6.4), (0.0, cz + 7.6)], 24, WOOD_RAW)
    for z in (cz + 3.6, cz + 4.2, cz + 4.8, cz + 5.4, cz + 6.0):
        r = 1.85 - (z - cz - 3.25) * 0.032 + 0.01
        wt.lathe(tx, ty, [(r, z), (r, z + 0.06)], 24, BLACK)
    flag(wt, (-8.0, -9.0, cz), 6.0)
    parts["one_crown_tank"] = wt
    aw = MB()
    for side in ("front", "right"):
        w = ws[side]
        for c in bay_centres(w.L, 3.0, 1.0):
            if side == "front" and abs(c - w.L / 2) < 2.0:
                continue
            p0, p1 = w.P(c - 1.25, 3.45, 0.1), w.P(c + 1.25, 3.45, 0.1)
            q0, q1 = w.P(c - 1.25, 2.75, 1.3), w.P(c + 1.25, 2.75, 1.3)
            aw.poly([p0, p1, q1, q0], CANVAS, w.n + UP)
            aw.poly([q0, q1, q1 - UP * 0.22, q0 - UP * 0.22], CANVAS, w.n)
            aw.beam(q0, q1, 0.035, 0.035, BLACK)
    parts["opt_awnings_p60"] = aw
    return parts, dict(cam=(48.0, -86.0, 8.0), target=(0.0, 0.0, 28.0))


BUILDINGS = {
    "industrial_factory": build_factory,
    "industrial_apartment": build_apartment,
    "industrial_station": build_station,
    "industrial_gasometer": build_gasometer,
    "industrial_warehouse": build_warehouse,
    "industrial_office": build_office,
}


# =============================================================================
# 5. EXPORT AND PREVIEW
# =============================================================================
def to_object(name, mb, mats):
    mesh = bpy.data.meshes.new(name + "_mesh")
    mb.bm.to_mesh(mesh)
    mb.bm.free()
    for m in mats:
        mesh.materials.append(m)
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj


def render_preview(path, cam_loc, target):
    scene = bpy.context.scene
    scene.render.engine = "BLENDER_EEVEE"
    scene.render.resolution_x = 1280
    scene.render.resolution_y = 960
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "AgX"
    scene.view_settings.exposure = -1.2
    try:
        scene.eevee.taa_render_samples = 32
    except AttributeError:
        pass
    world = bpy.data.worlds.new("preview_sky")
    scene.world = world
    nt = world.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputWorld")
    bg = nt.nodes.new("ShaderNodeBackground")
    sky = nt.nodes.new("ShaderNodeTexSky")
    sky.sky_type = "MULTIPLE_SCATTERING"
    sky.sun_disc = False
    sky.sun_elevation = math.radians(32)
    sky.sun_rotation = math.radians(210)
    bg.inputs["Strength"].default_value = 0.5
    nt.links.new(sky.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])
    sun_d = bpy.data.lights.new("preview_sun", "SUN")
    sun_d.energy = 4.0
    sun_d.angle = math.radians(1.0)
    sun = bpy.data.objects.new("preview_sun", sun_d)
    sun.rotation_euler = (math.radians(55), 0.0, math.radians(-35))
    scene.collection.objects.link(sun)
    bpy.ops.mesh.primitive_plane_add(size=400.0, location=(0.0, 0.0, -0.01))
    ground = bpy.context.active_object
    ground.name = "preview_ground"
    ground.data.materials.append(mat_simple("preview_ground", (0.42, 0.41, 0.39), roughness=0.85))
    cam_d = bpy.data.cameras.new("preview_cam")
    cam_d.lens = 32.0
    cam_d.clip_end = 1000.0
    cam = bpy.data.objects.new("preview_cam", cam_d)
    scene.collection.objects.link(cam)
    scene.camera = cam
    cam.location = Vector(cam_loc)
    cam.rotation_euler = (Vector(target) - cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


def build_one(name, out_dir, tex_dir, preview=True):
    global RNG
    RNG = random.Random(sum(ord(ch) for ch in name) * 7919)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mats = create_materials(tex_dir)
    parts, view = BUILDINGS[name]()
    root = None
    objs = []
    tris = 0
    for pname, mb in parts.items():
        tris += sum(len(f.verts) - 2 for f in mb.bm.faces)
        obj = to_object(name if pname == "" else pname, mb, mats)
        objs.append(obj)
        if pname == "":
            root = obj
    for o in objs:
        if o is not root:
            o.parent = root
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = root
    # glTF with its own .bin; the textures stay in the shared folder, named by relative URIs.
    path = os.path.join(out_dir, name + ".gltf")
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLTF_SEPARATE", export_texture_dir=TEX_DIR_NAME,
                              use_selection=True, export_yup=True, export_apply=True, export_image_format="AUTO",
                              export_extras=False, export_animations=False)
    print(f"BUILT {name}: {tris} triangles (all parts) -> {path}")
    if preview:
        render_preview(os.path.join(out_dir, "preview_" + name + ".png"), view["cam"], view["target"])


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if not argv:
        print("usage: blender -b --python build_industrial_buildings.py -- OUT_DIR [name ...] [--no-preview]")
        return
    out_dir = os.path.abspath(argv[0])
    preview = "--no-preview" not in argv
    names = [a for a in argv[1:] if not a.startswith("--")] or list(BUILDINGS)
    os.makedirs(out_dir, exist_ok=True)
    tex_dir = os.path.join(out_dir, TEX_DIR_NAME)
    if not os.path.exists(os.path.join(tex_dir, "decal_albedo.png")):
        generate_textures(tex_dir)
    for n in names:
        build_one(n if n.startswith("industrial_") else "industrial_" + n, out_dir, tex_dir, preview)


if __name__ == "__main__":
    main()
