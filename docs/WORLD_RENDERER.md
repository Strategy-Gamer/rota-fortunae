# Physical world renderer

> The map as a landscape: isometric pixel art of terrain, rivers, forests, fields, towns, roads
> and traffic that change with the simulation's state. The **planet** draws the sim's whole map as
> one streamed world, from the globe down to single buildings; it is the foundation of the game's
> physical map. **Regions** draw one georeferenced area generated whole (Olympus) and remain the
> art test bed. Both run standalone on mock sim data and are not yet wired into the game. This doc
> records the decisions, measurements and traps; the code is the reference for everything else.

---

## 1. Running it

Everything runs from the repo root with the console build of Godot 4.5.1 (`<godot>` below). The
default SCons target builds the renderer library (`rota_physical`) next to the sim's. Its DLL
isn't tracked, so build before the first run.

**Planet heights.** The planet's macro elevation is derived from the sim map and fetched elevation
tiles, and is git-ignored (`project/World/Planet/height.png`). Build it once (it caches tiles in
`project/World/Planet/.tile_cache`):

```
py tools/world_import/build_planet.py
```

It also writes `locations.csv`, which is committed: the per-location geography the planet reads as
mock sim data (§6).

**Olympus heights.** The demo region's heightmap is fetched, not committed (it's 3.4 MB):

```
py tools/world_import/fetch_region.py project/World/Regions/olympus --name "Olympus and the Thermaic Gulf" --lon 22.0 23.7 --lat 39.8 40.95 --zoom 11 --bathymetry-zoom 10
```

It merges into the existing `region.json`, keeping its curated places, river inflows and views.
The data needs credits; see [`tools/world_import/ATTRIBUTION.md`](../tools/world_import/ATTRIBUTION.md).

| Tool | Command | What it's for |
|---|---|---|
| **Rota World Studio** | `<godot> --path project res://World/studio.tscn` | "Rota world" (the planet) or a region. Every backend parameter live, the mock sim, go-to by location name, the "why" inspector, debug layers, streaming and change diagnostics, archetype previews, A/B, screenshots, benchmarks |
| **Planet shots** | `<godot> --path project -s res://World/Tools/planet_shots.gd -- out=<dir> [views=world@0,Tirol@600,Tirol@24] [debug=0\|1\|2]` | Screenshots along a camera path of `Location@mpp[/yaw/pitch]`; each waits until the view is complete and prints how long that took |
| **Planet benchmark** | `<godot> --path project -s res://World/Tools/planet_bench.gd -- out=<dir> [scenarios=dive,climb,travel,repeat,pan_fast,pan_far,dateline,change]` | Frame times, hitches, settle time, generation work and memory per leg of scripted camera paths; CSV and JSON. With `region=olympus` it measures the region renderer's load and change instead |
| **Region shots** | `<godot> --path project -s res://World/Tools/world_shots.gd -- out=<dir> [region=olympus \| procedural=7 climate=arid] [views=a,b] [set=key:value,...]` | Repeatable screenshots of a region's named views or `name@lon/lat/mpp[/yaw/pitch]`; prints the content hash |
| **Region benchmark** | `<godot> --path project -s res://World/Tools/world_bench.gd -- out=<dir> [region=… \| procedural=…] [settings=low,medium,high,native] [views=…]` | Frame times, GPU time, primitives and draw calls per setting and view, still and panning |
| **Lab** | `py tools/physical_lab/lab.py <region \| procedural:SEED> <out_dir> [key=value ...]` | The region backend without Godot, built with g++ `-Wall -Wextra`: stage timings, content hash, a PNG per layer |
| **Planet lab** | `py tools/physical_lab/lab.py planet <out_dir> [path=NAME@MPP,...] [era=E] [change=FACTOR] [consistency=NAME,... box=M]` | The planet backend without Godot: what each view along a path generates and what it costs. `change` scales the last view's location's people and checks localized regeneration against a full one (§4.6). `consistency` prints every page level's mean land use and slope around each place (§4.2) |

Shots and benchmarks need a window. Under `--headless` nothing renders and they never settle.

Studio and view controls: WASD or arrows to pan, wheel to zoom, right or middle drag to pan,
Q/E to rotate by 45°, R/F to tilt, left click to inspect.

