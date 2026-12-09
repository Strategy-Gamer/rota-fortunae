class_name PlanetView
extends Control

## The sim's whole map as one physical world (docs/WORLD_RENDERER.md). Ground pages, objects and
## ribbons stream around the camera from a PlanetWorld, and a floating origin keeps render
## coordinates small, so every zoom from the whole map to a doorstep draws at full precision.
## `target`, the camera and everything on screen are in render space: a world position is the
## origin plus a render position. The world is drawn into a low-resolution viewport and scaled up
## with nearest filtering. The orthographic camera snaps to that viewport's pixel grid, and the
## sub-pixel remainder shifts the upscaled image, so panning is smooth while every texel stays put.

signal inspected(world_pos: Vector3, rows: Array)
signal view_changed
## A change to the world has been drawn everywhere the view looks: what it reached and what it cost.
signal change_settled(info: Dictionary)

const MIN_MPP := 100.0          # the closest gameplay view
const MAX_MPP := 40000.0
const SYMBOL_BASE_MPP := 3.0    # metres per pixel at which level-0 objects are drawn at their size
const PAGE_BASE_MPP := 9.0      # metres per pixel at which the finest pages are drawn; planet.h page_level_for_symbol matches
const GRID_N := 384             # terrain grid quads per side
const TREE_PARAMS := ["tree_spacing", "tree_size", "lone_trees", "shrubs", "garden_trees", "hedgerows", "orchard_spacing"]  # backend parameters the ground shader draws trees with
const NOISE_N := 256            # mirrors rf_terrain.gdshaderinc
const ZOOM_STEP := 1.25         # per wheel notch
const ZOOM_EASE_S := 0.07       # time constant of the eased zoom
const PAN_PX_S := 900.0         # key panning, in screen pixels per second
const REGEN_DELAY_MS := 250
const ORIGIN_TILE := 16384.0    # mirrors rf_ground.gdshaderinc
const DETAIL_PERIOD := 1048576.0
const REBASE_PX := 32768.0      # the origin follows the view once its centre is this many pixels away
const REBASE_MAX_M := 2.0e6     # or this many metres, well inside the terrain's culling box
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
const EVERYWHERE := Rect2(-1e12, -1e12, 2e12, 2e12)

var world := PlanetWorld.new()
var pages := PlanetPages.new()
var ribbons := PlanetRibbons.new()
var chunks := ObjectChunks.new()

# view
var pixel_scale := 1
var yaw := 0.0
var pitch := 52.0
var target := Vector2()         # render x, z the view centres on
var mpp := 40.0
var exag_override := 0.0        # 0: automatic
var hour := 14.0
var sun_offset := 45.0          # sun azimuth relative to the view (45: from the upper left)
var outline_strength := 1.0
var show_labels := true
var show_chunks := false
var show_objects := true
var shadows := false
var season := 0.45
var origin_x := 0.0
var origin_z := 0.0
var vt_level := 0
var vt_debug := 0
var show_dirty := false

# diagnostics
var loaded := false
var load_ms := 0.0
var frame_ms := 0.0
var rebases := 0
var last_change := {}
var phase_ms := {}              # main-thread milliseconds of this frame's phases
var labels_drawn := 0

var _viewport: SubViewport
var _display: TextureRect
var _camera: Camera3D
var _sun: DirectionalLight3D
var _env: Environment
var _terrain: MeshInstance3D
var _terrain_mat: ShaderMaterial
var _ribbon_mats: Array = []
var _materials: Array = []
var _uniforms := {}             # name -> the value every material last got
var _uniforms_changed := false
var _family_mats := {}
var _archetype_meshes: Array = []
var _outline_mat: ShaderMaterial
var _labels: Control
var _max_height := 3000.0
var _drag := false
var _zoom_goal := 0.0           # the mpp an eased zoom heads for; 0 when none is under way
var _zoom_offset := Vector2()   # sea level under the cursor, from the view's centre, per m/px (the camera is orthographic)
var _zoom_lift := Vector2()     # how far that sea level lies behind the ground under the cursor, per unit of exaggeration
var _snap_offset := Vector2()
var _level := 0
var _view_rect := Rect2()
var _queued_params := {}
var _regen_at := -1
var _label_items := {}          # location -> {name, em, size, width, x, y, z, lift, population, alpha, alive}
var _label_order: Array = []    # locations, largest first
var _labels_age := INF
var _labels_level := -1
var _labels_fading := false
var _drawn: Array = []          # what the last 3D frame was drawn from
var _dirty: Array = []          # [land, roads] rectangles of each recent change, oldest first
var _change := {}               # the change followed until the view settles

