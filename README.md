# Relays of Dawn

A 3D space game in OpenGL: an endless procedural universe of galaxies that you can cross with your ship,
from the void between galaxies down to the ground of a planet, without any loading screen. The home
galaxy has the size of the Milky Way (120,000 light-years across, about 90 billion stars).

Everything is generated from a seed. The same seed always gives the same universe: the same galaxies at
the same place, with the same stars at the same coordinates, the same planets, terrain, nebulae and
black holes.

## What you can do

- Fly your ship, seen from a chase camera or from the cockpit, with flight instruments: two arc
  gauges round the centre of the view (speed on the left, altitude or range on the right), an
  artificial horizon near planets, the hyperdrive panel and a target indicator. The interface
  scales with the window, so it reads the same at 720p and at 1440p.
  The chase camera lags a little behind the ship; drag with the left button to look round it,
  `Ctrl` + wheel to move it nearer or further, `B` to bring it back, `Tab` to capture the mouse.
  The cockpit (`V`) is a room built in 3D under the canopy on the hull's back: struts and
  glass that looks out over the nose, a dashboard whose three screens show the
  speed, the throttle, the altitude or range, the target, the hyperdrive, the heading and the horizon,
  side consoles with the throttle and the stick, a seat. The sun comes in through the panes and the
  struts throw their shadows; at night and in space the screens and the keys light the room. The
  pilot's head is pressed back when the engines push and swings in the turns; hold the left button
  to look round the room.

- Save your position with `F5` and come back to it with `F9`, or at the next start with `--load`. The
  save holds the seed of the universe, so it brings you back to the same place whatever seed the
  game was started with. It also holds the world's clock, so you come back at the same hour of the
  day (on a server, at the server's hour, on the same ground). Positions saved before planets
  turned are still read.
- The game opens on its title menu, with nothing loaded yet: Play, Multiplayer, load the saved
  position, a new galaxy from a seed, the tutorial, sound levels, key bindings, Quit. The galaxy is built only
  once you choose. Any place asked on the command line (`--scene`, `--load`, `--pos`,
  `--server`...) skips the title menu.
- Multiplayer, from the title menu or from the game's menu: type the server's address
  (`host` or `host:port`, port 7777 by default) and your name, then Connect; Disconnect leaves the
  server and you keep playing alone. A server is started with
  `./build/wormhole-server --port 7777 --db wormhole-server.db`; it and the players must use the
  same seed (42 unless `--seed` is given to both), and be of the same version. The server keeps the
  names of the worlds, the gates lit and the resources taken (gone for everyone for a day), and tells
  every player at once; what you did alone stays in your own file and is not sent to it. There are no
  accounts yet: the server trusts the name a player gives, and what he says his ship carries. It
  checks that a gate or a resource exists and was not lit or taken before, but not that the core
  set in a gate was ever picked up, so a modified game can cheat. Play with people you trust.
- Name the worlds you find. When a probe locks a world nobody has named, the HUD proposes it for a
  while; `F3` opens a field for the name (32 letters, digits, spaces or hyphens), Enter gives it, Esc
  leaves. Later, `F3` near a known world without a name does the same, and so does `/claim NAME` in
  the chat. The first name stays, and is shown beside the code, which never changes: `New Terra
  [K49X-2M7Q]`. The planets of Sol keep theirs. `L` opens the directory: the worlds, with who
  discovered them and who relit their gate, then at a second press the table of the discoverers.
- Bookmark the system or the planet you are at with `N`. The BOOKMARKS tab at the top right of the
  HUD (or `O`) opens the list beside the view, without pausing the game: each bookmark with how far
  it is (the one of the place you are at in amber), Go and x (remove) buttons, and "Add this place".
  Click a bookmark or Go, or choose it with Up / Down and press Enter; `Delete` removes the chosen
  one, Esc or `O` closes the list. Esc > Bookmarks shows the same list in the menu. A bookmark
  picked becomes the target, so `J` takes you there (its star first when it is in another system,
  then the planet; its galaxy first when it is in another galaxy). Each universe (seed) shows only its own bookmarks, up to 30; all are kept in `bookmarks.txt`
  beside the saved position.
- Find what the worlds hide with the scanner and the probes. Until a world is found, its info bubble
  shows only what a telescope tells (type, orbit, mass, gravity, temperature, atmosphere); its code,
  its civilization, its gate and its city stay hidden. `Y` lists the raw signatures round the ship;
  `U` launches a formation of probes, `I` scans with it, and a signature locked at 100 % is found for
  good: targeted for `J`, ready for a bookmark, and published to the server's directory when you
  are online. See [Scanning with probes](#scanning-with-probes).
- Learn by doing with the Tutorial, in the title menu or the game's menu: six lessons (flying, landing
  and walking, scanning, energy cores, building, ring gates). A panel says what to do next, with
  your own keys, and goes on once you have done it; `F4` skips a step, or goes on to the next lesson. They are
  played in a universe apart: your own game, set aside meanwhile, comes back as you left it. The
  guide, on the same menu page, explains it all in ten pages to read.
- Press `Esc` for the menu, which pauses the game: multiplayer, the tutorial, the ship's design (the
  modern courier, faceted and armoured, the classic one with an engine in each wing, or the runic one, a
  hammer-headed hull of brushed alloy with blue drives and a cockpit of its own; it changes at once), sound levels (master, music, effects), key bindings (click an action, press its new key), save,
  load, a new galaxy from a seed you type or draw at random, and quit. The sound levels, the keys, the
  ship's design, the last server and your name are kept in `wormhole-xtrem/settings.txt` in your
  configuration directory.
- Leave the ship on foot once landed: the pilot walks out from the hull. Walk around, and call the
  ship to you when it is far: it flies in and lands on open ground. Engines raise dust near the ground,
  hot exhaust shimmers in air, and a fast entry wraps the hull in plasma.
- Fly between the towers of a city: buildings, the gate's platform and its ring, the trees and the
  fountains are solid. The ship slides along what it meets and can land on a roof; the chase camera
  comes nearer rather than enter a building; on foot you go round walls, the console and the parked
  ship, and you fall if you step off a roof.