**Determinism check:** run shots twice with the same arguments and compare the printed content
hashes. With `set=population:10` (or any other mock-sim key) the hash must change, and changing
it back must restore the original.

---

## 2. The boundary with the simulation

- **A separate library with its own API classes.** `src/physical` builds `rota_physical`, which
  registers `PlanetWorld` (the planet) and `PhysicalWorld` (a region). This is a deliberate
  exception to "a single Godot API object" (DESIGN §13). The renderer has to evolve, be profiled
  and be thrown away without touching `SimWorld`.
- **It reads the sim and never writes back.** The planet loads the sim's own map with the sim's
  loader ([`map_builder`](../src/map/map_builder.h)): location IDs per pixel, adjacency, straits,
  terrain. Per-location state arrives through [`WorldState`](../src/physical/world_state.h), the
  whole seam: population, agriculture, forestry, infrastructure, wealth, industry, plus the era,
  season and traffic. The sim never sees anything the renderer derives: villages, fields, trees,
  roads. A mock fills `WorldState` today (§6).
- **Floats are allowed here**, because none of this is authoritative. Generation is deterministic
  for a given binary: the same inputs give the same content, and remaking a page or chunk
  reproduces it bit for bit (the planet lab checks this on every change experiment). It is **not**
  deterministic across compilers: MSVC and g++ give different bytes for the same inputs, because
  the code uses the platform's float math. Players on one release build see the same towns.
  Builds for different platforms may not.

---

## 3. What both renderers share

