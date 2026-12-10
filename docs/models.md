# Models of buildings

How to make a building in Blender and have the game use it: as a building of the cities, as the look
of a construction piece, or in the preview.

## 1. Quick start

1. In Blender, model the building in metres, standing on the ground at the world origin, its front
   facing **-Y** (what Front view, numpad 1, shows).
2. Name the object after its era: `scifi_my_tower` (eras: `prehistoric`, `medieval`, `industrial`,
   `scifi`). That alone makes it a building of that era's cities.
3. File > Export > glTF 2.0, format **glTF Binary (.glb)**, into `assets/models/` (any sub-folder).
4. Check it: `./build/wx_model_check assets/models/my_tower.glb --decode`. It prints the model, its
   size, parts, materials with their factors and textures, the prefabs and every warning;
   `--city SEED` lists which buildings of a SciFi city would take it.

The folder `assets/models` is never committed. Links to folders elsewhere work (for example a link
`assets/models/scifi-building` to the folder where you keep your `.blend` files): only `.glb`, `.gltf`
and `.wxprefab` files are read, everything else in there is ignored, and so are folders whose name
starts with `.` or `_`.

## 2. Axes, units, origin

- 1 Blender unit = 1 metre. Blender's "Z up" is right; keep the exporter's "+Y Up" on.
- The origin of the object is the centre of its footprint on the ground. The object may stand
  anywhere in the scene: only its origin counts (its rotation and scale are kept).
- The front faces Blender -Y. In a city the game turns each building by quarter turns so that its
  front looks towards the gate.

Inside the game a model keeps its shape and its left and right; coordinates are glTF's with x turned
over, because a site counts x to the east and z to the north.

## 3. Names

Names are compared in lower case, spaces as `_`, and Blender's `.001` suffix is dropped, so
`SciFi Tower.001` is `scifi_tower`.

| Name | Meaning |
|---|---|
| `<name>` at the top of the scene | A model. |
| `<family>-<variant>` (variant: 1 to 3 letters or digits) | A variant: `house-a` and `house-b` are the family `house`. |
| `<name>_lod1`, `<name>_lod2` | A coarser version of `<name>`, for far away. |
| `pf_<name>` (an Empty) | A prefab: see section 4. |

Children of a model or of a prefab:

| Prefix | Meaning |
|---|---|
| none | Always drawn. |
| `opt_<name>` or `opt_<name>_p<NN>` | Drawn NN% of the time (50% by default). |
| `one_<group>_<name>` or `..._w<N>` | Exactly one of each `<group>` is drawn; weight N from 1 to 16 (1 by default). |
| `col_<name>` | Not drawn: its box is solid. A cube Empty works too. |
| `sock_<name>` (an Empty) | A named place. `sock_pad` is a landing pad on a roof. |
| `_...`, `preview...`, cameras, lights | Ignored. |

Example: `one_roof_flat`, `one_roof_dome_w2` and `opt_antenna_p40` give a flat roof one time in three,
a dome two times in three, and an antenna four times in ten.

Without `col_` children, the solid boxes are worked out from the triangles: eight bands of the
model's height, each the box round what is in it (what is see-through or only glows is left out).

## 4. Variants and prefabs in Blender

A prefab puts models together. In Blender, make an Empty `pf_<name>`, and under it:

- Empties `ref_<model>`: the model stands there. `ref_house` takes any variant of `house`, chosen for
  each instance; `ref_house-b` always takes that one. Move, turn (about the vertical) and scale the
  Empty; a negative X scale mirrors the model.
- Meshes: a model of their own, placed where they stand.
- `col_` and `sock_` children, as above. `col_` boxes replace the models' own solid boxes.
- Prefixes combine from the left: `opt_ref_antenna_p30` is a reference to `antenna`, kept 30% of the
  time.

`pf_scifi_block.glb` in the samples is an example.

## 5. The `.wxprefab` format

A text file beside the models says more: for which era, on which lots, how often, or which
construction piece. `#` starts a comment; a wrong line is skipped with a warning naming the file and
the line, an error inside a prefab drops that prefab only.

```
wxprefab 1
prefab garden-tower
  use city scifi                 # or: use build <piece>, use preview
  part scifi_tower_hd            # a model, or a family (any variant)
  part garden at 0 0 14 yaw 180 optional 300   # 30% of the time
  share 400                      # of the lots that fit, 400 in 1000 take it
  tint #c8ccd2 #a7b0ba           # colours for the tint_ materials, one per building
end
```

