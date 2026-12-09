class_name PlanetBenchmark
extends RefCounted

## Repeatable navigation benchmark for a PlanetView over the gameplay zoom range. Camera paths move
## at a steady speed in screen pixels (or zoom octaves) per second of real time, as a player would,
## with vsync off; every frame is timed. Each leg reports the frame-time distribution, GPU time, the
## view's main-thread phases, how long new ground took to show at full detail, how much generation was
## wasted, and memory. After each leg it waits until the view is complete and reports how long that
## took. Writes CSV and JSON. Used by the Studio and by Tools/planet_bench.gd.

signal progress(text: String)

const SCENARIOS := {
	"europe": "rapid traversal of Europe, at 400 and at 100 m/px",
	"continents": "out to continent zoom, Europe to India, Japan and across the Pacific to America, back in",
	"zoom": "the closest gameplay view out to the whole map and back, three times",
	"unseen": "a long pan over ground never visited before, at the closest zoom",
	"revisit": "the same pan over Europe back and forth, three times",
	"terrain": "forest, coast, mountains, farmland, sea and desert, from Sweden to the Sahara",
	"change": "a slow pan while one location after another changes its people",
	"dateline": "panning across the date line at Fiji",
}
const COLUMNS := ["scenario", "leg", "frames", "seconds", "mean_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms", "late", "hitches",
	"gpu_mean_ms", "gpu_p95_ms", "gpu_max_ms", "script_mean_ms", "script_max_ms", "pages_max_ms", "chunks_max_ms", "ribbons_max_ms",
	"labels_max_ms", "upload_ms_max", "coverage", "full_frames", "latency_mean_ms", "latency_p95_ms", "latency_max_ms", "settle_ms",
	"pages_built", "page_ms", "pages_wasted", "chunks_built", "chunk_ms", "ribbons_built", "ribbon_ms", "pending_max",
	"routes", "route_ms", "pages_resident_max", "vt_mb", "page_cache_mb", "ground_cache_mb", "macro_mb",
	"godot_static_mb", "vram_mb"]
const LATE_MS := 16.7            # a frame that misses 60 Hz
const HITCH_MS := 33.4           # two frames at 60 Hz
const PAN_PX_S := 1500.0         # screen pixels per second: scrolling across a region
const FAST_PAN_PX_S := 3600.0    # a fast drag across a continent
const ZOOM_OCT_S := 2.0          # zoom octaves per second: a quickly turned wheel
const CLOSEST := 100.0

var settle_timeout_ms := 30000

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
			"europe": await _scenario_europe()
			"continents": await _scenario_continents()
			"zoom": await _scenario_zoom()
			"unseen": await _scenario_unseen()
			"revisit": await _scenario_revisit()
			"terrain": await _scenario_terrain()
			"change": await _scenario_change()
			"dateline": await _scenario_dateline()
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

func _scenario_europe() -> void:
	await _start_at(_place("Lisbon"), 400.0)
	await _leg("europe", "Lisbon to Moscow @400", _pan(_place("Moscow"), FAST_PAN_PX_S))
	await _start_at(_place("Wien"), CLOSEST)
	await _leg("europe", "Wien to Rome @100", _pan(_place("Rome"), FAST_PAN_PX_S))

func _scenario_continents() -> void:
	await _start_at(_place("London"), 1200.0)
	await _leg("continents", "zoom out", _zoom(8000.0))
	for to in ["Delhi", "Kyōto", "Kentucky"]:
		await _leg("continents", "to " + to, _pan(_place(to), FAST_PAN_PX_S))
	await _leg("continents", "zoom in", _zoom(400.0))

func _scenario_zoom() -> void:
	await _start_at(_place("Wien"), CLOSEST)
	for i in 3:
		await _leg("zoom", "out %d" % (i + 1), _zoom(_fit_mpp()), false)
		await _leg("zoom", "in %d" % (i + 1), _zoom(CLOSEST), i == 2)

func _scenario_unseen() -> void:
	var p := _place("Manaos")
	await _start_at(p, CLOSEST)
	await _leg("unseen", "Amazon east @100", _pan(p + Vector2(2.0e6, 0.0), FAST_PAN_PX_S))

