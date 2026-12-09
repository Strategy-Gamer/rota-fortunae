class_name PlanetView
extends WorldView

## The sim's whole map as one physical world (docs/WORLD_RENDERER.md). Ground pages, objects and
## ribbons stream around the camera from a PlanetWorld, and a floating origin keeps render
## coordinates small, so every zoom from the whole map to a doorstep draws at full precision.
## `target`, the camera and everything on screen are in render space: a world position is the
## origin plus a render position.

const PLANET_MIN_MPP := 100.0   # the closest gameplay view
const PLANET_MAX_MPP := 40000.0
const PAGE_BASE_MPP := 6.0      # metres per pixel at which the finest pages are drawn; planet.h page_level_for_symbol matches
const ORIGIN_TILE := 16384.0    # mirrors rf_ground.gdshaderinc
const DETAIL_PERIOD := 1048576.0
const REBASE_PX := 32768.0      # the origin follows the view once its centre is this many pixels away
const REBASE_MAX_M := 2.0e6     # or this many metres, well inside the terrain's culling box (WorldView)
const LABEL_SECONDS := 0.25
const LABEL_MARGIN := 0.25      # of the view's size each side, so labels are known before they scroll in
const LABEL_MAX := 160
const LABEL_SIZES := [12, 14, 16, 18]  # font size by how many levels further out a place stays drawn
const LABEL_FADE_S := 0.2
const LABEL_GAP_PX := 3.0
const LABEL_CELL_PX := 96.0     # grid for the labels' overlap test
const LATENCY_PAGES := 64       # recent pages the latency diagnostic averages
const MAP_PATH := "res://MapData/provinces.png"
const PLANET_DIR := "res://World/Planet"
const HEIGHT_OFFSET := 12000.0  # tools/world_import/build_planet.py
const HEIGHT_SCALE := 2.0
const DIRTY_KEPT := 8
const IDLE_REDRAW_S := 0.1      # how often a still view redraws, for the rivers' flow and the smoke
const EVERYWHERE := Rect2(-1e12, -1e12, 2e12, 2e12)

## A change to the world has been drawn everywhere the view looks: what it reached and what it cost.
signal change_settled(info: Dictionary)

var pages := PlanetPages.new()
var ribbons := PlanetRibbons.new()
var origin_x := 0.0
var origin_z := 0.0
var season := 0.45
var vt_level := 0
var vt_debug := 0
var loaded := false
var load_ms := 0.0
var rebases := 0
var show_dirty := false
var last_change := {}
var phase_ms := {}              # main-thread milliseconds of this frame's phases
var _label_items := {}          # location -> {name, em, size, width, x, y, z, lift, population, alpha, alive}
var _label_order: Array = []    # locations, largest first
var _labels_age := INF
var _labels_level := -1
var labels_drawn := 0
var _labels_fading := false
var _drawn: Array = []          # what the last 3D frame was drawn from
var _drawn_us := 0
var _dirty: Array = []          # [land, roads] rectangles of each recent change, oldest first
var _change := {}               # the change followed until the view settles

func _make_world() -> Object:
	return PlanetWorld.new()

func _shader(name: String) -> Shader:
	if name in ["terrain", "ribbon", "object", "outline"]:
		return load("res://World/Shaders/%s_planet.gdshader" % name)
	return super(name)

