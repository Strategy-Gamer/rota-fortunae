# Physical world renderer

> The map as a landscape: isometric pixel art of terrain, rivers, forests, fields, towns, roads
> and traffic that change with the simulation's state. The **planet** draws the sim's whole map as
> one streamed strategy map, from the whole map in to about 100 m per pixel; it is the foundation
> of the game's physical map. **Regions** draw one georeferenced area generated whole (Olympus),
> down to single buildings, and remain the art test bed. Both run standalone on mock sim data and
> are not yet wired into the game. This doc records the decisions, measurements and traps; the
> code is the reference for everything else.

---

## 1. Running it

Everything runs from the repo root with the console build of Godot 4.5.1 (`<godot>` below). The
default SCons target builds the renderer library (`rota_physical`) next to the sim's. Its DLL
isn't tracked, so build before the first run.

**Planet heights.** The planet's macro elevation and river lines are derived from the sim map, a
global elevation grid and a river map, and are git-ignored (`project/World/Planet/height.png`).
Build them once (the downloads, about 470 MB, are cached in `project/World/Planet/.cache`):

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
| **Rota World Studio** | `<godot> --path project res://World/studio.tscn` | "Rota world" (the planet) or a region. Every backend parameter live, the mock sim, go-to by location name, the "why" inspector, debug layers, streaming and change diagnostics with a frame-time graph, map-style sliders, archetype previews, A/B, screenshots, benchmarks |
| **Planet shots** | `<godot> --path project -s res://World/Tools/planet_shots.gd -- out=<dir> [views=world@0,Innsbruck@400,Innsbruck@100] [debug=0\|1\|2] [overlay=0\|1]` | Screenshots along a camera path of `Location@mpp[/yaw/pitch]`; each waits until the view is complete and prints how long that took. `overlay=1` saves the window, labels included |
| **Planet benchmark** | `<godot> --path project -s res://World/Tools/planet_bench.gd -- out=<dir> [scenarios=europe,continents,zoom,unseen,revisit,terrain,change,dateline]` | Scripted camera paths over the gameplay zoom range at a player's speed: frame times, late frames and hitches, how much of the view's ground is at full detail and how long new ground takes to get there, generation work and memory per leg; CSV and JSON. With `region=olympus` it measures the region renderer's load and change instead |
| **Region shots** | `<godot> --path project -s res://World/Tools/world_shots.gd -- out=<dir> [region=olympus \| procedural=7 climate=arid] [views=a,b] [set=key:value,...]` | Repeatable screenshots of a region's named views or `name@lon/lat/mpp[/yaw/pitch]`; prints the content hash |
| **Region benchmark** | `<godot> --path project -s res://World/Tools/world_bench.gd -- out=<dir> [region=… \| procedural=…] [settings=low,medium,high,native] [views=…]` | Frame times, GPU time, primitives and draw calls per setting and view, still and panning |
| **Lab** | `py tools/physical_lab/lab.py <region \| procedural:SEED> <out_dir> [key=value ...]` | The region backend without Godot, built with g++ `-Wall -Wextra`: stage timings, content hash, a PNG per layer |
| **Planet lab** | `py tools/physical_lab/lab.py planet <out_dir> [path=NAME@MPP,...] [era=E] [change=FACTOR] [consistency=NAME,... box=M]` | The planet backend without Godot: what each view along a path generates and what it costs. `change` scales the last view's location's people and checks localized regeneration against a full one (§4.7). `consistency` prints every page level's mean land use and slope around each place, and how far each level strays from the finer one (§4.2) |

Shots and benchmarks need a window. Under `--headless` nothing renders and they never settle.

Studio and view controls: WASD or arrows to pan, wheel to zoom (eased, holding the ground under the
cursor), right or middle drag to pan, Q/E to rotate by 45°, R/F to tilt, left click to inspect.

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
- A settlement ranks the spots it could build on once and builds the first *N*. Growth adds spots
  on the fringe, and decline removes the newest. A small population change doesn't rearrange it.

**Symbol levels bound detail by the screen, not the world.**
- Level *k* = round(log2(metres per pixel / 3)). Level-*k* chunks are 1024·2^k m across, so
  instance counts per screen stay roughly flat at every zoom, and chunks crossfade (dithered)
  across a level change.
