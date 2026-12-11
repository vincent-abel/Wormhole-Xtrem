# Models of buildings

How to make a building in Blender and have the game use it: as a building of the cities, as the look
of a construction piece, or in the preview.

## 1. Quick start

1. In Blender, model the building in metres, standing on the ground at the world origin, its front
   facing **-Y** (what Front view, numpad 1, shows).
2. Name the object after its era: `scifi_my_tower` (eras: `prehistoric`, `medieval`, `industrial`,
   `scifi`). That alone makes it a building of that era's cities, on the lots that are about its size:
   see the sizes in section 5.
3. File > Export > glTF 2.0, format **glTF Binary (.glb)**, into `assets/models/` (any sub-folder).
4. Check it: `./build/wx_model_check assets/models/my_tower.glb --decode`. It prints the model, its
   size, parts, materials with their factors and textures, the prefabs and every warning;
   `--city SEED` says on how many lots of a city it fits, what is in the way on the others, and which
   buildings take it. When a prefab uses models of other files, check the whole folder instead.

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
`SciFi Tower.001` is `scifi_tower`. Use only letters without accents, digits, `_` and `-`: anything else
is left out (`Café` is read as `caf`, with a warning for a model or a prefab), and two names that differ
only by it become the same one. Two models of the same name: the first file in alphabetical order wins.

| Name | Meaning |
|---|---|
| `<name>` at the top of the scene | A model. |
| `<family>-<variant>` (variant: 1 to 3 letters or digits) | A variant: `house-a` and `house-b` are the family `house`. |
| `<name>_lod1`, `<name>_lod2` | A coarser version of `<name>`, for far away: from about 500 m and 1500 m. Big models (20 000 triangles and more) that bring none get two made when they are read, from 150 m and 450 m. |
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

Optional and one-of parts may stand inside one another: what is in a part that is left out is left out
with it, and the groups inside a part are its own.

A child may have coarser versions too, beside it or inside it: `window` and `window_lod1` replace one
another, and the rest of the model stays. A `_lod1` child that bears the name of the model itself
replaces the whole model; one that bears no name of its neighbours is ignored, with a warning.

Without `col_` children, the solid boxes are worked out from the triangles: eight bands of the
model's height, each a box from the ground up round what is in it (what is see-through or only glows is
left out).

A model that is really open below is told apart: a bridge between two towers, an arch, a canopy on
pillars. There the bands are divided into several boxes, so that one walks or flies through, and what
hangs over the way is solid from its underside only. An opening counts from 1.5 m wide and 2.2 m
high, under a roof that reaches 2 m out or more, give or take the small cells it is measured
in (0.25 m, or 1/160 of the width of a large model); narrower ledges are solid down to the ground.
See-through glass closes an opening, so a lobby behind panes stays shut; in such a model it is solid.
When the result does not suit, give `col_` boxes: they are taken as they are. `wx_model_check` lists the
raised boxes.

## 4. Variants and prefabs in Blender

A prefab puts models together. In Blender, make an Empty `pf_<name>`, and under it:

- Empties `ref_<model>`: the model stands there. `ref_house` takes any variant of `house`, chosen for
  each instance; `ref_house-b` always takes that one. Move, turn (about the vertical) and scale the
  Empty; a negative X scale mirrors the model.
- Meshes: drawn where they stand. They belong to this prefab: duplicates (`post`, `post.001`) and
  meshes of the same name in other prefabs stay apart, and no `ref_` reaches them. They have no
  `_lod1`: make a model of its own and refer to it when you need one.
- `col_` and `sock_` children, as above. `col_` boxes replace the solid boxes of everything in the
  prefab.
- Prefixes combine from the left: `opt_ref_antenna_p30` is a reference to `antenna`, kept 30% of the
  time.
- `ref_pf_<prefab>` puts another prefab in (up to four inside one another). It comes or goes as a whole,
  with its boxes and its sockets, and chooses its own parts for each place it stands in.

The prefab made by `pf_my_yard` is called `my_yard`.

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

A prefab is declared without `pf_` (it is dropped when written); names follow section 3.

| Line | Meaning |
|---|---|
| `use city <era>...` | A building of those eras' cities: `prehistoric`, `medieval`, `industrial`, `scifi`. |
| `use build <id or name>` | The look of a construction piece (names in `data/prefabs/build.wxprefab`: `watch-tower`, `habitat-pod`...). |
| `use preview` | Only for the preview (the default). |
| `fit footprint` or `fit none` | Scaled to fill the lot (default), or not. |
| `scale <min> <max>` | The scale it may take (default 0.8 to 1.25). A lot that would need more is left alone. Not for construction pieces, which keep the size they collide at. |
| `height <min> <max>` | Its height compared with the building it replaces (default 0.6 to 1.6). |
| `height-m <min> <max>` | Its height in metres. |
| `share <0..1000>` | How many lots in a thousand take it, among those it fits (default 250). |
| `weight <1..16>` | Against the other prefabs that fit the same lot (default 1). |
| `mirror x` | May be mirrored, at random. |
| `facing gate` or `facing fixed` | Turned towards the gate (default), or always facing south. |
| `part <model> [at x y z] [yaw deg] [scale s] [mirror] [optional <permille>] [group <g> [weight w]]` | What it is made of. `part pf_<prefab>` puts another prefab in, as in section 4; only its parts, boxes and sockets count there. |
| `tint #rrggbb ...` | The palette of the `tint_` materials. |
| `collide auto` | Solid where the models are (default). |
| `collide <x> <z> <bottom> <top> <halfW> <halfD>` | Solid boxes of your own instead of those of everything in the prefab, repeatable. What is below `<bottom>` is free: one walks under it when it is 1.8 m or more above the floor, and the ship flies under it when it fits. A bottom up to 0.6 m counts as the ground. `col_` boxes work the same way. |
| `socket <name> <x> <y> <z> [yaw deg]` | A named place, repeatable. |

