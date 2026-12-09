#!/usr/bin/env python3
"""Downloads the trees, shrubs and rocks of the sites and converts them for the game: assets/props.

Every model comes from Poly Haven (polyhaven.com), whose assets are all released as CC0 1.0 (public
domain). The script asks Poly Haven's API (api.polyhaven.com) for the files of each model at 1K
(glTF, its colour map, and the alpha mask of the leaves), checks them against the MD5 the API gives,
then runs Blender headless (tools/props_blender.py) to read the glTF, decimate it into LODs and write
the triangles; the pictures are written as QOI. Output, read by src/render/prop_models.cpp:

  <name>.wxm             the model: its parts (bark or leaves), and per LOD the vertices and triangles
  <name>_<part>.qoi      colour (sRGB) and, for leaves, the alpha mask

The game runs without these files: it then draws the trees it builds from code.
Needs Python 3 with numpy and Pillow, and Blender 3.6 or newer (no add-on beyond the bundled glTF one).

    python3 tools/fetch_props.py                       # downloads into assets/props-src, writes assets/props
    python3 tools/fetch_props.py --downloads DIR --out DIR --blender /usr/bin/blender
"""
import argparse
import hashlib
import json
import multiprocessing
import os
import struct
import subprocess
import sys
import urllib.request

import numpy as np
from PIL import Image

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_figures import qoi_encode  # noqa: E402

API = "https://api.polyhaven.com/files/{id}"
PAGE = "https://polyhaven.com/a/{id}"
RES = "1k"

# Name used by the game, Poly Haven asset, kind, height the game wants (metres; 0 keeps the model's own),
# triangles of each LOD (the leaves keep the same share of them as in the model).
PROPS = [
    ("tree_broad", "island_tree_02", "tree", 0.0, (400000, 90000, 18000)),
    ("tree_oak", "island_tree_01", "tree", 0.0, (400000, 90000, 18000)),
    ("tree_slim", "tree_small_02", "tree", 0.0, (350000, 80000, 16000)),
    ("tree_quiver", "quiver_tree_02", "tree", 0.0, (40000, 12000, 3000)),
    ("shrub_bush", "searsia_burchellii", "shrub", 0.0, (30000, 9000, 2000)),
    ("shrub_rooibos", "wild_rooibos_bush", "shrub", 0.0, (30000, 9000, 2000)),
    ("rock_a", "rock_07", "rock", 0.0, (8000, 2500, 600)),
    ("rock_b", "namaqualand_boulder_04", "rock", 0.0, (8000, 2500, 600)),
]
# Maps that hold the alpha of the leaves, by the names Poly Haven gives them.
ALPHA_MAPS = ("leaves_alpha", "Alpha", "Mask", "alpha")


def fetch(url, path, md5):
    if os.path.exists(path) and (not md5 or hashlib.md5(open(path, "rb").read()).hexdigest() == md5):
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-fetch-props"})
    with urllib.request.urlopen(req, timeout=120) as r:
        data = r.read()
    if md5 and hashlib.md5(data).hexdigest() != md5:
        raise RuntimeError(f"{url}: checksum differs")
    with open(path + ".part", "wb") as f:
        f.write(data)
    os.replace(path + ".part", path)


def download(job):
    asset, root = job
    folder = os.path.join(root, asset)
    req = urllib.request.Request(API.format(id=asset), headers={"User-Agent": "wormhole-xtrem-fetch-props"})
    with urllib.request.urlopen(req, timeout=60) as r:
        files = json.load(r)
    gltf = files["gltf"][RES]["gltf"]
    fetch(gltf["url"], os.path.join(folder, os.path.basename(gltf["url"])), gltf.get("md5"))
    for rel, entry in gltf["include"].items():
        fetch(entry["url"], os.path.join(folder, rel), entry.get("md5"))
    for key in ALPHA_MAPS:
        if key in files and RES in files[key]:
            entry = files[key][RES]["png"]
            fetch(entry["url"], os.path.join(folder, "textures", os.path.basename(entry["url"])), entry.get("md5"))
    return asset