- A region draws its towns' real buildings, merged into representatives as the view pulls back
  (§5). The planet draws each settlement as a map symbol (§4.3).

**The ground keeps its look as the view zooms.**
- Each land use covers the share of the ground its layer gives it, in patches of a noise fixed in
  the world and uniform over 0..1, so the same places are wooded or farmed at every zoom. Fields
  and woods take the two ends of one noise, so they keep apart in masses; sorted among the other
  uses, woods would be the band between pasture and open ground and ring every meadow. An
  octave of the noise fades out smoothly as it shrinks towards a pixel, instead of aliasing, and
  each octave is warped by a noise of its own size so patch edges stay organic. The noise comes
  from a texture of random bytes, which costs far less than hashing per pixel.
- Every pattern (field strips, hedges, rows, a region's crowns) is drawn at its own size, or at
  the power of two of it that spans a few pixels, so an area keeps its mean colour. Over the second
  half of each octave of zoom the finer layout takes over element by element (parcel by parcel,
  crown by crown), so a small zoom step changes little. The planet's fields are the exception
  (§4.3).
- Trees are part of the ground, never meshes: meshes were noisy, hid roads and rivers, and cost
  more than the shader does. A region draws crowns on a jittered lattice seen from above, each a
  species the climate favours, with their shadows. The planet draws their mean colour (§4.3).

**Rendering.**
- 3D is drawn into a low-resolution viewport and upscaled with nearest filtering. The
  orthographic camera snaps to that viewport's texels, so panning doesn't shimmer.
- Lighting is toon-banded in `light()`. The bands light every slope that faces the sun like the
  plain, so the ground also carries a banded hillshade in its colour, from the same exaggerated
  relief, or mountains would show only as rock and snow. The planet skips the shadow pass.
- Buildings and props carry a second pass of their own (`outline.gdshader`) that darkens their
  pixels where the depth buffer is farther away one pixel right or down, so objects are outlined
  and the ground never is. Nothing reads Godot's normal-roughness buffer, so `project.godot`
  turns the depth prepass off, which saves about half a millisecond a frame.
- Terrain is one camera-following grid displaced in its vertex shader; water is drawn in the
  same shader. Rivers, roads and rails are ribbons draped on the drawn ground, each with a
  minimum width in pixels while it matters at the current zoom. A river is a pixel wider for every
  threefold of the area it drains.
- Regions also draw village tracks and town streets close up. They are tiled, culled tile by tile,
  and hidden outright above their level.
- Chunks, ribbon tiles and traffic sit directly on the RenderingServer, so the scene tree stays
  a handful of nodes.
- Generation runs on worker threads, and old content keeps drawing until its replacement is
  ready, so streaming and changes never show holes. On the planet the main thread applies
  finished results within a per-frame budget.

### Values mirrored between C++ and shaders

These live in two places and must change together:

- Ribbon kinds ↔ `ribbon.gdshader`; a region's street kinds (`ROUTE_STREET_KIND` in
  `physical_world.cpp`) and the levels at which tracks and streets vanish ↔ `TILED_RIBBONS` in
  `world_view.gd`.
- The 16-float instance layout ↔ `rf_object.gdshaderinc` and `object_chunks.gd`; the planet's
  symbol scale (`REF_MPP`, `UNIT_PX`, `SHRINK` in `chunk.cpp`) ↔ `rf_object.gdshaderinc`.
