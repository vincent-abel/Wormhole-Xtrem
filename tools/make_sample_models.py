#!/usr/bin/env python3
"""Builds the sample models of the game (CC0, made here from code) and the small test fixtures.

Everything is modelled from code in Blender, run headless; the pictures are drawn with numpy and Pillow.
Nothing is downloaded. Output:

  <assets>/models/samples/          the samples, read by the game (never committed: assets stay out of Git)
    scifi_kiosk-a.glb, scifi_kiosk-b.glb   a family of two variants: brushed metal, tint_paint, BLEND glass,
                                           an emissive sign (strength 4), a textured, normal-mapped plinth;
                                           children opt_antenna_p40, one_roof_flat, one_roof_dome_w2,
                                           col_body and sock_pad
    pf_scifi_block.glb                     a prefab made in Blender: two kiosks (one mirrored), a socket
    scifi_watchtower.glb                   a 6 x 6 x 18 m model that dresses the WatchTower piece
    samples.wxprefab                       a SciFi city prefab and a construction piece prefab
  tests/fixtures/models/            (with --fixtures) tri_basic.glb, materials.glb, hierarchy.gltf (+ .bin,
                                    .png), variants.glb: each under 64 KB, committed for the unit tests

    python3 tools/make_sample_models.py --assets assets [--fixtures tests/fixtures/models] [--blender PATH]

Needs Python 3 with numpy and Pillow, and Blender 4.2 or newer (the bundled glTF exporter).
The same file is the script Blender runs (blender -b --factory-startup --python make_sample_models.py -- ...).
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys

try:
    import bpy  # noqa: F401
    import bmesh
    IN_BLENDER = True
except ImportError:
    IN_BLENDER = False


# ----------------------------------------------------------------------------------------------------
# Outside Blender: the pictures, then Blender, then a little tidying of the fixtures.

def make_pictures(folder):
    import numpy as np
    from PIL import Image

    os.makedirs(folder, exist_ok=True)
    rng = np.random.default_rng(1234)

    def save(name, array):
        Image.fromarray(array.astype(np.uint8)).save(os.path.join(folder, name), optimize=True)

    # 256x256 panels: a grid of plates with seams, a little noise; and the normal map of the seams.
    n = 256
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    plate = 64
    fx, fy = (x % plate) / plate, (y % plate) / plate
    seam = np.minimum(np.minimum(fx, 1 - fx), np.minimum(fy, 1 - fy)) * plate
    edge = np.clip(seam / 3.0, 0, 1)
    shade = 0.82 + 0.1 * rng.random((n // plate, n // plate)).repeat(plate, 0).repeat(plate, 1)
    noise = rng.normal(0, 0.025, (n, n))
    grey = np.clip((shade + noise) * (0.55 + 0.45 * edge), 0, 1)
    albedo = np.stack([grey * 0.86, grey * 0.89, grey * 0.93], -1) * 255
    save("panels_albedo.png", albedo)
    height = edge
    gy, gx = np.gradient(height)
    nx, ny, nz = -gx * 4.0, gy * 4.0, np.ones_like(gx)
    length = np.sqrt(nx * nx + ny * ny + nz * nz)
    normal = np.stack([nx / length, ny / length, nz / length], -1) * 127.5 + 127.5
    save("panels_normal.png", normal)
    # The sign: a bright band of light with letters made of bars.
    sign = np.zeros((64, 256, 3))
    sign[:, :] = (20, 40, 60)
    for i in range(10):
        x0 = 12 + i * 24
        sign[16:48, x0:x0 + 14] = (120, 240, 255) if i % 3 else (255, 200, 120)
    save("sign_emissive.png", sign)
    # 16x16 pictures for the fixtures.
    small = np.zeros((16, 16, 4))
    small[..., 0] = np.linspace(0, 255, 16)[None, :]
    small[..., 1] = np.linspace(0, 255, 16)[:, None]
    small[..., 2] = 128
    small[..., 3] = 255
    save("fixture_albedo.png", small)
    flat = np.zeros((16, 16, 3))
    flat[:] = (128, 128, 255)
    flat[4:12, 4:12] = (170, 128, 230)
    save("fixture_normal.png", flat)


def glb_set_material(path, edit):
    """Rewrites the JSON of a .glb through edit(json) (used to state a MASK cutoff exactly)."""
    data = open(path, "rb").read()
    magic, version, _ = struct.unpack_from("<III", data, 0)
    json_len, json_type = struct.unpack_from("<II", data, 12)
    doc = json.loads(data[20:20 + json_len])
    rest = data[20 + json_len:]
    edit(doc)
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * ((4 - len(text) % 4) % 4)
    out = struct.pack("<III", magic, version, 12 + 8 + len(text) + len(rest)) + struct.pack("<II", len(text), json_type) + text + rest
    open(path, "wb").write(out)


def outer():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--assets", required=True, help="the game's assets folder; the samples go to <assets>/models/samples")
    ap.add_argument("--fixtures", help="also write the unit test fixtures into this folder")
    ap.add_argument("--blender", default=shutil.which("blender") or "blender")
    args = ap.parse_args()
    out = os.path.join(os.path.abspath(args.assets), "models", "samples")
    os.makedirs(out, exist_ok=True)
    pictures = os.path.join(out, "_textures")   # a folder starting with '_': the game does not look in it
    make_pictures(pictures)
    cmd = [args.blender, "-b", "--factory-startup", "--python", os.path.abspath(__file__), "--", "--out", out, "--pictures", pictures]
    if args.fixtures:
        cmd += ["--fixtures", os.path.abspath(args.fixtures)]
    subprocess.run(cmd, check=True)
    if args.fixtures:
        fix = os.path.abspath(args.fixtures)

        # The exporter writes MASK only for some node setups; the fixture states its cutoff outright.
        def mask(doc):
            for m in doc.get("materials", []):
                if m.get("name") == "Fixture_Mask":
                    m["alphaMode"] = "MASK"
                    m["alphaCutoff"] = 0.3
        glb_set_material(os.path.join(fix, "materials.glb"), mask)
        for name in sorted(os.listdir(fix)):
            size = os.path.getsize(os.path.join(fix, name))
            print(f"fixture {name}: {size} bytes")
            if size > 64 * 1024:
                sys.exit(f"fixture {name} is larger than 64 KB")
    with open(os.path.join(out, "samples.wxprefab"), "w") as f:
        f.write(SAMPLES_WXPREFAB)
    print("samples written to", out)


SAMPLES_WXPREFAB = """wxprefab 1
# Sample prefabs (tools/make_sample_models.py). CC0.