**Identity comes from position, never from iteration order.**
- Every placement decision hashes a position (or a settlement's seed) with a salt for that kind
  of decision ([`core/hash.h`](../src/physical/core/hash.h)). Adding something can't reshuffle
  its neighbours, and generating an area alone gives the same result as generating it with its
  surroundings.
- A town grows its streets and plots once for a radius comfortably beyond its population, ranks
  the plots, and builds the first *N*. Growth adds plots on the fringe, and decline removes the
  newest. A small population change doesn't rearrange the town.
- A plot's rank is its distance from the centre along streets, plus a toll for lying further from
  the sea than the centre, so coastal towns spread along the shore. A port's centre moves to its
  harbour, the nearest shore to its given position.
- Layouts are cached under a key of everything they depend on, so a change elsewhere leaves a
  town's layout bit-identical.

**Symbol levels bound detail by the screen, not the world.**
- Level *k* = round(log2(metres per pixel / 3)). Level-*k* chunks are 1024·2^k m across. A
  building is a few pixels at every level: at 6 m/px a town shows its streets of houses and at
  40 m/px a town is many roofs and a village one or two.
- At level *k* an object stands for 2^k of its kind: buildings merge into representatives, one per
  cell of their place's own layout. A settlement keeps a symbol only while it's large enough for
  the level.
- Past the village tier, places are larger than life, for a game map's readability: a seat is
  drawn as it is at that tier, magnified about a point so it keeps its size on screen (a dozen
  buildings for a modest seat at 400 m/px, dozens for a great city). The object shader makes the
  magnification continuous between levels and keeps each building on the drawn ground. A place on
  the sea grows from its shore, so it spreads along the coast and inland rather than over the
  water. Villages are drawn true to size and only up to the village tier.
- Instance counts per screen stay roughly flat from a village to a continent, and chunks
  crossfade (dithered) across a level change.

**The ground keeps its look as the view zooms.**
- Each land use covers the share of the ground its layer gives it, in patches of a noise fixed in
  the world and uniform over 0..1, so the same places are wooded or farmed at every zoom. An
  octave of the noise fades out smoothly as it shrinks towards a pixel, instead of aliasing, and
  each octave is warped by a noise of its own size so patch edges stay organic. The noise comes
  from a texture of random bytes, which costs far less than hashing per pixel.
- Every pattern (field strips, crowns, hedges, rows) is drawn at its own size, or at the power of
  two of it that spans a few pixels, so an area keeps its mean colour. Over the second half of each
  octave of zoom the finer layout takes over element by element (parcel by parcel, crown by
  crown), so a small zoom step changes little.
- Trees are part of the ground: crowns on a jittered lattice seen from above, each a species the
  climate favours, with their shadows. Meshes for them were noisy, hid roads and rivers, and cost
  more than the shader does.

**Rendering.**
- 3D is drawn into a low-resolution viewport and upscaled with nearest filtering. The
  orthographic camera snaps to that viewport's texels, so panning doesn't shimmer.
- Lighting is toon-banded in `light()`, with a one-sided outline pass. The bands light every slope
  that faces the sun like the plain, so the ground also carries a banded hillshade in its colour,
  from the same exaggerated relief, or mountains would show only as rock and snow.
- Terrain is one camera-following grid displaced in its vertex shader; water is drawn in the
  same shader. Rivers, roads and rails are ribbons draped on the drawn ground, each with a
  minimum width in pixels while it matters at the current zoom. A river is a pixel wider for every
  threefold of the area it drains, and roads reach the valley tier.
- Tracks and town streets only show close up. They are tiled, culled tile by tile, and hidden
  outright above their level.
- Chunks, ribbon tiles and traffic sit directly on the RenderingServer, so the scene tree stays
  a handful of nodes.
- Generation runs on worker threads, and old content keeps drawing until its replacement is
  ready, so streaming and changes never show holes. On the planet the main thread applies
  finished results within a per-frame budget.

### Values mirrored between C++ and shaders

These live in two places and must change together:

- Ribbon kinds (streets are kinds 5–7, `ROUTE_STREET_KIND`), and the levels at which tracks and
  streets vanish ↔ `ribbon.gdshader`, `TILED_RIBBONS` in `world_view.gd` and the limits in
  `planet_ribbons.gd`.
- The 16-float instance layout ↔ `rf_object.gdshaderinc` and `object_chunks.gd`; how magnified
  places pack their buildings (`TRUE_LEVEL`, `ANCHOR_M` in `chunk.cpp`) ↔ `rf_object.gdshaderinc`.
- Ground-layer packing ↔ `terrain.gdshader` and `rf_ground.gdshaderinc` (the planet's pages).
- The planet's page geometry, origin tile and detail period ↔ `rf_ground.gdshaderinc` and
  `planet_view.gd`.
- Which page level a symbol level draws on: `page_level_for_symbol` in `planet.h` ↔ `PAGE_BASE_MPP`
  and `SYMBOL_BASE_MPP` in the views (and `rf_object.gdshaderinc`).

---

## 4. The planet

The planet ([`src/physical/planet`](../src/physical/planet/planet.h), `PlanetView` in GDScript)
draws the sim's whole map, about 34,600 × 12,600 km, wrapping east to west. Its rendering
resolution is decoupled from the sim's: a sim pixel is about 6 km of ground, and the ground is
drawn down to 16 m texels with objects and streets finer still. Everything finer than the sim map
is a pure function of position and state, generated where the camera looks.

### 4.1 The macro layer

Built once at load from the sim map, `height.png` and `locations.csv`, and kept resident: macro
elevation and relief, distance to the coast, a climate field, drainage (a river network routed
over the whole map), one seat per land location, and one trunk road per pair of neighbouring
seats. It takes about 4 s and 160 MB. This is the only part whose memory grows with the map.

Location borders follow the sim's pixels, roughened by noise so the pixel staircase never shows,
and a location's vegetation and topography blend into its neighbours' near the border. Each
location keeps one climate, one vegetation and one topography class, as the design doc gives it;
variety inside a location comes from elevation, relief, rivers, coasts and settlement.

### 4.2 Ground pages

The ground (height, water, river wetness, land use, crops, soil) is a virtual texture: pages of
64² texels over 11 levels, from 16 m texels up to the whole world in a few hundred pages. The
coarsest level is always resident; finer pages stream around the view, and the shader draws the
finest resident page at each point, so missing pages show their coarser parent instead of a
hole. Pages are generated on worker threads and uploaded within a per-frame time budget.

Generating a page has two parts. The **physical ground** (height, water level, river wetness) is
the expensive part and depends only on geography and parameters. It is cached separately and
survives every state and era change. **Land use** (fields, pasture, forest, towns) is computed on
top from the location's state and the settlements near the page, and is what a state change
remakes.

A coarse page draws what its finer pages average to, so an area keeps its colour as the view
zooms. Its texels are wider than what shapes the fine land use, so they average over it instead
of sampling it at their centres: the relief octaves too fine for the page (which steepen the
ground, and so thin fields and thicken woods), villages smaller than the texels (by their expected
nearness and built-up share), and seats across the texel. `lab.py planet ... consistency=NAMES`
prints every level's mean land use around each place.

### 4.3 Objects and ribbons

Object chunks (buildings, rocks, animals) are generated per symbol level from the pages
under them (at the page level the view draws at that zoom, so objects sit on the drawn ground),
the towns that reach them and the roads beside them. Rivers, roads, railways, tracks and streets
are ribbon tiles in five bands of size, each drawn only at the zooms that suit it.

### 4.4 Connectivity across independently generated pieces

Pages, chunks and tiles are generated alone, in any order, on any thread. They join up because
every linear feature is a whole object that any piece can ask for:

- **Rivers** are cut from the macro drainage network, which is routed once for the whole map,
  so a stretch of river is the same whichever piece asks for it.
- **Trunk roads and railways** join two neighbouring seats. The border crossing is fixed per
  pair, and each half is routed inside its own location from its seat to that crossing. A half
  depends on nothing outside its location, so both halves meet wherever they are generated.
  Roads are cached per half and class.
- **Village tracks** link a village to a neighbour nearer its seat, chosen from a global hashed
  village lattice. A track depends only on its own location's state.

Bridges come from the roads within a margin of each chunk, so a road crossing a chunk border is
bridged on both sides.

### 4.5 Streaming, caches and the floating origin

| What | Kept | Bound |
|---|---|---|
| Macro layer | always | grows with the sim map (160 MB) |
| Page virtual texture (GPU) | the view's pages, two coarser levels and the base level | 1,024 pages (86 MB) |
| Generated pages (CPU) | LRU | 1,536 pages (128 MB) |
| Physical ground under pages | LRU, survives state changes | 1,024 pages (53 MB) |
| Object chunks | LRU around the view | 360 chunks |
| Ribbon tiles | LRU around the view | 700 tiles |
| Town layouts, routes | LRU, keyed by what they depend on | counts in `planet.h` |

So steady-state memory depends on the screen and the cache sizes, not on how far the camera has
travelled or how large the map is. The render origin follows the camera in whole tiles, so float
precision near the camera is the same anywhere on the map, including across the date line.

### 4.6 Local changes

A change to one location's state returns rectangles of the map it can affect
(`Planet::set_state`):

- **land**: the location's own pixels (as runs merged down the rows) and its seat. Everything
  drawn there can change: land use, villages, the town, roads.
- **roads**: the pixels of neighbours whose shared road changed class or gained a railway. Only
  roads and towns can change there; their ground cannot.

Each kind of item is out of date only where those rectangles come within its own **reach**: how
far past its own rectangle it reads places, roads and borders (`page_reach`, `chunk_reach`,
`ribbon_reach`). A page reads the settlements within a window of it, and a settlement stands within
a border's wander of its location's pixels. A chunk reads the pages under it, the towns whose
buildings can reach it, and the roads beside it. Pages ignore road rectangles. The reach is
derived from how the generators read, not tuned: a rectangle and a reach that are too small leave
stale content, and the lab checks for exactly that.

The physical ground is never remade by a state change. Era changes remake land use and objects
everywhere; parameter changes also drop the ground.

**Checking it.** `lab.py planet ... change=F` builds a view's working set, scales one location's
people by F, remakes what the rectangles reach, then remakes the whole working set from scratch
and compares bytes. Over 13 locations from Cairo to Kyoto, at 600, 120 and 24 m/px, scaled ×0.05
and ×10 at era 3.6 (78 runs), **no item differs** from a full regeneration.

**Unnecessary work.** Work on an item whose remade bytes come out identical was unnecessary. The
same runs, against remaking the whole working set:

| View | Items remade | Needless items avoided | Needless time avoided |
|---|---|---|---|
| 600 m/px (continent) | 958 of 8,532 | 93.6% | 98.2% |
| 120 m/px (region) | 4,764 of 7,310 | 49.5% | 81.0% |
| 24 m/px (inside the location) | 5,202 of 5,266 | 3.2% | 57.4% |

The 90% target is met at continental zoom. At 120 m/px it is met by temperate locations whose
roads keep their class (Tirol 96%, Kyoto 93%, London 93%, Lombardia 91%) and missed by two kinds:

- **Large dry locations** (Bukhara 61,000 km², Cyrenaica 45,000, Ningxia 86,000, Aswan, Cairo).
  Every page in a location reads its state, so they all are remade, but in desert the land use
  rounds to zero either way. No dependency scheme can know that without computing the page. At
  24 m/px the view lies entirely inside the changed location, so this is most of the view.
- **Road-class changes** mark the neighbours' whole areas for objects and ribbons, roughly
  doubling the needless work at 120 m/px. Reporting each changed road's own route box instead was
  tried: it saved 2–3 more points at 120 m/px, but it had to route the road's new class on the
  calling thread, which took up to 261 ms per change (Beijing ×0.05). Rejected.

The lab's "work saved" figure is biased by order (the localized pass warms the town layout cache
the full pass then reuses); the needless-work figures are the measure.

---

## 5. Regions

A region ([`physical_world.h`](../src/physical/physical_world.h), `WorldView`) is generated whole
from a fetched heightmap and its curated places.

**A chain of stages.** Terrain, ecology, locations, settlements, network, layouts, land use,
objects (`Stage`). Each parameter names the first stage it dirties, and generation reruns from
there. Each stage has a version, and `WorldView` re-uploads only the products whose versions
moved. Season, traffic and lighting dirty nothing; they live in shaders.

**Three resolutions, no visible grid.** The *base raster* is the source heights; the *fine
raster* is upsampled, with rivers carved in; everything a player looks at closely is a
*continuous function* evaluated per pixel or per object (parcels, field lanes, furrows, soil
patches, ground colour). The rasters only feed smooth inputs into those functions. The planet's
pages play the fine raster's part.

**Incremental updates.** After each generation the backend reports dirty rectangles from three
diffs: land-use tiles that moved, settlements compared by identity and a hash of their buildings,
and routes compared by a hash of their geometry. `WorldView` rebuilds only the chunks those
rectangles touch. But the network and land-use stages rerun over the whole region, and its
textures are re-uploaded whole, which is what the planet's measurements are compared against
(§7).

The region partitions itself into its own locations (30 on Olympus), seeded on a jittered grid
over land and grown by travel cost; they are not the sim's.

---

## 6. Mock simulation data

The sim doesn't yet store what the renderer needs per location, so the planet fills it in. All of
it is replaceable by real sim data without touching the renderer:

- **`locations.csv`** (from `build_planet.py`): each location's Köppen class (majority of the
  Köppen–Geiger raster over its pixels) and climate group; topography from the sim's terrain and
  measured relief; vegetation from the sim's terrain and climate; mean height, relief, lake level
  and whether it is coastal. This follows `Planning/Rota Fortunae_ Civilizations.txt`: one
  climate, one vegetation and one topography per location.
