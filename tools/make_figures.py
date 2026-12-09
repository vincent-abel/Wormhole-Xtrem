#!/usr/bin/env python3
"""Builds the people of the crowd from MakeHuman's CC0 data: assets/figures/figures.wxf and its textures.

The data is not part of this repository. It comes from two places, both released as CC0:
  --makehuman  the `makehuman/data` directory of github.com/makehumancommunity/makehuman
               (base mesh, targets, rig and its weights);
  --assets     the unpacked "makehuman_system_assets_cc0" pack (skins, clothes, hair, eyes).

For every person of the cast below the script shapes the base mesh with targets, fits the clothes, the
hair, the eyes, the brows and the lashes on it, hides the skin that the clothes cover, and brings the
whole to the standing pose and the thirteen bones of the game's own skeleton (src/render/figure_mesh.h).
Needs numpy and Pillow.
"""
import argparse
import json
import os
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# ---------------------------------------------------------------------------------------------------
# The game's skeleton: joints of the standing figure, metres, 1.75 m tall, facing +z (figure_mesh.cpp).
PELVIS, CHEST, HEAD, UARM_L, UARM_R, FARM_L, FARM_R, THIGH_L, THIGH_R, SHIN_L, SHIN_R, FOOT_L, FOOT_R = range(13)
HIP_HALF, ANKLE = 0.092, 0.085
K = np.array([
    [0.0, 0.95, 0.0], [0.0, 1.06, -0.01], [0.0, 1.50, 0.0],
    [0.185, 1.415, 0.0], [-0.185, 1.415, 0.0],
    [0.215, 1.135, -0.005], [-0.215, 1.135, -0.005],
    [HIP_HALF, 0.92, 0.0], [-HIP_HALF, 0.92, 0.0],
    [HIP_HALF, 0.50, 0.0], [-HIP_HALF, 0.50, 0.0],
    [HIP_HALF, ANKLE, 0.0], [-HIP_HALF, ANKLE, 0.0]])
K_WRIST = np.array([[0.235, 0.885, 0.02], [-0.235, 0.885, 0.02]])
HEIGHT_M = 1.75

# Which of the game's bones a bone of MakeHuman's rig belongs to: the first rule that matches the bone
# or one of its parents. Side: .L is on +x in both.
RULES = [("upperarm", UARM_L), ("lowerarm", FARM_L), ("wrist", FARM_L), ("upperleg", THIGH_L), ("lowerleg", SHIN_L), ("foot", FOOT_L),
         ("neck02", HEAD), ("neck03", HEAD), ("head", HEAD),
         ("neck01", CHEST), ("spine01", CHEST), ("spine02", CHEST), ("spine03", CHEST), ("clavicle", CHEST), ("shoulder01", CHEST), ("breast", CHEST),
         ("spine04", PELVIS), ("spine05", PELVIS), ("pelvis", PELVIS), ("root", PELVIS)]

