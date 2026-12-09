# Wormhole-Xtrem

A 3D space game in OpenGL: an endless procedural universe of galaxies that you can cross with your ship,
from the void between galaxies down to the ground of a planet, without any loading screen. The home
galaxy has the size of the Milky Way (120,000 light-years across, about 90 billion stars).

Everything is generated from a seed. The same seed always gives the same universe: the same galaxies at
the same place, with the same stars at the same coordinates, the same planets, terrain, nebulae and
black holes.

## What you can do

- Fly your ship, seen from a chase camera or from the cockpit, with flight instruments: speed and
  altitude gauges, an artificial horizon near planets, the hyperdrive panel and a target indicator.

- Save your position with `F5` and come back to it with `F9`, or at the next start with `--load`. The
  save holds the seed of the universe, so it brings you back to the same place whatever seed the
  game was started with.
- Leave the ship on foot once landed, walk around, and call the ship to you when it is far.
- Fly between the towers of a city: buildings, the gate's platform and its ring are solid, the ship
  slides along what it meets, and it can land on a roof.
- Use the gate network: a ring gate stands on one world of every 64-light-year cell that has a suitable
  planet, the most hospitable one of the cell's first star. Walk to its console, dial a seven-symbol
  address (by clicking the symbols or typing their keys), watch the signs of the address light up on
  the ring as the seven lamps lock, and walk through to the other world. The console lists the gates
  nearby; planets and stars show their gate address in their info bubble.
- Visit the cities that surround the gates on worlds with air: a paved plaza, streets with their
  markings, hundreds of buildings, people walking, aircars flying over the streets.
- See the whole galaxy from outside, then fly into it.
- Travel to other galaxies, without limit: spirals, barred spirals, ellipticals, lenticulars, irregulars,
  ring galaxies and dwarfs. They are visible from afar with their real shape; hover one for its name,
  type, distance, size and star count, click it and jump. The destination is generated during the jump.
- Fly up to and through nebulae: emission and reflection nebulae, planetary nebulae, supernova remnants
  and dark clouds.
- Approach black holes: a supermassive one at the centre of most galaxies, stellar ones among the stars.
  They bend the light of everything behind them. Inside 15 horizon radii the ship is pulled in; inside 3
  it is lost, falls to the horizon and comes out of a wormhole somewhere else (elsewhere in the galaxy
  for a stellar hole, in another galaxy for a supermassive one).
  Press `G` to target the one at the centre of the galaxy from anywhere, then `J`: the jump ends where
  it fills the view, outside its pull, and each further `J` halves the distance, down to twice the
  point of no return.
- Fly at realistic speeds: the engines never exceed the speed of light. To cross the distances between
  planets, stars or arms of the galaxy, jump through hyperspace.
- Hover any star to open an info bubble: name, coordinates, spectral class, temperature, mass, radius,
  luminosity and the list of its planets.
- Fly close to a star (half a light-year) to enter its system. Its planets appear with their labels,
  and hovering one shows its type, size, gravity, temperature, moons and whether you can land.
- Go down to a planet and land on it. Rocky, desert, ice, lava, ocean and terran worlds have a solid
  surface with terrain down to about two metres of detail. Gas giants and ice giants have none: the
  ship is held above their cloud tops.

## Setup

You need a C++20 compiler, CMake 3.20 or later, GLFW 3 and libepoxy, and a graphics card with
OpenGL 4.5. On Ubuntu:

```bash
sudo apt install build-essential cmake pkg-config libglfw3-dev libepoxy-dev
```

