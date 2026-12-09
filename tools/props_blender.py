"""Run by tools/fetch_props.py inside Blender (blender -b --python props_blender.py -- IN.gltf OUT.npz TRIANGLES).

Reads a glTF with Blender's bundled importer and writes, for every mesh object of the file, its
triangles part by part (one part per material) into a NumPy archive, in the glTF's own axes (y up):
  <object>|<material>|<lod>|pos, nrm, uv, idx    and   <object>|<material>|leaf  (1 when alpha-tested)
TRIANGLES (comma separated) is how many triangles each LOD of an object should have. Leaves are written
whole (fetch_props.py thins them out itself, keeping the same share); every other part is decimated
(Blender's "collapse" decimation) to that share of its triangles, LOD 0 included when it has too many.
"""
import sys

import bpy
import numpy as np


def corner_arrays(obj):
    me = obj.data
    me.calc_loop_triangles()
    nt = len(me.loop_triangles)
    loops = np.zeros(nt * 3, dtype=np.int64)
    me.loop_triangles.foreach_get("loops", loops)
    verts = np.zeros(len(me.loops), dtype=np.int64)
    me.loops.foreach_get("vertex_index", verts)
    co = np.zeros(len(me.vertices) * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    nrm = np.zeros(len(me.loops) * 3, dtype=np.float32)
    me.corner_normals.foreach_get("vector", nrm)
    nrm = nrm.reshape(-1, 3)
    uv = np.zeros(len(me.loops) * 2, dtype=np.float32)
    if me.uv_layers.active:
        me.uv_layers.active.data.foreach_get("uv", uv)
    uv = uv.reshape(-1, 2)
    # Blender is z up; the glTF (and the game) y up.
    pos = co[verts][:, [0, 2, 1]] * np.array([1, 1, -1], np.float32)
    nrm = nrm[:, [0, 2, 1]] * np.array([1, 1, -1], np.float32)
    uv = np.stack([uv[:, 0], 1.0 - uv[:, 1]], 1)       # rows from the top, as the pictures are stored
    # Merge corners that are the same.
    key = np.concatenate([pos, nrm, uv], 1)
    uniq, inverse = np.unique(np.round(key, 5), axis=0, return_inverse=True)
    idx = inverse.reshape(-1)[loops].astype(np.uint32)
    return uniq[:, 0:3].astype(np.float32), uniq[:, 3:6].astype(np.float32), uniq[:, 6:8].astype(np.float32), idx


def main():
    argv = sys.argv[sys.argv.index("--") + 1:]
    src, out, targets = argv[0], argv[1], [float(r) for r in argv[2].split(",")]
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=src)
    result = {}
    objects = [o for o in bpy.context.scene.objects if o.type == "MESH"]
    for obj in objects:
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
        name = obj.name
        obj.data.calc_loop_triangles()
        ratios = [min(1.0, t / max(len(obj.data.loop_triangles), 1)) for t in targets]
        result[f"{name}|ratios"] = np.array(ratios)
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="SELECT")
        bpy.ops.mesh.separate(type="MATERIAL")
        bpy.ops.object.mode_set(mode="OBJECT")
        parts = [o for o in bpy.context.selected_objects]
        for part in parts:
            mat = part.material_slots[0].material if part.material_slots and part.material_slots[0].material else None
            mname = mat.name if mat else "none"
            leaf = False
            # Alpha-tested: a material whose alpha is read from a picture.
            if mat and mat.node_tree:
                for node in mat.node_tree.nodes:
                    if node.type == "BSDF_PRINCIPLED" and node.inputs["Alpha"].is_linked:
                        leaf = True
            key = f"{name}|{mname}"
            result[key + "|leaf"] = np.array([1 if leaf else 0])
            if leaf:
                pos, nrm, uv, idx = corner_arrays(part)
                for n, a in zip(("pos", "nrm", "uv", "idx"), (pos, nrm, uv, idx)):
                    result[f"{key}|0|{n}"] = a
                continue
            for lod, ratio in enumerate(ratios):
                if ratio > 0.97:
                    pos, nrm, uv, idx = corner_arrays(part)
                    for n, a in zip(("pos", "nrm", "uv", "idx"), (pos, nrm, uv, idx)):
                        result[f"{key}|{lod}|{n}"] = a
                    continue
                copy = part.copy()
                copy.data = part.data.copy()
                bpy.context.scene.collection.objects.link(copy)
                mod = copy.modifiers.new("decimate", "DECIMATE")
                mod.decimate_type = "COLLAPSE"
                mod.ratio = max(ratio, 0.002)
                mod.use_collapse_triangulate = True
                bpy.ops.object.select_all(action="DESELECT")
                copy.select_set(True)
                bpy.context.view_layer.objects.active = copy
                bpy.ops.object.modifier_apply(modifier=mod.name)
                pos, nrm, uv, idx = corner_arrays(copy)
                for n, a in zip(("pos", "nrm", "uv", "idx"), (pos, nrm, uv, idx)):
                    result[f"{key}|{lod}|{n}"] = a
                bpy.data.objects.remove(copy)
        # Which picture each material uses: the image behind its base colour and behind its alpha.
    for mat in bpy.data.materials:
        if not mat.node_tree:
            continue
        for node in mat.node_tree.nodes:
            if node.type == "BSDF_PRINCIPLED":
                for socket in ("Base Color", "Alpha"):
                    link = node.inputs[socket].links[0] if node.inputs[socket].is_linked else None
                    while link and link.from_node.type != "TEX_IMAGE" and link.from_node.inputs:
                        inner = [s for s in link.from_node.inputs if s.is_linked]
                        link = inner[0].links[0] if inner else None
                    if link and link.from_node.type == "TEX_IMAGE" and link.from_node.image:
                        result[f"image|{mat.name}|{socket}"] = np.array(bpy.path.basename(link.from_node.image.filepath))
    np.savez(out, **result)


main()