# The cast. `age`: 0 young .. 1 old. Texture names are files of the asset pack.
CAST = [
    dict(name="man_casual", woman=False, race="caucasian", age=0.0, skin="young_caucasian_male/young_lightskinned_male_diffuse.png",
         clothes=["male_casualsuit02", "shoes04"], hair="short02", brows="eyebrow001", eyes="brownlight"),
    dict(name="man_suit", woman=False, race="caucasian", age=0.45, skin="middleage_caucasian_male/middleage_lightskinned_male_diffuse.png",
         clothes=["male_elegantsuit01", "shoes04"], hair="short04", brows="eyebrow009", eyes="blue"),
    dict(name="man_jacket", woman=False, race="african", age=0.1, skin="young_african_male/young_darkskinned_male_diffuse.png",
         clothes=["male_casualsuit05", "shoes01"], hair="short01", brows="eyebrow010", eyes="brown"),
    dict(name="man_worker", woman=False, race="asian", age=0.35, skin="middleage_asian_male/middleage_lightskinned_male_diffuse2.png",
         clothes=["male_worksuit01", "shoes03"], hair="short02", brows="eyebrow012", eyes="brown"),
    dict(name="man_old", woman=False, race="caucasian", age=0.85, skin="old_caucasian_male/old_lightskinned_male_diffuse.png",
         clothes=["male_casualsuit03", "shoes01"], hair="short04", brows="eyebrow009", eyes="blue"),
    dict(name="woman_casual", woman=True, race="caucasian", age=0.0, skin="young_caucasian_female/young_lightskinned_female_diffuse.png",
         clothes=["female_casualsuit01", "shoes05"], hair="long01", brows="eyebrow003", eyes="green"),
    dict(name="woman_suit", woman=True, race="african", age=0.3, skin="middleage_african_female/middleage_darkskinned_female_diffuse.png",
         clothes=["female_elegantsuit01", "shoes04"], hair="braid01", brows="eyebrow004", eyes="brown"),
    dict(name="woman_sport", woman=True, race="asian", age=0.0, skin="young_asian_female/young_lightskinned_female_diffuse3.png",
         clothes=["female_sportsuit01", "shoes05"], hair="ponytail01", brows="eyebrow006", eyes="brown"),
    dict(name="woman_old", woman=True, race="caucasian", age=0.85, skin="old_caucasian_female/old_lightskinned_female_diffuse.png",
         clothes=["female_elegantsuit01", "shoes04"], hair="bob02", brows="eyebrow008", eyes="blue"),
    dict(name="woman_shorts", woman=True, race="caucasian", age=0.15, skin="young_caucasian_female/young_lightskinned_female_diffuse.png",
         clothes=["female_casualsuit02", "shoes05"], hair="long01", brows="eyebrow003", eyes="green"),
]
LASHES = "eyelashes02"
# Clothes that take a colour of the wearer's own: the cloth whose colour is sampled in this box of the
# picture (u0, v0, u1, v1, from the top left) is the cloth that is dyed.
DYED = {"male_casualsuit02": (0.08, 0.10, 0.25, 0.30), "female_casualsuit01": (0.10, 0.12, 0.35, 0.30), "female_casualsuit02": (0.10, 0.12, 0.35, 0.30),
        "female_sportsuit01": (0.10, 0.12, 0.35, 0.30)}
# Marks printed on some clothes, painted over with the cloth around them: boxes of the picture.
MARKS = {"male_casualsuit02": (0.46, 0.07, 0.66, 0.27), "female_casualsuit01": (0.67, 0.12, 0.91, 0.34), "female_casualsuit02": (0.67, 0.12, 0.91, 0.34)}
PLAIN, CLOTH, HAIR = 0, 1, 2       # how a picture takes the wearer's colours
BIG, SMALL = 2048, 1024            # sides of the two texture arrays: skins, and everything else
# Sizes of the cells the coarser levels of detail are merged in, metres; None is the mesh as it is.
LOD_CELLS = [None, None, 0.022, 0.07]


# ---------------------------------------------------------------------------------------------------
# Reading MakeHuman's files.
class Obj:
    """A Wavefront mesh: positions, texture coordinates, and faces as (vertex, uv) corners per group."""

    def __init__(self, path):
        v, vt, faces, groups, group = [], [], [], [], ""
        with open(path) as f:
            for line in f:
                if line.startswith("v "):
                    v.append([float(x) for x in line.split()[1:4]])
                elif line.startswith("vt "):
                    vt.append([float(x) for x in line.split()[1:3]])
                elif line.startswith("g "):
                    group = line.split()[1]
                elif line.startswith("f "):
                    corners = []
                    for word in line.split()[1:]:
                        parts = word.split("/")
                        corners.append((int(parts[0]) - 1, int(parts[1]) - 1 if len(parts) > 1 and parts[1] else 0))
                    faces.append(corners)
                    groups.append(group)
        self.v = np.array(v)
        self.vt = np.array(vt) if vt else np.zeros((1, 2))
        self.faces, self.groups = faces, groups


def read_target(path, count):
    out = np.zeros((count, 3))
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            w = line.split()
            out[int(w[0])] = [float(w[1]), float(w[2]), float(w[3])]
    return out