Build:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build -j
```

Run the tests (they need no graphics card):

```bash
ctest --test-dir build --output-on-failure
```

## Usage

Sound (a soft generated music and effects) needs the PulseAudio client library at run time, which
PulseAudio and PipeWire desktops provide; without it the game runs silently.

```bash
./build/wormhole
```

| Option | Effect |
|---|---|
| `--seed N` | Galaxy seed (default 42). |
| `--pos X,Y,Z` | Start at these galactic coordinates, in light-years. |
| `--jump X,Y,Z` | Start with a hyperspace jump to these galactic coordinates. |
| `--jump-galaxy X,Y,Z` | Start with a hyperspace jump to the galaxy of this universe cell. |
| `--galaxy X,Y,Z` | Start in the galaxy of this universe cell instead of the home galaxy. |
| `--list-galaxies` | Print the galaxies around the home galaxy, with their cell, type and distance, and quit. |
| `--scene NAME` | Start at a ready-made place: `far` (outside the galaxy), `disk` (inside it), `system`, `orbit`, `surface`, `tour` (a demonstration: hyperspace to a star, then to a planet, down to the plaza of a city, then on foot to the gate, which is dialled and walked through), `city` (on foot in a city), `gate` (in front of a gate being dialled), `gatetour` (the part of the demonstration that is on foot), `ship` (on foot, looking at the parked ship), `nebula`, `blackhole`, `capture` (falling into the central black hole) or `intergalactic`. |
| `--planet TYPE` | Planet used by the `system`, `orbit`, `surface` and `tour` scenes: `lava`, `barren`, `desert`, `terran`, `ocean`, `ice`, `gas`, `icegiant`, `city` (a gate world with a city; the `tour` scene's choice when none is given) or `gate` (a gate world without one). |
| `--ship-view E,N` | Where the `ship` scene stands, in metres east and north of the ship (default `26,24`). |
| `--load` | Start from the saved position, in the universe of its seed. |
| `--save-file PATH` | File where `F5` saves the position and `F9` or `--load` reads it. Default: `wormhole-xtrem/position.txt` in your data directory (`$XDG_DATA_HOME`, or `~/.local/share`). |
| `--save-at S` | For scripted checks: save the position S seconds after the start. |
| `--fly SPEED` | For scripted checks: the ship flies straight ahead at SPEED metres per second (for instance into a building, with `--scene surface --planet city`). |
| `--record DIR` | Save every frame into `DIR` as PPM images, 30 per simulated second, each one taken once everything in view has loaded, with the soundtrack in `DIR/sound.wav`. `--record-seconds S` sets the length (default 40). |
| `--size WxH` | Window size (default 1600x900). |
| `--fullscreen` | Use the whole primary monitor. |
| `--cockpit` | Start in the cockpit view instead of the chase view. |
| `--mute` | No music and no sound effects. |
| `--screenshot FILE` | Save a PPM image once everything is loaded, then quit. Add `--hidden` to do it without showing a window, and `--mouse X,Y` to place the cursor. |

### Controls

| Input | Action |
|---|---|
| `W` / `S` | Forward / back |
| `A` / `D` | Left / right |
| `R` / `F` (or `Space` / `Ctrl`) | Up / down |
| Right mouse button held, or arrow keys | Look around |
| `Q` / `E` | Roll |
| Mouse wheel | Throttle, from x0.02 to x50 (never faster than light) |
| `Shift` | Ten times faster |
| Mouse over a star, planet, nebula or galaxy | Info bubble |
| Left click | Set the hovered object as the target |
| `J` | Hyperspace jump to the target; with no target, straight ahead |
| `PgUp` / `PgDn` | Distance of a jump straight ahead, from 0.001 to 100,000 light-years |
| `X` | Abort the jump (the ship drops out where it is), or clear the target |
| `H` | Level the ship with the horizon of the nearest planet |
| `F5` / `F9` | Save the position (with the seed) / load it back |
| `G` | Target the black hole at the centre of the galaxy |
| `[` / `]` | Darker / brighter stars |
| `V` | Switch between the chase view and the cockpit view |
| `E` | Landed: leave the ship. On foot: board the ship, or use the gate console, when next to them |
| `C` | On foot: call the ship, which lands a few steps ahead |
| `F1` | Show or hide the controls |
| `F2` | Show or hide the flight details panel |
| `Esc` | Quit |

To make a film of the demonstration (the folder must exist; the recording stops by itself when the
demonstration ends, after a little under two minutes):

```bash
./build/wormhole --hidden --scene tour --record frames --record-seconds 200
```

```bash
ffmpeg -framerate 30 -start_number 1 -i frames/frame_%05d.ppm -i frames/sound.wav -c:v libx264 -crf 20 -pix_fmt yuv420p -c:a aac tour.mp4
```

The ship's speed follows the distance to the nearest star, planet or ground, up to the speed of light:
it slows down by itself to a few metres per second near the ground. The throttle multiplies that speed.

### Hyperspace

At light speed the nearest star is years away, so long trips go through hyperspace. Click a star or a
planet to target it, then press `J`: the drive charges for a second and a half, the ship turns to its
target, and a window on hyperspace opens ahead of it. The ship lunges through, the stars drawn out
into streaks, and flies along a tunnel of blue cloud whose walls sweep past it; at the far end a
window on normal space opens in the same way. A jump lasts at least 12.5 seconds, even between two
planets of a system, of which more than 10 are spent in the tunnel: about 15 seconds to a nearby
star, 25 across the galaxy and 31 to another galaxy. A jump to a star ends just outside its outermost planet; a jump
to a planet ends three radii from its centre; a jump to a galaxy ends outside it, facing it. Moving
during the charge cancels the jump.

A jump to another galaxy waits in the tunnel until that galaxy has been generated (one or two seconds
on worker threads), then continues.

## How it works

- **Universe.** Space is cut into cells of about two million light-years, indexed by 64-bit integers.
  A cell holds at most one galaxy, a pure function of the seed and the cell. Each galaxy has its own
  frame, and the ship's position is kept in the frame of the galaxy it is in, so precision does not
  depend on how far that galaxy is.
- **Galaxy shapes.** One density model (disk with arms or a ring, spheroid, bar, clumps) covers every
  type through its parameters.
- **Stars.** The stars are split into four brightness levels, each on its own grid of cubic cells
  (16, 64, 256 and 1024 light-years). A cell is a pure function of the seed, the level and the cell
  coordinates. The rare, very bright stars are generated once for the whole galaxy (about 1.8 million);
  the fainter ones are generated on worker threads for the cells around the ship and dropped behind it.
- **Systems.** The star's properties and its planets derive from the star's own seed, so the info bubble
  and the system you enter always agree.
- **Planets.** A planet is a cube projected onto a sphere, cut into a quadtree of terrain chunks that
  refine around the ship. Heights come from layered noise evaluated in double precision. On top of the
  mesh, the shader adds grain and relief at three sizes on the ground, planet-wide markings, waves on
  liquids, clouds and turbulent bands on gas giants. Clouds are one field of noise, drawn on the ground
  from above their layer and in the sky from below it, where they drift with the wind. The star's
  disc shows boiling cells and dark spots.
- **Gates.** A gate's address is its cell's coordinates packed into 36 bits, scrambled by steps that
  can each be undone, and written with seven symbols out of 36: every valid address names one cell and
  every gate has one address. The ground around a gate is levelled by the terrain function itself, so
  the site is the same at every level of detail.
- **Exposure.** The picture adapts to where the ship is, as an eye would. Outside a galaxy the
  exposure rises so that its whole body shows; inside, the glow of its body drops to a faint band and
  vanishes around the ship, where the stars are drawn one by one; where stars crowd, near the centre,
  the exposure drops again, so the sky stays dark between them and other galaxies remain in sight.
- **Saved positions.** A save is a short text file, one named value per line: the seed, the galaxy's
  cell, the position and attitude, the star system, whether the pilot is on foot, and where the ship is
  parked. Numbers are written with 17 significant digits, so the position read back is the very same.
  Since everything else is generated from the seed, nothing more needs saving.
- **Collisions.** What is solid on a gate site is described once, in the site's own metres: the
  tiers of each building, the platform's steps, the ring, the console. The ship is a handful of balls
  moved in steps shorter than the smallest of them, so it cannot pass through a wall at any speed.
- **Ground materials.** Six tileable 1024-pixel textures (grass, rock, sand, snow, regolith, basalt)
  with normal maps are generated at start-up and projected on the terrain along three axes, at two
  sizes, blended by the share of each material at each point.
- **Sound.** Everything is synthesised sample by sample: no audio file is shipped.
- **Ship.** A survey corvette whose mesh is built from code: a broad hull with a blunt bow, a bridge,
  two fuel tanks, three engine bells, landing legs and a boarding ramp. Its shader lays the plating
  (seams, fasteners, heat-shield tiles, portholes, grime) from the model's own coordinates. The sensor
  dish turns, the position lights blink, the flames flicker, the hull leans into its turns and glows
  when it meets air at speed, and the ramp comes down when the pilot steps out.
- **Sites.** The ground of a gate site is a disc laid over the levelled terrain, on which a shader
  draws the slabs of the plaza, the roadways, the pavements and the lots. Buildings are boxes stacked
  in tiers, with facades, shop fronts, roofs and lights drawn by their shader; lit windows change
  through the night. Walkers are jointed figures whose legs and arms are moved in the vertex shader.
- **Nebulae.** Each is a sphere of noise-shaped gas, ray-marched per pixel.
- **Black holes.** The finished picture is bent by integrating the path of light for every pixel, which
  gives the shadow, the photon ring and an accretion disk that wraps over the hole.
- **Precision.** Positions are kept in light-years in the galaxy and in kilometres relative to the star
  inside a system, and everything is drawn relative to the camera with a reversed depth buffer.

The generation code (`src/galaxy`, `src/planet`) has no graphics dependency. `tools/gen_font.py`
rebuilds the embedded HUD font from the system's monospace font.
