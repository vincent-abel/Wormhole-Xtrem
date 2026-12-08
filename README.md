# Wormhole-Xtrem

A 3D space game in OpenGL: one procedural galaxy of about 90 billion stars that you can cross with your
ship, from the view of the whole spiral down to the ground of a planet, without any loading screen.

Everything is generated from a seed. The same seed always gives the same galaxy: the same stars at the
same coordinates, with the same planets and the same terrain.

## What you can do

- See the whole galaxy from outside, then fly into it.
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

```bash
./build/wormhole
```

| Option | Effect |
|---|---|
| `--seed N` | Galaxy seed (default 42). |
| `--pos X,Y,Z` | Start at these galactic coordinates, in light-years. |
| `--scene NAME` | Start at a ready-made place: `far` (outside the galaxy), `disk` (inside it), `system`, `orbit` or `surface`. |
| `--size WxH` | Window size (default 1600x900). |
| `--fullscreen` | Use the whole primary monitor. |
| `--screenshot FILE` | Save a PPM image once everything is loaded, then quit. Add `--hidden` to do it without showing a window, and `--mouse X,Y` to place the cursor. |

### Controls

| Input | Action |
|---|---|
| `W` / `S` | Forward / back |
| `A` / `D` | Left / right |
| `R` / `F` (or `Space` / `Ctrl`) | Up / down |
| Right mouse button held, or arrow keys | Look around |
| `Q` / `E` | Roll |
| Mouse wheel | Throttle, from x0.02 to x20000 |
| `Shift` | Ten times faster |
| Mouse over a star or a planet | Info bubble |
| Left click | Set the hovered star or planet as the target |
| `G` | Autopilot to the target (any movement key cancels it) |
| `X` | Clear the target |
| `H` | Level the ship with the horizon of the nearest planet |
| `[` / `]` | Darker / brighter stars |
| `F1` | Show or hide the controls |
| `Esc` | Quit |

The ship's speed follows the distance to the nearest star, planet or ground: it moves light-years per
second between the stars and slows down by itself to a few metres per second near the ground. The
throttle multiplies that speed.

## How it works

- **Stars.** The stars are split into four brightness levels, each on its own grid of cubic cells
  (16, 64, 256 and 1024 light-years). A cell is a pure function of the seed, the level and the cell
  coordinates. The rare, very bright stars are generated once for the whole galaxy (about 1.8 million);
  the fainter ones are generated on worker threads for the cells around the ship and dropped behind it.
- **Systems.** The star's properties and its planets derive from the star's own seed, so the info bubble
  and the system you enter always agree.
- **Planets.** A planet is a cube projected onto a sphere, cut into a quadtree of terrain chunks that
  refine around the ship. Heights come from layered noise evaluated in double precision.
- **Precision.** Positions are kept in light-years in the galaxy and in kilometres relative to the star
  inside a system, and everything is drawn relative to the camera with a reversed depth buffer.

The generation code (`src/galaxy`, `src/planet`) has no graphics dependency. `tools/gen_font.py`
rebuilds the embedded HUD font from the system's monospace font.