- Use the gate network: a ring gate stands on one world of every 64-light-year cell that has a suitable
  planet, the most hospitable one of the cell's first star. Walk to its console and dial a seven-symbol
  address (by clicking the symbols or typing their keys). The ring carries a band of the 36 signs that
  turns, like the dial of a safe, to bring each sign of the address under its lock; the lock bites on
  it, its lens lights, and the console key stays down. When the seventh lock closes, the surface forms
  from the rim, erupts several metres out of the ring, falls back and settles into a pool that
  ripples, bends what is seen through it and lights the platform and the people around. It can be
  crossed once it is at rest: walking through takes you down a tunnel that winds between the stars,
  its walls hardly more than a veil through which space rushes past, to the other gate. What is seen
  through it is the real way: the galaxy's band lies where the plane of the disk is, the streaking
  stars are as many as the stars around, and the suns met are the real stars that lie within a few
  light-years of the straight line between the two gates, each coming out of the far end on its own
  side, at its true colour and size, and sweeping past when you go by it, the tunnel swerving round
  the nearest; half-way through the crossing you are half-way along it. The crossing lasts with the
  distance: 3 s to a neighbouring cell, about 13 s across the galaxy. The way is one-way: the gate
  dialled only lets travellers out, and to come back you dial from its own console. On a server,
  players standing at the dialled gate see its locks close one by one and its surface form. It
  tears up when it closes. The console lists the gates you have found; planets and stars show their gate
  address in their info bubble.
- Find a gate world's city: a jump to that planet ends high above the city, looking at it, and a
  cyan City marker (an arrow on the edge of the view when it is out of sight, fainter when the
  planet hides it) leads down to it from anywhere near the planet.
- Visit the cities that surround the gates on worlds with air: a paved plaza with fountains, flags and
  trees, streets with their markings, hundreds of buildings that throw their shadows on each other.
  People are modelled and textured figures, ten men and women of different ages, each in their own
  colours; they walk the pavements without sliding, stand and
  talk, stop to look at the gate, and step aside from you and your ship. Aircars circle the blocks and
  taxis hop between roofs, braking for corners and leaning into them.
- See the whole galaxy from outside, then fly into it.
- Travel to other galaxies, without limit: spirals, barred spirals, ellipticals, lenticulars, irregulars,
  ring galaxies and dwarfs. They are visible from afar with their real shape; hover one for its name,
  type, distance, size and star count, click it and jump. The destination is generated during the jump.
- Fly up to and through nebulae: emission and reflection nebulae, planetary nebulae, supernova remnants
  and dark clouds.
- Approach black holes at their true size: a supermassive one at the centre of most galaxies
  (Sagittarius A* in the Milky Way, 4.3 million suns, a horizon 12.7 million km in radius), stellar
  ones of five to thirty suns (15 to 89 km) among the stars. They bend the light of everything behind
  them. Inside twice the innermost stable orbit (6 horizon radii), or further out where the tides of a
  stellar hole would tear the ship apart, the alarm sounds and the ship is pulled in; inside the
  innermost stable orbit (3 radii) it is lost, falls to the horizon and comes out of a wormhole
  somewhere else (elsewhere in the galaxy for a stellar hole, in another galaxy for a supermassive one).
  Press `G` to target the one at the centre of the galaxy from anywhere, then `J`: the jump ends 20
  horizon radii from it (one and a half times the danger radius for a stellar hole), where its disc
  fills the view, and each further `J` halves the distance, down to a quarter outside the danger zone.
- Fly at realistic speeds: the engines never exceed the speed of light. To cross the distances between
  planets, stars or arms of the galaxy, jump through hyperspace.
- Hover any star to open an info bubble: name, coordinates, spectral class, temperature, mass, radius,
  luminosity and the list of its planets.
- Fly close to a star (half a light-year) to enter its system. Its planets appear with their labels,
  and hovering one shows its type, size, gravity, temperature, moons and whether you can land.
- Watch the days pass: every planet turns on its axis, which leans by its own tilt (the planets of
  the Sun by their real ones; Venus turns backwards, Uranus lies on its side). From orbit the planet
  is seen turning; on the ground the sun rises in the east, crosses the sky and sets, shadows turn,
  the sky reddens at dusk, the city lights its lamps and the stars come out. The turn of the planets is
  played 60 times faster than on a real clock: a day of 24 hours lasts 24 minutes, a world with a
  6-hour day turns once in 6 minutes, one with a 60-hour day in an hour. Only day and night are
  sped up: nothing else in the game runs faster. A world whose day is as long as its year always shows its sun the same face.
  On the ground and in the low air you turn with the planet, so walking, landing and what is built
  stay where they are; high in orbit you do not, and the ground slides by under the ship. The local
  time is shown on foot and in a planet's info bubble. On a server everyone shares the server's
  clock, and so the same hour.
- Go down to a planet and land on it. Rocky, desert, ice, lava, ocean and terran worlds have a solid
  surface with terrain down to about two metres of detail. Gas giants and ice giants have none: the
  ship is held above their cloud tops.
- Visit ringed giants. In the Solar System, Saturn has its C, B and A rings with the Cassini division
  and the Encke gap, tilted 26.7 degrees with the planet; Uranus has its dark narrow rings, turned on
  their side with it; Jupiter and Neptune have faint dusty ones, best seen looking towards the Sun.
  About a quarter of the other giants have rings too: broad bright icy ones, thin dusty ones or a few
  dark ringlets. Their info bubble says "Ringed". Seen from so far that the planet is a point, a ringed
  giant is a little point with its ring round it, tilted as the ring is. Rings have no collision: the
  ship flies through them, and within a couple of kilometres of their plane they are their rocks,
  pebbles to blocks tens of metres wide, as many as the ring is dense, lit by the sun and shaded by
  the planet; the smooth sheet that stands for them from afar gives way to them around the ship.

## Setup

You need a C++20 compiler, CMake 3.20 or later, GLFW 3, libepoxy and libpng, and a graphics card with
OpenGL 4.5. On Ubuntu:

