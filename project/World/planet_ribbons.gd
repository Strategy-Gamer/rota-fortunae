class_name PlanetRibbons
extends RefCounted

## Rivers, roads and railways of the planet, as square tiles around the view.
## One band of tile size suits each zoom (coarser bands carry only the larger rivers); tiles are built
## on worker threads, kept least-recently-used, and drawn relative to the floating origin. While a new
## band fills in, the old one stays on screen.

const ROADS_MAX_BAND := 3        # the coarsest tiles roads and railways are built in
const ROADS_MAX_LEVEL := 9       # symbol levels that draw them; the ribbon shader thins them out before
const RIVERS_GONE_MPP := 10000.0 # mirrors rf_ribbon.gdshaderinc: zoomed out past this, rivers draw nothing

var planet                       # PlanetWorld
var scenario: RID
var materials: Array = []        # material RID per ribbon shader `what`: rivers, roads, railways
var max_tiles := 700
var max_in_flight := 3           # pages share the low-priority threads, and the ground comes first
var apply_budget_ms := 3.0
var origin_x := 0.0
var origin_z := 0.0

# key -> {what, band, tx, tz, mesh, inst, used, shown}
var _tiles := {}
var _pending := {}               # key -> task id
var _redo := {}
var _stale := {}                 # tiles whose content is out of date; they draw until rebuilt
var _results: Array = []
var _mutex := Mutex.new()
var _needed := {}                # key -> [what, band, tx, tz]
var _bands := {}                 # what -> the band of its tiles the view wants
var _frame := 0
var _ranges := PackedInt64Array() # per kind wanted: what, band, i0, i1, j0, j1 of the last update
var _quiet := false              # the last update had every tile it wanted, and nothing is in flight
var _need_scan := true
var _want: Array = []
var _want_idx := 0
var worked := false              # this frame's update did more than find nothing changed

# diagnostics
var builds := 0
var build_ms := 0.0
var tiles_visible := 0

static func key_of(what: int, band: int, tx: int, tz: int) -> int:
	return (what << 56) | (band << 52) | ((tx + (1 << 23)) << 24) | tz

## The tile band for a view this many metres wide.
func band_for(view_width: float) -> int:
	return clampi(roundi(log(maxf(view_width / 3.0 / planet.ribbon_tile_size(0), 1e-6)) / log(4.0)), 0, planet.ribbon_bands() - 1)

func update(x0: float, z0: float, x1: float, z1: float, level: int, mpp: float = 0.0) -> void:
	var view_band := band_for(x1 - x0)
	var bands := {}
	if mpp < RIVERS_GONE_MPP:
		bands[0] = view_band
	if level <= ROADS_MAX_LEVEL:
		bands[1] = mini(view_band, ROADS_MAX_BAND)
		bands[2] = bands[1]
	var ranges := PackedInt64Array()
	for what in bands:
		var band: int = bands[what]
		var size: float = planet.ribbon_tile_size(band)
		var margin := size * 0.25
		var i0 := floori((x0 - margin) / size)
		var i1 := floori((x1 + margin) / size)
		var j0 := maxi(floori((z0 - margin) / size), 0)
		var j1 := mini(floori((z1 + margin) / size), ceili(planet.depth_m() / size) - 1)
		i1 = mini(i1, i0 + ceili(planet.width_m() / size) - 1)
		ranges.append_array([what, band, i0, i1, j0, j1])
	var ranges_changed := ranges != _ranges
	if not _need_scan and not ranges_changed and _quiet:
		worked = false
		return
	var applied_before := builds
	if _need_scan or ranges_changed:
		_ranges = ranges
		_need_scan = false
		_frame += 1
		_bands = bands
		_needed.clear()
		_want.clear()
		_want_idx = 0
		for r in range(0, ranges.size(), 6):
			for j in range(ranges[r + 4], ranges[r + 5] + 1):
				for i in range(ranges[r + 2], ranges[r + 3] + 1):
					var key := key_of(ranges[r], ranges[r + 1], i, j)
					_needed[key] = [ranges[r], ranges[r + 1], i, j]
					if not _tiles.has(key) or _stale.has(key):
						_want.append(key)
	_apply_results()
	while _want_idx < _want.size() and _pending.size() < max_in_flight:
		var key: int = _want[_want_idx]
		_want_idx += 1
		if (not _tiles.has(key) or _stale.has(key)) and not _pending.has(key) and _needed.has(key):
			var v: Array = _needed[key]
			_pending[key] = WorkerThreadPool.add_task(_build.bind(key, v[0], v[1], v[2], v[3]))
	var changed := ranges_changed or builds != applied_before
	if changed:
		_update_visibility()
		_evict()
	_quiet = _want_idx >= _want.size() and _pending.is_empty()
	worked = changed

func _build(key: int, what: int, band: int, tx: int, tz: int) -> void:
	var t := Time.get_ticks_usec()
	var arrays: Array = planet.ribbon_tile(what, band, tx, tz)
	var ms := (Time.get_ticks_usec() - t) / 1000.0
	_mutex.lock()
	_results.append([key, [what, band, tx, tz], arrays, ms])
	_mutex.unlock()