class Fitted:
    """A mesh that follows the body (clothes, hair, eyes...): every vertex hangs on three of the body's."""

    def __init__(self, path):
        self.dir = os.path.dirname(path)
        self.scale_refs, self.refs, self.delete = {}, [], set()
        self.obj_file = self.material = None
        section = None
        with open(path) as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                w = line.split()
                if w[0] in ("x_scale", "y_scale", "z_scale"):
                    self.scale_refs["xyz".index(w[0][0])] = (int(w[1]), int(w[2]), float(w[3]))
                elif w[0] == "obj_file":
                    self.obj_file = w[1]
                elif w[0] == "material":
                    self.material = w[1]
                elif w[0] == "verts":
                    section = "verts"
                elif w[0] == "delete_verts":
                    section = "delete"
                elif w[0][0].isalpha():
                    continue               # another setting; the lists go on after it
                elif section == "verts":
                    if len(w) == 1:
                        self.refs.append((int(w[0]), int(w[0]), int(w[0]), 1.0, 0.0, 0.0, 0.0, 0.0, 0.0))
                    else:
                        numbers = [float(x) for x in w[3:9]]
                        self.refs.append(tuple(int(x) for x in w[:3]) + tuple(numbers + [0.0] * (6 - len(numbers))))
                elif section == "delete":
                    i = 0
                    while i < len(w):
                        if i + 2 < len(w) and w[i + 1] == "-":
                            self.delete.update(range(int(w[i]), int(w[i + 2]) + 1))
                            i += 3
                        else:
                            self.delete.add(int(w[i]))
                            i += 1
        self.obj = Obj(os.path.join(self.dir, self.obj_file))
        refs = np.array(self.refs)
        self.idx = refs[:, :3].astype(int)
        self.w = refs[:, 3:6]
        self.offset = refs[:, 6:9]

    def texture(self):
        """Path of the diffuse texture named by the material file, and of the occlusion map if any."""
        path = os.path.normpath(os.path.join(self.dir, self.material))
        diffuse = ao = None
        with open(path) as f:
            for line in f:
                w = line.split()
                if len(w) == 2 and w[0] == "diffuseTexture":
                    diffuse = os.path.join(os.path.dirname(path), w[1])
                if len(w) == 2 and w[0] == "aomapTexture":
                    ao = os.path.join(os.path.dirname(path), w[1])
        return diffuse, ao

    def place(self, body):
        scale = np.ones(3)
        for axis, (a, b, den) in self.scale_refs.items():
            scale[axis] = abs(body[a, axis] - body[b, axis]) / den
        return (body[self.idx] * self.w[:, :, None]).sum(1) + self.offset * scale


# ---------------------------------------------------------------------------------------------------
def rotation_between(a, b):
    """The smallest rotation that takes unit vector a to unit vector b."""
    v, c = np.cross(a, b), float(np.dot(a, b))
    if np.linalg.norm(v) < 1e-9:
        return np.eye(3)
    vx = np.array([[0, -v[2], v[1]], [v[2], 0, -v[0]], [-v[1], v[0], 0]])
    return np.eye(3) + vx + vx @ vx / (1.0 + c)


class Part:
    """One piece of a figure with its own texture: positions on the body's scale, uvs, triangles, weights."""

    def __init__(self, name, pos, weights, obj, keep_face, texture, big, fine_only=False):
        self.name, self.texture, self.big, self.fine_only = name, texture, big, fine_only
        corner_index, self.src, uv, tris = {}, [], [], []
        for face_no, face in enumerate(obj.faces):
            if not keep_face(face_no, face):
                continue
            ids = []
            for corner in face:
                if corner not in corner_index:
                    corner_index[corner] = len(self.src)
                    self.src.append(corner[0])
                    uv.append(obj.vt[corner[1]])
                ids.append(corner_index[corner])
            for i in range(1, len(ids) - 1):
                tris.append((ids[0], ids[i], ids[i + 1]))
        self.src = np.array(self.src, dtype=int)
        self.pos = pos[self.src]
        self.weights = weights[self.src]
        self.uv = np.array(uv).reshape(-1, 2)
        self.tris = np.array(tris, dtype=int).reshape(-1, 3)