```bash
sudo apt install build-essential cmake pkg-config libglfw3-dev libepoxy-dev libpng-dev
```

libjpeg is optional (`libjpeg-turbo8-dev` on Ubuntu, `libjpeg-dev` on Debian): with it, models may
carry JPEG textures; without it, only PNG.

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

### Windows

Every push to `main` builds the game for Windows on GitHub Actions (`.github/workflows/windows.yml`)
and runs the tests there. The build's page on GitHub offers a `wormhole-xtrem-windows` archive to
download: unzip it and start `wormhole.exe`. It holds the game, the server
(`wormhole-server.exe`), the libraries they need and the people's files. The photographed
materials, the photographed skies and the modelled trees are not in it; with Python 3, numpy and
Pillow installed, `python tools/fetch_assets.py` and `python tools/fetch_sky.py` run in the unzipped
folder download and convert the first two, and `python tools/fetch_props.py --blender <path to
blender.exe>` the trees. Without them the game uses its own materials, sky and trees. Settings and the saved position go to `%APPDATA%\wormhole-xtrem`.
Every path may hold letters outside ASCII, as for a user named José or a game unzipped into
`C:\Users\José\Jeux`: the game reads its arguments, the environment and its files as UTF-8 through
the wide Windows functions (`src/core/paths.h`), and the build on GitHub runs the tests and a start of
the game under such a folder.