- Ground-layer packing ↔ `terrain.gdshader` and `rf_ground.gdshaderinc` (the planet's pages).
- The planet's page geometry, origin tile and detail period ↔ `rf_ground.gdshaderinc` and
  `planet_view.gd`.
- Which page level a symbol level draws on: `page_level_for_symbol` in `planet.h` ↔ `PAGE_BASE_MPP`
  and `SYMBOL_BASE_MPP` in the views (and `rf_object.gdshaderinc`).
- What a planet view asks for (page levels, chunks, ribbon kinds and bands) ↔ `working_set` in
  `tools/physical_lab/planet_lab.cpp`, or the lab checks a different working set than the game
  draws.

---

## 4. The planet

The planet ([`src/physical/planet`](../src/physical/planet/planet.h), `PlanetView` in GDScript)
draws the sim's whole map, about 33,600 × 16,800 km, wrapping east to west. It is a strategy map:
the view runs from the whole map in to about 100 m/px, where a province fills the screen and a
town is a symbol. Its rendering resolution is decoupled from the sim's: a sim pixel is about 4 km
of ground, and at the closest zoom the ground is drawn from 256 m texels with procedural detail
inside them. Everything finer than the sim map is a pure function of position and state, generated
where the camera looks. The planet that zoomed in to single buildings and streets is in the
history up to `f4ebe29`.

### 4.1 The macro layer

Built once at load from the sim map, `height.png` and `locations.csv`, and kept resident: macro
elevation and relief, distance to the coast, a climate field, drainage (a river network routed
over the whole map), one seat per land location, and one trunk road per pair of neighbouring
seats. It takes about 13 s on a six-core CPU and 500 MB. Everything but the drainage flood runs
on every core. This is the only part whose memory grows with the map.

Location borders follow the sim's pixels, roughened by noise so the pixel staircase never shows,
and a location's vegetation and topography blend into its neighbours' near the border. Each
location keeps one climate, one vegetation and one topography class, as the design doc gives it;
variety inside a location comes from elevation, relief, rivers, coasts and settlement.

Vegetation has two classes beyond the design doc's five, taken from EU5: grassland beside lush
(farmland), and woods beside forested. Grassland is open country, farmed like lush ground but with
few wild trees however wet it is (the steppe, Pannonia, the Po), except tropical grassland, which
keeps a savanna's scattered trees; woods are lighter than forest. Trees stop where summers are too
cold, not winters: the warmest month is the annual mean plus a warming per Köppen class, larger
for polar land far from the equator, so the taiga is forested and tundra and high mountains are
bare. The same warming is the half-swing of the seasons the shaders draw snow by, so the Arctic
thaws in summer. A class's lowland shift fades out on high ground, where the height already made
the class, and broad high ground warms the air above it, so plateaus like Tibet are milder than
their height alone says. Lush land is watered whatever its climate: in a desert it is irrigated, so
the Nile, Mesopotamia and the Tarim oases are green. Impassable land has no people and keeps its
wild woods.

**Coasts** don't step either. Near the coast, the distance field measures to a B-spline rounding of
the line between land and sea pixel centres, which keeps every pixel centre on its own side, so a
one-pixel island or strait survives. Within a texel of the coast the depth runs straight through
zero, so the shore drawn between texels follows that line at every page level instead of the
texels.

**Drainage** is a priority flood. On flats every height ties, and a flood that took ties in queue
order drained breadth-first, so rivers ran down straight eight-way rays for hundreds of
kilometres. Ties go in the order of a smooth noise instead, so rivers wander across plains;
filled heights and lake levels are unchanged.

Real rivers are drawn into `height.png` as lines (Natural Earth's centre lines, until the sim has a
river map of its own), and the flood runs along a line at the level it reached it, whatever the
line's height. A river then keeps to its real course through gorges narrower than a pixel, such as
the Danube's Iron Gates, instead of spilling over the lowest pass. That holds only from a line's
lowest end, where it joins the river or water it runs into: entering a line anywhere else costs
its height, less a valley's depth. Otherwise two rivers whose lines touch at their sources would
drain one into the other over the pass between them (the Ticino took the Rhône's upper valley over
the Alps). A line passing below a lake doesn't flow up into it.

**Distributaries.** Where one river has two outlets the flood splits it into halves that meet at a
divide, each running to its own mouth. If one half runs back into a river with far more water, it
is turned round to leave that river and run on to its own mouth. A line whose upper end touches
another river becomes a branch of it if it runs to lower water. A river shares its water evenly
with its branches, and a branch's line starts at the river it leaves. This gives the Nile its
Rosetta and Damietta branches, and gives deltas to the Rhine, the Ganges, the Niger and others.

### 4.2 Ground pages

The ground (height, water, river wetness, land use, crops, soil) is a virtual texture: pages of
64² texels over 11 levels, from 16 m texels up to the whole world in a few hundred pages. The view
draws the level whose texels suit its zoom, level 3 at the closest, so the finer levels are never
asked for. The coarsest level is always resident; finer pages stream around the view, and the
shader draws the finest resident page at each point, so missing pages show their coarser parent
instead of a hole. Pages are generated on worker threads and uploaded within a per-frame time
budget.

Labels and picking read the drawn ground on the main thread, from the finest page already made.
They fall back to the coarsest level, which the backend keeps as the GPU does, so they never make
a page themselves; labels wait until that level is in.

Generating a page has two parts. The **physical ground** (height, water level, river wetness) is
the expensive part and depends only on geography and parameters. It is cached separately and
survives every state and era change. **Land use** (fields, pasture, forest, villages, towns) is
computed on top from the location's state and the settlements near the page, and is what a state
change remakes.

Within a location, land use follows the ground: fields settle on its lowest ground and woods on its
highest, by the map's landform, the relief drawn below the map, and river valleys. The landform
ranks a location's pixels by their height above the land around them, in metres, less their
nearness to a river, which pulls harder and reaches farther the bigger the river. On flat land, where
a few metres would otherwise decide, the rivers lead, so the steppe is farmed along its rivers and
around its towns. That puts woods on hills and fields in basins and along rivers in masses fixed to
the terrain, and the land noise only draws their edges. Woods keep to the high ground only as far as
the location's people need the low ground for fields and pasture: in wild land the noise alone places
its clearings, which would otherwise run down every valley as veins. A location's people's land use is only moved about inside it: fields were already
likelier on flat, warm low ground and woods on high ground, so per location a shift of its landform,
solved at load, keeps their totals.

A coarse page draws what its finer pages average to, so an area keeps its colour as the view
zooms. Its texels are wider than what shapes the fine land use, so they average over it instead
of sampling it at their centres: the relief octaves too fine for the page (which steepen the
ground, and so thin fields and thicken woods, and loosen how closely land use follows it) and the
seats and villages across the texel. Only on the coarsest pages, where placing every village would
cost too much, are villages expected instead (by their expected nearness and built-up share). The view
also eases its ground (height, water, land use and climate) into the next coarser level over each
octave of zoom, so a level change moves shores, slopes and edges a little at a time instead of all at
once. `lab.py planet ...
consistency=NAMES` prints every level's mean land use around each place and how far each level
strays from the one finer than it.

### 4.3 Drawing a strategy map

Generalization is conservative: the map keeps the landscape's look and drops only what stops
reading at strategy zoom.

- **Land use.** The land noise's octaves fade out between 1 and 2.7 pixels (a region's below 8),
  and each page level is drawn until its texels shrink to little over a pixel, so woods and fields
  keep their patch size well out instead of merging into masses soon after the view pulls back.
  The widest octave fades too, without the rest being rescaled for it, so far out each pixel shows the land use with the most of the ground there: crisp masses from the
  layers rather than a speckle of single pixels.