## Builds the planet from the sim's map and the importer's elevation. Returns an error, or "".
func load_planet() -> String:
	var t := Time.get_ticks_msec()
	var map := GameMap.load_map_image(MAP_PATH)
	if map.is_empty():
		return "cannot read " + MAP_PATH
	# World/Planet is .gdignore'd data, so read the PNG itself
	var height := Image.load_from_file(ProjectSettings.globalize_path(PLANET_DIR + "/height.png"))
	if height == null or height.is_empty():
		return "no %s/height.png: run tools/world_import/build_planet.py" % PLANET_DIR
	height.convert(Image.FORMAT_RGB8)
	var err: String = world.load(map.get_data(), map.get_width(), map.get_height(),
		GameMap.read_sidecar(MAP_PATH, "_locations.txt"), GameMap.read_sidecar(MAP_PATH, "_straits.txt"),
		height.get_data(), HEIGHT_OFFSET, HEIGHT_SCALE, FileAccess.get_file_as_string(PLANET_DIR + "/locations.csv"))
	if err != "":
		return err
	min_mpp = PLANET_MIN_MPP
	max_mpp = PLANET_MAX_MPP
	show_traffic = false
	shadows = false
	_terrain.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	pages.setup(world)
	ribbons.planet = world
	ribbons.scenario = _viewport.find_world_3d().scenario
	ribbons.materials = _ribbon_mats.map(func(m: ShaderMaterial): return m.get_rid())
	build_archetypes()
	chunks.wrap_width = world.width_m()
	chunks.max_builds_in_flight = 3  # pages share the low-priority threads, and the ground comes first
	chunks.local_positions = true
	chunks.reach.clear()
	for k in world.max_level() + 1:
		chunks.reach.append(world.chunk_reach(k))
	set_uniform("rf_vt_hw", pages.hw)
	set_uniform("rf_vt_a", pages.layer_a)
	set_uniform("rf_vt_b", pages.layer_b)
	set_uniform("rf_vt_c", pages.layer_c)
	set_uniform("rf_vt_table", pages.table)
	set_uniform("rf_vt_pages_x", world.pages_x(0))
	set_uniform("rf_vt_window_x", pages.window_x)
	set_uniform("rf_depth_m", world.depth_m())
	set_uniform("rf_sea_level", 0.0)
	set_uniform("rf_drought", 0.4)
	_viewport.render_target_update_mode = SubViewport.UPDATE_DISABLED  # _request_render draws it
	loaded = true
	load_ms = Time.get_ticks_msec() - t
	frame_world(world.width_m() * 0.5, world.depth_m() * 0.5, 0.0)
	return ""

func _exit_tree() -> void:
	pages.wait_idle()
	ribbons.clear()
	super()

# ---------------------------------------------------------------- framing

## Centres the view on a world point; an mpp of 0 fits the whole map.
func frame_world(x: float, z: float, metres_per_pixel: float) -> void:
	_zoom_goal = 0.0
	_set_origin(floorf(x / ORIGIN_TILE) * ORIGIN_TILE, floorf(z / ORIGIN_TILE) * ORIGIN_TILE)
	target = Vector2(x - origin_x, z - origin_z)
	mpp = metres_per_pixel if metres_per_pixel > 0.0 else world.width_m() / maxf(size.x / pixel_scale, 1.0) * 1.02
	mpp = clampf(mpp, min_mpp, max_mpp)
	_labels_age = INF
	view_changed.emit()

## Centres the view on a location's seat (or the middle of its bounds). False if there is no such place.
func frame_location(name: String, metres_per_pixel: float) -> bool:
	var id: int = world.find_location(name)
	if id < 0:
		return false
	var info: Dictionary = world.location_info(id)
	if info.has_seat:
		frame_world(info.seat_x, info.seat_z, metres_per_pixel)
	else:
		var b: PackedFloat64Array = info.bounds
		frame_world((b[0] + b[2]) * 0.5, (b[1] + b[3]) * 0.5, metres_per_pixel)
	return true

func world_centre() -> Vector2:
	return Vector2(origin_x + target.x, origin_z + target.y)

func _set_origin(x: float, z: float) -> void:
	origin_x = x
	origin_z = z
	chunks.set_origin(x, z)
	ribbons.set_origin(x, z)

# Keeps render coordinates small enough that float precision stays well under a pixel.
func _rebase() -> void:
	var limit := clampf(REBASE_PX * mpp, ORIGIN_TILE * 4.0, REBASE_MAX_M)
	if absf(target.x) < limit and absf(target.y) < limit:
		return
	var dx := floorf(target.x / ORIGIN_TILE) * ORIGIN_TILE
	var dz := floorf(target.y / ORIGIN_TILE) * ORIGIN_TILE
	_set_origin(origin_x + dx, origin_z + dz)
	target -= Vector2(dx, dz)
	_view_rect.position -= Vector2(dx, dz)
	rebases += 1

# ---------------------------------------------------------------- per frame

