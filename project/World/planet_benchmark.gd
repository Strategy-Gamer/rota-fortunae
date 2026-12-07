class_name PlanetBenchmark
extends RefCounted

## Repeatable streaming benchmark for a PlanetView: scripted camera paths at a steady screen speed,
## with vsync off, timing every frame and counting the generation work each leg causes. After each
## leg it waits until the view is complete and reports how long that took. The "change" scenario
## changes one location's mock state and compares what that rebuilds with regenerating everything.
## Writes CSV and JSON. Used by the Studio and by Tools/planet_bench.gd.

signal progress(text: String)

const SCENARIOS := {
	"dive": "the whole map down to a street in Tirol",
	"climb": "a street in Tirol up to the whole map",
	"travel": "Tirol to Yunnan: out to a continent, across, and down to a village",
	"repeat": "Tirol and Yunnan and back, three times",
	"pan_fast": "rapid panning at village zoom",
	"pan_far": "a long fast pan at valley zoom",
	"dateline": "panning across the date line at Fiji",
	"change": "one location's state changes, against regenerating everything, at three zooms",
}
const COLUMNS := ["scenario", "leg", "frames", "mean_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms", "hitches", "settle_ms",
	"pages_built", "page_ms", "page_uploads", "upload_ms", "upload_ms_max", "chunks_built", "chunk_ms", "ribbons_built",
	"ribbon_ms", "backend_pages", "backend_page_ms", "towns", "town_ms", "routes", "route_ms",
	"pages_resident_max", "vt_mb", "page_cache_mb", "ground_cache_mb", "macro_mb", "godot_static_mb", "vram_mb"]
const HITCH_MS := 33.4           # two frames at 60 Hz
const ZOOM_RATE := 1.04          # per frame while zooming
const PAN_PX := 40.0             # screen pixels per frame on long moves
const FAST_PAN_PX := 90.0
const HOME := "Tirol"
const AWAY := "Yunnan"
const DATELINE := "Fiji"

var settle_timeout_ms := 60000

var _view: PlanetView
var _tree: SceneTree
var _rows: Array = []

## Runs the named scenarios (keys of SCENARIOS) in order. Returns {rows, info, csv, json}.
func run(view: PlanetView, names: Array, out_dir: String) -> Dictionary:
	_view = view
	_tree = view.get_tree()
	_rows.clear()
	var vsync := DisplayServer.window_get_vsync_mode()
	var max_fps := Engine.max_fps
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	for name: String in names:
		progress.emit(name + ": " + SCENARIOS[name])
		match name:
			"dive": await _scenario_dive()
			"climb": await _scenario_climb()
			"travel": await _scenario_travel()
			"repeat": await _scenario_repeat()
			"pan_fast": await _scenario_pan_fast()
			"pan_far": await _scenario_pan_far()
			"dateline": await _scenario_dateline()
			"change": await _scenario_change()
	DisplayServer.window_set_vsync_mode(vsync)
	Engine.max_fps = max_fps
	var info := environment_info(view)
	var stamp := Time.get_datetime_string_from_system().replace(":", "-")
	DirAccess.make_dir_recursive_absolute(out_dir)
	var csv_path := "%s/planet_bench_%s.csv" % [out_dir, stamp]
	var json_path := "%s/planet_bench_%s.json" % [out_dir, stamp]
	var f := FileAccess.open(csv_path, FileAccess.WRITE)
	f.store_line(",".join(COLUMNS))
	for r in _rows:
		f.store_line(",".join(COLUMNS.map(func(c): return str(r.get(c, "")))))
	f.close()
	f = FileAccess.open(json_path, FileAccess.WRITE)
	f.store_string(JSON.stringify({"info": info, "rows": _rows}, "  "))
	f.close()
	return {"rows": _rows, "info": info, "csv": csv_path, "json": json_path}

# ---------------------------------------------------------------- scenarios