- **Fields** are drawn at one size at every zoom, `MAP_FIELD_K` times life size, so they never lay
  themselves out anew as the view zooms (a region's still take the power of two that spans a few
  pixels). Pulling back, fields too thin to draw give way one by one to their block's main crop, and
  blocks too small to draw to the place's, so farmland turns from strips to a patchwork of blocks to
  plain colour without blurring. The finer pages take their crops and the lie of their strips from the
  coarsest level that still draws strips: crops follow thresholds (gardens near villages, rice on wet
  flats) that each level would otherwise draw a texel's width apart, and a block's strips turn about
  its seed, so the slightest change of angle moves its far strips.
- **Trees** are one canopy colour: the mean of the climate's species, weighted by the ground their
  crowns would cover, over that share of the ground, with seasons, snow and a faint mottling fixed
  to the world. The Studio's Map style sliders set its shade and mottle.
- **Water** is calm. Glints and ripples finer than a pixel read as static at map zoom, so the planet
  drops them, and draws surf wherever the next pixel over is land, one unbroken line out to
  continent zoom.
- **Settlements** are symbols, larger than life. A seat packs its buildings around its landmark, a
  few pixels apart at the closest zoom and slowly closer as the view pulls back. It takes the cells
  of a grid turned to its own angle in rank order: nearness to the landmark, roughened by a noise
  of its own, skipping water, so a port spreads along its shore. Ranks are measured at the closest
  zoom's scale, so the shape holds as the view pulls back. Size, castle, walls and cathedrals follow
  the townspeople and the era. A seat is drawn while its townspeople reach the `town_people`
  parameter scaled by a power of the zoom one symbol level nearer in, so small towns drop out first and great cities stay at
  continent zoom. Villages are land use, not symbols.