func _process(delta: float) -> void:
	var t0 := Time.get_ticks_usec()
	if animate:
		_time += delta
	_handle_keys(delta)
	if not loaded:
		return
	_ease_zoom(delta)
	if _regen_at >= 0 and Time.get_ticks_msec() >= _regen_at:
		_apply_queued()
	_rebase()
	if _view_rect.has_area():
		_max_height = world.height_bound(origin_x + _view_rect.position.x, origin_z + _view_rect.position.y,
			origin_x + _view_rect.end.x, origin_z + _view_rect.end.y)
	_update_camera()
	_update_light()
	_level = symbol_level()
	vt_level = clampi(roundi(_log2(maxf(mpp, 1e-3) / PAGE_BASE_MPP)), 0, world.page_levels() - 1)
	var x0 := origin_x + _view_rect.position.x
	var z0 := origin_z + _view_rect.position.y
	var x1 := origin_x + _view_rect.end.x
	var z1 := origin_z + _view_rect.end.y
	var tp := Time.get_ticks_usec()
	pages.update(x0, z0, x1, z1, vt_level)
	phase_ms.pages = (Time.get_ticks_usec() - tp) / 1000.0

	set_uniform("rf_season", season)
	set_uniform("rf_equator_z", world.equator_z() - origin_z)
	set_uniform("rf_mpp", mpp)
	set_uniform("rf_exag", exaggeration())
	set_uniform("rf_symbol_level", float(_level))
	set_uniform("rf_era", world.get_era())
	for key in TREE_PARAMS:
		set_uniform("rf_" + key, world.get_param(key))
	set_uniform("rf_field_size", world.get_param("field_size"))
	set_uniform("rf_field_tone", world.get_param("field_tone"))
	set_uniform("rf_vt_level", vt_level)
	set_uniform("rf_fine_spacing", 16.0 * float(1 << vt_level))
	set_uniform("rf_origin_tiles", Vector2(origin_x / ORIGIN_TILE, origin_z / ORIGIN_TILE))
	set_uniform("rf_detail_origin", Vector2(fposmod(origin_x, DETAIL_PERIOD), fposmod(origin_z, DETAIL_PERIOD)))
	_terrain_mat.set_shader_parameter("rf_vt_debug", vt_debug)
	_terrain.visible = pages.base_ready()
	_outline_mat.set_shader_parameter("strength", outline_strength)
	_outline_mat.set_shader_parameter("threshold", 2.5 * float(1 << _level) + mpp * 2.0)

	tp = Time.get_ticks_usec()
	if show_objects:
		chunks.set_view(_level, _view_rect)
	else:
		chunks.want_nothing()
	chunks.update(delta)
	phase_ms.chunks = (Time.get_ticks_usec() - tp) / 1000.0
	tp = Time.get_ticks_usec()
	ribbons.update(x0, z0, x1, z1, _level)
	phase_ms.ribbons = (Time.get_ticks_usec() - tp) / 1000.0
	tp = Time.get_ticks_usec()
	_labels_age += delta
	var refreshed := false
	if pages.base_ready() and (_labels_age >= LABEL_SECONDS or _labels_level != _level):  # before, their ground is made on this thread
		_refresh_labels(x0, z0, x1, z1)
		refreshed = true
	var moved := _request_render()
	if moved or refreshed or _labels_fading or show_chunks or show_dirty:
		_labels.queue_redraw()
	phase_ms.labels = (Time.get_ticks_usec() - tp) / 1000.0
	if not _change.is_empty() and settled():
		_finish_change()
	frame_ms = (Time.get_ticks_usec() - t0) / 1000.0

## Draws the 3D view when anything in it changed, and otherwise only a few times a second. Returns
## whether the camera or the viewport changed.
func _request_render() -> bool:
	var now := Time.get_ticks_usec()
	var state := [_camera.transform, _camera.size, _camera.near, _camera.far, _viewport.size, _display.position,
		_terrain.visible, vt_debug, outline_strength]
	var moved := state != _drawn
	if moved or _uniforms_changed or pages.worked or ribbons.worked or chunks.worked or now - _drawn_us >= IDLE_REDRAW_S * 1e6:
		_viewport.render_target_update_mode = SubViewport.UPDATE_ONCE
		_drawn = state
		_drawn_us = now
	_uniforms_changed = false
	return moved

# ---------------------------------------------------------------- the mock simulation