func _ready() -> void:
	clip_contents = true
	mouse_filter = Control.MOUSE_FILTER_STOP
	_build_pipeline()
	_build_materials()
	resized.connect(_resize_viewport)
	_resize_viewport()

func _build_pipeline() -> void:
	_viewport = SubViewport.new()
	_viewport.own_world_3d = true
	_viewport.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	_viewport.msaa_3d = Viewport.MSAA_DISABLED
	_viewport.screen_space_aa = Viewport.SCREEN_SPACE_AA_DISABLED
	_viewport.use_taa = false
	_viewport.scaling_3d_mode = Viewport.SCALING_3D_MODE_BILINEAR
	_viewport.positional_shadow_atlas_size = 0
	add_child(_viewport)
	RenderingServer.viewport_set_measure_render_time(_viewport.get_viewport_rid(), true)

	_display = TextureRect.new()
	_display.texture = _viewport.get_texture()
	_display.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_display.stretch_mode = TextureRect.STRETCH_SCALE
	_display.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(_display)

	_labels = Control.new()
	_labels.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_labels.set_anchors_preset(Control.PRESET_FULL_RECT)
	_labels.draw.connect(_draw_labels)
	add_child(_labels)

	var we := WorldEnvironment.new()
	_env = Environment.new()
	_env.background_mode = Environment.BG_COLOR
	_env.background_color = Color(0.08, 0.12, 0.19)
	_env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	_env.ambient_light_color = Color(0.56, 0.54, 0.74)
	_env.ambient_light_energy = 0.62
	_env.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	we.environment = _env
	_viewport.add_child(we)

	_sun = DirectionalLight3D.new()
	_sun.directional_shadow_mode = DirectionalLight3D.SHADOW_ORTHOGONAL
	_sun.shadow_bias = 0.04
	_sun.shadow_normal_bias = 1.0
	_sun.directional_shadow_blend_splits = false
	_sun.light_energy = 1.0
	_viewport.add_child(_sun)

	_camera = Camera3D.new()
	_camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	_camera.keep_aspect = Camera3D.KEEP_HEIGHT
	_viewport.add_child(_camera)
	_camera.current = true

	var plane := PlaneMesh.new()
	plane.size = Vector2(GRID_N, GRID_N)
	plane.subdivide_width = GRID_N - 1
	plane.subdivide_depth = GRID_N - 1
	_terrain = MeshInstance3D.new()
	_terrain.mesh = plane
	_terrain.custom_aabb = AABB(Vector3(-1e7, -1e5, -1e7), Vector3(2e7, 2e5, 2e7))
	_terrain.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_viewport.add_child(_terrain)

func _build_materials() -> void:
	_terrain_mat = ShaderMaterial.new()
	_terrain_mat.shader = _shader("terrain")
	_terrain.material_override = _terrain_mat
	_terrain_mat.set_shader_parameter("rf_noise", _noise_texture())
	_materials.append(_terrain_mat)
	for i in 3:
		var m := ShaderMaterial.new()
		m.shader = _shader("ribbon")
		m.set_shader_parameter("what", i)
		_ribbon_mats.append(m)
		_materials.append(m)
	var building := ShaderMaterial.new()
	building.shader = _shader("object")
	var prop := ShaderMaterial.new()
	prop.shader = building.shader
	prop.set_shader_parameter("windows", false)
	var smoke := ShaderMaterial.new()
	smoke.shader = _shader("smoke")
	_family_mats = {0: building, 1: smoke, 2: prop}
	_materials.append_array([building, prop, smoke])
	_outline_mat = ShaderMaterial.new()
	_outline_mat.shader = _shader("outline")
	building.next_pass = _outline_mat
	prop.next_pass = _outline_mat
	_materials.append(_outline_mat)