func _scenario_revisit() -> void:
	await _start_at(_place("Wien"), CLOSEST)
	for i in 3:
		await _leg("revisit", "to Rome %d" % (i + 1), _pan(_place("Rome"), FAST_PAN_PX_S))
		await _leg("revisit", "to Wien %d" % (i + 1), _pan(_place("Wien"), FAST_PAN_PX_S))

func _scenario_terrain() -> void:
	var stops := ["Falun", "Leiden", "Innsbruck", "Milan", "Palermo", "Tunis"]
	await _start_at(_place(stops[0]), 200.0)
	for i in range(1, stops.size()):
		await _leg("terrain", "to " + stops[i], _pan(_place(stops[i]), PAN_PX_S))
	await _leg("terrain", "into the Sahara", _pan(_place("Tunis") + Vector2(0.0, 8.0e5), PAN_PX_S))

## A slow pan over northern Italy while, twice a second, the people of a location in view triple or go back.
func _scenario_change() -> void:
	var names := ["Milan", "Venice", "Ravenna", "Bolzano"]
	var ids: Array = names.map(func(n): return _view.world.find_location(n))
	var before: Array = ids.map(func(id): return _view.world.location_state(id))
	await _start_at(_place("Milan"), 200.0)
	var k := [0]
	var change := func() -> void:
		var i: int = k[0] % ids.size()
		var s: Dictionary = (before[i] as Dictionary).duplicate()
		if (k[0] / ids.size()) % 2 == 0:
			s.population *= 3.0
		_view.set_location_state(ids[i], s)
		k[0] += 1
	await _leg("change", "pan east, a change every 0.5 s", _pan(_place("Milan") + Vector2(3.0e5, 0.0), 150.0), true, change, 500)
	for i in ids.size():
		_view.set_location_state(ids[i], before[i])
	await _settle()

func _scenario_dateline() -> void:
	var p := _place("Taveuni")
	var w: float = _view.world.width_m()
	# start west of the date line, whichever side of it the seat is drawn on
	var edge := roundf(p.x / w) * w
	await _start_at(Vector2(edge - 300000.0, p.y), 200.0)
	await _leg("dateline", "east across", _pan(Vector2(edge + 300000.0, p.y), PAN_PX_S))
	await _leg("dateline", "west across", _pan(Vector2(edge - 300000.0, p.y), PAN_PX_S))

# ---------------------------------------------------------------- paths

## A pan from wherever the view is when the leg starts to a world point, at a fixed zoom: a function
## of seconds into the leg returning [world centre, mpp], or [] once it has arrived.
func _pan(p: Vector2, px_per_s: float) -> Callable:
	var state := {}
	return func(t: float) -> Array:
		if state.is_empty():
			var from := _view.world_centre()
			var w: float = _view.world.width_m()
			var d := p - from
			d.x -= roundf(d.x / w) * w
			state.from = from
			state.d = d
			state.mpp = _view.mpp
			state.dur = maxf(d.length() / (px_per_s / _view.pixel_scale * _view.mpp), 1e-3)
		if t >= state.dur:
			return []
		return [state.from + state.d * (t / state.dur), state.mpp]

## A zoom about the view's centre at a steady rate in octaves per second.
func _zoom(mpp: float) -> Callable:
	var state := {}
	return func(t: float) -> Array:
		if state.is_empty():
			state.from = _view.mpp
			state.c = _view.world_centre()
			state.dur = maxf(absf(log(mpp / _view.mpp) / log(2.0)) / ZOOM_OCT_S, 1e-3)
		if t >= state.dur:
			return []
		return [state.c, state.from * pow(mpp / state.from, t / state.dur)]

# ---------------------------------------------------------------- measurement

func _start_at(p: Vector2, mpp: float) -> void:
	_view.frame_world(p.x, p.y, mpp)
	await _settle()