- **People** (`Planet::mock_state`): a density per climate, vegetation and topography, ×1.25 on
  the coast, with a hashed jitter per location. Agriculture, forestry, infrastructure and wealth
  are hashed within plausible ranges; industry is 0.
- **Urban share** of the people grows with infrastructure (`urban_share`).
- **Road class**: a highway from era 3.5 between two seats that both have 20,000 town people; a
  railway from the Studio's railway era between towns above its railway population.
- **World-wide constants** that should become per-location state later: summer drought and the
  seasonal temperature amplitude in the shaders.

The Studio's scenarios and secular-cycle timeline apply to the picked location only.

---

## 7. Measurements

On a Ryzen 5 5600X and RTX 3060 at 1600×900 with 2 screen pixels per render pixel, debug build.
"Hitch" is a frame over 33 ms. "Settled" is when the view has everything it wants.

**Before: the region renderer** (Olympus, 144 × 128 km, `planet_bench.gd region=olympus`):

- Load: generated in 7.3 s, drawn after 8.3 s. Seeing another area means loading another region.
- Video memory: 513–522 MB at 3 screen pixels per render pixel, 589–614 MB at 1 (`world_bench.gd`).
  About a quarter of a gigabyte of it is the height and ground textures, which cover the whole
  region at fine resolution, so it grows with the region's area.