class Builder:
    def __init__(self, makehuman, assets):
        self.mh, self.assets = makehuman, assets
        self.base = Obj(os.path.join(makehuman, "3dobjs", "base.obj"))
        rig = json.load(open(os.path.join(makehuman, "rigs", "default.mhskel")))
        self.joints, self.bones = rig["joints"], rig["bones"]
        raw = json.load(open(os.path.join(makehuman, "rigs", "default_weights.mhw")))["weights"]
        # Weights of the body's vertices on the game's thirteen bones.
        self.weights = np.zeros((len(self.base.v), 13))
        for bone, pairs in raw.items():
            mine = self.game_bone(bone)
            for vertex, weight in pairs:
                self.weights[vertex, mine] += weight
        total = self.weights.sum(1, keepdims=True)
        self.weights = np.where(total > 0, self.weights / np.maximum(total, 1e-9), 0)
        self.targets = {}
        self.textures = []          # (key, big, image) in the order of their layers
        self.fitted = {}

    def game_bone(self, name):
        bone = name
        while bone:
            for prefix, mine in RULES:
                if bone.startswith(prefix):
                    right = name.endswith(".R") and mine >= UARM_L
                    return mine + (1 if right else 0)
            bone = self.bones[bone]["parent"]
        return PELVIS

    def target(self, relative):
        if relative not in self.targets:
            self.targets[relative] = read_target(os.path.join(self.mh, "targets", relative), len(self.base.v))
        return self.targets[relative]

    def fit(self, relative):
        if relative not in self.fitted:
            self.fitted[relative] = Fitted(os.path.join(self.assets, relative))
        return self.fitted[relative]

    def joint(self, body, bone, end="head"):
        return body[self.joints[self.bones[bone][end]]].mean(0)

    # -- the shape of the body ------------------------------------------------------------------
    def shape(self, person):
        gender = "female" if person["woman"] else "male"
        body = self.base.v.copy()
        for age, share in (("young", 1.0 - person["age"]), ("old", person["age"])):
            if share <= 0:
                continue
            body += share * self.target(f"macrodetails/{person['race']}-{gender}-{age}.target")
            body += share * self.target(f"macrodetails/universal-{gender}-{age}-averagemuscle-averageweight.target")
            cup = f"breast/female-{age}-averagemuscle-averageweight-averagecup-averagefirmness.target"
            if person["woman"] and os.path.exists(os.path.join(self.mh, "targets", cup)):
                body += share * self.target(cup)
        return body

    # -- from MakeHuman's pose and scale to the game's standing figure ---------------------------
    def stand(self, body, parts):
        """Moves every part to the game's rest pose. Returns nothing: sets part.rest."""
        skin = body[:13380]
        s = HEIGHT_M / (skin[:, 1].max() - skin[:, 1].min())
        J = lambda bone: self.joint(body, bone)
        hips = [J("upperleg01.L"), J("upperleg01.R")]
        hip_mid = (hips[0] + hips[1]) / 2
        chest_j, neck_j = J("spine03"), J("neck02")
        shoulders = [J("upperarm01.L"), J("upperarm01.R")]
        elbows, wrists = [J("lowerarm01.L"), J("lowerarm01.R")], [J("wrist.L"), J("wrist.R")]
        knees, ankles = [J("lowerleg01.L"), J("lowerleg01.R")], [J("foot.L"), J("foot.R")]
        hip_k = np.array([0.0, K[THIGH_L][1], 0.0])
        clamp = lambda x, a, b: max(a, min(b, x))

        def pelvis(p):
            q = (p - hip_mid) * s
            up = (K[CHEST][1] - hip_k[1]) / ((chest_j[1] - hip_mid[1]) * s)
            q[:, 1] = np.where(q[:, 1] > 0, q[:, 1] * up, q[:, 1])
            return hip_k + q

        def chest(p):
            q = (p - chest_j) * s
            q[:, 1] *= (K[HEAD][1] - K[CHEST][1]) / ((neck_j[1] - chest_j[1]) * s)
            q[:, 0] *= clamp(K[UARM_L][0] / (shoulders[0][0] * s), 0.85, 1.2)
            return K[CHEST] + q

        def head(p):
            return K[HEAD] + (p - neck_j) * s

        def limb(j0, j1, k0, k1):
            a, length = (j1 - j0) / np.linalg.norm(j1 - j0), np.linalg.norm(j1 - j0) * s
            b, to = (k1 - k0) / np.linalg.norm(k1 - k0), np.linalg.norm(k1 - k0)
            turn = rotation_between(a, b)

            def move(p):
                q = (p - j0) * s
                t = q @ a
                across = q - np.outer(t, a)
                along = np.where(t < 0, t, np.where(t > length, to + (t - length), t * to / length))
                return k0 + across @ turn.T + np.outer(along, b)
            return move

        def foot(side):
            def move(p):
                return K[FOOT_L + side] + (p - ankles[side]) * s
            return move

        moves = [pelvis, chest, head]
        for side in (0, 1):
            moves.append(limb(shoulders[side], elbows[side], K[UARM_L + side], K[FARM_L + side]))
        for side in (0, 1):
            moves.append(limb(elbows[side], wrists[side], K[FARM_L + side], K_WRIST[side]))
        for side in (0, 1):
            moves.append(limb(hips[side], knees[side], K[THIGH_L + side], K[SHIN_L + side]))
        for side in (0, 1):
            moves.append(limb(knees[side], ankles[side], K[SHIN_L + side], K[FOOT_L + side]))
        for side in (0, 1):
            moves.append(foot(side))
        for part in parts:
            rest = np.zeros_like(part.pos)
            for bone in range(13):
                share = part.weights[:, bone]
                used = share > 0
                if used.any():
                    rest[used] += share[used, None] * moves[bone](part.pos[used])
            part.rest = rest
        # The soles on the ground: what the feet carry is squeezed or stretched below the ankle.
        low = min(part.rest[:, 1].min() for part in parts)
        for part in parts:
            y = part.rest[:, 1]
            below = y < ANKLE
            y[below] = ANKLE - (ANKLE - y[below]) * (ANKLE / (ANKLE - low))

    # -- textures -------------------------------------------------------------------------------
    def layer(self, key, big, make):
        for index, (have, have_big, _) in enumerate(self.textures):
            if have == key:
                return sum(1 for k, b, _ in self.textures[:index] if b == have_big)
        self.textures.append((key, big, make()))
        return sum(1 for k, b, _ in self.textures if b == big) - 1

    # -- one person -----------------------------------------------------------------------------
    def person(self, person):
        body = self.shape(person)
        parts = []
        hidden = set()
        clothes = [self.fit(f"clothes/{c}/{c}.mhclo") for c in person["clothes"]]
        for item in clothes:
            hidden |= item.delete
        hidden_mask = np.zeros(len(body), bool)
        hidden_mask[list(hidden)] = True

        def skin_face(face_no, face):
            if self.base.groups[face_no] != "body":
                return False
            return not all(hidden_mask[v] for v, _ in face)

        skin_path = os.path.join(self.assets, "skins", person["skin"])
        parts.append(Part("skin", body, self.weights, self.base, skin_face, ("skin", skin_path, None), True))
        extras = [(f"clothes/{c}/{c}.mhclo", False) for c in person["clothes"]]
        extras += [(f"hair/{person['hair']}/{person['hair']}.mhclo", False), ("eyes/low-poly/low-poly.mhclo", True),
                   (f"eyebrows/{person['brows']}/{person['brows']}.mhclo", True)]
        if person["woman"]:
            extras.append((f"eyelashes/{LASHES}/{LASHES}.mhclo", True))
        for relative, fine_only in extras:
            item = self.fit(relative)
            pos = item.place(body)
            share = np.clip(item.w, 0, None)
            share /= np.maximum(share.sum(1, keepdims=True), 1e-9)
            weights = (self.weights[item.idx] * share[:, :, None]).sum(1)
            diffuse, ao = item.texture()
            if relative.startswith("eyes/"):
                diffuse, ao = os.path.join(self.assets, "eyes", "materials", person["eyes"] + "_eye.png"), None
            parts.append(Part(relative, pos, weights, item.obj, lambda n, f: True, ("fit", diffuse, ao), False, fine_only))
        self.stand(body, parts)
        return parts


