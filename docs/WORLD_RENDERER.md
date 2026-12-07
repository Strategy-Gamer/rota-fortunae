# Physical world renderer

> A prototype of the map as a landscape: isometric pixel art of terrain, rivers, forests, fields,
> towns, roads and traffic that change with the simulation's state. It runs standalone, on mock
> sim data, and is not yet wired into the game. This doc records the decisions and the traps; the
> code is the reference for everything else.

---

## 1. Running it

Everything runs from the repo root with the console build of Godot 4.5.1 (`<godot>` below). The
default SCons target builds the renderer library (`rota_physical`) next to the sim's. Its DLL
isn't tracked, so build before the first run.

**Olympus heights.** The demo region's heightmap is fetched, not committed (it's 3.4 MB):

```
py tools/world_import/fetch_region.py project/World/Regions/olympus --name "Olympus and the Thermaic Gulf" --lon 22.0 23.7 --lat 39.8 40.95 --zoom 11 --bathymetry-zoom 10
```

It merges into the existing `region.json`, keeping its curated places, river inflows and views.
The data needs credits; see [`tools/world_import/ATTRIBUTION.md`](../tools/world_import/ATTRIBUTION.md).

| Tool | Command | What it's for |
|---|---|---|
| **Rota World Studio** | `<godot> --path project res://World/studio.tscn` | Every backend parameter live, the mock sim, the "why" inspector, debug layers, archetype previews, A/B, screenshots, benchmarks |
| **Shots** | `<godot> --path project -s res://World/Tools/world_shots.gd -- out=<dir> [region=olympus \| procedural=7 climate=arid] [views=a,b] [set=key:value,...]` | Repeatable screenshots of named views (`RegionLoader.views`) or `name@lon/lat/mpp[/yaw/pitch]`; prints the content hash |
| **Benchmark** | `<godot> --path project -s res://World/Tools/world_bench.gd -- out=<dir> [region=… \| procedural=…] [settings=low,medium,high,native] [views=…]` | Frame times (mean, percentiles), GPU time, primitives and draw calls per setting and view (named or `name@lon/lat/mpp`), still and panning; CSV and JSON with hardware, engine, commit and parameters |
| **Lab** | `py tools/physical_lab/lab.py <region \| procedural:SEED> <out_dir> [key=value ...]` | The backend without Godot, built with g++ `-Wall -Wextra`: stage timings, content hash, a PNG per layer |

Shots and the benchmark need a window. Under `--headless` nothing renders and they never settle.

Studio and view controls: WASD or arrows to pan, wheel to zoom, right or middle drag to pan,
Q/E to rotate by 45°, R/F to tilt, left click to inspect.

**Determinism check:** run shots twice with the same arguments and compare the printed content
hashes. With `set=population:10` (or any other mock-sim key) the hash must change, and changing
it back must restore the original.

---

## 2. The boundary with the simulation

- **A separate library with its own API class.** `src/physical` builds `rota_physical`, which
  registers one RefCounted class, `PhysicalWorld`. This is a deliberate exception to "a single
  Godot API object" (DESIGN §13). The renderer has to evolve, be profiled and be thrown away
  without touching `SimWorld`.
- **It reads the sim through one struct and never writes back.**
  [`WorldState`](../src/physical/world_state.h) is the whole seam: per-location facts plus the era,
  season and traffic. The sim never sees anything the renderer derives: villages, fields, trees,
  roads. A mock fills `WorldState` today (`compose_state`).
- **Floats are allowed here**, because none of this is authoritative. Generation is deterministic
  for a given binary: the same heights, seed, parameters and state give the same content hash and
  the same chunks, and rebuilding a chunk reproduces it bit for bit. It is **not** deterministic
  across compilers. MSVC and g++ give different hashes for the same inputs, because the code uses
  the platform's float math. Players on one release build see the same towns. Builds for
  different platforms may not.

---

## 3. How a world is made

**A chain of stages.** Terrain, ecology, locations, settlements, network, layouts, land use,
objects ([`physical_world.h`](../src/physical/physical_world.h) `Stage`). Each parameter names the
first stage it dirties, and generation reruns from there. Each stage has a version, and
`WorldView` re-uploads only the products whose versions moved. Season, traffic and lighting
dirty nothing; they live in shaders.

**Three resolutions, no visible grid.**
- The *base raster* is the source heights.
- The *fine raster* is upsampled, with rivers carved in.
- Everything a player looks at closely is a *continuous function* evaluated per pixel or per
  object: parcels, field lanes, furrows, soil patches, ground colour.

The rasters only feed smooth inputs into those functions. Detail appears on zoom without the
sample grid showing.

