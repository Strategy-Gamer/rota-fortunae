class_name PlanetView
extends WorldView

## The sim's whole map as one physical world (docs/WORLD_RENDERER.md). Ground pages, objects and
## ribbons stream around the camera from a PlanetWorld, and a floating origin keeps render
## coordinates small, so every zoom from the whole map to a doorstep draws at full precision.
## `target`, the camera and everything on screen are in render space: a world position is the
## origin plus a render position.

const PLANET_MAX_MPP := 20000.0
const OBJECTS_MAX_MPP := 700.0  # beyond this the coarsest symbols would be smaller than a location
const ORIGIN_TILE := 16384.0    # mirrors rf_ground.gdshaderinc
const DETAIL_PERIOD := 1048576.0
const REBASE_PX := 32768.0      # the origin follows the view once its centre is this many pixels away
const LABEL_SECONDS := 0.25
const MAP_PATH := "res://MapData/provinces.png"
const PLANET_DIR := "res://World/Planet"
const HEIGHT_OFFSET := 12000.0  # tools/world_import/build_planet.py
const HEIGHT_SCALE := 2.0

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
var _labels_cache: Array = []   # [name, render position, population], by population
var _labels_age := INF

func _make_world() -> Object:
	return PlanetWorld.new()

func _shader(name: String) -> Shader:
	if name in ["terrain", "ribbon", "foliage"]:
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
	max_mpp = PLANET_MAX_MPP
	show_traffic = false
	pages.setup(world)
	ribbons.planet = world
	ribbons.scenario = _viewport.find_world_3d().scenario
	ribbons.materials = _ribbon_mats.map(func(m: ShaderMaterial): return m.get_rid())
	build_archetypes()
	chunks.wrap_width = world.width_m()
	chunks.local_positions = true
	set_uniform("rf_vt_hw", pages.hw)
	set_uniform("rf_vt_a", pages.layer_a)
	set_uniform("rf_vt_b", pages.layer_b)
	set_uniform("rf_vt_c", pages.layer_c)
	set_uniform("rf_vt_table", pages.table)
	set_uniform("rf_vt_pages_x", world.pages_x(0))
	set_uniform("rf_depth_m", world.depth_m())
	set_uniform("rf_sea_level", 0.0)
	set_uniform("rf_drought", 0.4)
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
	_set_origin(floorf(x / ORIGIN_TILE) * ORIGIN_TILE, floorf(z / ORIGIN_TILE) * ORIGIN_TILE)
	target = Vector2(x - origin_x, z - origin_z)
	mpp = metres_per_pixel if metres_per_pixel > 0.0 else world.width_m() / maxf(size.x / pixel_scale, 1.0) * 1.02
	mpp = clampf(mpp, MIN_MPP, max_mpp)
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
	var limit := maxf(ORIGIN_TILE * 4.0, REBASE_PX * mpp)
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
	_rebase()
	if _view_rect.has_area():
		_max_height = world.height_bound(origin_x + _view_rect.position.x, origin_z + _view_rect.position.y,
			origin_x + _view_rect.end.x, origin_z + _view_rect.end.y)
	_update_camera()
	_update_light()
	_level = symbol_level()
	vt_level = clampi(roundi(_log2(maxf(mpp, 1e-3) / SYMBOL_BASE_MPP)) - 2, 0, world.page_levels() - 1)
	var x0 := origin_x + _view_rect.position.x
	var z0 := origin_z + _view_rect.position.y
	var x1 := origin_x + _view_rect.end.x
	var z1 := origin_z + _view_rect.end.y
	pages.update(x0, z0, x1, z1, vt_level)

	set_uniform("rf_season", season)
	set_uniform("rf_mpp", mpp)
	set_uniform("rf_exag", exaggeration())
	set_uniform("rf_level_scale", float(1 << _level))
	set_uniform("rf_symbol_level", float(_level))
	set_uniform("rf_era", world.get_era())
	set_uniform("rf_field_size", world.get_param("field_size"))
	set_uniform("rf_vt_level", vt_level)
	set_uniform("rf_fine_spacing", 16.0 * float(1 << vt_level))
	set_uniform("rf_origin_tiles", Vector2(origin_x / ORIGIN_TILE, origin_z / ORIGIN_TILE))
	set_uniform("rf_detail_origin", Vector2(fposmod(origin_x, DETAIL_PERIOD), fposmod(origin_z, DETAIL_PERIOD)))
	_terrain_mat.set_shader_parameter("rf_vt_debug", vt_debug)
	_terrain.visible = pages.base_ready()
	_outline_mat.set_shader_parameter("strength", outline_strength)
	_outline_mat.set_shader_parameter("threshold", 2.5 * float(1 << _level) + mpp * 2.0)
	_outline.visible = outline_strength > 0.0

	if show_objects and mpp <= OBJECTS_MAX_MPP:
		chunks.set_view(_level, _view_rect, mpp)
	else:
		chunks.want_nothing()
	chunks.update(delta)
	ribbons.update(x0, z0, x1, z1, _level)
	_labels_age += delta
	if _labels_age >= LABEL_SECONDS:
		_refresh_labels(x0, z0, x1, z1)
	_labels.queue_redraw()
	frame_ms = (Time.get_ticks_usec() - t0) / 1000.0