func _scenario_dive() -> void:
	await _start_at(Vector2(_view.world.width_m(), _view.world.depth_m()) * 0.5, 0.0)
	var home := _place(HOME)
	await _leg("dive", "pan to " + HOME, func(): return _pan_to(home, PAN_PX))
	await _leg("dive", "zoom in", func(): return _zoom_to(1.5))

func _scenario_climb() -> void:
	await _start_at(_place(HOME), 1.5)
	await _leg("climb", "zoom out", func(): return _zoom_to(_fit_mpp()))

func _scenario_travel() -> void:
	await _start_at(_place(HOME), 6.0)
	await _travel("travel", HOME, AWAY)

func _scenario_repeat() -> void:
	await _start_at(_place(HOME), 6.0)
	for i in 3:
		await _travel("repeat %d" % (i + 1), HOME, AWAY)
		await _travel("repeat %d" % (i + 1), AWAY, HOME)

func _scenario_pan_fast() -> void:
	await _start_at(_place(HOME), 6.0)
	var p := _place(HOME)
	await _leg("pan_fast", "east 600 frames", func(): return _pan_to(p + Vector2(FAST_PAN_PX * 6.0 * 600.0, 0.0), FAST_PAN_PX))
	await _leg("pan_fast", "back west", func(): return _pan_to(p, FAST_PAN_PX))

func _scenario_pan_far() -> void:
	await _start_at(_place(HOME), 40.0)
	var p := _place(HOME)
	await _leg("pan_far", "east 600 frames", func(): return _pan_to(p + Vector2(FAST_PAN_PX * 40.0 * 600.0, 0.0), FAST_PAN_PX))

func _scenario_dateline() -> void:
	var p := _place(DATELINE)
	var w: float = _view.world.width_m()
	# start west of the date line, whichever side of it the seat is drawn on
	var edge := roundf(p.x / w) * w
	await _start_at(Vector2(edge - 150000.0, p.y), 24.0)
	await _leg("dateline", "east across", func(): return _pan_to(Vector2(edge + 150000.0, p.y), PAN_PX))
	await _leg("dateline", "west across", func(): return _pan_to(Vector2(edge - 150000.0, p.y), PAN_PX))

## At each zoom: change the home location's people, then put them back, then regenerate everything.
func _scenario_change() -> void:
	var id: int = _view.world.find_location(HOME)
	var before: Dictionary = _view.world.location_state(id)
	for mpp in [120.0, 24.0, 6.0]:
		await _start_at(_place(HOME), mpp)
		var more := before.duplicate()
		more.population = before.population * 3.0
		await _change("change @%s m/px" % _fmt(mpp), "people x3", func(): _view.set_location_state(id, more))
		await _change("change @%s m/px" % _fmt(mpp), "people back", func(): _view.set_location_state(id, before))
		await _change("change @%s m/px" % _fmt(mpp), "everything", func(): _view.regenerate_all())

# ---------------------------------------------------------------- paths

func _travel(scenario: String, from: String, to: String) -> void:
	var b := _place(to)
	await _leg(scenario, from + " zoom out", func(): return _zoom_to(2500.0))
	await _leg(scenario, from + " to " + to, func(): return _pan_to(b, PAN_PX))
	await _leg(scenario, to + " zoom in", func(): return _zoom_to(6.0))

## Frames of a pan from the view's centre to a world point, at a fixed zoom: [world centre, mpp] each.
func _pan_to(p: Vector2, px_per_frame: float) -> Array:
	var from := _view.world_centre()
	var w: float = _view.world.width_m()
	var d := p - from
	d.x -= roundf(d.x / w) * w
	var n := maxi(ceili(d.length() / (px_per_frame * _view.mpp)), 1)
	var out: Array = []
	for k in range(1, n + 1):
		out.append([from + d * (float(k) / n), _view.mpp])
	return out