# A block of two kiosks (the Blender prefab pf_scifi_block) standing on some lots of SciFi cities.
prefab city-kiosk-block
  use city scifi
  fit footprint
  scale 0.8 2.5
  height 0.4 1.6
  share 150
  facing gate
  part pf_scifi_block
  tint #c8ccd2 #a7b0ba #d9d2c4
end

# The WatchTower construction piece (id 7, 6 x 6 x 18 m) drawn from a model.
prefab build-watchtower-dress
  use build 7
  part scifi_watchtower
end
"""


# ----------------------------------------------------------------------------------------------------
# Inside Blender.

def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def material(name, base=(0.8, 0.8, 0.8, 1.0), metal=0.0, rough=0.5, emission=None, strength=1.0, coat=0.0, coat_rough=0.03,
             alpha=1.0, blend=False, albedo=None, normal=None, normal_strength=1.0, emissive_map=None):
    m = bpy.data.materials.new(name)
    if m.node_tree is None:  # Blender 5 materials always have their nodes
        m.use_nodes = True
    nodes, links = m.node_tree.nodes, m.node_tree.links
    p = nodes.get("Principled BSDF")
    p.inputs["Base Color"].default_value = base
    p.inputs["Metallic"].default_value = metal
    p.inputs["Roughness"].default_value = rough
    if emission is not None:
        p.inputs["Emission Color"].default_value = (*emission, 1.0)
        p.inputs["Emission Strength"].default_value = strength
    if coat > 0:
        p.inputs["Coat Weight"].default_value = coat
        p.inputs["Coat Roughness"].default_value = coat_rough
    if alpha < 1.0:
        p.inputs["Alpha"].default_value = alpha
    if blend:
        m.surface_render_method = "BLENDED"
    if albedo:
        t = nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(albedo)
        links.new(t.outputs["Color"], p.inputs["Base Color"])
    if normal:
        t = nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(normal)
        t.image.colorspace_settings.name = "Non-Color"
        nm = nodes.new("ShaderNodeNormalMap")
        nm.inputs["Strength"].default_value = normal_strength
        links.new(t.outputs["Color"], nm.inputs["Color"])
        links.new(nm.outputs["Normal"], p.inputs["Normal"])
    if emissive_map:
        t = nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(emissive_map)
        links.new(t.outputs["Color"], p.inputs["Emission Color"])
    return m


def mesh_object(name, build, mat, parent=None, location=(0, 0, 0)):
    me = bpy.data.meshes.new(name + "_mesh")
    bm = bmesh.new()
    build(bm)
    bm.to_mesh(me)
    bm.free()
    if mat is not None:
        me.materials.append(mat)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = parent
    ob.location = location
    return ob


def empty(name, parent=None, location=(0, 0, 0), scale=(1, 1, 1), rotation=(0, 0, 0)):
    ob = bpy.data.objects.new(name, None)
    ob.empty_display_type = "CUBE"
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = parent
    ob.location = location
    ob.scale = scale
    ob.rotation_euler = rotation
    return ob


def box(sx, sy, sz, z0=0.0, x=0.0, y=0.0):
    """A box of size (sx, sy, sz) standing on z0, centred on (x, y)."""
    def build(bm):
        bm.loops.layers.uv.verify()   # calc_uvs fills a layer that exists, and makes none
        bmesh.ops.create_cube(bm, size=1.0, calc_uvs=True)
        for v in bm.verts:
            v.co.x = v.co.x * sx + x
            v.co.y = v.co.y * sy + y
            v.co.z = (v.co.z + 0.5) * sz + z0
    return build


def cylinder(radius, height, z0=0.0, segments=24, top_radius=None, x=0.0, y=0.0):
    def build(bm):
        bm.loops.layers.uv.verify()
        bmesh.ops.create_cone(bm, cap_ends=True, segments=segments, radius1=radius, radius2=radius if top_radius is None else top_radius,
                              depth=height, calc_uvs=True)
        for v in bm.verts:
            v.co.x += x
            v.co.y += y
            v.co.z += z0 + height / 2
    return build


def dome(radius, z0=0.0):
    def build(bm):
        bm.loops.layers.uv.verify()
        bmesh.ops.create_uvsphere(bm, u_segments=24, v_segments=12, radius=radius, calc_uvs=True)
        bmesh.ops.delete(bm, geom=[v for v in bm.verts if v.co.z < -1e-4], context="VERTS")
        for v in bm.verts:
            v.co.z += z0
    return build


def export(path, fmt="GLB"):
    for ob in bpy.context.scene.objects:
        ob.select_set(True)
    bpy.ops.export_scene.gltf(filepath=path, export_format=fmt, export_apply=True, export_extras=False,
                              export_draco_mesh_compression_enable=False, export_yup=True, export_cameras=False,
                              export_lights=False, export_tangents=False)
    print("written", path)


def kiosk(variant, pictures, out):
    """A small SciFi kiosk; variant 'a' is low and wide, 'b' taller and narrower. Front: Blender -Y."""
    reset()
    metal = material("Metal_Brushed", (0.62, 0.65, 0.69, 1.0), metal=0.9, rough=0.25)
    paint = material("tint_paint", (0.9, 0.9, 0.9, 1.0), metal=0.0, rough=0.45)
    glass = material("Glass_Kiosk", (0.25, 0.42, 0.5, 1.0), metal=0.1, rough=0.05, alpha=0.4, blend=True)
    sign = material("Sign_Glow", (0.05, 0.05, 0.05, 1.0), emission=(0.5, 0.9, 1.0), strength=4.0,
                    emissive_map=os.path.join(pictures, "sign_emissive.png"))
    panels = material("Panels_Plinth", (1.0, 1.0, 1.0, 1.0), metal=0.0, rough=0.7, albedo=os.path.join(pictures, "panels_albedo.png"),
                      normal=os.path.join(pictures, "panels_normal.png"), normal_strength=0.8)
    w, d, h = (6.0, 4.0, 3.2) if variant == "a" else (4.5, 4.0, 4.4)
    body = mesh_object(f"scifi_kiosk-{variant}", box(w, d, 0.5), panels)                       # plinth
    mesh_object("shell", box(w - 0.4, d - 0.4, h - 0.5, z0=0.5), paint, parent=body)
    mesh_object("window", box(w - 1.2, 0.08, h - 1.6, z0=1.0, y=-(d - 0.4) / 2 - 0.04), glass, parent=body)
    mesh_object("sign", box(w - 1.0, 0.06, 0.5, z0=h - 0.45, y=-(d - 0.4) / 2 - 0.06), sign, parent=body)
    mesh_object("frame", box(w - 0.2, d - 0.2, 0.15, z0=h), metal, parent=body)
    mesh_object("one_roof_flat", box(w - 0.6, d - 0.6, 0.3, z0=h + 0.15), metal, parent=body)
    mesh_object("one_roof_dome_w2", dome(min(w, d) * 0.4, z0=h + 0.15), glass, parent=body)
    mesh_object("opt_antenna_p40", cylinder(0.06, 2.5, z0=h + 0.15, segments=8, x=w * 0.35, y=d * 0.25), metal, parent=body)
    empty("col_body", parent=body, location=(0, 0, h / 2), scale=(w / 2, d / 2, h / 2))
    empty("sock_pad", parent=body, location=(0, 0, h + 0.45))
    export(os.path.join(out, f"scifi_kiosk-{variant}.glb"))


def block(out):
    """A prefab made in Blender: two kiosks side by side, the right one mirrored, and the entrance."""
    reset()
    pf = empty("pf_scifi_block")
    empty("ref_scifi_kiosk", parent=pf, location=(-3.6, 0, 0))
    empty("ref_scifi_kiosk.001", parent=pf, location=(3.6, 0, 0), scale=(-1, 1, 1))
    empty("sock_entrance", parent=pf, location=(0, -3.0, 0))
    export(os.path.join(out, "pf_scifi_block.glb"))


def watchtower(out):
    """6 x 6 x 18 m: a plinth, a shaft, a glazed crown and a beacon (the WatchTower piece's envelope)."""
    reset()
    concrete = material("Concrete_Tower", (0.82, 0.84, 0.86, 1.0), rough=0.8)
    glass = material("Glass_Crown", (0.3, 0.5, 0.6, 1.0), metal=0.2, rough=0.05, coat=0.6)
    metal = material("Metal_Tower", (0.6, 0.63, 0.67, 1.0), metal=0.9, rough=0.3)
    beacon = material("Beacon_Glow", (0.05, 0.05, 0.05, 1.0), emission=(0.4, 0.95, 1.0), strength=6.0)
    root = mesh_object("scifi_watchtower", box(5.8, 5.8, 0.8), concrete)
    mesh_object("shaft", cylinder(1.9, 13.0, z0=0.8), concrete, parent=root)
    mesh_object("crown", cylinder(2.8, 2.6, z0=13.8, segments=32), glass, parent=root)
    mesh_object("cap", dome(2.9, z0=16.4), metal, parent=root)
    mesh_object("beacon", cylinder(0.3, 0.6, z0=17.3, segments=12), beacon, parent=root)
    export(os.path.join(out, "scifi_watchtower.glb"))


def fixtures(folder, pictures):
    os.makedirs(folder, exist_ok=True)
    # One triangle, one plain material.
    reset()
    plain = material("Fixture_Plain", (0.5, 0.25, 0.125, 1.0), metal=0.0, rough=0.75)

    def triangle(bm):
        a, b, c = bm.verts.new((0, 0, 0)), bm.verts.new((1, 0, 0)), bm.verts.new((0, 0, 1))
        bm.faces.new((a, b, c))
    mesh_object("tri_basic", triangle, plain)
    export(os.path.join(folder, "tri_basic.glb"))

    # Every material feature the game reads, one cube each, children of one model.
    reset()
    albedo = os.path.join(pictures, "fixture_albedo.png")
    normal = os.path.join(pictures, "fixture_normal.png")
    textured = material("Fixture_Textured", (1, 1, 1, 1), rough=0.6, albedo=albedo, normal=normal, normal_strength=0.5)
    coat = material("Fixture_Clearcoat", (0.2, 0.3, 0.4, 1.0), metal=0.5, rough=0.3, coat=0.8, coat_rough=0.1)
    glow = material("Fixture_Glow", (0, 0, 0, 1), emission=(1.0, 0.5, 0.25), strength=3.5)
    blend = material("Fixture_Blend", (0.1, 0.2, 0.3, 1.0), rough=0.1, alpha=0.55, blend=True)
    mask = material("Fixture_Mask", (0.9, 0.9, 0.9, 1.0), rough=0.9)
    tint = material("tint_fixture", (1, 1, 1, 1), rough=0.5)
    root = mesh_object("materials", box(1, 1, 1), textured)
    for i, m in enumerate((coat, glow, blend, mask, tint)):
        mesh_object(f"cube_{i}", box(1, 1, 1, x=2.0 * (i + 1)), m, parent=root)
    export(os.path.join(folder, "materials.glb"))

    # A hierarchy of turned and scaled nodes, written as .gltf + .bin + .png.
    reset()
    tex = material("Fixture_Hierarchy", (1, 1, 1, 1), albedo=albedo)
    root = mesh_object("hierarchy", box(2, 2, 1), tex, location=(5, 3, 0))
    child = mesh_object("arm", box(1, 0.5, 0.5), tex, parent=root, location=(2, 0, 1))
    child.rotation_euler = (0, 0, 1.5707963267948966)
    child.scale = (2, 1, 1)
    mesh_object("opt_lamp_p25", box(0.2, 0.2, 0.2), tex, parent=child, location=(1, 0, 0.5))
    empty("sock_top", parent=root, location=(0, 0, 2))
    export(os.path.join(folder, "hierarchy.gltf"), fmt="GLTF_SEPARATE")

    # A family of two variants with optional and one-of children, and a level of detail.
    reset()
    wall = material("Fixture_Wall", (0.7, 0.6, 0.5, 1.0), rough=0.8)
    roof = material("Fixture_Roof", (0.5, 0.2, 0.1, 1.0), rough=0.6)
    for i, (name, w, h) in enumerate((("house-a", 6.0, 5.0), ("house-b", 5.0, 7.0))):
        x = i * 20.0
        house = mesh_object(name, box(w, 4.0, h), wall, location=(x, 0, 0))
        mesh_object("one_roof_flat", box(w, 4.0, 0.3, z0=h), roof, parent=house)
        mesh_object("one_roof_gable_w3", cylinder(2.0, 1.5, z0=h, segments=3), roof, parent=house)
        mesh_object("opt_chimney_p50", box(0.5, 0.5, 1.5, z0=h, x=w * 0.3), wall, parent=house)
        empty("col_walls", parent=house, location=(0, 0, h / 2), scale=(w / 2, 2.0, h / 2))
        lod = mesh_object(name + "_lod1", box(w, 4.0, h + 1.0), wall, location=(x, 30, 0))
        del lod
    export(os.path.join(folder, "variants.glb"))


def inner():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--pictures", required=True)
    ap.add_argument("--fixtures")
    args = ap.parse_args(argv)
    kiosk("a", args.pictures, args.out)
    kiosk("b", args.pictures, args.out)
    block(args.out)
    watchtower(args.out)
    if args.fixtures:
        fixtures(args.fixtures, args.pictures)


if __name__ == "__main__":
    if IN_BLENDER:
        inner()
    else:
        outer()