## Drives the view along a path, one rendered frame at a time, then (when settle is true) waits for it to
## settle. on_tick, if given, is called every tick_ms of the leg.
func _leg(scenario: String, leg: String, path: Callable, settle := true, on_tick := Callable(), tick_ms := 0) -> void:
	progress.emit("%s: %s" % [scenario, leg])
	var c0 := _counters()
	var times := PackedFloat64Array()
	var gpu := PackedFloat64Array()
	var script := PackedFloat64Array()
	var phases := {"pages": 0.0, "chunks": 0.0, "ribbons": 0.0, "labels": 0.0}
	var upload_max := 0.0
	var resident_max := 0
	var pending_max := 0
	var covered := 0.0
	var full := 0
	var lat0 := _view.pages.latencies.size()
	var vp := _view._viewport.get_viewport_rid()
	var start := Time.get_ticks_usec()
	var last := start
	var next_tick := tick_ms
	while true:
		var t := (Time.get_ticks_usec() - start) / 1e6
		var f: Array = path.call(t)
		if f.is_empty():
			break
		if on_tick.is_valid() and t * 1000.0 >= next_tick:
			on_tick.call()
			next_tick += tick_ms
		var p: Vector2 = f[0]
		_view.mpp = f[1]
		_view.target = p - _origin()
		var u0: float = _view.pages.upload_ms
		await _tree.process_frame
		var now := Time.get_ticks_usec()
		times.append((now - last) / 1000.0)
		last = now
		gpu.append(RenderingServer.viewport_get_measured_render_time_gpu(vp))
		script.append(_view.frame_ms)
		for k in phases:
			phases[k] = maxf(phases[k], _view.phase_ms.get(k, 0.0))
		upload_max = maxf(upload_max, _view.pages.upload_ms - u0)
		resident_max = maxi(resident_max, _view.pages.resident_count())
		pending_max = maxi(pending_max, _view.pages.pending_count() + _view.chunks.pending_count() + _view.ribbons.pending_count())
		var need := maxi(_view.pages.needed_level, 1)
		covered += 1.0 - float(_view.pages.missing) / need
		if _view.pages.missing == 0:
			full += 1
	var seconds := (Time.get_ticks_usec() - start) / 1e6
	var settle_ms := await _settle() if settle else 0.0
	var lat := _view.pages.latencies.slice(lat0)
	var row := _row(scenario, leg, times, settle_ms, c0, upload_max, resident_max)
	var n := maxi(times.size(), 1)
	row.merge({
		"seconds": snappedf(seconds, 0.01),
		"gpu_mean_ms": snappedf(_mean(gpu), 0.01), "gpu_p95_ms": _quantile(gpu, 0.95), "gpu_max_ms": _quantile(gpu, 1.0),
		"script_mean_ms": snappedf(_mean(script), 0.01), "script_max_ms": _quantile(script, 1.0),
		"pages_max_ms": snappedf(phases.pages, 0.01), "chunks_max_ms": snappedf(phases.chunks, 0.01),
		"ribbons_max_ms": snappedf(phases.ribbons, 0.01), "labels_max_ms": snappedf(phases.labels, 0.01),
		"coverage": snappedf(covered / n, 0.001), "full_frames": snappedf(float(full) / n, 0.001),
		"latency_mean_ms": snappedf(_mean(lat), 1.0), "latency_p95_ms": _quantile(lat, 0.95), "latency_max_ms": _quantile(lat, 1.0),
		"pending_max": pending_max,
	})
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
		"pages": _view.pages.generated, "page_ms": _view.pages.generate_ms, "wasted": _view.pages.wasted,
		"uploads": _view.pages.uploads, "upload_ms": _view.pages.upload_ms,
		"chunks": _view.chunks.builds, "chunk_ms": _view.chunks.build_ms_total,
		"ribbons": _view.ribbons.builds, "ribbon_ms": _view.ribbons.build_ms,
		"routes": b.routes_refined, "route_ms": b.route_ms,
	}

