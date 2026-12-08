class_name WorldView
extends Control

## The physical-world renderer. Draws a PhysicalWorld in 3D into a low-resolution viewport and
## scales it up with nearest filtering. The orthographic camera snaps to that viewport's pixel grid,
## and the sub-pixel remainder shifts the upscaled image, so panning is smooth while every texel
## stays put on the world. See docs/WORLD_RENDERER.md.

signal generation_finished(info: Dictionary)
signal inspected(world_pos: Vector3, rows: Array)
signal view_changed

const MIN_MPP := 0.25
const MAX_MPP := 600.0
const SYMBOL_BASE_MPP := 3.0   # metres per pixel at which level-0 objects are drawn at their size
const GRID_N := 384            # terrain grid quads per side
# Ribbons seen only close up, cut into tiles that are culled one by one and hidden when zoomed out:
# what -> [tile metres, highest symbol level drawn]. ribbon.gdshader hides them above these levels.
const TILED_RIBBONS := {3: [4096.0, 1], 4: [8192.0, 3]}  # town streets, tracks
const TREE_PARAMS := ["tree_spacing", "tree_size", "lone_trees", "shrubs", "garden_trees", "hedgerows", "orchard_spacing"]  # backend parameters the ground shader draws trees with
const NOISE_N := 256           # mirrors rf_terrain.gdshaderinc
const ZOOM_STEP := 1.25         # per wheel notch
const ZOOM_EASE_S := 0.07       # time constant of the eased zoom
const PAN_PX_S := 900.0         # key panning, in screen pixels per second

var world = _make_world()       # the backend: a PhysicalWorld here, a PlanetWorld in PlanetView
var meta: Dictionary = {}

# view
var min_mpp := MIN_MPP
var max_mpp := MAX_MPP
var pixel_scale := 1
var yaw := 0.0
var pitch := 52.0
var target := Vector2()        # world x, z the view centres on
var mpp := 40.0
var exag_override := 0.0       # 0: automatic
var hour := 14.0
var sun_offset := 45.0         # sun azimuth relative to the view (45: from the upper left)
var outline_strength := 1.0
var show_labels := true
var show_chunks := false
var show_objects := true
var show_traffic := true
var shadows := true
var debug_layer := ""
var debug_mix := 0.0
var animate := true

var chunks := ObjectChunks.new()
var generating := false
var last_timings: Dictionary = {}
var last_generate_ms := 0.0
var frame_ms := 0.0
var traffic_ms := 0.0
var traffic_count := 0

var _viewport: SubViewport
var _display: TextureRect
var _camera: Camera3D
var _sun: DirectionalLight3D
var _env: Environment
var _terrain: MeshInstance3D
var _terrain_mat: ShaderMaterial
var _ribbons: Array = []
var _ribbon_mats: Array = []
var _ribbon_tiles := {}          # what -> [[mesh, instance], ...] on the RenderingServer
var _ribbon_tiles_visible := {}  # what -> bool
var _materials: Array = []
var _family_mats := {}
var _archetype_meshes: Array = []
var _traffic := {}
var _outline: MeshInstance3D
var _outline_mat: ShaderMaterial
var _labels: Control
var _settlements: Array = []
var _gen_task := -1
var _gen_info: Dictionary = {}
var _gen_started := 0
var _versions := {}
var _height_tex: ImageTexture
var _water_tex: ImageTexture
var _ground_tex: Array = []
var _debug_tex: ImageTexture
var _max_height := 3000.0
var _time := 0.0
var _drag := false
var _zoom_goal := 0.0          # the mpp an eased zoom heads for; 0 when none is under way
var _zoom_offset := Vector2()  # sea level under the cursor, from the view's centre, per m/px (the camera is orthographic)
var _zoom_lift := Vector2()    # how far that sea level lies behind the ground under the cursor, per unit of exaggeration
var _snap_offset := Vector2()
var _level := 0
var _view_rect := Rect2()
var _queued_params := {}
var _queued_changes: Array[Callable] = []
var _regen_at := -1