## Frames of a zoom about the view's centre, at a steady rate.
func _zoom_to(mpp: float) -> Array:
	var from := _view.mpp
	var n := maxi(ceili(absf(log(mpp / from)) / log(ZOOM_RATE)), 1)
	var c := _view.world_centre()
	var out: Array = []
	for k in range(1, n + 1):
		out.append([c, from * pow(mpp / from, float(k) / n)])
	return out

# ---------------------------------------------------------------- measurement

func _start_at(p: Vector2, mpp: float) -> void:
	_view.frame_world(p.x, p.y, mpp)
	await _settle()

## Drives the view along the frames path() returns, one per rendered frame, then waits for it to settle.
func _leg(scenario: String, leg: String, path: Callable) -> void:
	progress.emit("%s: %s" % [scenario, leg])
	var frames: Array = path.call()
	var c0 := _counters()
	var times := PackedFloat64Array()
	var upload_max := 0.0
	var resident_max := 0
	var last := Time.get_ticks_usec()
	for f in frames:
		var p: Vector2 = f[0]
		_view.mpp = f[1]
		_view.target = p - _origin()
		var u0: float = _view.pages.upload_ms
		await _tree.process_frame
		var now := Time.get_ticks_usec()
		times.append((now - last) / 1000.0)
		last = now
		upload_max = maxf(upload_max, _view.pages.upload_ms - u0)
		resident_max = maxi(resident_max, _view.pages.resident_count())
	var settle_ms := await _settle()
	_rows.append(_row(scenario, leg, times, settle_ms, c0, upload_max, resident_max))

## Applies a change while the camera holds still and measures it until the view has redrawn it.
func _change(scenario: String, leg: String, change: Callable) -> void:
	progress.emit("%s: %s" % [scenario, leg])
	var c0 := _counters()
	change.call()
	var t := Time.get_ticks_usec()
	var times := PackedFloat64Array()
	var upload_max := 0.0
	var last := t
	while true:
		var u0: float = _view.pages.upload_ms
		await _tree.process_frame
		var now := Time.get_ticks_usec()
		times.append((now - last) / 1000.0)
		last = now
		upload_max = maxf(upload_max, _view.pages.upload_ms - u0)
		if not _view.changing():
			break
		if (now - t) / 1000.0 > settle_timeout_ms:
			break
	var row := _row(scenario, leg, times, (Time.get_ticks_usec() - t) / 1000.0, c0, upload_max, _view.pages.resident_count())
	var lc: Dictionary = _view.last_change
	row.merge({"map_share": lc.get("map_share", 0.0), "pages_reached": lc.get("pages_reached", 0),
		"chunks_reached": lc.get("chunks_reached", 0), "ribbons_reached": lc.get("ribbons_reached", 0)})
	_rows.append(row)

## Waits until the view has everything it wants on screen; returns how long that took.
func _settle() -> float:
	var t := Time.get_ticks_msec()
	var calm := 0
	while calm < 3 and Time.get_ticks_msec() - t < settle_timeout_ms:
		await _tree.process_frame
		calm = calm + 1 if _view.settled() else 0
	return Time.get_ticks_msec() - t

func _counters() -> Dictionary:
	var b: Dictionary = _view.world.stats()
	return {
		"pages": _view.pages.generated, "page_ms": _view.pages.generate_ms,
		"uploads": _view.pages.uploads, "upload_ms": _view.pages.upload_ms,
		"chunks": _view.chunks.builds, "chunk_ms": _view.chunks.build_ms_total,
		"ribbons": _view.ribbons.builds, "ribbon_ms": _view.ribbons.build_ms,
		"be_pages": b.pages_generated, "be_page_ms": b.page_ms, "towns": b.towns_laid_out, "town_ms": b.town_ms,
		"routes": b.routes_refined, "route_ms": b.route_ms,
	}