- One location's people ×3: drawn after 3.5–3.7 s (network 1.1 s, land use 1.2 s, upload
  0.6 s), with one frame of 560–620 ms while the region's textures upload.

**After: the planet**, the whole sim map, about 24,000 times Olympus' area (`planet_bench.gd`):

| Scenario | Frames: mean / worst | Hitches | Settled |
|---|---|---|---|
| Load | | | 4.0–4.9 s, whole map |
| Dive: whole map to a street in Tirol | 7.9 / 13 ms | 0 | 0.8 s |
| Climb: back out to the whole map | 9.3 / 18 ms | 0 | 0.1 s |
| Travel: Tirol out, across Asia, into a Yunnan village | 4.5–11 / 20 ms | 0 | 1.7 s |
| Repeat: Tirol ↔ Yunnan three times | 4.5–11 / 27 ms | 0 | in 0.2–1.6 s, out under 0.1 s |
| Fast pan at village zoom, 600 frames each way | 9.3–17 / 32 ms | 0 | 0.9–1.6 s |
| Long pan at valley zoom | 10 / 28 ms | 0 | 0.3 s |
| Across the date line at Fiji | 6.2–7.3 / 13 ms | 0 | 0.3 s |
| One location's people ×3 and back, at 120 / 24 / 6 m/px | 8.2–11 / 25 ms | 0 | 0.2–0.8 s |
| Regenerating everything instead, same zooms | 8.9–11 / 22 ms | 0 | 1.1–1.8 s |