const REGEN_DELAY_MS := 250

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
	_sun.shadow_enabled = true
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
	_viewport.add_child(_terrain)

	for i in 3:
		var mi := MeshInstance3D.new()
		mi.custom_aabb = AABB(Vector3(-1e7, -1e5, -1e7), Vector3(2e7, 2e5, 2e7))
		mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
		_viewport.add_child(mi)
		_ribbons.append(mi)

	var quad := QuadMesh.new()
	quad.size = Vector2(1, 1)
	_outline = MeshInstance3D.new()
	_outline.mesh = quad
	_outline.custom_aabb = AABB(Vector3(-1e7, -1e7, -1e7), Vector3(2e7, 2e7, 2e7))
	_outline.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_camera.add_child(_outline)

func _make_world() -> Object:
	return PhysicalWorld.new()

func _shader(name: String) -> Shader:
	return load("res://World/Shaders/%s.gdshader" % name)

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
		_ribbons[i].material_override = m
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
	_outline.material_override = _outline_mat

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
func build_archetypes(seed := 1) -> void:
	_archetype_meshes.clear()
	var shadows: Array = []
	for a in world.archetype_count():
		var info: Dictionary = world.archetype_info(a)
		var arrays: Array = world.archetype_arrays(a, seed)
		var mesh := ArrayMesh.new()
		if not arrays.is_empty():
			mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
			mesh.surface_set_material(0, _family_mats[info.family])
		_archetype_meshes.append(mesh)
		shadows.append(info.casts_shadow)
	chunks.setup(world, _viewport.find_world_3d().scenario, _archetype_meshes.map(func(m): return m.get_rid()), shadows)

func archetype_mesh(a: int) -> ArrayMesh:
	return _archetype_meshes[a]

func family_material(family: int) -> ShaderMaterial:
	return _family_mats[family]

func set_uniform(name: String, value) -> void:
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

func _exit_tree() -> void:
	if _gen_task >= 0:
		WorkerThreadPool.wait_for_task_completion(_gen_task)
	chunks.clear()
	for a in _traffic:
		RenderingServer.free_rid(_traffic[a][1])
		RenderingServer.free_rid(_traffic[a][0])
	_traffic.clear()
	for what in TILED_RIBBONS:
		_free_ribbon_tiles(what)

# ---------------------------------------------------------------- generation

func load_region(name: String) -> void:
	_reset_world()
	meta = RegionLoader.load_region(world, name)
	start_generate()

func load_procedural(seed: int, climate: String) -> void:
	_reset_world()
	meta = RegionLoader.load_procedural(world, seed, climate)
	start_generate()

func _reset_world() -> void:
	if _gen_task >= 0:
		WorkerThreadPool.wait_for_task_completion(_gen_task)
		_gen_task = -1
		generating = false
	chunks.clear()
	_versions.clear()

## Parameter changes wait while the backend is busy, then regenerate once things settle.
func queue_param(key: String, value: float) -> void:
	_queued_params[key] = value
	_regen_at = Time.get_ticks_msec() + REGEN_DELAY_MS

## True while generating, or while a queued change waits to start one.
func busy() -> bool:
	return generating or _regen_at >= 0

func has_queued_param(key: String) -> bool:
	return _queued_params.has(key)

## Any other change to the backend (seed, overrides) runs here, never during a generation.
func queue_world_change(change: Callable) -> void:
	_queued_changes.append(change)
	_regen_at = Time.get_ticks_msec() + REGEN_DELAY_MS

func queue_regenerate() -> void:
	_regen_at = Time.get_ticks_msec() + REGEN_DELAY_MS