## Changes a location's mock state and regenerates only what it can reach. Returns the world
## rectangles it dirtied.
func set_location_state(location: int, values: Dictionary) -> Array[Rect2]:
	var reach: Dictionary = world.set_location_state(location, values)
	var land := _rects(reach.land)
	var roads := _rects(reach.roads)
	_invalidate(land, roads, world.location_info(location).name)
	var all := land.duplicate()
	all.append_array(roads)
	return all

static func _rects(r: PackedFloat64Array) -> Array[Rect2]:
	var out: Array[Rect2] = []
	for i in range(0, r.size(), 4):
		out.append(Rect2(r[i], r[i + 1], r[i + 2] - r[i], r[i + 3] - r[i + 1]))
	return out

func set_era(era: float) -> void:
	world.set_era(era)
	_invalidate([EVERYWHERE], [], "era")

## Regenerates everything, as a change without a known reach would have to.
func regenerate_all() -> void:
	world.invalidate(EVERYWHERE.position.x, EVERYWHERE.position.y, EVERYWHERE.end.x, EVERYWHERE.end.y)
	_invalidate([EVERYWHERE], [], "everything")

## True from a change until the view has drawn it.
func changing() -> bool:
	return not _change.is_empty()

func _apply_queued() -> void:
	for key in _queued_params:
		world.set_param(key, _queued_params[key])
	var what := ", ".join(_queued_params.keys())
	_queued_params.clear()
	_regen_at = -1
	_invalidate([EVERYWHERE], [], what)

## Marks what world rectangles reach out of date, and follows the change until the view has redrawn it.
## Land rectangles reach everything drawn; road rectangles only objects and road ribbons.
func _invalidate(land: Array[Rect2], roads: Array[Rect2], what: String) -> void:
	var view_pages := pages.needed
	var view_chunks := chunks.needed_count()
	var view_ribbons := ribbons.needed_count()
	var map := Rect2(0.0, 0.0, world.width_m(), world.depth_m())
	var rects := land.duplicate()
	rects.append_array(roads)
	var area := 0.0
	for r in rects:
		area += r.intersection(map).get_area() if r.size.x < map.size.x else map.get_area()
	_change = {
		"what": what, "rects": rects, "share": minf(area / map.get_area(), 1.0),
		"pages_reached": pages.invalidate(land),
		"ribbons_reached": ribbons.invalidate(rects),
		"chunks_reached": chunks.invalidate(land),
		"view_pages": view_pages, "view_chunks": view_chunks, "view_ribbons": view_ribbons,
		"start_us": Time.get_ticks_usec(),
		"pages0": pages.generated, "page_ms0": pages.generate_ms,
		"chunks0": chunks.builds, "chunk_ms0": chunks.build_ms_total,
		"ribbons0": ribbons.builds, "ribbon_ms0": ribbons.build_ms,
	}
	if land[0].size.x < map.size.x:
		_dirty.append([land, roads])
		if _dirty.size() > DIRTY_KEPT:
			_dirty.pop_front()
	_labels_age = INF

func _finish_change() -> void:
	var c := _change
	_change = {}
	last_change = {
		"what": c.what, "rects": c.rects, "map_share": c.share,
		"settle_ms": (Time.get_ticks_usec() - c.start_us) / 1000.0,
		"pages_reached": c.pages_reached, "chunks_reached": c.chunks_reached, "ribbons_reached": c.ribbons_reached,
		"view_pages": c.view_pages, "view_chunks": c.view_chunks, "view_ribbons": c.view_ribbons,
		"pages_built": pages.generated - c.pages0, "page_ms": pages.generate_ms - c.page_ms0,
		"chunks_built": chunks.builds - c.chunks0, "chunk_ms": chunks.build_ms_total - c.chunk_ms0,
		"ribbons_built": ribbons.builds - c.ribbons0, "ribbon_ms": ribbons.build_ms - c.ribbon_ms0,
	}
	change_settled.emit(last_change)

# ---------------------------------------------------------------- picking and labels

func screen_to_ground(screen_pos: Vector2) -> Vector3:
	if not loaded:
		return Vector3.INF
	var internal := (screen_pos - _display.position) / pixel_scale
	var o := _camera.project_ray_origin(internal)
	var d := _camera.project_ray_normal(internal)
	var hit: PackedFloat64Array = world.ray_ground(origin_x + o.x, o.y, origin_z + o.z, d, exaggeration(), vt_level,
		maxf(mpp * 2.0, 0.5), _max_height)
	if hit.is_empty():
		return Vector3.INF
	return Vector3(hit[0] - origin_x, hit[1], hit[2] - origin_z)