# ---------------------------------------------------------------- the mock simulation

## Changes a location's mock state and regenerates only what it can reach. Returns the world
## rectangle it dirtied as [x0, z0, x1, z1].
func set_location_state(location: int, values: Dictionary) -> PackedFloat64Array:
	var r: PackedFloat64Array = world.set_location_state(location, values)
	_invalidate(r[0], r[1], r[2], r[3])
	return r

func set_era(era: float) -> void:
	world.set_era(era)
	_invalidate(-1e12, -1e12, 1e12, 1e12)

func set_planet_param(key: String, value: float) -> void:
	world.set_param(key, value)
	_invalidate(-1e12, -1e12, 1e12, 1e12)

func _invalidate(x0: float, z0: float, x1: float, z1: float) -> void:
	pages.invalidate(x0, z0, x1, z1)
	ribbons.invalidate(x0, z0, x1, z1)
	chunks.invalidate([Rect2(x0, z0, x1 - x0, z1 - z0)])
	_labels_age = INF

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

func inspect_at(p: Vector3) -> Array:
	return world.inspect(origin_x + p.x, origin_z + p.z)

func _refresh_labels(x0: float, z0: float, x1: float, z1: float) -> void:
	_labels_age = 0.0
	_labels_cache.clear()
	if not show_labels:
		return
	for l in world.labels(x0, z0, x1, z1, 0.0, 64):
		var g: Vector2 = world.drawn_ground(l.x, l.z, vt_level)
		_labels_cache.append([l.name, Vector3(l.x - origin_x, maxf(g.x, g.y), l.z - origin_z), l.population])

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
	if not show_labels:
		return
	var font := get_theme_default_font()
	var screen := Rect2(Vector2(), size)
	var taken: Array[Rect2] = []
	for l in _labels_cache:
		var pop: float = l[2]
		var p := ground_to_screen(l[1])
		if not screen.has_point(p):
			continue
		var fs := 13 if pop < 5000 else (16 if pop < 20000 else 20)
		var text: String = l[0]
		var w := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x
		var box := Rect2(p + Vector2(-w * 0.5 - 4, -18 - fs), Vector2(w + 8, fs + 6))
		if taken.any(func(t: Rect2): return t.intersects(box)):
			continue
		taken.append(box)
		var at := p + Vector2(-w * 0.5, -18)
		_labels.draw_string_outline(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, 5, Color(0.12, 0.1, 0.08, 0.9))
		_labels.draw_string(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, Color(1.0, 0.97, 0.88))

# ---------------------------------------------------------------- diagnostics

func render_stats() -> Dictionary:
	var s := super()
	var by_level := pages.resident_by_level()
	s.merge({
		"vt_level": vt_level,
		"origin": Vector2(origin_x, origin_z),
		"rebases": rebases,
		"pages_resident": pages.resident_count(),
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
	})
	return s

## True once everything the view wants is on screen.
func settled() -> bool:
	return loaded and pages.missing == 0 and pages.pending_count() == 0 and ribbons.pending_count() == 0 \
		and (chunks.settled or not show_objects or mpp > OBJECTS_MAX_MPP)