def islands(idx, nverts):
    """The connected pieces of a triangle list: a label per triangle."""
    label = np.arange(nverts)
    tri = idx.reshape(-1, 3)
    while True:
        low = label[tri].min(1)
        new = label.copy()
        for k in range(3):
            np.minimum.at(new, tri[:, k], low)
        new = new[new]
        if np.array_equal(new, label):
            return label[tri[:, 0]]
        label = new


def thin_leaves(pos, nrm, uv, idx, share, rng):
    """Keeps about `share` of the leaf cards, each one grown so that the crown stays as full."""
    if share >= 0.97:
        return pos, nrm, uv, idx
    tri = idx.reshape(-1, 3)
    piece = islands(idx, len(pos))
    pieces, first = np.unique(piece, return_inverse=True)
    keep_piece = rng.random(len(pieces)) < share
    keep = keep_piece[first]
    tri = tri[keep]
    used, inverse = np.unique(tri.reshape(-1), return_inverse=True)
    # Grow each kept card about its middle.
    vpiece = np.zeros(len(pos), np.int64)
    vpiece[tri.reshape(-1)] = first[keep].repeat(3)
    p = pos[used]
    owner = vpiece[used]
    centre = np.zeros((len(pieces), 3))
    count = np.zeros(len(pieces))
    np.add.at(centre, owner, p)
    np.add.at(count, owner, 1)
    centre = centre[owner] / np.maximum(count[owner], 1)[:, None]
    grow = min(share ** -0.42, 3.4)
    p = centre + (p - centre) * grow
    return p.astype(np.float32), nrm[used], uv[used], inverse.astype(np.uint32)


def write_picture(path, colour, alpha, size):
    img = Image.open(colour).convert("RGB")
    if img.size[0] > size:
        img = img.resize((size, size), Image.LANCZOS)
    rgba = np.dstack([np.asarray(img), np.full(img.size[::-1], 255, np.uint8)])
    if alpha:
        a = Image.open(alpha).convert("L").resize(img.size, Image.LANCZOS)
        rgba[:, :, 3] = np.asarray(a)
        # Under the cut-out the colour bleeds out from the leaves, so that filtering does not darken their edges.
        solid = rgba[:, :, 3] > 127
        if solid.any():
            mean = rgba[solid][:, :3].mean(0)
            rgba[~solid, :3] = (rgba[~solid, :3] * 0.3 + mean * 0.7).astype(np.uint8)
    with open(path, "wb") as f:
        f.write(qoi_encode(rgba))


def write_model(path, parts, lods, height_wanted):
    """parts: [(leaf, picture)], lods: [[(pos, nrm, uv, idx) per part]]."""
    # Stand the model on y = 0 with the foot of its trunk (or its middle) on x = z = 0: the variants of a
    # file are laid out side by side.
    allpos = np.concatenate([lods[0][i][0] for i in range(len(parts))])
    low = allpos[:, 1].min()
    foot = allpos[allpos[:, 1] < low + 0.04 * (allpos[:, 1].max() - low)]
    shift = np.array([foot[:, 0].mean(), low, foot[:, 2].mean()], np.float32)
    lods = [[(pos - shift, nrm, uv, idx) for pos, nrm, uv, idx in lod] for lod in lods]
    allpos = allpos - shift
    lo, hi = allpos.min(0), allpos.max(0)
    with open(path, "wb") as f:
        f.write(b"WXM1" + struct.pack("<II", len(parts), len(lods)) + struct.pack("<6f", *lo, *hi))
        for leaf, picture in parts:
            name = picture.encode()
            f.write(struct.pack("<II", 1 if leaf else 0, len(name)) + name)
        for lod in lods:
            for pos, nrm, uv, idx in lod:
                n = np.clip(np.round(nrm / np.maximum(np.linalg.norm(nrm, axis=1, keepdims=True), 1e-9) * 127), -127, 127).astype(np.int8)
                n = np.concatenate([n, np.zeros((len(n), 1), np.int8)], 1)
                v = np.zeros(len(pos), dtype=[("p", "<f4", 3), ("n", "i1", 4), ("t", "<f2", 2)])
                v["p"], v["n"], v["t"] = pos, n, uv
                f.write(struct.pack("<II", len(pos), len(idx)))
                f.write(v.tobytes())
                f.write(idx.astype("<u4").tobytes())