## Runs the backend's dirty stages on a worker thread; the view keeps drawing the old world.
func start_generate() -> void:
	if generating:
		return
	for change in _queued_changes:
		change.call()
	_queued_changes.clear()
	for key in _queued_params:
		world.set_param(key, _queued_params[key])
	_queued_params.clear()
	_regen_at = -1
	generating = true
	chunks.paused = true
	chunks.wait_idle()
	_gen_started = Time.get_ticks_msec()
	_gen_task = WorkerThreadPool.add_task(_generate_task)

func _generate_task() -> void:
	_gen_info = world.generate()

func _finish_generate() -> void:
	WorkerThreadPool.wait_for_task_completion(_gen_task)
	_gen_task = -1
	generating = false
	last_generate_ms = Time.get_ticks_msec() - _gen_started
	last_timings = _gen_info
	var v := {}
	for s in 8:
		v[s] = world.version(s)
	var changed := func(stage: int) -> bool: return v[stage] != _versions.get(stage, -1)
	var t := Time.get_ticks_usec()
	if changed.call(0):
		_upload_terrain()
		_upload_ribbon(0)
		var first := _versions.is_empty()
		if first:
			target = Vector2(world.width_m(), world.depth_m()) * 0.5
			mpp = maxf(world.width_m() / maxf(size.x / pixel_scale, 1.0) * 1.05, 4.0)
	if changed.call(1) or changed.call(6):
		_upload_ground()
	if changed.call(4) or changed.call(5):
		_upload_ribbon(1)
		_upload_ribbon(2)
		for what in TILED_RIBBONS:
			_upload_ribbon_tiles(what)
	if changed.call(2) or changed.call(3) or changed.call(5):
		_settlements = world.settlements()
	var rects: Array = world.dirty_rects()
	if changed.call(0) or changed.call(1) or changed.call(2):
		chunks.invalidate_all()
	else:
		chunks.invalidate(rects)
	_versions = v
	_set_world_uniforms()
	last_timings["upload_ms"] = (Time.get_ticks_usec() - t) / 1000.0
	chunks.paused = false
	generation_finished.emit(last_timings)
	if debug_layer != "":
		set_debug_layer(debug_layer, debug_mix)

func _upload_terrain() -> void:
	var himg: Image = world.height_image()
	himg.generate_mipmaps()
	if _height_tex != null and _height_tex.get_size() == Vector2(himg.get_size()):
		_height_tex.update(himg)
	else:
		_height_tex = ImageTexture.create_from_image(himg)
	var wimg: Image = world.water_image()
	if _water_tex != null and _water_tex.get_size() == Vector2(wimg.get_size()):
		_water_tex.update(wimg)
	else:
		_water_tex = ImageTexture.create_from_image(wimg)
	set_uniform("rf_height", _height_tex)
	set_uniform("rf_water", _water_tex)
	var mx := 0.0
	var data := himg.get_data().to_float32_array()
	for i in range(0, data.size(), 97):
		mx = maxf(mx, data[i])
	_max_height = mx

func _upload_ground() -> void:
	var imgs: Array = world.ground_images()
	var mip := [true, true, false]
	for i in 3:
		var img: Image = imgs[i]
		if mip[i]:
			img.generate_mipmaps()
		if i < _ground_tex.size() and _ground_tex[i].get_size() == Vector2(img.get_size()):
			_ground_tex[i].update(img)
		else:
			if i < _ground_tex.size():
				_ground_tex[i] = ImageTexture.create_from_image(img)
			else:
				_ground_tex.append(ImageTexture.create_from_image(img))
	set_uniform("rf_ground_a", _ground_tex[0])
	set_uniform("rf_ground_b", _ground_tex[1])
	set_uniform("rf_ground_c", _ground_tex[2])

func _upload_ribbon(what: int) -> void:
	var arrays: Array = world.ribbon_arrays(what)
	var mesh := ArrayMesh.new()
	if not arrays.is_empty():
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays, [], {},
			Mesh.ARRAY_CUSTOM_RGBA_FLOAT << Mesh.ARRAY_FORMAT_CUSTOM0_SHIFT)
	_ribbons[what].mesh = mesh