Memory over all scenarios: page cache at its 128 MB bound, ground cache 53 MB, virtual texture
86 MB, macro layer 160 MB, video memory 400–450 MB. None of it grows with repeated traversal:
over three Tirol ↔ Yunnan round trips Godot's own memory falls from 232 to 213 MB and video
memory stays at 421–428 MB. Generation work on a return trip is mostly pages the page cache
evicted (§11).

**Ground cache.** Before it, a one-location change at 6 m/px spent about 3.0 s of worker time on
pages; with it, about 1.1 s, because the remade pages reuse their physical ground.

**Main-thread stalls.** Labels and picking used to read the view's own page level and make a
missing page on the spot; at village zoom over new ground that stalled frames for 13–80 ms. They
now read the finest page already made. Before, on a quiet machine: 3 hitches over the dive,
travel and repeat scenarios, worst 49 ms. After: none, worst 27 ms.

**Frame cost.** With almost nothing streaming (crossing between continents, the second date-line
crossing) a planet frame takes 4.5–6 ms at 2 screen pixels per render pixel. Olympus takes
1.4–4.5 ms at 3 and 3.2–10.9 ms at 1 (`world_bench.gd`, which has no run at 2), so the two are in
the same range; they haven't been compared at equal settings.

---

## 8. The alternative prototype

The task's "Neon" prototype is taken to be branch `t3/ecd601b2` (`world_studio/`), the only other
renderer prototype in the repository. It is pure GDScript over one bounded 320 × 320 domain with
at most 100 resident chunks, one chunk job per frame on the main thread, cached placement
candidates (p95 job time 9.2 → 5.8 ms), a route corridor index, and replacement meshes that keep
the old resources until ready. Its report recommends a streaming corridor with eviction and work
off the frame.

- **Adopted:** caching the expensive, state-independent inputs separately from what state changes
  (its placement candidates; here the physical ground under pages); dirty bounds from the old and
  new extent of what changed (here the land and road rectangles); spatial indexes for routes and
  places; keeping old content until its replacement is ready.
- **Not adopted:** the main-thread queue and the fixed domain, which are what its report names as
  the obstacles to scale. Generation here runs on worker threads, and everything but the macro
  layer streams.

---

## 9. Connecting it to the simulation

Nothing here is built yet. This is the proposed path, and it keeps the boundary in §2.

**Correspondence.** The planet already uses the sim's own location IDs: it draws the sim map's
pixels, so a location in the renderer is a location in the sim. (Regions are separate
partitions; mapping them would need control points, since the sim map carries no coordinates.)

**Mapping** (from `rota::core::World` to `WorldState::Location`). These are proposals, so tune
them against how a cycle should look:

| `WorldState` | From the sim | Reads as |
|---|---|---|
| `population` | commoners + elites | towns grow and shrink, villages appear and empty |
| `agriculture` | land pressure: people / `capacity` | farming intensifies as land fills |
| `forestry` | falls with land pressure | forests are cleared in the boom and return in a depression, the most visible sign of decline |
| `wealth` | income per head (`commoner_wealth`, `elite_wealth`) against a reference | richer buildings, paving |
| `infrastructure` | the owner's control of the location (`compute_control`) | roads decay under weak or contested rule |
| `industry` | 0 until the sim has industry | mines, factories, smoke |
| `era` | the calendar year | building styles, paved roads, railways |
| `season` | the calendar's day of year | crops and snow; render-only |
| `traffic` | lower in civil war or occupation | movement on roads, rails and sea lanes; render-only |

**Cadence.**
- Snapshot once a year, or when the sim sets `render_dirty`.
- Quantize the inputs (population in steps of about 10%) and send only the locations whose
  quantized values moved. Every location changes a little every year; sending them all would
  remake everything on screen every year.
- A change is drawn 0.2–0.8 s later and costs work only for what is on screen (cached content
  off screen is only marked stale and remade if the camera returns).

**Plumbing.**
- A query in `src/queries/` returns the per-location values as one packed array.
- `PlanetWorld` takes the locations that moved in one call (today it takes one location per
  call, `set_location_state`). Nothing flows back.
- If gameplay ever needs roads or towns, they belong in the sim, in fixed point, and the renderer
  draws them. The sim must not read the renderer's products.

---

## 10. Data, assets and licensing

- **No third-party art.** Every mesh, texture, colour and animation is generated by code in
  `src/physical` (`meshgen.cpp`) and `project/World/Shaders`.
- **Elevation data:** AWS Open Data Terrain Tiles, which merge SRTM, GMTED2010, ETOPO1 and EU-DEM.
  The planet samples them at zoom 5; regions at zoom 11. Credits and licence notes are in
  [`ATTRIBUTION.md`](../tools/world_import/ATTRIBUTION.md). Check the EU-DEM terms before shipping
  European heightmaps commercially.
- **Climate classes:** the Köppen–Geiger raster in `project/MapData`.
- **Code dependencies:** Godot and godot-cpp (MIT). The importers and the lab use numpy and
  Pillow; they are dev tools and are not shipped.
- **Inspiration:** [Hexagonal Earth](https://hexagonal.earth/) for the look (isometric pixel-art
  landscapes, dense vegetation, pixel lighting). Only ideas were taken from it, no assets or code.

---

## 11. Limits that shape future work

- **Needless work inside large dry locations and around road-class changes** (§4.6).
- **Returning to a place regenerates its fine pages.** The page cache holds the working set, not
  history, so a zoom back into a village a few minutes later takes 1.2–1.6 s to settle (coarser
  ground shows meanwhile).
- **Remaining slow frames are in the engine.** Probing frame by frame, a few 33–75 ms frames at
  the first village zoom of a session spent under 3 ms in the view's own code; first-use pipeline
  compilation and instance-buffer uploads are the suspects. Not investigated further.
- **Street-zoom chunks are the costliest work** (tens of ms each on a worker), so a fast pan at
  village zoom settles about a second after it stops.
- **Great cities are laid out as soon as they are in view**, at any zoom, since magnified places
  draw from their own layout. A city of a hundred thousand takes about 0.2 s on a worker, so the
  first zoom into populous land settles more slowly (Yunnan: 3.2 s instead of 1.4 s).
- **A magnified building can stand on a road or a river**: the place grows over ground its layout
  never saw. Only water under a building's own position drops it.
- **Seams.** Procedural ground detail repeats every 2^20 m (float precision in the shaders), and
  the village lattice has a seam at the date line.
- **Long tracks can be cut.** A village's track can reach farther than villages are gathered
  around a chunk or tile, so a rare long track can stop at a tile edge.
- **Exported builds:** the planet reads `height.png` as a raw file under `res://`, which an export
  doesn't ship as such. Not tried.
- **Cross-compiler determinism** (§2).
- **Region coastlines follow the elevation data.** At 58 m per sample, flat deltas such as
  Thessaloniki's get a noisy shore. A smoothing filter didn't help; a vector coastline source
  would.