- **Roads** between two seats carry the coarsest symbol level at which both are drawn, and the
  ribbon shader shows each only up to its level, wider between greater towns, so roads thin out
  with their towns. **Rivers** widen with the area they drain, and coarser ribbon bands carry only
  the larger ones. Zoomed out past regional scale they thin out, smallest first, and at continent
  scale none is drawn.
- **Labels** name the places the symbols draw, at the levels that draw them, sized by how many
  levels further out each stays drawn and set just above its symbol. The view asks for a margin
  past the screen, and again whenever the level changes, so names are known before they scroll
  in. They fade in and out, and larger places claim their space first.
- **Camera.** A wheel notch sets a zoom goal that the view eases to, holding the ground that was
  under the cursor when the wheel turned. Both views share it.
- **Threads.** Godot runs low-priority tasks on at most `low_priority_thread_ratio` of its pool,
  0.3 by default, so pages, chunks and ribbon tiles shared about four threads on a twelve-thread
  CPU and the ground fell behind a fast pan. `project.godot` raises it to 0.75, which leaves the
  engine threads of its own. Chunk and ribbon builds, which take far longer than a page, are held
  to a few in flight each so pages always find a thread. Making pages high priority instead was
  faster still, but took the threads the renderer culls with and caused 40 ms hitches.
- **Redraws.** The planet's 3D viewport is drawn only on frames where the camera, a uniform or
  the streamed content changed: nothing on the map moves by itself (it draws no smoke, and a river's
  flow at map zoom moves far under a pixel a second). The streaming queues skip their work while the
  view and their contents are unchanged, so a still view costs almost nothing.

### 4.4 Objects and ribbons

Object chunks hold settlement symbols, generated per symbol level from the pages under them (at
the page level the view draws at that zoom, so symbols sit on the drawn ground) and the seats that
reach them. Rivers, roads and railways are ribbon tiles in five bands of size, each drawn only at
the zooms that suit it.

### 4.5 Connectivity across independently generated pieces

Pages, chunks and tiles are generated alone, in any order, on any thread. They join up because
every linear feature is a whole object that any piece can ask for:

- **Rivers** are cut from the macro drainage network, which is routed once for the whole map,
  so a stretch of river is the same whichever piece asks for it.
- **Trunk roads and railways** join two neighbouring seats. The border crossing is fixed per
  pair, and each half is routed inside its own location from its seat to that crossing. A half
  depends on nothing outside its location, so both halves meet wherever they are generated.
  Roads are cached per half and class.

### 4.6 Streaming, caches and the floating origin

| What | Kept | Bound |
|---|---|---|
| Macro layer | always | grows with the sim map (450 MB) |
| Page virtual texture (GPU) | the view's pages, two coarser levels and the base level | 2,048 pages (181 MB) |
| Generated pages (CPU) | LRU, and the base level | 1,536 pages (128 MB) |
| Physical ground under pages | LRU, survives state changes | 1,024 pages (53 MB) |
| Object chunks | LRU around the view | 360 chunks |
| Ribbon tiles | LRU around the view | 700 tiles |
| Routes, river curves | LRU, keyed by what they depend on | counts in `planet.h` |

So steady-state memory depends on the screen and the cache sizes, not on how far the camera has
travelled or how large the map is. The render origin follows the camera in whole tiles, so float
precision near the camera is the same anywhere on the map, including across the date line.

### 4.7 Local changes

A change to one location's state returns rectangles of the map it can affect
(`Planet::set_state`):

- **land**: the location's own pixels (as runs merged down the rows) and its seat. Everything
  drawn there can change: land use, villages, the seat's symbol and label, roads.
- **roads**: the pixels of neighbours whose shared road changed class, gained a railway, or
  changed the level up to which it is drawn. Only roads can change there.

Each kind of item is out of date only where those rectangles come within its own **reach**: how
far past its own rectangle it reads places, roads and borders (`page_reach`, `chunk_reach`,
`ribbon_reach`). A page reads the settlements within a window of it, and a settlement stands within
a border's wander of its location's pixels. A chunk reads the pages under it and the seats whose
symbols can reach it. Pages and chunks ignore road rectangles. The reach is derived from how the
generators read, not tuned: a rectangle and a reach that are too small leave stale content, and
the lab checks for exactly that.

The physical ground is never remade by a state change. Era changes remake land use and objects
everywhere; parameter changes also drop the ground.