func _upload_ribbon_tiles(what: int) -> void:
	_free_ribbon_tiles(what)
	var tile: float = TILED_RIBBONS[what][0]
	var margin := tile * 0.25
	var on: bool = _level <= TILED_RIBBONS[what][1]
	var scenario := _viewport.find_world_3d().scenario
	var tiles: Array = []
	for t in world.ribbon_tiles(what, tile):
		var mesh := ArrayMesh.new()
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, t[1], [], {},
			Mesh.ARRAY_CUSTOM_RGBA_FLOAT << Mesh.ARRAY_FORMAT_CUSTOM0_SHIFT)
		var inst := RenderingServer.instance_create2(mesh.get_rid(), scenario)
		var p := Vector2(t[0]) * tile - Vector2(margin, margin)
		var s := tile + margin * 2.0
		RenderingServer.instance_set_custom_aabb(inst, AABB(Vector3(p.x, -1e5, p.y), Vector3(s, 2e5, s)))
		RenderingServer.instance_geometry_set_material_override(inst, _ribbon_mats[1].get_rid())
		RenderingServer.instance_geometry_set_cast_shadows_setting(inst, RenderingServer.SHADOW_CASTING_SETTING_OFF)
		RenderingServer.instance_set_visible(inst, on)
		tiles.append([mesh, inst])
	_ribbon_tiles[what] = tiles
	_ribbon_tiles_visible[what] = on

func _free_ribbon_tiles(what: int) -> void:
	for t in _ribbon_tiles.get(what, []):
		RenderingServer.free_rid(t[1])
	_ribbon_tiles.erase(what)

func _set_world_uniforms() -> void:
	var bs: Vector2i = world.base_size()
	set_uniform("rf_world_size", Vector2(world.width_m(), world.depth_m()))
	set_uniform("rf_base_size", Vector2(bs))
	set_uniform("rf_base_spacing", world.spacing())
	set_uniform("rf_fine_spacing", world.fine_spacing())
	set_uniform("rf_sea_level", world.get_param("sea_level"))
	set_uniform("rf_field_size", world.get_param("field_size"))
	for key in TREE_PARAMS:
		set_uniform("rf_" + key, world.get_param(key))
	set_uniform("rf_drought", world.get_param("summer_drought"))
	set_uniform("rf_era", world.get_param("era"))

func set_debug_layer(name: String, mix_amount: float) -> void:
	debug_layer = name
	debug_mix = mix_amount if name != "" else 0.0
	if name != "" and not generating:
		var bs: Vector2i = world.base_size()
		var img: Image = world.debug_layer(name, maxi(bs.x / 2, 1), maxi(bs.y / 2, 1))
		_debug_tex = ImageTexture.create_from_image(img)
		_terrain_mat.set_shader_parameter("debug_tex", _debug_tex)
	_terrain_mat.set_shader_parameter("debug_mix", debug_mix)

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
	if animate:
		_time += delta
	if generating and _gen_task >= 0 and WorkerThreadPool.is_task_completed(_gen_task):
		_finish_generate()
	if not generating and _regen_at >= 0 and Time.get_ticks_msec() >= _regen_at:
		start_generate()
	_handle_keys(delta)
	if _height_tex == null:
		return
	_ease_zoom(delta)
	_update_camera()
	_update_light()
	var season: float = world.get_param("season")
	set_uniform("rf_season", season)
	set_uniform("rf_mpp", mpp)
	set_uniform("rf_exag", exaggeration())
	_level = symbol_level()
	set_uniform("rf_symbol_level", float(_level))
	_outline_mat.set_shader_parameter("strength", outline_strength)
	_outline_mat.set_shader_parameter("threshold", 2.5 * float(1 << _level) + mpp * 2.0)
	_outline.visible = outline_strength > 0.0
	for what in _ribbon_tiles:
		var on: bool = _level <= TILED_RIBBONS[what][1]
		if on != _ribbon_tiles_visible[what]:
			_ribbon_tiles_visible[what] = on
			for t in _ribbon_tiles[what]:
				RenderingServer.instance_set_visible(t[1], on)

	if show_objects:
		chunks.set_view(_level, _view_rect)
		chunks.update(delta)
	elif chunks.chunk_count() > 0:
		chunks.clear()
	if show_traffic and not generating:
		_update_traffic()
	elif not show_traffic:
		_hide_traffic()
	_labels.queue_redraw()
	frame_ms = (Time.get_ticks_usec() - t0) / 1000.0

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