To build on Windows yourself, install [MSYS2](https://www.msys2.org), open its UCRT64 shell and run:

```bash
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-glfw mingw-w64-ucrt-x86_64-libepoxy mingw-w64-ucrt-x86_64-sqlite3
```

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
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
| `--scene NAME` | Start at a ready-made place: `far` (outside the galaxy), `disk` (inside it), `system`, `star` (in front of a star, the Sun in the home galaxy), `orbit`, `surface`, `tour` (a demonstration: hyperspace to a star, then to a planet, down to the plaza of a city, then on foot to the gate, which is dialled and walked through), `city` (on foot in a city), `gate` (in front of a gate being dialled), `gatetour` (the part of the demonstration that is on foot), `ship` (on foot, looking at the parked ship), `portrait` (on foot, in front of four passers-by), `resource` (on foot, 8 m from energy cores, on a world of a gate system near Sol; `--planet` asks for a kind of world), `resource-ore` (the same for a deposit of ore), `resource-debris` (for the debris of a dead city; all three are played by the rules, as with `--play-rules`), `nebula`, `blackhole` (the black hole at the centre of the galaxy), `stellarhole` (the nearest stellar black hole), `activehole` (a black hole that blows jets: the central one if it is active, else the nearest active stellar hole), `capture` (falling into the central black hole) or `intergalactic`. |
| `--planet TYPE` | Planet used by the `system`, `orbit`, `surface` and `tour` scenes: `lava`, `barren`, `desert`, `terran`, `ocean`, `ice`, `gas`, `icegiant`, `city` (a gate world with a city, seen by day; the `tour` scene's choice when none is given), `nightcity` (a city, at an hour of its night), `gate` (a gate world without one), `ringed` (a giant with rings), or in the Milky Way a planet of the Solar System by its name, from `mercury` to `neptune` (`earth`, `mars`, `jupiter`, `saturn`...). |
| `--star NAME` | In the `star` scene, this star of the Milky Way's list of named stars instead of the Sun: the neighbours (`Sirius A`, `Proxima Centauri`...) and the famous giants (`Betelgeuse`, `Antares`, `Rigel`...). |
| `--star-radii N` | In the `star` scene, the distance to the centre of the star, in radii of that star (default `10`; at `3` its disc takes two thirds of the height of the view). |
| `--bh-spin A` | For checks: give every black hole the spin `A`, from `0` (a hole that does not turn, Schwarzschild) to `0.998` (default: its own; Sagittarius A* turns at a half to nine tenths, the others anywhere up to 0.95). |
| `--bh-radii N` | In the `blackhole`, `stellarhole` and `activehole` scenes, the distance to the hole, in Schwarzschild (horizon) radii (default: where a jump to it ends, `20` for Sagittarius A*; at `6` the shadow fills the middle of the view, at `1000` it is a point in a small ring of bent stars). |
| `--orbit-view AZ,EL,D` | In the `orbit` scene, look at the planet from AZ degrees round its axis from the direction of its sun, EL degrees above its equator (and rings), and D planet radii from its centre (for instance `--planet saturn --orbit-view 180,-15,5`: the night side of the rings, towards the Sun). |
| `--time-of-day H` | Start a scene at hour H by the sun (0 to 24; 6 is about sunrise, 12 noon) at its place: the gate of the scene's world, or the ground under the ship. The `tour` scene takes it as the hour at which it sets off. |
| `--time-scale X` | Game seconds per real second, when not on a server: planets turn X times faster than real ones. Default 60 (a 24-hour day in 24 minutes); 0 stops the clock. Only the turn of the planets follows it. A `--screenshot` taken once everything is loaded (without `--screenshot-at`) stops it by default, so that the same command always gives the same light. |
| `--clock S` | The world's clock at the start, in game seconds (default 0). The same clock always gives the same turn of every planet. |
| `--trace-place` | For scripted checks: print every second where the pilot and the parked ship stand on the turning ground of the nearest planet. |
| `--portrait-view WHO,D` | In the `portrait` scene, stand D metres in front of figure WHO (0 to 3). |
| `--portrait-first N` | In the `portrait` scene, the figure of the cast that stands first in the row (0 to 9). |
| `--assets DIR` | Where the game's files are. Default: `$WORMHOLE_ASSETS`, or the `assets` directory next to the program, one level above it, or in the current directory. |
| `--ship-view E,N` | Where the `ship` scene stands, in metres east and north of the ship (default `26,24`). |
| `--ship DESIGN` | The ship's design for this run, `modern`, `classic` or `runic`, whatever the settings say (they keep theirs). Default: the settings, `modern`. |
| `--load` | Start from the saved position, in the universe of its seed. |
| `--save-file PATH` | File where `F5` saves the position and `F9` or `--load` reads it. Default: `wormhole-xtrem/position.txt` in your data directory (`$XDG_DATA_HOME`, or `~/.local/share`). |
| `--save-at S` | For scripted checks: save the position S seconds after the start. |
| `--gate-view E,N,YAW,PITCH` | In the scenes on foot, stand E metres east and N metres north of the gate, looking YAW degrees east of north and PITCH degrees up. |
| `--settings-file PATH` | File where the sound levels and the keys are kept. Default: `wormhole-xtrem/settings.txt` in your configuration directory (`$XDG_CONFIG_HOME`, or `~/.config`). |
| `--lesson N` | Play lesson N of the tutorial (1 to 6). |
| `--menu NAME` | For scripted checks: start with a menu open (`title`, `main`, `audio`, `keys`, `galaxy`, `multiplayer`, `bookmarks`, `tutorial`, `guide` or `guide:N`; `hud-bookmarks` opens the bookmarks list of the HUD). |
| `--panels LIST` | For scripted checks: start with these panels shown, separated by commas: `help` (the controls), `details` (the flight details), `directory` (the public beacons), `discoverers` (its second tab), `naming` (the field that names the world the ship is near), `chat` (a sample conversation), `console` (on foot: the dialling console), `install` (on foot, with `--play-rules`: the cores of the hold are set in the gate) and `dscan` (the directional scanner). |
| `--known-file PATH` | File where the places you have found are kept. Default: `known.txt` beside the saved position (none with `--hidden`, unless given). |
| `--progress-file PATH` | File where what you gathered and changed is kept: fuel, cores, materials, gates lit, worlds named. Default: `progress.txt` beside the saved position (none with `--hidden`, unless given). |
| `--press LIST` | For scripted checks: keys pressed by themselves, separated by commas: the action as the settings file names it, the second it goes down and, after a `+`, how long it stays down (`interact@5,jump@8`, `interact@3+20`). `click` is the left mouse button, `enter` the Enter key, and `key:X` a digit or a capital letter. |
| `--play-rules` | For scripted checks: a `--scene` plays by the rules (dormant gates, fuel, materials). Without it every gate is lit and nothing costs anything there. |
| `--fog` | For scripted checks: a `--scene` knows only what a pilot would. Without it, a scene knows beforehand the gate world of every system it goes to, so that its cities are found as before. |
| `--probes N[,STEP]` | For scripted checks: launch the probes and scan N times, the first scan at radius step STEP (0 is the widest), each next one centred on the best signature not yet locked, one step tighter. |
| `--walk SPEED` | For scripted checks: on foot, walk straight ahead at SPEED metres per second. |
| `--fly SPEED` | For scripted checks: the ship flies straight ahead at SPEED metres per second (for instance into a building, with `--scene surface --planet city`). |
| `--record DIR` | Save every frame into `DIR` as PPM images, 30 per simulated second, each one taken once everything in view has loaded, with the soundtrack in `DIR/sound.wav`. `--record-seconds S` sets the length (default 40). |
| `--frame-log FILE` | Write one line per frame to FILE: its number, the time since the previous frame and the time of its own work, in milliseconds, then the parts of the frame above a tenth of a millisecond, the longest first (`planets=3.1 site=1.2 ...`). The GPU is waited for at the end of each frame, so a frame's cost is its own. `$WORMHOLE_FRAME_LOG` does the same. `python3 tools/frame_stats.py FILE` prints the histogram and the slowest frames. |
| `--size WxH` | Window size (default 1600x900). |
| `--fullscreen` | Use the whole primary monitor. |
| `--cockpit` | Start in the cockpit view instead of the chase view. |
| `--look YAW,PITCH` | For scripted checks: turn the view YAW degrees to the left and PITCH degrees up, as with the left mouse button (for instance `--cockpit --look 40,-25` to see the dashboard). |
| `--mute` | No music and no sound effects. |
| `--screenshot FILE` | Save a PPM image once everything is loaded, then quit. Add `--hidden` to do it without showing a window, and `--mouse X,Y` to place the cursor. Without `--screenshot-at`, each frame waits for what it asked to load and the world moves on a sixtieth of a second a frame, so the same command gives the same picture on any machine (the picture is taken 13 frames in, once loaded). In the `capture` scene, which starts falling into the hole, it is taken 1.25 seconds into the five-second fall (75 frames in), the shadow filling the view inside the ring of the disc, before the white of the wormhole. |
| `--precompile` | Prepare the textures and shaders of the cache (see below) without showing a window, then quit. |

### The cache of textures and shaders

The materials, the gate's surfaces and the pictures of the people take seconds to decode, generate
and compress, and the shaders to compile. The game does it once, in the background from the moment
it starts (the title menu shows meanwhile), and keeps the result, ready for the graphics card, in a
cache directory: `~/.cache/wormhole-xtrem` (or `$XDG_CACHE_HOME/wormhole-xtrem`) on Linux,
`%LOCALAPPDATA%\wormhole-xtrem\cache` on Windows. Later starts read it, and Play takes about a
second. It holds about 500 MB. Each entry is checked against the files and the version of the code it
was made from, and made again when they changed; a shader is compiled again after a driver update.
Deleting the directory is always safe: it is filled again at the next start. `WORMHOLE_CACHE=DIR`
uses another directory, `WORMHOLE_CACHE=off` none. `tools/fetch_assets.py` runs the game once with
`--precompile` when it is built, so even the first start is quick; entries found in `assets/cache`
are read too, for a copy of the game that ships them.

### Controls

These are the default keys; all but `Esc`, the digits, `Backspace`, `Space` and the arrows can be
changed in the menu.

| Input | Action |
|---|---|
| `W` / `S` | Forward / back |
| `A` / `D` | Left / right |
| `R` / `F` (or `Space` for up) | Up / down |
| Right mouse button held, or arrow keys | Steer the ship; on foot, look around |
| Left mouse button held | Turn the camera round the ship without turning the ship (free look in the cockpit) |
| `Ctrl` + mouse wheel | Bring the chase camera nearer or further |
| `B`, or middle click | Bring the camera back behind the ship |
| `Tab` | Capture the mouse: it steers without a button held; `Tab` again releases it |
| `Q` / `E` | Roll |
| Mouse wheel | Throttle, from x0.02 to x50 (never faster than light) |
| `Shift` | Ten times faster |
| Mouse over a star, planet, nebula or galaxy | Info bubble |
| Left click (without dragging) | Set the hovered object as the target |
| `J` | Hyperspace jump to the target; with no target, straight ahead |
| `PgUp` / `PgDn` | Distance of a jump straight ahead, from 0.001 to 100,000 light-years |
| `X` | Abort the jump (the ship drops out where it is), or clear the target |
| `H` | Level the ship with the horizon of the nearest planet |
| `F5` / `F9` | Save the position (with the seed) / load it back |
| `N` | Bookmark the system or planet you are at; with the probes out, the world they have just locked |
| `O` | Open or close the bookmarks list on the HUD (also the BOOKMARKS tab, top right, or Esc > Bookmarks) |
| `G` | Target the black hole at the centre of the galaxy |
| `Y` | Open or close the directional scanner |
| `U` | Launch the probes round the ship, or recall them |
| `I` | Scan with the probes |
| `,` / `.` | Probes: wider / tighter radius |
| `/` | Probes: centre the formation on the next signature not yet locked |
| `Z` | Probes: switch between Tetra 4 and Pinpoint 8 |
| `F3` | Name the world the probes have just locked, or the one you are near, if it has no name |
| `L` | Open the directory of the worlds, then its table of the discoverers, then close it |
| `0` to `9` | In a system: target its star (`0`) or one of its planets (`1` for the first); `J` then jumps there |
| `[` / `]` | Darker / brighter stars |
| `V` | Switch between the chase view and the cockpit view |
| `E` | Landed: leave the ship. On foot: board the ship, or use the gate console, when next to them |
| `C` | On foot: call the ship, which lands a few steps ahead |
| `F1` | Show or hide the controls |
| `F2` | Show or hide the flight details panel |
| `Esc` | Open the menu (multiplayer, audio, key bindings, save, load, new galaxy, quit); close the gate console |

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

### Fuel, gates and bases

You start in orbit of the Earth with a full tank, an empty hold, and a galaxy whose gates are almost all
dormant. The panel at the top left shows what the ship holds.

- **Fuel.** A jump takes 1 unit, and 1 more for every 10 light-years; the tank holds 100. The price shows
  beside the jump key. Land near a living city to fill the tank at once, land on an ice world, or skim a gas
  giant slowly, under two radii. When no star is within reach any more, the jump key uses the emergency coil:
  free, 30 seconds to charge, to a planet of the system or a star you target within 10 light-years, else to
  the nearest star. Other galaxies are out of the tank's reach; the black hole
  at the centre still throws ships there.
- **Dormant gates.** One gate in a hundred is lit when a universe begins, and the Earth's always is. A lit
  gate reaches any other, lit or dormant, but a dormant one only receives: to dial from it, light it first, or
  call the ship to leave. The console lists the gates you have found, and says which are dormant; one you have
  not found can still be dialled by its address.
- **Energy cores.** Four to six lie on the worlds of each system whose gate is dormant. Set three of them at
  the console, on foot: the gate wakes, for good. Crossing a gate takes no fuel.
- **Materials.** They are mined from deposits on dry rocky worlds and from the debris of ruined cities, and
  each module built takes some. Removing a module gives half of them back.

Played alone, all of this is kept in `progress.txt` beside the saved position, with the bases you build. The
numbers are in `src/world/gameplay.h`.

### Hyperspace

At light speed the nearest star is years away, so long trips go through hyperspace. Click a star or a
planet to target it, then press `J`: the drive charges for a second and a half, the ship turns to its
target, and a window on hyperspace opens ahead of it. The ship lunges through, the stars drawn out
into streaks, and flies along a tunnel of blue cloud whose walls sweep past it; at the far end a
window on normal space opens in the same way. A jump lasts at least 12.5 seconds, even between two
planets of a system, of which more than 10 are spent in the tunnel: about 15 seconds to a nearby
star, 25 across the galaxy and 31 to another galaxy. A jump to a star ends just outside its outermost planet, where the planets are
labelled with the key that targets each (`1` to `9`, and `0` for the star); from among its planets,
a jump to the star ends three radii from it, where its disc takes two thirds of the height of the
view. Inside one and a half radii the ship warns of the heat, and it cannot go below 1.03. A jump
to a planet ends three radii from its centre; a jump to a galaxy ends outside it, facing it. Moving
during the charge cancels the jump.

A jump to another galaxy waits in the tunnel until that galaxy has been generated (one or two seconds
on worker threads), then continues.

### Scanning with probes

Every world with a gate or a civilization, living or dead, gives a signature: life (biosphere), heat
(forges, factories), radio (EM) and the gravity of a gate. Until it is found, the info bubbles show only
what a telescope tells; a world is found when the probes lock it at 100 %, when you fly within two
of its radii or walk on it, when you bookmark it, or when it is in the server's directory. Sol and its
planets are known from the start. What you have found is kept in `known.txt` beside the saved
position, written as soon as something is found.

The scanner works at two scales: between the stars, across the galaxy, in light-years, where a
signature is a whole gate system; inside a system, in astronomical units, where it is one world.

- **Directional scanner** (`Y`). A panel on the left lists the signatures within 256 light-years (or
  the worlds of the system), nearest first, by an anonymous number and their raw signal:
  `SIG-204  Biosphere + Gravitic`, `SIG-406  Strong gravitic distortion`. Its reach is drawn round
  the ship.
- **Probes** (`U`). A formation of 4 probes (Tetra 4, a scan in 1.5 s) or 8 (Pinpoint 8, 2.5 s, more
  forgiving off centre; `Z` switches) is launched round the ship. Its radius goes by steps, `,` wider
  and `.` tighter: 256, 128, 64, 32, 16 and 8 light-years, or 16, 8, 4, 2, 1, 0.5, 0.25 and 0.05 AU.
  Each probe's sphere is drawn in space; they stay at the scale, and in the system, they were
  launched in.
- **Scan** (`I`). A ping, then the lock on every signature the formation reaches: one probe can only
  tell that something is there (20 % at most), two or three narrow it down (60 % at most), four or
  more can place it exactly. The tighter the radius round a signature and the better centred, the
  higher the lock; a large, strong signature (a metropolis) locks a step or two before a small, faint
  one (a ruin). Each signature keeps its best lock until the probes are recalled.
- **Closing in.** Each result is drawn as a sphere of uncertainty round where the scan placed it,
  in the colour of its lock, with its number on the HUD. `/` centres the formation on the next one;
  tighten, scan again, and the sphere shrinks.

| Lock | Colour | What you learn |
|---|---|---|
| under 25 % | red | its number and its strongest signal |
| 25 to 74 % | yellow | what it is: a gate in the wild, ruins, prehistoric tribes, a medieval civilization, an industrial world, a sci-fi civilization |
| 75 to 99 % | amber | which star or world it is |
| 100 % | green | its immutable code: the world is found, targeted for `J`, and `N` bookmarks it |

Online, a world locked at 100 % is published to the public directory (`L`) in your name, if no one
has published it before; the server checks that it gives a signature and names the entry itself.
Offline it stays your own.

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
  refine around the ship. Heights come from layered noise evaluated in double precision. The sea, the
  shores, the rock of the heights, the snow and the polar ice are worked out for each pixel from a
  height read between the vertices: smoothed to hold no feature as small as a quad, eased in from the
  parent chunk's as a chunk replaces it, and given the finer relief the mesh lacks by the shader, down
  to the pixel. Coasts and snow lines then follow the relief instead of the triangles, from far orbit to
  the ground, and nothing jumps when a chunk splits. On top of the mesh, the shader adds grain and relief at three sizes on the ground, planet-wide markings, waves on
  liquids, clouds and turbulent bands on gas giants. Clouds are one field of noise, drawn on the ground
  from above their layer and in the sky from below it, where they drift with the wind. The star's
  disc shows boiling cells and dark spots.
- **Rings.** Giants have an axial tilt, and their rings lie in their equatorial plane. A ring is a flat
  annulus whose radial profile (bands, gaps, ringlets, colour and optical depth) is computed once into
  a mipmapped 1D texture; noise at three finer sizes adds ringlets as the ship gets close, each fading
  out before it gets smaller than a pixel. They are lit as a thin slab of particles: brighter on the
  sunlit face, glowing on the other side where they are thin, icy particles lighting back towards the
  sun and dust forwards. The planet's shadow falls across the rings and theirs on the planet, both
  computed exactly in the shaders. Rings and tilts come from their own hash of each planet's seed, so
  adding them changed nothing else in the generated universe.
- **Probes.** The signatures are a pure function of the seed: each world's civilization profile gives
  its four signals and the size of its signature. Across the galaxy the scanner reads the first star
  of each 64-light-year cell (where the gates stand), a few dozen cells a frame, and keeps them, so
  that opening it never stalls the picture. A scan's lock is the probes that reach the signature
  (capped at 20, 60 or 100 %) times how tight the formation is round it and how well centred; where it
  is placed is the truth moved by a fixed direction of its own, the less the surer the scan. The
  spheres are drawn as lines sent to the card as directions from the camera, exact at any distance.
- **Gates.** A gate's address is its cell's coordinates packed into 36 bits, scrambled by steps that
  can each be undone, and written with seven symbols out of 36: every valid address names one cell and
  every gate has one address. The ground around a gate is levelled by the terrain function itself, so
  the site is the same at every level of detail.
- **Stars.** A star far away is a point of light, however bright: its sprite grows only slowly with
  its brightness, so a blue giant a hundred light-years off does not look like a sun close by. The
  star of the system the ship is in is a sphere of its true radius (the Sun, 695,700 km: half a
  degree across from the Earth, 39 degrees from three radii), never enlarged. Seen as a few pixels
  it is a blinding point in a glare (a white heart, a halo, thin spikes) that starts at the edge of
  the disc, so the light seen grows as the ship comes near. Once the disc is large it is seen as
  through a dark glass: boiling cells of several sizes, spots, a dimmer and redder limb, and a
  corona with its streamers, all sized in radii of the star, so that they grow with it.
- **Exposure.** The picture adapts to where the ship is, as an eye would. In front of a sun it closes
  down: the other stars, the nebulae and the galaxies fade as they do by day, and come back in the
  shadow of a planet. Nebulae are faint unless they fill much of the view. Outside a galaxy the
  exposure rises so that its whole body shows; inside, the glow of its body drops to a faint band and
  vanishes around the ship, where the stars are drawn one by one; where stars crowd, near the centre,
  the exposure drops again, so the sky stays dark between them and other galaxies remain in sight.
- **Saved positions.** A save is a short text file, one named value per line: the seed, the galaxy's
  cell, the position and attitude, the star system, whether the pilot is on foot, and where the ship is
  parked. Numbers are written with 17 significant digits, so the position read back is the very same.
  Since everything else is generated from the seed, nothing more needs saving.
- **Collisions.** What is solid on a gate site is described once, in the site's own metres: the
  tiers of each building (the same boxes the renderer draws), the platform and its steps, the ring, the
  console, the trees, fountains and flag poles of the plaza. The ship is a handful of balls moved in
  steps shorter than the smallest of them, so it cannot pass through a wall at any speed. The walker
  is an upright cylinder pushed out of what he meets, and the camera's way to its place behind the
  ship is tested with a ball.
- **Materials.** Fifteen tileable 2048-pixel materials are generated from code while the galaxy is
  built: six natural grounds (grass, rock, sand, snow, regolith, basalt) and nine built ones (hull
  plating, concrete, brick, cut stone, asphalt, paving, metal cladding, roof gravel, lawn), each with
  a normal map. They are block-compressed (DXT5 and RGTC2) on the CPU to keep graphics memory low.
  The grounds are projected on the terrain along three axes, at two sizes, blended by the share of
  each material at each point.
- **Shading.** The ship, the gate, the buildings, the city ground and the terrain are lit with a
  physically based model: a GGX highlight from the sun, and the light of the sky above and the ground
  below, which metal and glass mirror.
- **Sound.** Everything is synthesised sample by sample: no audio file is shipped. The gate has its
  own sounds: the turning band, the locks, the eruption, the hum of the open surface and the closing.
- **Ship.** A long-range courier about 43 m long whose mesh is built from code, as one smooth skin:
  a lifting body with a rounded nose that blends into a delta wing, a glazed canopy over the pilot,
  two canted fins, an engine nacelle with its intake on each wing, two large bells and two small
  ones with their inner cones, three landing legs with struts and braces, and boarding stairs that
  fold out of a door on the right flank. Vents, hatches, aerials, a turning sensor and a docking ring
  are part of the mesh; a second, lighter mesh serves far away and in the shadow maps. The shader
  paints it: white panels with their seams and rivets, an orange band and tips, the hull number, dark
  heat tiles underneath, wear on the edges, a varnish that mirrors the sky, and red, green and white
  lights with their glow. The flames are glowing gas drawn sheet by sheet against the scene's depth:
  a white-blue core with shock discs in air, a violet sheath that spreads wide in vacuum, an orange
  rim in air, flickering with the thrust. Hull, flames and lights are drawn into the HDR picture with
  antialiasing, before the tone mapping, so the flames and lights bloom like the rest of the scene;
  only when the picture is remade round the ship (hyperspace, a black hole's lensing) is it drawn over
  the finished picture. The hull leans into its turns, flares and settles on its
  gear when it lands, and glows when it meets air at speed. For a scripted check of the flames,
  `WORMHOLE_SHIP_ENGINES=THRUST[,AIR[,hyper]]` (each from 0 to 1) lights the engines of every ship
  drawn, even a parked one, and `WORMHOLE_SHIP_STATS=1` prints the size of the two meshes.
- **Cockpit.** The inside of that canopy is a mesh built from code too, clad in the hull's
  plating and drawn over the finished picture with a depth buffer of its own. Its screens are drawn
  every frame into a small texture; the sun reaches a point of the room if the line to it passes
  through one of the seven panes, which gives the shadows of the struts without a shadow map; the
  glass adds its grime, lit round the sun, and a faint mirror of the room.
- **Gate.** Its mesh is built from code: a section turned round the axis, bevelled blocks, domes. Two
  2048-pixel materials (alloy, stone) and the signs in relief are generated at start-up. The open
  surface is a sheet moved in the vertex shader; its light on the scene is added from the depth buffer.
- **Sites.** The ground of a gate site is a disc laid over the levelled terrain, textured with the
  plaza's stone, the asphalt of the roadways, the paving and the lawns. Every window of a building is
  an opening cut into the wall: the shader finds whether the eye meets the glass, set back in the
  wall, or a side of the cut, and behind the glass draws a room with its far wall, ceiling lights and
  blinds. Cornices, parapets, ledges, plinths and roof machinery are real boxes. A map of roof heights
  lets the buildings cast soft shadows on the streets, on each other and on the gate.
- **People and traffic.** A walker is a figure of about thirty thousand triangles at its finest
  level of detail, read from `assets/figures`, whose points follow thirteen bones; the bones are placed
  from the distance walked, so the feet stay planted. Skin, clothes, hair and eyes are pictures; hair
  and some clothes take a colour of the person's own. Without the `assets` directory the game still
  runs, with simpler figures built from code. Everything that moves throws a shadow. Aircars follow circuits round the
  blocks; flags, fountains, trees and birds animate the plaza.
- **Nebulae.** Each is a sphere of noise-shaped gas, ray-marched per pixel.
- **Black holes.** Holes that do not turn (Schwarzschild), at their true size: horizon r_s = 2GM/c^2
  (2.95 km per solar mass), photon sphere at 1.5 r_s, a shadow 2.6 r_s wide (3 sqrt(3) / 2), the disc
  from the innermost stable orbit (3 r_s) out to 35 to 140 r_s. A full-screen pass follows the light of
  every pixel round the hole: in the plane of each ray it integrates d2u/dphi2 = 1.5 u^2 - u
  (u = r_s / r) with Runge-Kutta steps, finds exactly where the ray crosses the plane of the disc, and
  sees where it leaves; far from the hole and its disc the weak-field bending (2 r_s / b) is used.
  Holes also turn (Kerr): Sagittarius A* with a spin a = J / (M c) between a half and nine tenths, the
  others anywhere up to 0.95, shown in their details. Round them the pass follows the null geodesics of
  the Kerr metric (Boyer-Lindquist coordinates, Carter's constant, Mino time, Runge-Kutta steps sized by
  the ray's angular momentum and distance), so the shadow is flattened on the side that turns towards
  the viewer; the disc lies in the plane of the equator, turns with the hole at the Kerr orbital speed
  and comes in to the innermost stable orbit of its spin (3 r_s without spin, under 1 r_s at 0.95).
  A spin of 0 gives the render of a hole that does not turn, exactly.
  The sky behind, off the screen too, is drawn round the camera into a cube map (all six faces at
  first, then one a frame every second and a half) and read with the blur that the spread of the bent
  rays asks for, so stars crowd into rings near the shadow without shimmering. The disc radiates as a
  thin disc does (hottest at 4.1 r_s, dark at its inner edge) in the colours of a black body; the gas
  orbits at its Keplerian speed, so the side coming towards the viewer is brighter and bluer (Doppler
  beaming, g^4) and the light climbing out of the hole is reddened; its streaks turn with the gas, in
  two layers that take turns so that the shear never winds them too thin. The far side of the disc
  shows over and under the shadow, edged by the thin photon ring; four more rays are traced for each
  pixel at the edge of the shadow. Active holes blow two jets. From far, the hole is a point of light
  (the glare of its disc) in a ring of bent stars; close, its shadow fills the view; falling in, the
  picture is that of a camera falling freely (aberration and blueshift ahead). A jump stops at 20 r_s;
  tides (more than 1000 m/s^2 over 2 m) make a stellar hole dangerous tens of r_s out, Sagittarius A*
  only inside its horizon.
- **Precision.** Positions are kept in light-years in the galaxy and in kilometres relative to the star
  inside a system, and everything is drawn relative to the camera with a reversed depth buffer.

The generation code (`src/galaxy`, `src/planet`) has no graphics dependency.

### The interface

The HUD and the menus are drawn by one small toolkit, `src/ui/hud_style.h`: a palette (one accent
colour, amber for a warning, red for danger), a few text styles, and widgets such as panels of dark
glass, buttons, sliders, keycaps, info panels, notices, arc gauges and markers. Its header lists
them; a new panel should be built from them so that it looks like the rest. Under it,
`src/render/text.h` draws text and antialiased shapes (lines, arcs, boxes with rounded or cut
corners, glows) in one batch.

The typeface is [Chakra Petch](https://github.com/m4rc1e/Chakra-Petch) (Medium and SemiBold),
Copyright 2018 The Chakra Petch Project Authors, under the SIL Open Font License 1.1
(`docs/licenses/ChakraPetch-OFL.txt`). Only the outlines of its ASCII glyphs are embedded, in
`src/render/font_data.h`; the game rasterises them itself at the sizes the window needs, so there
is no font file to ship and no font library to link. `tools/gen_font.py` rebuilds that header: it
fetches the two font files into `assets/fonts-src/` (not part of this repository) and needs only
Python 3.

### The figures of the crowd

The people in `assets/figures` are built from [MakeHuman](http://www.makehumancommunity.org/)'s base
mesh, targets, skins, clothes and hair, which the MakeHuman team released into the public domain
(CC0 1.0). `tools/make_figures.py` rebuilds them; it needs Python 3 with numpy and Pillow, and two
downloads that are not part of this repository:

- the `makehuman/data` directory of <https://github.com/makehumancommunity/makehuman>;
- the unpacked `makehuman_system_assets_cc0` asset pack from the MakeHuman community's file server.

```bash
python3 tools/make_figures.py --makehuman /opt/makehuman/makehuman/data --assets /opt/makehuman-assets --out assets/figures
```

The script shapes the base mesh for each person of its cast, fits the clothes, hair and eyes, hides the
skin that the clothes cover, and brings everything to the standing pose and the bones of the game's
skeleton. The pictures are stored as QOI files, read by the game's own decoder.

### The photographed materials

The stone, cobbles, brick, plaster, wood, roof tiles, thatch, metal, asphalt and earth of the cities
can be photographed materials instead of the ones the game generates from code. They are 24 textures
from [Poly Haven](https://polyhaven.com), all released into the public domain (CC0 1.0), and are not
part of this repository: `tools/fetch_assets.py` downloads them (2048-pixel JPEG, about 190 MB),
checks each file's SHA-256, and converts every material into two QOI pictures in `assets/materials`
(about 720 MB): colour with roughness, and normal with ambient occlusion. It needs Python 3 with
numpy and Pillow.

```bash
python3 tools/fetch_assets.py
```

When the game is built, the script then runs it with `--precompile` to compress the materials for the
graphics card into the cache directory (`--no-precompile` skips this).

`assets/materials/materials.txt` lists each material, the metres one repetition covers and its source
page. The game finds the directory like the figures (`$WORMHOLE_ASSETS`, or `assets` near the
program); without it, it uses its generated materials. On the graphics card the materials are
block-compressed texture arrays with mipmaps and anisotropic filtering, tiled at their real size; the
grounds without a pattern blend in a second, turned sample to hide the repetition, and slabs and
streets vary from one to the next.

### Buildings from models

Buildings of the cities and the pieces players build can be models made in Blender, exported as glTF
(`.glb`) into `assets/models` (not part of this repository). [docs/models.md](docs/models.md) is the
guide for the author: axes and names, variants and prefabs, materials, the `.wxprefab` format, the
checker (`wx_model_check`) and the CC0 samples (`tools/make_sample_models.py`). Every choice is drawn
from the seeds, so players with the same files see the same city. Without `assets/models` every city
is built from code.

### The trees, shrubs and rocks

The trees of the plazas and avenues, the shrubs in the planters and the boulders round the gates of
the wilder sites can be modelled ones instead of the ones the game builds from code. They are Poly
Haven models, all released into the public domain (CC0 1.0), and are not part of this repository:

- trees: [island_tree_01](https://polyhaven.com/a/island_tree_01), [island_tree_02](https://polyhaven.com/a/island_tree_02),
  [tree_small_02](https://polyhaven.com/a/tree_small_02), [quiver_tree_02](https://polyhaven.com/a/quiver_tree_02);
- shrubs: [searsia_burchellii](https://polyhaven.com/a/searsia_burchellii), [wild_rooibos_bush](https://polyhaven.com/a/wild_rooibos_bush);
- rocks: [rock_07](https://polyhaven.com/a/rock_07), [namaqualand_boulder_04](https://polyhaven.com/a/namaqualand_boulder_04).

`tools/fetch_props.py` downloads them from Poly Haven's API (glTF with 1K pictures, about 450 MB,
checked against the MD5 the API gives), runs Blender headless (`tools/props_blender.py`, only the
bundled glTF importer) to decimate each into three levels of detail, thins out the leaf cards of the
coarser levels, and writes `assets/props` (about 66 MB): `.wxm` meshes, QOI pictures and `props.txt`,
which lists each model and its source page. It needs Python 3 with numpy and Pillow, and Blender.

```bash
python3 tools/fetch_props.py                  # or --blender /path/to/blender
```

The game draws them instanced, each at the level of detail its distance asks for; leaves are cut out
by their alpha, lit from both sides and stir in the wind, and everything casts its shadow into the
sun's shadow maps. Without `assets/props` the game draws the trees it builds from code.