func _apply_results() -> void:
	var start := Time.get_ticks_usec()
	while (Time.get_ticks_usec() - start) / 1000.0 < apply_budget_ms:
		_mutex.lock()
		var r = _results.pop_front() if not _results.is_empty() else null
		_mutex.unlock()
		if r == null:
			break
		var key: int = r[0]
		WorkerThreadPool.wait_for_task_completion(_pending[key])
		_pending.erase(key)
		builds += 1
		build_ms += r[3]
		if _redo.has(key):
			_redo.erase(key)
			_need_scan = true
			continue
		_free_tile(key)
		_stale.erase(key)
		var v: Array = r[1]
		var t := {"what": v[0], "band": v[1], "tx": v[2], "tz": v[3], "mesh": null, "inst": RID(), "used": _frame, "shown": false}
		var arrays: Array = r[2]
		if not arrays.is_empty():
			var mesh := ArrayMesh.new()
			mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays, [], {},
				Mesh.ARRAY_CUSTOM_RGBA_FLOAT << Mesh.ARRAY_FORMAT_CUSTOM0_SHIFT)
			var size: float = planet.ribbon_tile_size(v[1])
			var inst := RenderingServer.instance_create2(mesh.get_rid(), scenario)
			RenderingServer.instance_set_transform(inst, _corner(t))
			RenderingServer.instance_set_custom_aabb(inst, AABB(Vector3(-size * 0.5, -1e5, -size * 0.5), Vector3(size * 2.0, 2e5, size * 2.0)))
			RenderingServer.instance_geometry_set_material_override(inst, materials[v[0]])
			RenderingServer.instance_geometry_set_cast_shadows_setting(inst, RenderingServer.SHADOW_CASTING_SETTING_OFF)
			RenderingServer.instance_set_visible(inst, false)
			t.mesh = mesh
			t.inst = inst
		_tiles[key] = t

func _corner(t: Dictionary) -> Transform3D:
	var size: float = planet.ribbon_tile_size(t.band)
	return Transform3D(Basis(), Vector3(t.tx * size - origin_x, 0.0, t.tz * size - origin_z))

## The current band's tiles once a kind is complete; until then that kind keeps its older tiles too.
func _update_visibility() -> void:
	var complete := {}
	for key in _needed:
		var what: int = _needed[key][0]
		if not complete.has(what):
			complete[what] = true
		if not _tiles.has(key):
			complete[what] = false
	tiles_visible = 0
	for key in _tiles:
		var t: Dictionary = _tiles[key]
		var show: bool = _needed.has(key) or (complete.has(t.what) and not complete[t.what] and t.band != _bands[t.what])
		if show:
			t.used = _frame
		if show != t.shown:
			t.shown = show
			if t.inst.is_valid():
				RenderingServer.instance_set_visible(t.inst, show)
		if show and t.inst.is_valid():
			tiles_visible += 1

func _evict() -> void:
	if _tiles.size() <= max_tiles:
		return
	var idle: Array = []
	for key in _tiles:
		if not _tiles[key].shown:
			idle.append([_tiles[key].used, key])
	idle.sort()
	for i in mini(_tiles.size() - max_tiles, idle.size()):
		_free_tile(idle[i][1])

func _free_tile(key: int) -> void:
	var t = _tiles.get(key)
	if t == null:
		return
	if t.inst.is_valid():
		RenderingServer.free_rid(t.inst)
	_tiles.erase(key)
	_stale.erase(key)

func set_origin(x: float, z: float) -> void:
	origin_x = x
	origin_z = z
	for key in _tiles:
		var t: Dictionary = _tiles[key]
		if t.inst.is_valid():
			RenderingServer.instance_set_transform(t.inst, _corner(t))

## Marks tiles the world rectangles reach out of date. Returns how many cached or in-flight tiles they reached.
func invalidate(rects: Array[Rect2]) -> int:
	_quiet = false
	_need_scan = true
	var w: float = planet.width_m()
	var reach: float = planet.ribbon_reach()
	var box := rects[0]
	for r in rects:
		box = box.merge(r)
	var n := 0
	for key in _tiles:
		var t: Dictionary = _tiles[key]
		if _touches(t.band, t.tx, t.tz, rects, box, w, reach):
			_stale[key] = true
			n += 1
	for key in _pending:
		var tx: int = ((key >> 24) & 0xFFFFFF) - (1 << 23)
		if _touches((key >> 52) & 15, tx, key & 0xFFFFFF, rects, box, w, reach):
			_redo[key] = true
			n += 1
	return n

func _touches(band: int, tx: int, tz: int, rects: Array[Rect2], box: Rect2, w: float, reach: float) -> bool:
	var size: float = planet.ribbon_tile_size(band)
	# a tile carries ribbons a little past its edges
	var tile := Rect2(fposmod(tx * size, w), tz * size, size, size).grow(size * 0.5 + reach)
	for shift in [0.0, -w, w]:
		var t := Rect2(tile.position + Vector2(shift, 0.0), tile.size)
		if not t.intersects(box):
			continue
		for r in rects:
			if t.intersects(r):
				return true
	return false

func wait_idle() -> void:
	for key in _pending:
		WorkerThreadPool.wait_for_task_completion(_pending[key])
	_pending.clear()
	_redo.clear()
	_mutex.lock()
	_results.clear()
	_mutex.unlock()

func clear() -> void:
	wait_idle()
	_quiet = false
	_need_scan = true
	_want.clear()
	_want_idx = 0
	for key in _tiles.keys():
		_free_tile(key)

func tile_count() -> int:
	return _tiles.size()

func needed_count() -> int:
	return _needed.size()

func pending_count() -> int:
	return _pending.size()