# ---------------------------------------------------------------------------------------------------
# Textures: what a part does not show is painted over with the part's mean colour, so that the files
# are small and hold nothing but what is seen; colour is spread under transparent places so that the
# edges of hair do not darken.
def prepare_texture(path, ao_path, size, uvs_tris):
    """The picture as an array of RGBA bytes, how it takes the wearer's colours, and the colour that is replaced."""
    image = Image.open(path).convert("RGBA")
    stem = os.path.basename(os.path.dirname(path))
    hairy = any(word in path for word in ("/hair/", "/eyebrows/", "/eyelashes/"))
    kind, key = PLAIN, (0, 0, 0)
    if stem in MARKS:
        # What is far from the colour of the cloth in the box is the mark: it takes the cloth's colour.
        u0, v0, u1, v1 = MARKS[stem]
        w, h = image.size
        box = (int(u0 * w), int(v0 * h), int(u1 * w), int(v1 * h))
        patch = np.asarray(image.crop(box), dtype=np.float32)
        cloth = np.median(patch[:, :, :3].reshape(-1, 3), axis=0)
        mark = np.linalg.norm(patch[:, :, :3] - cloth, axis=2) > 38.0
        mark = np.asarray(Image.fromarray((mark * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(9))) > 0
        soft = np.asarray(Image.fromarray(np.where(mark[:, :, None], cloth, patch[:, :, :3]).astype(np.uint8)).filter(ImageFilter.GaussianBlur(6)), dtype=np.float32)
        grain = patch[:, :, :3] - np.asarray(Image.fromarray(patch[:, :, :3].astype(np.uint8)).filter(ImageFilter.GaussianBlur(3)), dtype=np.float32)
        patch[:, :, :3] = np.where(mark[:, :, None], soft + 0.0 * grain, patch[:, :, :3])
        image.paste(Image.fromarray(patch.clip(0, 255).astype(np.uint8), "RGBA"), box[:2])
    if os.path.basename(path) == "brown_eye.png":
        # This iris is nearer red than brown: its red is brought down.
        data = np.asarray(image, dtype=np.float32).copy()
        iris = data[:, :, 0] > 1.35 * data[:, :, 1]
        data[iris, :3] *= np.array([0.58, 0.80, 0.80], dtype=np.float32)
        image = Image.fromarray(data.clip(0, 255).astype(np.uint8), "RGBA")
    if stem in DYED:
        u0, v0, u1, v1 = DYED[stem]
        w, h = image.size
        sample = np.asarray(image.crop((int(u0 * w), int(v0 * h), int(u1 * w), int(v1 * h))), dtype=np.float32)
        kind, key = CLOTH, tuple(int(c) for c in np.median(sample[:, :, :3].reshape(-1, 3), axis=0))
    if ao_path and os.path.exists(ao_path):
        ao = np.asarray(Image.open(ao_path).convert("L").resize(image.size, Image.LANCZOS), dtype=np.float32) / 255.0
        data = np.asarray(image, dtype=np.float32)
        data[:, :, :3] *= (0.35 + 0.65 * ao)[:, :, None]
        image = Image.fromarray(data.astype(np.uint8), "RGBA")
    if image.size != (size, size):
        image = image.resize((size, size), Image.LANCZOS)
    mask = Image.new("L", (size, size), 0)
    draw = ImageDraw.Draw(mask)
    for uv, tris in uvs_tris:
        pix = np.stack([uv[:, 0] * size, (1.0 - uv[:, 1]) * size], axis=1)
        for a, b, c in tris:
            draw.polygon([tuple(pix[a]), tuple(pix[b]), tuple(pix[c])], fill=255, outline=255)
    mask = mask.filter(ImageFilter.MaxFilter(13))
    data = np.asarray(image, dtype=np.float32)
    used = np.asarray(mask, dtype=np.float32) / 255.0
    alpha = data[:, :, 3] / 255.0 * used
    # Colour spread from where there is some to where there is none.
    colour = data[:, :, :3].copy()
    known = alpha > 0.02
    mean = colour[known].mean(0) if known.any() else np.array([128.0, 128.0, 128.0])
    filled, weight = colour * known[:, :, None], known.astype(np.float32)
    result = np.where(known[:, :, None], colour, 0)
    have = known.copy()
    for radius in (2, 4, 8, 16):
        blur_c = np.asarray(Image.fromarray((filled).astype(np.uint8), "RGB").filter(ImageFilter.GaussianBlur(radius)), dtype=np.float32)
        blur_w = np.asarray(Image.fromarray((weight * 255).astype(np.uint8), "L").filter(ImageFilter.GaussianBlur(radius)), dtype=np.float32) / 255.0
        reach = (blur_w > 0.03) & ~have
        result[reach] = (blur_c[reach] / blur_w[reach, None]).clip(0, 255)
        have |= reach
    result[~have] = mean
    if hairy:
        # Hair takes its colour from the wearer: the picture keeps how light each strand is.
        shown = alpha > 0.3
        kind, key = HAIR, tuple(int(c) for c in (colour[shown].mean(0) if shown.any() else mean))
        if "/hair/" not in path:
            result[:] = mean               # brows and lashes: one colour, their shape is in the alpha
    out = np.dstack([result, (data[:, :, 3] * used)]).round().clip(0, 255).astype(np.uint8)
    # Stored coarser, and as small numbers so that neighbours differ by little and the file is small:
    # six bits of each colour, four of the alpha. The game widens them again (figure_assets.cpp).
    out[:, :, :3] >>= 2
    out[:, :, 3] >>= 4
    return out, kind, key


def qoi_encode(pixels):
    """QOI, four channels (the format is described at qoiformat.org)."""
    h, w, _ = pixels.shape
    out = bytearray(b"qoif" + struct.pack(">IIBB", w, h, 4, 0))
    seen = [(0, 0, 0, 0)] * 64
    prev = (0, 0, 0, 255)
    run = 0
    flat = pixels.reshape(-1, 4).tolist()
    for r, g, b, a in flat:
        px = (r, g, b, a)
        if px == prev:
            run += 1
            if run == 62:
                out.append(0xC0 | (run - 1))
                run = 0
            continue
        if run:
            out.append(0xC0 | (run - 1))
            run = 0
        slot = (r * 3 + g * 5 + b * 7 + a * 11) & 63
        if seen[slot] == px:
            out.append(slot)
        else:
            seen[slot] = px
            if a == prev[3]:
                dr, dg, db = (r - prev[0] + 128 & 255) - 128, (g - prev[1] + 128 & 255) - 128, (b - prev[2] + 128 & 255) - 128
                if -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                    out.append(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2))
                elif -32 <= dg <= 31 and -8 <= dr - dg <= 7 and -8 <= db - dg <= 7:
                    out.append(0x80 | (dg + 32))
                    out.append((dr - dg + 8) << 4 | (db - dg + 8))
                else:
                    out += bytes((0xFE, r, g, b))
            else:
                out += bytes((0xFF, r, g, b, a))
        prev = px
    if run:
        out.append(0xC0 | (run - 1))
    out += b"\0\0\0\0\0\0\0\1"
    return bytes(out)