static func _shader(name: String) -> Shader:
	return load("res://World/Shaders/%s.gdshader" % name)

## Random bytes the ground shader reads its land noise from: a lookup costs less than hashing per pixel.
static func _noise_texture() -> ImageTexture:
	var rng := RandomNumberGenerator.new()
	rng.seed = 1
	var bytes := PackedByteArray()
	bytes.resize(NOISE_N * NOISE_N * 4)
	for i in NOISE_N * NOISE_N:
		bytes.encode_u32(i * 4, rng.randi())
	return ImageTexture.create_from_image(Image.create_from_data(NOISE_N, NOISE_N, false, Image.FORMAT_RGBA8, bytes))

## Builds one mesh per archetype from the backend's procedural assets.
func _build_archetypes() -> void:
	_archetype_meshes.clear()
	var casts: Array = []
	for a in world.archetype_count():
		var info: Dictionary = world.archetype_info(a)
		var arrays: Array = world.archetype_arrays(a, 1)
		var mesh := ArrayMesh.new()
		if not arrays.is_empty():
			mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
			mesh.surface_set_material(0, _family_mats[info.family])
		_archetype_meshes.append(mesh)
		casts.append(info.casts_shadow)
	chunks.setup(world, _viewport.find_world_3d().scenario, _archetype_meshes.map(func(m): return m.get_rid()), casts)

func set_uniform(name: String, value) -> void:
	var old = _uniforms.get(name)
	if typeof(old) == typeof(value) and old == value:
		return
	_uniforms[name] = value
	_uniforms_changed = true
	for m in _materials:
		m.set_shader_parameter(name, value)

func _resize_viewport() -> void:
	if _viewport == null:
		return
	var s := Vector2i(ceili(size.x / pixel_scale) + 2, ceili(size.y / pixel_scale) + 2)
	_viewport.size = s.max(Vector2i(8, 8))
	_display.size = Vector2(_viewport.size) * pixel_scale

func set_pixel_scale(s: int) -> void:
	pixel_scale = clampi(s, 1, 6)
	_resize_viewport()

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
	pages.setup(world)
	ribbons.planet = world
	ribbons.scenario = _viewport.find_world_3d().scenario
	ribbons.materials = _ribbon_mats.map(func(m: ShaderMaterial): return m.get_rid())
	_build_archetypes()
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
	chunks.clear()

# ---------------------------------------------------------------- framing

## Centres the view on a world point; an mpp of 0 fits the whole map.
func frame_world(x: float, z: float, metres_per_pixel: float) -> void:
	_zoom_goal = 0.0
	_set_origin(floorf(x / ORIGIN_TILE) * ORIGIN_TILE, floorf(z / ORIGIN_TILE) * ORIGIN_TILE)
	target = Vector2(x - origin_x, z - origin_z)
	mpp = metres_per_pixel if metres_per_pixel > 0.0 else world.width_m() / maxf(size.x / pixel_scale, 1.0) * 1.02
	mpp = clampf(mpp, MIN_MPP, MAX_MPP)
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

static func _log2(x: float) -> float:
	return log(x) / log(2.0)

func symbol_level() -> int:
	return clampi(roundi(_log2(maxf(mpp, 1e-3) / SYMBOL_BASE_MPP)), 0, world.max_level())

func exaggeration() -> float:
	if exag_override > 0.0:
		return exag_override
	return 1.0 + clampf(_log2(mpp / 2.0), 0.0, 8.0) * 0.32

func _process(delta: float) -> void:
	var t0 := Time.get_ticks_usec()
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
	var blend := clampf(_log2(maxf(mpp, 1e-3) / PAGE_BASE_MPP) - vt_level + 0.5, 0.0, 1.0) if vt_level < world.page_levels() - 1 else 0.0
	set_uniform("rf_vt_blend", blend)
	set_uniform("rf_fine_spacing", 16.0 * pow(2.0, vt_level + blend))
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