Positions are in the model's metres: z towards the front, y up, and x to the left of someone looking
at the front (that is, east when the front looks north).

The lots of a metropolis, in metres (smallest, median, largest, over five planets):

| Era | Short side | Long side | Height of the building there |
|---|---|---|---|
| `prehistoric` | 15, 19, 27 | 15, 24, 27 | 4, 8, 14 |
| `medieval` | 18, 23, 40 | 19, 29, 42 | 8, 15, 72 |
| `industrial` | 24, 30, 44 | 24, 38, 44 | 13, 26, 68 |
| `scifi` | 26, 33, 48 | 26, 42, 48 | 9, 27, 151 |

With `fit footprint` the prefab is scaled until it touches the sides of the lot, and that scale must lie
within `scale`, then its height within `height`. The footprint is measured from the origin, the same on
both sides: a model that is off its origin counts as wider than it is. So a house 10 m wide is never
used as it is: put several in a prefab that fills a lot, or give it a wider `scale` and `height`.
`wx_model_check --city` says which limit is in the way.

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
- `dark_<name>`: glazing without lights at night (see below). Comes first: `dark_tint_glass`.

A smooth clearcoat (roughness under 0.1) is taken for glazing, and mirrors the sky as the windows of
the city do: give it to opaque glass facades.

At night the game lights rooms behind such glazing, as in the city's own towers: a little over half of
them, warm or cool, drawn for each building from where it stands. A room is 3 m wide and 3.5 m high in
the model's own axes and metres, from its origin. A light shows where the metallic-roughness
picture is smooth (roughness under 0.06, fading out to 0.26), so that frames and floors stay dark;
without that picture, the game draws a floor and a thin wall between the rooms. Faces that look up or
down, see-through glass (BLEND) and all other materials get no light, and by day there is none.

- To keep a facade dark, name its material `dark_<name>`.
- To light it your own way, give the material an emission: any emissive picture, or an emissive colour
  that is not black, takes the place of the game's rooms. It glows by day too.
- `wx_model_check` says `lit-at-night` beside the materials that get the game's rooms.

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
./build/wormhole --prefab my_yard --model-camera 0,1.7,40,0,10,60
```

`--model` shows the first prefab written in the file, or its first model when it holds none, and names
the others in the terminal. `--prefab` takes the name of a prefab (`my_yard` or `pf_my_yard`), of a model,
or of a family. Optional parts, variants and tints are drawn as they would be for one building: add
`--model-seed N` (0, 1, 2...) to see other draws.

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
./build/wx_model_check assets/models --city 1 --era medieval
```

It reads the files exactly as the game does, and never needs them converted. Given one file, it knows no other: a prefab that uses the models of another
file is then said to be dropped, and is right once the folder is checked.

## 10. Who gets what: choices and multiplayer

Which lots take a model, which variant, which optional parts, which tint: everything is drawn from
the planet's and the building's seeds and from the names, never from chance. The same files give the
same city on every machine, and the order of the files does not matter. Adding a variant only changes
the buildings that now take it.

Players must hold the same `assets/models` for their cities to look the same; the game logs a
fingerprint at start, which must match. It covers what decides the buildings: names, sizes, parts and
their chances, solid boxes, sockets and prefabs; not the exact shapes, the materials and the pictures,
which change only what each player sees. The collisions with a city's buildings are
worked out by each player's game from what it draws. Construction pieces always collide as their
built-in boxes, whatever their look, so a player without the models can build with one who has them.

## 11. Samples and licence

`python3 tools/make_sample_models.py --assets assets` makes small CC0 samples with Blender in
`assets/models/samples`: two variants of a kiosk with optional parts, a prefab made in Blender, a
watchtower for the construction piece of that name, and `samples.wxprefab`.

The cities of three eras have generators of their own, which write six detailed buildings each, with
their previews, into a folder of your choice (Blender 5, with numpy and Pillow):

```bash
blender -b --python tools/build_prehistoric_buildings.py -- /path/to/models/prehistoric
blender -b --python tools/build_medieval_buildings.py -- /path/to/models/medieval
blender -b --python tools/build_industrial_buildings.py -- /path/to/models/industrial
```

Put the folders in `assets/models` (or link them there) and add a `.wxprefab` beside each to say how
common each building is: with `share 1000` on all of them and a `weight` per building, every lot of
that era takes one, the houses often and the landmarks rarely. Each generator also accepts the names of
some of its buildings, and `--no-preview`.

Only use models that you made, or CC0 ones; keep their source beside them. Model files are never
committed to Git, except the small test fixtures in `tests/fixtures/models`, made by the same script.