| Line | Meaning |
|---|---|
| `use city <era>...` | A building of those eras' cities: `prehistoric`, `medieval`, `industrial`, `scifi`. |
| `use build <id or name>` | The look of a construction piece (names in `data/prefabs/build.wxprefab`: `watch-tower`, `habitat-pod`...). |
| `use preview` | Only for the preview (the default). |
| `fit footprint` or `fit none` | Scaled to fill the lot (default), or not. |
| `scale <min> <max>` | The scale it may take (default 0.8 to 1.25). A lot that would need more is left alone. |
| `height <min> <max>` | Its height compared with the building it replaces (default 0.6 to 1.6). |
| `height-m <min> <max>` | Its height in metres. |
| `share <0..1000>` | How many lots in a thousand take it, among those it fits (default 250). |
| `weight <1..16>` | Against the other prefabs that fit the same lot (default 1). |
| `mirror x` | May be mirrored, at random. |
| `facing gate` or `facing fixed` | Turned towards the gate (default), or always facing south. |
| `part <model> [at x y z] [yaw deg] [scale s] [mirror] [optional <permille>] [group <g> [weight w]]` | What it is made of. `part pf_<prefab>` puts another prefab in. |
| `tint #rrggbb ...` | The palette of the `tint_` materials. |
| `collide auto` | Solid where the models are (default). |
| `collide <x> <z> <bottom> <top> <halfW> <halfD>` | Solid boxes of your own instead, repeatable. |
| `socket <name> <x> <y> <z> [yaw deg]` | A named place, repeatable. |

Positions are in the model's metres: z towards the front, y up, and x to the left of someone looking
at the front (that is, east when the front looks north).

A model whose name holds an era word gets the same thing without any file, as if one had been
written: `prefab city:<model>` with `use city <era>`, the defaults above and `part <model>`. Writing
`prefab city:<model>` yourself replaces it: a larger `share`, other limits, or `share 0` to keep it
out of the cities.

## 6. Materials

The Principled BSDF as glTF writes it: base colour, metallic, roughness (factors and textures),
normal map, ambient occlusion, emission with its strength, alpha (BLEND, or MASK with a cutoff),
clearcoat (Coat weight and roughness), vertex colours. Textures should be PNG; JPEG works only if the
game was built with libjpeg.

- `tint_<name>`: the base colour is multiplied by the building's tint (see `tint` above).
- `built_<name>`: takes the material the player chose (construction pieces).

A smooth clearcoat (roughness under 0.1) is taken for glazing, and mirrors the sky as the windows of
the city do: give it to opaque glass facades. Windows do not light up at night by themselves; what
must glow at night needs an emission of its own.

Limits: reflections show the sky, not the other buildings; the clearcoat is an approximation; glass
is drawn with its alpha (transmission and volume are not read).

## 7. Exporting

| Setting | Value |
|---|---|
| Format | glTF Binary (.glb), or glTF Separate (.gltf with its .bin and pictures beside it) |
| Include | Selected objects if the scene holds helpers; Custom Properties not needed |
| Transform | +Y Up |
| Geometry | Apply Modifiers, UVs, Normals; Tangents if you like; Vertex colours if used |
| Images | Automatic (PNG) |
| Compression (Draco) | off: such a file is refused |
| Animation | off, ignored |

A file that cannot be used is refused with the reason, and the rest of the folder is read anyway.

## 8. Preview

A model or a prefab alone on the plaza, 120 m north of the gate, its front to the
camera:

```bash
./build/wormhole --model assets/models/my_tower.glb
./build/wormhole --prefab pf-or-prefab-name --model-camera 0,1.7,40,0,10,60
```

`--model-camera x,y,z,yaw,pitch,fov` is the camera in the site's metres (x east, y up, z north) and
degrees (yaw from north towards east). For a capture without a window or sound:
`--hidden --mute --size 640x360 --screenshot out.ppm`.

The camera stays where it was put until you walk. The model shown this way is not solid.

Two more options, for the preview and the game alike: `--no-models` ignores `assets/models`, as if it
were empty, and `--model-texture-size <pixels>` limits the side of the models' pictures (2048 by
default) when memory is short.

## 9. The checker

```bash
./build/wx_model_check assets/models                       # a folder, or one file
./build/wx_model_check assets/models --decode --city 1     # decode the pictures, dress a city
```

It reads the files exactly as the game does, and never needs them converted.

## 10. Who gets what: choices and multiplayer

Which lots take a model, which variant, which optional parts, which tint: everything is drawn from
the planet's and the building's seeds and from the names, never from chance. The same files give the
same city on every machine, and the order of the files does not matter. Adding a variant only changes
the buildings that now take it.

Players must hold the same `assets/models` for their cities to look the same; the game logs a
fingerprint of the folder at start, which must match. The collisions with a city's buildings are
worked out by each player's game from what it draws. Construction pieces always collide as their
built-in boxes, whatever their look, so a player without the models can build with one who has them.

## 11. Samples and licence

`python3 tools/make_sample_models.py --assets assets` makes small CC0 samples with Blender in
`assets/models/samples`: two variants of a kiosk with optional parts, a prefab made in Blender, a
watchtower for the construction piece of that name, and `samples.wxprefab`.

Only use models that you made, or CC0 ones; keep their source beside them. Model files are never
committed to Git, except the small test fixtures in `tests/fixtures/models`, made by the same script.