**Checking it.** `lab.py planet ... change=F` builds a view's working set, scales one location's
people by F, remakes what the rectangles reach, then remakes the whole working set from scratch
and compares bytes. Over Tirol, Lombardia, Kyoto, Cairo and Bukhara, at 2,500, 400 and 100 m/px,
scaled ×10 and ×0.05 (30 runs), **no item differs** from a full regeneration.

**Unnecessary work.** Work on an item whose remade bytes come out identical was unnecessary. The
same runs, against remaking the whole working set:

| View | Items remade | Needless items avoided | Needless time avoided |
|---|---|---|---|
| 2,500 m/px (country) | 115 of 3,446 | 97.6% | 98.9% |
| 400 m/px (region) | 469 of 2,034 | 81.1% | 96.0% |
| 100 m/px (province) | 1,184 of 1,852 | 48.2% | 79.2% |

The 90% target for needless time is met at 2,500 m/px, and at 400 m/px everywhere but Bukhara
(87–89%). At 100 m/px the view lies mostly inside the changed location: temperate locations still
avoid 83–92% of the needless time, large dry ones far less (Cairo 72%, Bukhara 52%). Every page in
a location reads its state, so they are all remade, but in desert the land use rounds to zero
either way. No dependency scheme can know that without computing the page.

Road changes mark the neighbours' whole areas for ribbon tiles. Reporting each changed road's own
route box instead was tried when chunks still drew roads: it saved 2–3 points at 120 m/px, but it
had to route the road's new class on the calling thread, which took up to 261 ms per change
(Beijing ×0.05). Rejected.

The lab's "work saved" figure is biased by order (the localized pass warms the route cache the
full pass then reuses); the needless-work figures are the measure.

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

**Towns are laid out for real.** A town grows its streets and plots once for a radius comfortably
beyond its population, ranks the plots, and builds the first *N*. A plot's rank is its distance
from the centre along streets, plus a toll for lying further from the sea than the centre, so
coastal towns spread along the shore; a port's centre moves to its harbour, the nearest shore to
its given position. Layouts are cached under a key of everything they depend on, so a change
elsewhere leaves a town's layout bit-identical. A building is a few pixels at every level: at
6 m/px a town shows its streets of houses and at 40 m/px a town is many roofs and a village one or
two. At level *k* an object stands for 2^k of its kind, one per cell of its place's own layout, and
a settlement keeps a symbol only while it's large enough for the level. Regions also keep what the
planet dropped for the strategy map: crowns, waves and glints, tracks and streets.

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
  Köppen–Geiger raster over its pixels); climate group, vegetation and topography from the map's
  `provinces_terrain.txt`; mean height, relief, lake level and whether it is coastal. This follows `Planning/Rota Fortunae_ Civilizations.txt`: one
  climate, one vegetation and one topography per location (with two more vegetation classes, §4.1).
- **People** (`Planet::mock_state`): a density per climate, vegetation and topography, ×1.25 on
  the coast, with a hashed jitter per location; irrigated land (lush in an arid climate) is as
  crowded as temperate farmland. Agriculture, forestry, infrastructure and wealth
  are hashed within plausible ranges; industry is 0.
- **Urban share** of the people grows with infrastructure (`urban_share`).
- **Road class**: a highway from era 3.5 between two seats that both have 20,000 town people; a
  railway from the Studio's railway era between towns above its railway population.
- **World-wide constants** that should become per-location state later: summer drought in the
  shaders. South of the equator the seasons run half a year apart.

The Studio's scenarios and secular-cycle timeline apply to the picked location only.

---

## 7. Measurements

On a Ryzen 5 5600X and RTX 3060, debug build. A "late" frame misses 60 Hz (over 16.7 ms); a
"hitch" is a frame over 33.4 ms. "Settled" is when the view has everything it wants.

**The region renderer** (Olympus, 144 × 128 km, `planet_bench.gd region=olympus`, 1600×900 with 2
screen pixels per render pixel):

- Load: generated in 7.3 s, drawn after 8.3 s. Seeing another area means loading another region.
- Video memory: 513–522 MB at 3 screen pixels per render pixel, 589–614 MB at 1 (`world_bench.gd`).
  About a quarter of a gigabyte of it is the height and ground textures, which cover the whole
  region at fine resolution, so it grows with the region's area.