# ---------------------------------------------------------------------------------------------------
def smooth_normals(pos, tris, same):
    """Normals shared by the vertices that were one vertex of the source mesh (`same` names it)."""
    face = np.cross(pos[tris[:, 1]] - pos[tris[:, 0]], pos[tris[:, 2]] - pos[tris[:, 0]])
    total = np.zeros((same.max() + 1, 3))
    for corner in range(3):
        np.add.at(total, same[tris[:, corner]], face)
    n = total[same]
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)


def merge_cells(mesh, cell):
    """A coarser mesh: the vertices that fall in one cell (and one texture) become one."""
    pos, normal, uv, bones, material, tris = mesh
    key = np.concatenate([np.floor(pos / cell).astype(np.int64), material[:, None].astype(np.int64)], axis=1)
    _, first, inverse = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inverse = inverse.reshape(-1)
    count = np.bincount(inverse).astype(float)
    new_pos = np.stack([np.bincount(inverse, pos[:, i]) / count for i in range(3)], axis=1)
    new_normal = np.stack([np.bincount(inverse, normal[:, i]) for i in range(3)], axis=1)
    new_normal /= np.maximum(np.linalg.norm(new_normal, axis=1, keepdims=True), 1e-12)
    t = inverse[tris]
    t = t[(t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])]
    _, keep = np.unique(np.sort(t, axis=1), axis=0, return_index=True)
    return new_pos, new_normal, uv[first], bones[first], material[first], t[np.sort(keep)]