def convert(job):
    name, asset, kind, targets, root, out, blender, scratch = job
    folder = os.path.join(root, asset)
    gltf = os.path.join(folder, f"{asset}_{RES}.gltf")
    npz = os.path.join(scratch, f"{asset}.npz")
    subprocess.run([blender, "-b", "--factory-startup", "--python", os.path.join(os.path.dirname(os.path.abspath(__file__)), "props_blender.py"), "--",
                    gltf, npz, ",".join(str(t) for t in targets)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    d = np.load(npz)
    textures = os.path.join(folder, "textures")
    alphas = sorted(f for f in os.listdir(textures) if f.endswith(".png") and ("alpha" in f or "mask" in f))
    objects = sorted({k.split("|")[0] for k in d.files if k.endswith("|ratios")})
    # The variants of a model: its largest objects.
    size = {o: sum(len(d[k]) for k in d.files if k.startswith(o + "|") and k.endswith("|0|idx")) for o in objects}
    objects = [o for o in sorted(objects, key=lambda o: -size[o]) if size[o] >= 0.4 * max(size.values())][:2]
    written = []
    rng = np.random.default_rng(7)
    for v, obj in enumerate(objects):
        ratios = d[f"{obj}|ratios"]
        mats = sorted({k.split("|")[1] for k in d.files if k.startswith(obj + "|") and k.endswith("|leaf")})
        parts, lods = [], [[] for _ in ratios]
        for m in mats:
            leaf = bool(d[f"{obj}|{m}|leaf"][0]) and kind != "rock"
            colour = str(d[f"image|{m}|Base Color"]) if f"image|{m}|Base Color" in d.files else ""
            alpha = None
            if leaf:
                own = [a for a in alphas if "leaves" in a] if "leav" in m else [a for a in alphas if "alpha" in a] or alphas
                alpha = os.path.join(textures, (own or alphas)[0]) if (own or alphas) else None
                leaf = alpha is not None
            picture = f"{name}_{m.replace(asset, '').strip('_') or 'main'}.qoi"
            if not os.path.exists(os.path.join(out, picture)) and colour:
                write_picture(os.path.join(out, picture), os.path.join(textures, colour), alpha, 1024 if kind == "tree" else 512)
            parts.append((leaf, picture))
            for lod, ratio in enumerate(ratios):
                if leaf:
                    arrays = tuple(d[f"{obj}|{m}|0|{n}"] for n in ("pos", "nrm", "uv", "idx"))
                    lods[lod].append(thin_leaves(*arrays, float(ratio), rng))
                else:
                    lods[lod].append(tuple(d[f"{obj}|{m}|{lod}|{n}"] for n in ("pos", "nrm", "uv", "idx")))
        file = f"{name}_{v}.wxm"
        write_model(os.path.join(out, file), parts, lods, 0)
        written.append((file, [sum(len(p[3]) // 3 for p in lod) for lod in lods]))
    return name, kind, asset, written


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap.add_argument("--downloads", default=os.path.join(here, "assets", "props-src"))
    ap.add_argument("--out", default=os.path.join(here, "assets", "props"))
    ap.add_argument("--blender", default="blender")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--download-only", action="store_true")
    args = ap.parse_args()
    assets = sorted({p[1] for p in PROPS})
    with multiprocessing.Pool(args.jobs) as pool:
        for name in pool.imap_unordered(download, [(a, args.downloads) for a in assets]):
            print("downloaded", name, flush=True)
    if args.download_only:
        return
    os.makedirs(args.out, exist_ok=True)
    scratch = os.path.join(args.downloads, "converted")
    os.makedirs(scratch, exist_ok=True)
    jobs = [(name, asset, kind, tris, args.downloads, args.out, args.blender, scratch) for name, asset, kind, _, tris in PROPS]
    lines = []
    with multiprocessing.Pool(max(1, args.jobs // 2)) as pool:
        for name, kind, asset, written in pool.imap(convert, jobs):
            for file, counts in written:
                print(f"{file}: {kind}, triangles per LOD {counts}", flush=True)
                lines.append(f"{kind} {file} {asset} {PAGE.format(id=asset)}")
    with open(os.path.join(args.out, "props.txt"), "w") as f:
        f.write("# kind, model, Poly Haven asset, source (CC0 1.0). Written by tools/fetch_props.py.\n")
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