## Draws the 3D view only when anything in it changed: nothing on the map moves by itself. Returns
## whether the camera or the viewport changed.
func _request_render() -> bool:
	var state := [_camera.transform, _camera.size, _camera.near, _camera.far, _viewport.size, _display.position,
		_terrain.visible, vt_debug, outline_strength]
	var moved := state != _drawn
	if moved or _uniforms_changed or pages.worked or ribbons.worked or chunks.worked:
		_viewport.render_target_update_mode = SubViewport.UPDATE_ONCE
		_drawn = state
	_uniforms_changed = false
	return moved

func _update_camera() -> void:
	var exag := exaggeration()
	var basis := Basis.from_euler(Vector3(deg_to_rad(-pitch), deg_to_rad(yaw), 0.0))
	var fwd := -basis.z
	var right := basis.x
	var up := basis.y
	var internal := Vector2(_viewport.size)
	var top := _max_height * exag + 200.0
	var sp := maxf(sin(deg_to_rad(pitch)), 0.1)
	var half_h := 0.5 * internal.y * mpp / maxf(tan(deg_to_rad(pitch)), 0.05)
	var dist := top / sp + half_h + 100.0
	var focus := Vector3(target.x, 0.0, target.y)
	var pos := focus - fwd * dist
	# snap to the internal pixel grid along the camera's own axes
	var r := right.dot(pos)
	var u := up.dot(pos)
	var rs := roundf(r / mpp) * mpp
	var us := roundf(u / mpp) * mpp
	pos += right * (rs - r) + up * (us - u)
	_snap_offset = Vector2(-(r - rs) / mpp, (u - us) / mpp)
	_camera.transform = Transform3D(basis, pos)
	_camera.size = internal.y * mpp
	# near and far bracket the terrain tightly, which keeps the shadow map sharp
	_camera.near = maxf(1.0, dist - top / sp - half_h - 50.0)
	_camera.far = dist + half_h + 200.0 + 60.0 * exag / sp
	_display.position = Vector2(-pixel_scale, -pixel_scale) + _snap_offset * pixel_scale

	# ground footprint, bounded between sea level and the highest summit
	var pts: Array = []
	for c: Vector2 in [Vector2(-1, -1), Vector2(1, -1), Vector2(-1, 1), Vector2(1, 1)]:
		var o: Vector3 = pos + right * c.x * internal.x * 0.5 * mpp + up * c.y * internal.y * 0.5 * mpp
		for y: float in [0.0, top]:
			var t: float = (y - o.y) / fwd.y
			var p: Vector3 = o + fwd * t
			pts.append(Vector2(p.x, p.z))
	var rect := Rect2(pts[0], Vector2())
	for p in pts:
		rect = rect.expand(p)
	_view_rect = rect

	# terrain grid: power-of-two spacing, snapped so vertices stay put while panning
	var extent := maxf(rect.size.x, rect.size.y)
	var spacing := maxf(extent / (GRID_N - 2), mpp * 3.0)
	spacing = pow(2.0, ceilf(_log2(spacing)))
	var centre := rect.get_center()
	var origin := (centre / spacing).floor() * spacing - Vector2(GRID_N, GRID_N) * 0.5 * spacing
	# PlaneMesh vertices run from -N/2 to N/2
	_terrain_mat.set_shader_parameter("grid_origin", origin + Vector2(GRID_N, GRID_N) * 0.5 * spacing)
	_terrain_mat.set_shader_parameter("grid_spacing", spacing)

	_sun.directional_shadow_max_distance = _camera.far
	_sun.shadow_enabled = shadows

func _update_light() -> void:
	# sun elevation from the hour; azimuth fixed relative to the view so relief always reads
	var day := sin(PI * (hour - 6.0) / 12.0)
	var elev := clampf(day, -1.0, 1.0) * 58.0
	var night := 1.0 - smoothstep(-6.0, 4.0, elev)
	var e := deg_to_rad(maxf(elev, 12.0))
	var az := deg_to_rad(yaw + sun_offset)
	var to_sun := Vector3(-sin(az) * cos(e), sin(e), -cos(az) * cos(e))
	# the view's "up" on screen is world -z rotated by yaw; offset 135 puts the sun at the upper left
	_sun.look_at_from_position(Vector3.ZERO, -to_sun, Vector3.UP if absf(to_sun.y) < 0.99 else Vector3.FORWARD)
	var warm := Color(1.0, 0.93, 0.80).lerp(Color(1.0, 0.62, 0.38), 1.0 - smoothstep(8.0, 30.0, elev))
	_sun.light_color = warm.lerp(Color(0.55, 0.62, 0.9), night)
	_sun.light_energy = lerpf(0.82, 0.16, night)
	_env.ambient_light_color = Color(0.58, 0.56, 0.78).lerp(Color(0.18, 0.22, 0.42), night)
	_env.ambient_light_energy = lerpf(0.5, 0.4, night)
	_env.background_color = Color(0.08, 0.12, 0.19).lerp(Color(0.02, 0.03, 0.07), night)
	set_uniform("rf_night", night)
	set_uniform("rf_sun_dir", to_sun)