func to_world(p: Vector3) -> Vector3:
	return Vector3(origin_x + p.x, p.y, origin_z + p.z)

## Labels go with the settlement symbols they name. Places that drop out fade before they go.
func _refresh_labels(x0: float, z0: float, x1: float, z1: float) -> void:
	_labels_age = 0.0
	_labels_level = _level
	for id in _label_items:
		_label_items[id].alive = false
	if not show_labels:
		return
	var mx := (x1 - x0) * LABEL_MARGIN
	var mz := (z1 - z0) * LABEL_MARGIN
	var font := get_theme_default_font()
	for l in world.labels(x0 - mx, z0 - mz, x1 + mx, z1 + mz, _level, vt_level, mpp, LABEL_MAX):
		var fs: int = LABEL_SIZES[mini(l.rank, LABEL_SIZES.size() - 1)]
		var e: Dictionary = _label_items.get(l.location, {})
		if e.is_empty() or e.name != l.name:
			var ref: int = LABEL_SIZES[-1]  # a name's width scales with the font size, so it is measured once
			e = {"name": l.name, "em": font.get_string_size(l.name, HORIZONTAL_ALIGNMENT_LEFT, -1, ref).x / ref, "alpha": e.get("alpha", 0.0)}
			_label_items[l.location] = e
		e.size = fs
		e.width = e.em * fs
		e.x = l.x
		e.y = l.y
		e.z = l.z
		e.lift = l.lift_px
		e.population = l.population
		e.alive = true
	_label_order = _label_items.keys()
	_label_order.sort_custom(func(a, b): return _label_items[a].population > _label_items[b].population or (_label_items[a].population == _label_items[b].population and a < b))

func _draw_labels() -> void:
	if show_chunks:
		var colours := [Color.YELLOW, Color.ORANGE, Color.RED, Color.MAGENTA, Color.CYAN, Color.GREEN, Color.WHITE, Color.BLUE, Color.PINK, Color.BROWN]
		for e in chunks.visible_rects():
			var r: Rect2 = e[0]
			var pts := PackedVector2Array()
			for k: Vector2 in [r.position, Vector2(r.end.x, r.position.y), r.end, Vector2(r.position.x, r.end.y), r.position]:
				var g: Vector2 = world.drawn_ground(k.x, k.y, vt_level)
				pts.append(ground_to_screen(Vector3(k.x - origin_x, maxf(g.x, g.y), k.y - origin_z)))
			_labels.draw_polyline(pts, colours[e[1] % colours.size()], 1.0)
	if show_dirty:
		for i in _dirty.size():
			var a := 0.35 + 0.65 * float(i + 1) / _dirty.size()
			for r: Rect2 in _dirty[i][0]:
				_draw_world_rect(r, Color(1.0, 0.25, 0.2, a), 2.0)
			for r: Rect2 in _dirty[i][1]:
				_draw_world_rect(r, Color(1.0, 0.8, 0.2, a), 2.0)
	var fade := clampf(get_process_delta_time() / LABEL_FADE_S, 0.0, 1.0)
	var font := get_theme_default_font()
	var screen := Rect2(Vector2(), size)
	var taken := {}   # grid cell -> boxes placed over it
	var gone: Array = []
	labels_drawn = 0
	_labels_fading = false
	# largest first, each above its symbol unless a larger one's label is there already
	for id in _label_order:
		var e: Dictionary = _label_items[id]
		var p := ground_to_screen(Vector3(e.x - origin_x, e.y, e.z - origin_z))
		var at := p + Vector2(-e.width * 0.5, -e.lift * pixel_scale - LABEL_GAP_PX)
		var box := Rect2(at + Vector2(-4.0, -e.size), Vector2(e.width + 8.0, e.size + 6.0))
		var placed: bool = e.alive and screen.intersects(box) and not _label_overlaps(taken, box)
		if placed:
			_label_take(taken, box)
		var goal := 1.0 if placed else 0.0
		e.alpha = move_toward(e.alpha, goal, fade)
		_labels_fading = _labels_fading or e.alpha != goal
		if e.alpha <= 0.0:
			if not e.alive:
				gone.append(id)
			continue
		labels_drawn += 1
		_labels.draw_string_outline(font, at, e.name, HORIZONTAL_ALIGNMENT_LEFT, -1, e.size, 5, Color(0.12, 0.1, 0.08, 0.9 * e.alpha))
		_labels.draw_string(font, at, e.name, HORIZONTAL_ALIGNMENT_LEFT, -1, e.size, Color(1.0, 0.97, 0.88, e.alpha))
	for id in gone:
		_label_items.erase(id)
		_label_order.erase(id)