**Identity comes from position, never from iteration order.**
- Every placement decision hashes a position (or a settlement's seed) with a salt for that kind
  of decision ([`core/hash.h`](../src/physical/core/hash.h)). Adding something can't reshuffle
  its neighbours.
- A town grows its streets and plots once for a radius comfortably beyond its population, ranks
  the plots, and builds the first *N*. Growth adds plots on the fringe, and decline removes the
  newest. A small population change doesn't rearrange the town.
- A plot's rank is its distance from the centre along streets, plus a toll for lying further from
  the sea than the centre, so coastal towns spread along the shore. A port's centre moves to its
  harbour, the nearest shore to its given position.
- Layouts are cached under a key of everything they depend on, so a change elsewhere leaves a
  town's layout bit-identical.

**Symbol levels bound detail by the screen, not the world.**
- Level *k* = round(log2(metres per pixel / 1.5)). Level-*k* chunks are 512·2^k m across.
- At level *k* an object stands for 2^k of its kind: trees thin out and grow, and buildings
  merge into representatives. A settlement keeps a symbol only while it's large enough for the
  level.
- Instance counts per screen stay roughly flat from a village to the whole region.
- Levels 1 and up use far meshes with fewer triangles, and chunks crossfade (dithered) across a
  level change. At level 0 a tree switches to its far mesh once it is only a few pixels wide
  (`ObjectChunks.FAR_TREE_PX`, with hysteresis); over dense forest at 1.8 m/px that halves the frame
  (25 ms to 12 ms on an RTX 3060 at 1080p) and the canopy looks the same.

**Incremental updates.**
- After each generation the backend reports dirty rectangles, built from three diffs:
  - Land-use tiles that moved.
  - Settlements compared by identity and a hash of their buildings.
  - Routes compared by a hash of their geometry.
- `WorldView` rebuilds only the chunks those rectangles touch, on worker threads, keeping an LRU
  cache.
- One location's override on Olympus rebuilds a few percent of the map. A global change (all
  populations ×10) rebuilds most of it.

**Rendering.**
- 3D is drawn into a low-resolution viewport and upscaled with nearest filtering. The
  orthographic camera snaps to that viewport's texels, so panning doesn't shimmer.
- Lighting is toon-banded in `light()`, with a one-sided outline pass.
- Terrain is one camera-following grid displaced in its vertex shader; water is drawn in the
  same shader. Rivers, roads and rails are ribbons draped on the height texture, each with a
  minimum width in pixels while it matters at the current zoom.
- Tracks and town streets only show close up. They are tiled, culled tile by tile, and hidden
  outright above their level.
- Chunks, ribbon tiles and traffic sit directly on the RenderingServer, so the scene tree stays
  a handful of nodes.

### Values mirrored between C++ and shaders

These live in two places and must change together:

- The parcel function and lane width: [`human.cpp`](../src/physical/human.cpp) `parcel_at` and
  `LANE_HALF_WIDTH` ↔ `terrain.gdshader`.
- Ribbon kinds (streets are kinds 5–7, `ROUTE_STREET_KIND`), and the levels at which tracks and
  streets vanish ↔ `ribbon.gdshader` and `TILED_RIBBONS` in `world_view.gd`.
- The 16-float instance layout ↔ `object.gdshader`, `foliage.gdshader` and `object_chunks.gd`.
- Ground-layer packing ↔ `terrain.gdshader`.

---

## 4. Connecting it to the simulation

Nothing here is built yet. This is the proposed path, and it keeps the boundary in §2.

**Location correspondence.**
- The renderer partitions its region into its own locations (30 on Olympus): seeds on a
  jittered grid over land, grown outward by travel cost.
- Map each one once, at load, to the sim `LocationID` under its centre. The renderer's region
  is georeferenced, but the sim's map carries no coordinates, only a ground scale per location
  (`Geography::metres_per_pixel_x`). So each region needs a few fitted control points, or the
  map data needs longitude and latitude.
- Store the result as a derived int array. Several renderer locations may share one sim
  location.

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
- Quantize the inputs (population in steps of about 10%) so drift doesn't trigger regeneration.
- A change costs seconds of worker-thread time on Olympus, dominated by the network and
  land-use stages (measure with the Studio's status line or the lab). Feed it per year, never
  per tick.

**Plumbing.**
- A query in `src/queries/` returns the per-location values as one packed array.
- GDScript hands the array to a new `PhysicalWorld.set_state` call, which replaces
  `compose_state`. It is one coarse call each way, with nothing flowing back.
- If gameplay ever needs roads or towns, they belong in the sim, in fixed point, and the renderer
  draws them. The sim must not read the renderer's products.

---

## 5. Data, assets and licensing

- **No third-party art.** Every mesh, texture, colour and animation is generated by code in
  `src/physical` (`meshgen.cpp`) and `project/World/Shaders`.
- **Elevation data:** AWS Open Data Terrain Tiles, which merge SRTM, GMTED2010, ETOPO1 and EU-DEM.
  Credits and licence notes are in [`ATTRIBUTION.md`](../tools/world_import/ATTRIBUTION.md). Check
  the EU-DEM terms before shipping European heightmaps commercially.
- **Code dependencies:** Godot and godot-cpp (MIT). The importer and the lab use numpy and Pillow;
  they are dev tools and are not shipped.
- **Inspiration:** [Hexagonal Earth](https://hexagonal.earth/) for the look (isometric pixel-art
  landscapes, dense vegetation, pixel lighting). Only ideas were taken from it, no assets or code.

---

## 6. Limits that shape future work

- **Regeneration cost per change** (see §4 Cadence). Making the network and land-use stages
  incremental is the next performance step for sim integration.
- **Video memory scales with region area.** The height and ground textures cover the whole region
  at fine resolution: about a quarter of a gigabyte for Olympus (144 × 128 km). A continent needs
  streamed height and ground tiles.
- **Cross-compiler determinism** (see §2).
- **Coastlines follow the elevation data.** At 58 m per sample, flat deltas such as Thessaloniki's
  get a noisy shore. A smoothing filter didn't help; a vector coastline source would.