func _update_traffic() -> void:
	var t := Time.get_ticks_usec()
	var data: Dictionary = world.traffic(_time, mini(_level, 6), _view_rect.grow(_view_rect.size.x * 0.1))
	traffic_count = data.count
	var buffers: Dictionary = data.buffers
	for a in _traffic:
		if not buffers.has(a):
			RenderingServer.instance_set_visible(_traffic[a][1], false)
	for a in buffers:
		var buf: PackedFloat32Array = buffers[a]
		var n := buf.size() / 16
		if not _traffic.has(a):
			var mm := RenderingServer.multimesh_create()
			RenderingServer.multimesh_set_mesh(mm, _archetype_meshes[a].get_rid())
			var inst := RenderingServer.instance_create2(mm, _viewport.find_world_3d().scenario)
			RenderingServer.instance_set_custom_aabb(inst, AABB(Vector3(-1e7, -1e5, -1e7), Vector3(2e7, 2e5, 2e7)))
			_traffic[a] = [mm, inst, -1]
		var e: Array = _traffic[a]
		if e[2] != n:
			RenderingServer.multimesh_allocate_data(e[0], n, RenderingServer.MULTIMESH_TRANSFORM_3D, false, true)
			e[2] = n
		RenderingServer.multimesh_set_buffer(e[0], buf)
		RenderingServer.instance_set_visible(e[1], true)
	traffic_ms = (Time.get_ticks_usec() - t) / 1000.0

func _hide_traffic() -> void:
	for a in _traffic:
		RenderingServer.instance_set_visible(_traffic[a][1], false)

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

## Centres the view on a world point; an mpp of 0 fits the whole map.
func frame(p: Vector2, metres_per_pixel: float) -> void:
	_zoom_goal = 0.0
	target = p
	mpp = metres_per_pixel if metres_per_pixel > 0.0 else world.width_m() / maxf(size.x / pixel_scale, 1.0) * 1.02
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
			_zoom_goal = clampf(from * pow(step, mb.factor if mb.factor > 0.0 else 1.0), min_mpp, max_mpp)
			_zoom_offset = (_screen_to_sea(mb.position) - target) / mpp
			var g := screen_to_ground(mb.position)
			var d := _camera.project_ray_normal(Vector2(_viewport.size) * 0.5)
			_zoom_lift = Vector2(d.x, d.z) / -d.y * (g.y if g != Vector3.INF else 0.0)
		elif mb.button_index == MOUSE_BUTTON_RIGHT or mb.button_index == MOUSE_BUTTON_MIDDLE:
			_drag = mb.pressed
		elif mb.button_index == MOUSE_BUTTON_LEFT and mb.pressed:
			grab_focus()
			var p := screen_to_ground(mb.position)
			if p != Vector3.INF and not generating:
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

## A render-space point as a world position.
func to_world(p: Vector3) -> Vector3:
	return p

## Where the view ray through a screen position meets sea level, in render space.
func _screen_to_sea(screen_pos: Vector2) -> Vector2:
	var internal := (screen_pos - _display.position) / pixel_scale
	var o := _camera.project_ray_origin(internal)
	var d := _camera.project_ray_normal(internal)
	var p := o - d * (o.y / d.y)
	return Vector2(p.x, p.z)