func _row(scenario: String, leg: String, times: PackedFloat64Array, settle_ms: float, c0: Dictionary, upload_max: float, resident_max: int) -> Dictionary:
	var c1 := _counters()
	var late := 0
	var hitches := 0
	for t in times:
		if t > LATE_MS:
			late += 1
		if t > HITCH_MS:
			hitches += 1
	var st: Dictionary = _view.world.stats()
	return {
		"scenario": scenario, "leg": leg, "frames": times.size(),
		"mean_ms": snappedf(_mean(times), 0.01), "p50_ms": _quantile(times, 0.5), "p95_ms": _quantile(times, 0.95),
		"p99_ms": _quantile(times, 0.99), "max_ms": _quantile(times, 1.0), "late": late, "hitches": hitches,
		"settle_ms": snappedf(settle_ms, 1.0),
		"pages_built": c1.pages - c0.pages, "page_ms": snappedf(c1.page_ms - c0.page_ms, 0.1), "pages_wasted": c1.wasted - c0.wasted,
		"upload_ms_max": snappedf(upload_max, 0.01),
		"chunks_built": c1.chunks - c0.chunks, "chunk_ms": snappedf(c1.chunk_ms - c0.chunk_ms, 0.1),
		"ribbons_built": c1.ribbons - c0.ribbons, "ribbon_ms": snappedf(c1.ribbon_ms - c0.ribbon_ms, 0.1),
		"routes": c1.routes - c0.routes, "route_ms": snappedf(c1.route_ms - c0.route_ms, 0.1),
		"pages_resident_max": resident_max, "vt_mb": snappedf(_view.pages.vram_bytes() / 1048576.0, 0.1),
		"page_cache_mb": snappedf(st.page_cache_mb, 0.1),
		"ground_cache_mb": snappedf(st.ground_cache_mb, 0.1), "macro_mb": snappedf(st.macro_mb, 0.1),
		"godot_static_mb": snappedf(OS.get_static_memory_usage() / 1048576.0, 0.1),
		"vram_mb": snappedf(RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_VIDEO_MEM_USED) / 1048576.0, 0.1),
	}

static func _mean(v: PackedFloat64Array) -> float:
	var total := 0.0
	for x in v:
		total += x
	return total / maxf(v.size(), 1)

## The q-quantile of v (1.0 is its largest), rounded to hundredths; 0 if empty.
static func _quantile(v: PackedFloat64Array, q: float) -> float:
	if v.is_empty():
		return 0.0
	var s := v.duplicate()
	s.sort()
	return snappedf(s[mini(s.size() - 1, int(s.size() * q))], 0.01)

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
	return minf(_view.world.width_m() / maxf(_view.size.x / _view.pixel_scale, 1.0) * 1.02, PlanetView.MAX_MPP)

## What a result depends on: hardware, driver, engine, build, window and the planet's parameters.
static func environment_info(view: PlanetView) -> Dictionary:
	var repo := ProjectSettings.globalize_path("res://")
	var commit := []
	OS.execute("git", ["-C", repo, "rev-parse", "--short", "HEAD"], commit)
	var changes := []
	OS.execute("git", ["-C", repo, "status", "--porcelain", "--untracked-files=no"], changes)
	return {
		"adapter": RenderingServer.get_video_adapter_name(),
		"vendor": RenderingServer.get_video_adapter_vendor(),
		"api": RenderingServer.get_video_adapter_api_version(),
		"cpu": OS.get_processor_name(),
		"cores": OS.get_processor_count(),
		"os": "%s %s" % [OS.get_name(), OS.get_version()],
		"engine": Engine.get_version_info().string,
		"debug_build": OS.is_debug_build(),
		"commit": ((commit[0] as String).strip_edges() if not commit.is_empty() else "")
			+ ("+uncommitted" if not changes.is_empty() and (changes[0] as String).strip_edges() != "" else ""),
		"time": Time.get_datetime_string_from_system(),
		"window": view.get_viewport_rect().size,
		"internal": view.render_stats().internal,
		"pixel_scale": view.pixel_scale,
		"world": "planet, %d locations" % view.world.location_count(),
		"load_ms": view.load_ms,
		"params": view.world.get_params().map(func(p): return [p.key, p.value]),
	}