def pack_mesh(mesh):
    pos, normal, uv, bones, material, tris = mesh
    n = len(pos)
    data = np.zeros(n, dtype=[("p", "<i2", 3), ("n", "i1", 3), ("material", "u1"), ("bone", "u1", 2), ("weight", "u1"), ("shade", "u1"), ("uv", "<u2", 2)])
    data["p"] = np.round(np.clip(pos, -1.999, 1.999) * 16384.0)
    data["n"] = np.round(normal * 127.0)
    data["material"] = material
    data["bone"] = bones[:, :2]
    data["weight"] = np.round(bones[:, 2] * 255.0)
    data["shade"] = 255
    data["uv"] = np.round(np.clip(uv, 0.0, 1.0) * 65535.0)
    return struct.pack("<II", n, tris.size) + data.tobytes() + tris.astype("<u2" if n <= 65536 else "<u4").tobytes()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--makehuman", required=True, help="the makehuman/data directory")
    ap.add_argument("--assets", required=True, help="the unpacked system asset pack")
    ap.add_argument("--out", required=True, help="where figures.wxf and the textures go")
    ap.add_argument("--only", help="build this one person of the cast")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    builder = Builder(args.makehuman, args.assets)
    cast = [p for p in CAST if not args.only or p["name"] == args.only]
    figures, texture_use = [], {}
    for person in cast:
        parts = builder.person(person)
        for part in parts:
            key = part.texture[1]
            texture_use.setdefault(key, (part.big, part.texture[2], []))[2].append((part.uv, part.tris))
        figures.append((person, parts))
        print(person["name"], sum(len(p.pos) for p in parts), "vertices", sum(len(p.tris) for p in parts), "triangles", file=sys.stderr)
    # Layers in a fixed order: the skins in the large array, the rest in the small one.
    names, layer_of = [], {}
    for key in sorted(texture_use):
        big = texture_use[key][0]
        layer_of[key] = sum(1 for _, b in names if b == big)
        names.append((key, big))
    out = bytearray(b"WXFG" + struct.pack("<I", 1))
    out += struct.pack("<I", len(names))
    for key, big in names:
        stem = os.path.splitext(os.path.basename(key))[0] + ".qoi"
        size = BIG if big else SMALL
        pixels, kind, dye = prepare_texture(key, texture_use[key][1], size, texture_use[key][2])
        with open(os.path.join(args.out, stem), "wb") as f:
            f.write(qoi_encode(pixels))
        out += struct.pack("<BBBBBH", 1 if big else 0, kind, dye[0], dye[1], dye[2], len(stem)) + stem.encode()
        print(stem, size, file=sys.stderr)
    out += struct.pack("<I", len(figures))
    for person, parts in figures:
        # Who it is: woman or man, how old, and whether the hair stays dark whatever colour is drawn.
        out += struct.pack("<BBB", 1 if person["woman"] else 0, int(round(person["age"] * 255)), 0 if person["race"] == "caucasian" else 1)
        levels = []
        for fine in (True, False):
            chosen = [p for p in parts if fine or not p.fine_only]
            pos = np.concatenate([p.rest for p in chosen])
            uv = np.concatenate([np.stack([p.uv[:, 0], 1.0 - p.uv[:, 1]], axis=1) for p in chosen])
            material = np.concatenate([np.full(len(p.rest), (64 if p.big else 16) + layer_of[p.texture[1]]) for p in chosen])
            tris, normals, bones, base = [], [], [], 0
            for p in chosen:
                tris.append(p.tris + base)
                normals.append(smooth_normals(p.rest, p.tris, p.src))
                order = np.argsort(-p.weights, axis=1)[:, :2]
                wa = np.take_along_axis(p.weights, order[:, :1], 1)[:, 0]
                wb = np.take_along_axis(p.weights, order[:, 1:2], 1)[:, 0]
                bones.append(np.stack([order[:, 0], order[:, 1], wb / np.maximum(wa + wb, 1e-9)], axis=1))
                base += len(p.rest)
            levels.append((pos, np.concatenate(normals), uv, np.concatenate(bones), material, np.concatenate(tris)))
        for lod, cell in enumerate(LOD_CELLS):
            if lod > 0 and cell is None:
                out += struct.pack("<I", 0xFFFFFFFF)        # the same mesh as the level before
                continue
            mesh = levels[0] if lod == 0 else merge_cells(levels[1], cell)
            out += pack_mesh(mesh)
            print("  level", lod, len(mesh[0]), "vertices", len(mesh[5]), "triangles", file=sys.stderr)
    with open(os.path.join(args.out, "figures.wxf"), "wb") as f:
        f.write(out)


if __name__ == "__main__":
    main()