## The ground point under a screen position, by marching the view ray over the heights.
func screen_to_ground(screen_pos: Vector2) -> Vector3:
	if _height_tex == null or generating:
		return Vector3.INF
	var internal := (screen_pos - _display.position) / pixel_scale
	var o := _camera.project_ray_origin(internal)
	var d := _camera.project_ray_normal(internal)
	var exag := exaggeration()
	var top := _max_height * exag + 10.0
	if d.y >= 0.0:
		return Vector3.INF
	var t := (top - o.y) / d.y
	var step := maxf(mpp * 2.0, 2.0)
	var prev := o + d * t
	for i in 6000:
		var p := o + d * t
		var h := maxf(world.height_at(p.x, p.z), world.water_level_at(p.x, p.z)) * exag
		if p.y <= h:
			# refine between the last two samples
			var lo := t - step
			var hi := t
			for k in 12:
				var mid := (lo + hi) * 0.5
				var q := o + d * mid
				if q.y <= maxf(world.height_at(q.x, q.z), world.water_level_at(q.x, q.z)) * exag:
					hi = mid
				else:
					lo = mid
			var r := o + d * hi
			return Vector3(r.x, r.y / exag, r.z)
		if p.y < -1000.0:
			break
		t += step
	return Vector3.INF

func ground_to_screen(p: Vector3) -> Vector2:
	var q := Vector3(p.x, p.y * exaggeration(), p.z)
	return _camera.unproject_position(q) * pixel_scale + _display.position

# ---------------------------------------------------------------- labels and overlays

func _draw_labels() -> void:
	if generating:
		return
	if show_chunks:
		var colours := [Color.YELLOW, Color.ORANGE, Color.RED, Color.MAGENTA, Color.CYAN, Color.GREEN, Color.WHITE, Color.BLUE, Color.PINK, Color.BROWN]
		for e in chunks.visible_rects():
			var r: Rect2 = e[0]
			var c: Color = colours[e[1] % colours.size()]
			var corners := [Vector2(r.position.x, r.position.y), Vector2(r.end.x, r.position.y), Vector2(r.end.x, r.end.y), Vector2(r.position.x, r.end.y)]
			var pts := PackedVector2Array()
			for k in corners:
				pts.append(ground_to_screen(Vector3(k.x, world.height_at(k.x, k.y), k.y)))
			pts.append(pts[0])
			_labels.draw_polyline(pts, c, 1.0)
	if not show_labels or _settlements.is_empty():
		return
	var font := get_theme_default_font()
	var rect := Rect2(Vector2(), size)
	for s in _settlements:
		if not s.named or s.built <= 0:
			continue
		var pop: float = s.population
		# the larger the place, the further out its name survives
		var reach := sqrt(pop) * 0.6
		if mpp > reach:
			continue
		var p := ground_to_screen(Vector3(s.x, world.height_at(s.x, s.z), s.z))
		if not rect.has_point(p):
			continue
		var fs := 13 if pop < 5000 else (16 if pop < 20000 else 20)
		var text: String = s.name
		var w := font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs).x
		var at := p + Vector2(-w * 0.5, -18)
		_labels.draw_string_outline(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, 5, Color(0.12, 0.1, 0.08, 0.9))
		_labels.draw_string(font, at, text, HORIZONTAL_ALIGNMENT_LEFT, -1, fs, Color(1.0, 0.97, 0.88))

# ---------------------------------------------------------------- capture and stats

## The world image alone, upscaled with nearest filtering (no UI).
func capture() -> Image:
	var img := _viewport.get_texture().get_image()
	var vs := img.get_size()
	img = img.get_region(Rect2i(1, 1, vs.x - 2, vs.y - 2))
	img.resize(img.get_width() * pixel_scale, img.get_height() * pixel_scale, Image.INTERPOLATE_NEAREST)
	return img

func render_stats() -> Dictionary:
	var vp := _viewport.get_viewport_rid()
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
		"traffic": traffic_count,
		"traffic_ms": traffic_ms,
		"script_ms": frame_ms,
	}