- One location's people ×3: drawn after 3.5–3.7 s (network 1.1 s, land use 1.2 s, upload
  0.6 s), with one frame of 560–620 ms while the region's textures upload.

**The planet as a strategy map** (`planet_bench.gd`, a 1600×900 window rendering 1922 × 1019
pixels, one render pixel per screen pixel, vsync off). Before is the planet at `f4ebe29`, the last
with buildings and streets, on the same scenarios; after is `bdf96ff`. "Full detail" is the share
of the view's pages drawn at the level it wants, averaged over the leg; latency is how long a
wanted page took to arrive.

| Scenario | Mean frame (ms) | Worst frame (ms) | Late frames | Hitches | Full detail | Page latency p95 (ms) |
|---|---|---|---|---|---|---|
| Fast pans across Europe, at 400 and 100 m/px | 17.6–28.8 → 7.2–10.7 | 38.7 → 32.9* | 196 → 1 | 37 → 0 | 16–44% → 76–83% | 7,310 → 228 |
| Out to 8,000 m/px, Europe to Delhi, Kyoto and Kentucky, back in | 15.7–17.8 → 5.0–8.2 | 182 → 14.2 | 71 → 0 | 5 → 0 | 67–100% → 73–100% | 1,814 → 480 |
| 100 m/px out to the whole map and back, three times | 17.4–20.7 → 5.5–8.3 | 42.8 → 25.4 | 648 → 12 | 37 → 0 | 71–83% → 83–97% | 1,038 → 272 |
| Long pan over unseen ground at 100 m/px | 20.9 → 5.6 | 33.0 → 9.5 | 253 → 0 | 0 → 0 | 62% → 92% | 332 → 173 |
| The same pan back and forth, three times | 13.5–17.1 → 5.1–5.5 | 23.6 → 8.0 | 259 → 0 | 0 → 0 | 69–93% → 91–98% | 264 → 102 |
| Forest, coast, mountains, farmland, sea and desert | 11.3–16.6 → 3.6–5.8 | 24.0 → 7.2 | 221 → 0 | 0 → 0 | 90–97% → 97–99% | 273 → 59 |
| Slow pan, a location's people changing every 0.5 s | 20.3 → 6.1 | 26.3 → 8.6 | 489 → 0 | 0 → 0 | 100% → 100% | 123 → 54 |
| Across the date line at Fiji | 9.2–9.4 → 2.9–3.0 | 11.9 → 4.0 | 0 → 0 | 0 → 0 | 98–100% → 99–100% | 29 → 13 |

\* One frame, outside the view's own code (its main-thread work peaked at 5 ms); two reruns of the
leg peaked at 7.6 and 11.8 ms.

Over all scenarios: 2,137 of 5,038 frames late and 79 hitches before; 13 of 15,325 late and none
after. The GPU takes 2.4–7.9 ms a frame, down from 6.8–25.6. Memory: page cache at its 128 MB
bound, ground cache 53 MB, virtual texture 86 MB, macro layer 160 MB, Godot's own memory
188–200 MB, video memory 395–454 MB (before 427–484). None of it grows with repeated traversal.
These runs were on the EU4 map. On the EU5 map, with 2.9 times the pixels, the same scenarios ran
1 of 16,424 frames late with no hitches; the macro layer is 450 MB and video memory 446–553 MB.

**What made the difference.**
- Crowns were most of the ground shader's cost: the flat canopy took the ground's GPU time from
  13.1 to 5.6 ms at 1000 m/px and from 9.5 to 5.2 ms at 400 m/px.
- Symbols instead of magnified towns, and no shadow pass, took the Europe pan at 400 m/px from
  28.8 to 14.5 ms mean.
- The thread ratio (§4.3) took that pan's ground from 21% to 82% at full detail, and its page
  latency from 831 to 76 ms mean.

**Main-thread stalls.** Labels and picking once made a missing page on the spot, which stalled
frames for 13–80 ms at village zoom; then, once the cache had evicted a top-level page, they made
it again, a 140 ms stall zooming out over a continent; and in the first second after load,
before the base level was in, labels made its pages, 200–240 ms. §4.2 says how each is avoided.
A label refresh now takes at most about 4 ms, on a level change.