# ---------------------------------------------------------------- the mock simulation

## Parameter changes wait for the slider to settle, then remake everything once.
func queue_param(key: String, value: float) -> void:
	_queued_params[key] = value
	_regen_at = Time.get_ticks_msec() + REGEN_DELAY_MS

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

# ---------------------------------------------------------------- input

func _handle_keys(delta: float) -> void:
	if not has_focus() and get_viewport().gui_get_focus_owner() != null:
		return
	var move := Vector2()
	if Input.is_physical_key_pressed(KEY_W) or Input.is_physical_key_pressed(KEY_UP): move.y -= 1
	if Input.is_physical_key_pressed(KEY_S) or Input.is_physical_key_pressed(KEY_DOWN): move.y += 1
	if Input.is_physical_key_pressed(KEY_A) or Input.is_physical_key_pressed(KEY_LEFT): move.x -= 1
	if Input.is_physical_key_pressed(KEY_D) or Input.is_physical_key_pressed(KEY_RIGHT): move.x += 1
	if move != Vector2():
		pan_screen(move.normalized() * PAN_PX_S * delta / pixel_scale)

## Moves an eased zoom on by one frame, keeping the point under the cursor in place; pans made meanwhile
## carry that point along.
func _ease_zoom(delta: float) -> void:
	if _zoom_goal <= 0.0:
		return
	var was := mpp
	var exag_was := exaggeration()
	mpp *= pow(_zoom_goal / mpp, 1.0 - exp(-delta / ZOOM_EASE_S))
	if absf(log(_zoom_goal / mpp)) < 0.002:
		mpp = _zoom_goal
		_zoom_goal = 0.0
	target += _zoom_offset * (was - mpp) + _zoom_lift * (exaggeration() - exag_was)
	view_changed.emit()

## Pans by a screen-space amount in internal pixels.
func pan_screen(d: Vector2) -> void:
	var a := deg_to_rad(yaw)
	var right := Vector2(cos(a), -sin(a))
	var down := Vector2(sin(a), cos(a)) / maxf(sin(deg_to_rad(pitch)), 0.2)
	target += (right * d.x + down * d.y) * mpp
	view_changed.emit()

func _gui_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var mb := event as InputEventMouseButton
		if mb.pressed and (mb.button_index == MOUSE_BUTTON_WHEEL_UP or mb.button_index == MOUSE_BUTTON_WHEEL_DOWN):
			var from := _zoom_goal if _zoom_goal > 0.0 else mpp
			var step := 1.0 / ZOOM_STEP if mb.button_index == MOUSE_BUTTON_WHEEL_UP else ZOOM_STEP
			_zoom_goal = clampf(from * pow(step, mb.factor if mb.factor > 0.0 else 1.0), MIN_MPP, MAX_MPP)
			_zoom_offset = (_screen_to_sea(mb.position) - target) / mpp
			var g := screen_to_ground(mb.position)
			var d := _camera.project_ray_normal(Vector2(_viewport.size) * 0.5)
			_zoom_lift = Vector2(d.x, d.z) / -d.y * (g.y if g != Vector3.INF else 0.0)
		elif mb.button_index == MOUSE_BUTTON_RIGHT or mb.button_index == MOUSE_BUTTON_MIDDLE:
			_drag = mb.pressed
		elif mb.button_index == MOUSE_BUTTON_LEFT and mb.pressed:
			grab_focus()
			var p := screen_to_ground(mb.position)
			if p != Vector3.INF:
				var w := to_world(p)
				inspected.emit(w, world.inspect(w.x, w.z))
		accept_event()
	elif event is InputEventMouseMotion and _drag:
		pan_screen(-(event as InputEventMouseMotion).relative / pixel_scale)
		accept_event()
	elif event is InputEventKey and event.pressed and not event.echo:
		match (event as InputEventKey).physical_keycode:
			KEY_Q: yaw = fposmod(yaw + 45.0, 360.0)
			KEY_E: yaw = fposmod(yaw - 45.0, 360.0)
			KEY_R: pitch = clampf(pitch + 5.0, 25.0, 89.0)
			KEY_F: pitch = clampf(pitch - 5.0, 25.0, 89.0)