func _row(scenario: String, leg: String, times: PackedFloat64Array, settle_ms: float, c0: Dictionary, upload_max: float, resident_max: int) -> Dictionary:
	var c1 := _counters()
	var sorted := times.duplicate()
	sorted.sort()
	var n := maxi(times.size(), 1)
	var total := 0.0
	var hitches := 0
	for t in times:
		total += t
		if t > HITCH_MS:
			hitches += 1
	var pick := func(q: float) -> float: return snappedf(sorted[mini(sorted.size() - 1, int(sorted.size() * q))], 0.01) if not sorted.is_empty() else 0.0
	var st: Dictionary = _view.world.stats()
	return {
		"scenario": scenario, "leg": leg, "frames": times.size(),
		"mean_ms": snappedf(total / n, 0.01), "p50_ms": pick.call(0.5), "p95_ms": pick.call(0.95), "p99_ms": pick.call(0.99),
		"max_ms": snappedf(sorted[sorted.size() - 1], 0.01) if not sorted.is_empty() else 0.0, "hitches": hitches,
		"settle_ms": snappedf(settle_ms, 1.0),
		"pages_built": c1.pages - c0.pages, "page_ms": snappedf(c1.page_ms - c0.page_ms, 0.1),
		"page_uploads": c1.uploads - c0.uploads, "upload_ms": snappedf(c1.upload_ms - c0.upload_ms, 0.1),
		"upload_ms_max": snappedf(upload_max, 0.01),
		"chunks_built": c1.chunks - c0.chunks, "chunk_ms": snappedf(c1.chunk_ms - c0.chunk_ms, 0.1),
		"ribbons_built": c1.ribbons - c0.ribbons, "ribbon_ms": snappedf(c1.ribbon_ms - c0.ribbon_ms, 0.1),
		"backend_pages": c1.be_pages - c0.be_pages, "backend_page_ms": snappedf(c1.be_page_ms - c0.be_page_ms, 0.1),
		"towns": c1.towns - c0.towns, "town_ms": snappedf(c1.town_ms - c0.town_ms, 0.1),
		"routes": c1.routes - c0.routes, "route_ms": snappedf(c1.route_ms - c0.route_ms, 0.1),
		"pages_resident_max": resident_max, "vt_mb": snappedf(_view.pages.vram_bytes() / 1048576.0, 0.1),
		"page_cache_mb": snappedf(st.page_cache_mb, 0.1),
		"ground_cache_mb": snappedf(st.ground_cache_mb, 0.1), "macro_mb": snappedf(st.macro_mb, 0.1),
		"godot_static_mb": snappedf(OS.get_static_memory_usage() / 1048576.0, 0.1),
		"vram_mb": snappedf(RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_VIDEO_MEM_USED) / 1048576.0, 0.1),
	}

# ---------------------------------------------------------------- helpers

func _place(name: String) -> Vector2:
	var id: int = _view.world.find_location(name)
	var info: Dictionary = _view.world.location_info(id)
	if info.has_seat:
		return Vector2(info.seat_x, info.seat_z)
	var b: PackedFloat64Array = info.bounds
	return Vector2((b[0] + b[2]) * 0.5, (b[1] + b[3]) * 0.5)

func _origin() -> Vector2:
	return Vector2(_view.origin_x, _view.origin_z)

func _fit_mpp() -> float:
	return _view.world.width_m() / maxf(_view.size.x / _view.pixel_scale, 1.0) * 1.02

static func _fmt(v: float) -> String:
	return str(snappedf(v, 0.1))

## What a result depends on: hardware, driver, engine, build, window and the planet's parameters.
static func environment_info(view: PlanetView) -> Dictionary:
	var info := WorldBenchmark.machine_info()
	info.merge({
		"window": view.get_viewport_rect().size,
		"internal": view.render_stats().internal,
		"pixel_scale": view.pixel_scale,
		"world": "planet, %d locations" % view.world.location_count(),
		"load_ms": view.load_ms,
		"params": view.world.get_params().map(func(p): return [p.key, p.value]),
	})
	return info