func _label_overlaps(taken: Dictionary, box: Rect2) -> bool:
	for j in range(floori(box.position.y / LABEL_CELL_PX), floori(box.end.y / LABEL_CELL_PX) + 1):
		for i in range(floori(box.position.x / LABEL_CELL_PX), floori(box.end.x / LABEL_CELL_PX) + 1):
			for t: Rect2 in taken.get(Vector2i(i, j), []):
				if t.intersects(box):
					return true
	return false

func _label_take(taken: Dictionary, box: Rect2) -> void:
	for j in range(floori(box.position.y / LABEL_CELL_PX), floori(box.end.y / LABEL_CELL_PX) + 1):
		for i in range(floori(box.position.x / LABEL_CELL_PX), floori(box.end.x / LABEL_CELL_PX) + 1):
			var c := Vector2i(i, j)
			if not taken.has(c):
				taken[c] = []
			taken[c].append(box)

## Outlines a world rectangle on the drawn ground, at whichever copy of it lies nearest the view.
func _draw_world_rect(r: Rect2, colour: Color, width: float) -> void:
	var w: float = world.width_m()
	var dx := roundf((origin_x + target.x - r.get_center().x) / w) * w
	var corners := [r.position, Vector2(r.end.x, r.position.y), r.end, Vector2(r.position.x, r.end.y), r.position]
	var pts := PackedVector2Array()
	for i in 4:
		for k in 16:
			var q: Vector2 = (corners[i] as Vector2).lerp(corners[i + 1], k / 16.0) + Vector2(dx, 0.0)
			var g: Vector2 = world.drawn_ground(q.x, clampf(q.y, 0.0, world.depth_m()), vt_level)
			pts.append(ground_to_screen(Vector3(q.x - origin_x, maxf(g.x, g.y), q.y - origin_z)))
	pts.append(pts[0])
	_labels.draw_polyline(pts, colour, width)

# ---------------------------------------------------------------- diagnostics

func render_stats() -> Dictionary:
	var s := super()
	var by_level := pages.resident_by_level()
	var lat := pages.latencies.slice(maxi(pages.latencies.size() - LATENCY_PAGES, 0))
	var lat_sum := 0.0
	for v in lat:
		lat_sum += v
	s.merge({
		"vt_level": vt_level,
		"origin": Vector2(origin_x, origin_z),
		"rebases": rebases,
		"pages_resident": pages.resident_count(),
		"pages_stale": pages.stale_count(),
		"pages_by_level": by_level,
		"pages_needed": pages.needed,
		"pages_missing": pages.missing,
		"pages_pending": pages.pending_count(),
		"page_uploads": pages.uploads,
		"page_upload_ms_avg": pages.upload_ms / maxf(pages.uploads, 1),
		"page_generate_ms_avg": pages.generate_ms / maxf(pages.generated, 1),
		"page_evictions": pages.evictions,
		"vt_mb": pages.vram_bytes() / 1048576.0,
		"ribbon_tiles": ribbons.tile_count(),
		"ribbon_tiles_visible": ribbons.tiles_visible,
		"ribbons_pending": ribbons.pending_count(),
		"ribbon_build_ms_avg": ribbons.build_ms / maxf(ribbons.builds, 1),
		"page_latency_n": lat.size(),
		"page_latency_mean_ms": lat_sum / maxf(lat.size(), 1),
		"page_latency_max_ms": Array(lat).max() if not lat.is_empty() else 0.0,
		"labels_drawn": labels_drawn,
		"labels_known": _label_items.size(),
	})
	return s

## True once everything the view wants is on screen.
func settled() -> bool:
	return loaded and pages.missing == 0 and pages.outdated == 0 and pages.pending_count() == 0 and ribbons.pending_count() == 0 \
		and (chunks.settled or not show_objects)