# ---------------------------------------------------------------- picking and labels

## Where the view ray through a screen position meets sea level, in render space.
func _screen_to_sea(screen_pos: Vector2) -> Vector2:
	var internal := (screen_pos - _display.position) / pixel_scale
	var o := _camera.project_ray_origin(internal)
	var d := _camera.project_ray_normal(internal)
	var p := o - d * (o.y / d.y)
	return Vector2(p.x, p.z)

## The ground point under a screen position, in render space.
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

func ground_to_screen(p: Vector3) -> Vector2:
	var q := Vector3(p.x, p.y * exaggeration(), p.z)
	return _camera.unproject_position(q) * pixel_scale + _display.position

## A render-space point as a world position.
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

# ---------------------------------------------------------------- capture and diagnostics

## The world image alone, upscaled with nearest filtering (no UI).
func capture() -> Image:
	var img := _viewport.get_texture().get_image()
	var vs := img.get_size()
	img = img.get_region(Rect2i(1, 1, vs.x - 2, vs.y - 2))
	img.resize(img.get_width() * pixel_scale, img.get_height() * pixel_scale, Image.INTERPOLATE_NEAREST)
	return img

func render_stats() -> Dictionary:
	var vp := _viewport.get_viewport_rid()
	var lat := pages.latencies.slice(maxi(pages.latencies.size() - LATENCY_PAGES, 0))
	var lat_sum := 0.0
	for v in lat:
		lat_sum += v
	return {
		"cpu_ms": RenderingServer.viewport_get_measured_render_time_cpu(vp),
		"gpu_ms": RenderingServer.viewport_get_measured_render_time_gpu(vp),
		"draw_calls": RenderingServer.viewport_get_render_info(vp, RenderingServer.VIEWPORT_RENDER_INFO_TYPE_VISIBLE, RenderingServer.VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME),
		"primitives": RenderingServer.viewport_get_render_info(vp, RenderingServer.VIEWPORT_RENDER_INFO_TYPE_VISIBLE, RenderingServer.VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME),
		"shadow_draw_calls": RenderingServer.viewport_get_render_info(vp, RenderingServer.VIEWPORT_RENDER_INFO_TYPE_SHADOW, RenderingServer.VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME),
		"vram_mb": RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_VIDEO_MEM_USED) / 1048576.0,
		"texture_mb": RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_TEXTURE_MEM_USED) / 1048576.0,
		"buffer_mb": RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_BUFFER_MEM_USED) / 1048576.0,
		"internal": _viewport.size,
		"level": _level,
		"mpp": mpp,
		"chunks": chunks.chunk_count(),
		"chunks_visible": chunks.chunks_visible,
		"instances_visible": chunks.instances_visible,
		"chunk_builds": chunks.builds,
		"chunk_build_ms_avg": chunks.build_ms_total / maxf(chunks.builds, 1),
		"chunks_pending": chunks.pending_count(),
		"script_ms": frame_ms,
		"vt_level": vt_level,
		"origin": Vector2(origin_x, origin_z),
		"rebases": rebases,
		"pages_resident": pages.resident_count(),
		"pages_stale": pages.stale_count(),
		"pages_by_level": pages.resident_by_level(),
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
	}

## True once everything the view wants is on screen.
func settled() -> bool:
	return loaded and pages.missing == 0 and pages.outdated == 0 and pages.pending_count() == 0 and ribbons.pending_count() == 0 \
		and (chunks.settled or not show_objects)