**Ground cache.** Before it, a one-location change at 6 m/px spent about 3.0 s of worker time on
pages; with it, about 1.1 s, because the remade pages reuse their physical ground. (Measured at
village zoom, before the strategy map.)

**Frame cost.** Over the benchmark's scenarios a moving planet frame averages 3.2 ms, 2.1 of it on
the GPU and 1.3 on the main thread, and 1.6 ms across the date line, where little streams. A
still view doesn't redraw its 3D (§4.3), so its frames cost a fraction of a millisecond. Olympus takes 1.4–4.5 ms at 3 screen pixels per render pixel and
3.2–10.9 ms at 1 (`world_bench.gd`); the two haven't been compared at equal settings.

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
partitions; the map's projection gives every sim pixel a latitude and longitude to place them by.)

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
- **Elevation data:** the planet samples NOAA's ETOPO 2022 (60 arc-second surface elevation,
  ice sheets included; public domain). Regions use AWS Open Data Terrain Tiles at zoom 11, which
  merge SRTM, GMTED2010, ETOPO1 and EU-DEM. Credits and licence notes are in
  [`ATTRIBUTION.md`](../tools/world_import/ATTRIBUTION.md). Check the EU-DEM terms before shipping
  European heightmaps commercially.
- **River lines:** Natural Earth's 1:10m river and lake centre lines (public domain).
- **Climate classes:** the Köppen–Geiger raster in `project/MapData`.
- **Code dependencies:** Godot and godot-cpp (MIT). The importers and the lab use numpy and
  Pillow; they are dev tools and are not shipped.
- **Inspiration:** [Hexagonal Earth](https://hexagonal.earth/) for the look (isometric pixel-art
  landscapes, dense vegetation, pixel lighting). Only ideas were taken from it, no assets or code.

---

## 11. Limits that shape future work

- **Needless work inside large dry locations** (§4.7).
- **Land use changes in one frame.** A state change remakes the location's pages, and the new land
  use replaces the old at once, so forest that turns to farmland flips instead of fading. A
  cross-fade between a page's old and new land use would hide it. The benchmark's change scenario,
  which triples people every half second, shows it at its worst.
- **Returning to a place regenerates its pages.** The page cache holds the working set, not
  history: the back-and-forth pan makes about 790 pages on every pass over the same stretch. They
  come back faster (page latency p95 102 ms the first time, about 25 ms after) because the ground
  cache keeps their physical ground.
- **Roads are the costliest work.** Routing a trunk road's half takes 3 ms on a worker in the lab
  and about 9 ms in the game, where pages share the threads, so the first fast pan across Europe at
  400 m/px spends about 12 s of worker time on 1,346 of them, and roads arrive after the ground.
  Not optimized.
- **Remaining slow frames.** Zooming still has rare late frames: 12 in the run above, up to 25 ms,
  mostly on the session's first zoom out; one in two later runs of the zoom scenarios, at 18.5 ms.
  Rare single frames spend their time outside the view's code; first-use pipeline compilation and
  buffer uploads are the suspects. Not investigated further.
- **Ground can drain uphill into lakes.** Lakes seed the drainage flood at their surface level, so
  lower ground near a lake can drain into it (Lake Balaton gathers rivers from the plain below
  it). River lines don't, but where the sim's lake covers a river's course the river ends in it:
  the upper Yarlung Tsangpo runs into Yamdrok Lake.
- **Lake levels come from the shore**, since the sim's lakes are coarser than the real ones and a
  little off them: the lowest height several shore pixels share (the real lake's flat surface),
  else the lowest shore. The Great Lakes come out far too low, because the elevation data has their
  floor, not their surface.
- **Rivers run across ice sheets.** Runoff counts on permanent ice, so meltwater streams are
  drawn across Greenland's ice.
- **A settlement symbol can stand on a road or a narrow river**: it skips only water the pages
  hold.
- **Seams.** Procedural ground detail repeats every 2^20 m (float precision in the shaders), and
  the village lattice has a seam at the date line.
- **Exported builds:** the planet reads `height.png` as a raw file under `res://`, which an export
  doesn't ship as such. Not tried.
- **Cross-compiler determinism** (§2).
- **Region coastlines follow the elevation data.** At 58 m per sample, flat deltas such as
  Thessaloniki's get a noisy shore. A smoothing filter didn't help; a vector coastline source
  would.
