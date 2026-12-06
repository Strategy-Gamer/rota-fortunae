extends Control

## Rota World Studio: the physical-world renderer on its real backend. Every backend parameter is
## live, grouped by studio. Scenarios and a secular-cycle timeline stand in for the simulation.
## Also here: A/B comparison, the "why" inspector, debug layers, archetype previews, lighting,
## screenshots and benchmarks.
##
## godot --path project res://World/studio.tscn

const PRESET_DIR := "user://world_studio/presets"
const SHOT_DIR := "user://world_studio/shots"
const BENCH_DIR := "user://world_studio/benchmarks"
const STUDIOS := ["Terrain", "Vegetation", "Agriculture", "Settlement", "Infrastructure", "Simulation"]
const STAGES := ["terrain", "ecology", "locations", "settlements", "network", "layouts", "land use", "objects", "nothing (render only)"]

# What a simulation outcome would do to the mock state: ["*", k] multiplies, ["=", v] sets.
const SCENARIOS := [
	["Population ×10", {"population": ["*", 10.0]}],
	["Population ÷10", {"population": ["*", 0.1]}],
	["Clear forests", {"forestry": ["=", 0.15]}],
	["Intensive farming", {"agriculture": ["=", 1.8]}],
	["Railways", {"era": ["=", 3.2], "infrastructure": ["=", 1.6]}],
	["Industrialise", {"era": ["=", 3.4], "industry": ["=", 0.8]}],
	["Winter", {"season": ["=", 0.04]}],
	["Spring sowing", {"season": ["=", 0.3]}],
	["Harvest", {"season": ["=", 0.6]}],
	["Busy traffic", {"traffic": ["=", 1.0]}],
]

# One secular cycle as the renderer would receive it: the sim's outputs at each phase.
const HISTORY := [
	["Founding", {"population": 0.3, "agriculture": 0.6, "forestry": 1.6, "infrastructure": 0.5, "wealth": 0.6, "industry": 0.0}],
	["Expansion", {"population": 1.0, "agriculture": 1.0, "forestry": 1.0, "infrastructure": 1.0, "wealth": 1.0, "industry": 0.0}],
	["Stagflation", {"population": 1.8, "agriculture": 1.4, "forestry": 0.45, "infrastructure": 1.2, "wealth": 0.7, "industry": 0.0}],
	["Crisis", {"population": 0.9, "agriculture": 0.8, "forestry": 0.6, "infrastructure": 0.8, "wealth": 0.4, "industry": 0.0}],
	["Depression", {"population": 0.45, "agriculture": 0.5, "forestry": 1.2, "infrastructure": 0.5, "wealth": 0.45, "industry": 0.0}],
	["Recovery", {"population": 0.8, "agriculture": 0.9, "forestry": 1.0, "infrastructure": 0.9, "wealth": 0.8, "industry": 0.0}],
]
const HISTORY_HOLD_S := 2.5

var view: WorldView
var _status: Label
var _source: OptionButton
var _climate: OptionButton
var _seed: SpinBox
var _preset_name: LineEdit
var _presets: OptionButton
var _param_rows := {}          # key -> {slider, value, def}
var _inspect: RichTextLabel
var _perf: Label
var _perf_timer := 0.0
var _history_index := -1
var _history_playing := false
var _history_button: Button
var _location := -1
var _loc_title: Label
var _loc_controls := {}
var _loc_box: VBoxContainer
var _bench_settings := {}
var _bench_frames: SpinBox
var _bench_button: Button
var _bench_result: Label
var _debug_layer: OptionButton
var _debug_mix: HSlider
# A/B comparison
var _compare: Control
var _compare_clip: Control
var _compare_tex: TextureRect
var _compare_handle: ColorRect
var _compare_toggle: CheckButton
var _shot_a: Image
var _split := 0.5
# asset preview
var _asset_list: ItemList
var _asset_viewport: SubViewport
var _asset_nodes: Array = []
var _asset_info: Label
var _asset_seed := 1
var _asset_yaw := 30.0

func _ready() -> void:
	set_anchors_preset(Control.PRESET_FULL_RECT)
	var root := VBoxContainer.new()
	root.set_anchors_preset(Control.PRESET_FULL_RECT)
	add_child(root)
	root.add_child(_build_top_bar())
	var split := HSplitContainer.new()
	split.size_flags_vertical = Control.SIZE_EXPAND_FILL
	root.add_child(split)
	var stage := Control.new()
	stage.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	stage.clip_contents = true
	split.add_child(stage)
	view = WorldView.new()
	view.set_anchors_preset(Control.PRESET_FULL_RECT)
	stage.add_child(view)
	stage.add_child(_build_compare())
	split.add_child(_build_side())
	_status = Label.new()
	_status.text = "Loading…"
	root.add_child(_status)

	view.build_archetypes()
	view.generation_finished.connect(_on_generated)
	view.inspected.connect(_on_inspected)
	_build_param_tabs()
	_refresh_presets()
	_load_source()

# ---------------------------------------------------------------- layout

func _build_top_bar() -> Control:
	var bar := HBoxContainer.new()
	_source = OptionButton.new()
	for r in RegionLoader.region_names():
		_source.add_item(r)
	_source.add_item("procedural")
	_source.tooltip_text = "Real region (measured heights) or the procedural continent"
	_source.item_selected.connect(func(_i): _load_source())
	bar.add_child(_label("World"))
	bar.add_child(_source)
	_climate = OptionButton.new()
	for c in RegionLoader.CLIMATES:
		_climate.add_item(c)
	_climate.select(RegionLoader.CLIMATES.keys().find("mediterranean"))
	_climate.tooltip_text = "Climate preset: sets the Terrain/Vegetation climate parameters"
	_climate.item_selected.connect(func(_i): _apply_climate())
	bar.add_child(_climate)
	_seed = SpinBox.new()
	_seed.min_value = 0
	_seed.max_value = 1 << 30
	_seed.value = 1
	_seed.tooltip_text = "Seed: the procedural continent, and every scatter and layout"
	_seed.value_changed.connect(func(_v): _apply_seed())
	bar.add_child(_label("Seed"))
	bar.add_child(_seed)
	bar.add_child(VSeparator.new())
	_preset_name = LineEdit.new()
	_preset_name.placeholder_text = "preset name"
	_preset_name.custom_minimum_size.x = 120
	bar.add_child(_preset_name)
	bar.add_child(_button("Save", _save_preset, "Save world, seed, climate and every parameter"))
	_presets = OptionButton.new()
	_presets.custom_minimum_size.x = 120
	bar.add_child(_presets)
	bar.add_child(_button("Load", _load_preset, "Load the selected preset"))
	bar.add_child(VSeparator.new())
	bar.add_child(_button("Snapshot A", _snapshot_a, "Keep the current image as A for comparison"))
	_compare_toggle = CheckButton.new()
	_compare_toggle.text = "A/B"
	_compare_toggle.tooltip_text = "Show snapshot A left of the divider, the live view (B) right of it"
	_compare_toggle.disabled = true
	_compare_toggle.toggled.connect(func(on): _compare.visible = on)
	bar.add_child(_compare_toggle)
	bar.add_child(_button("Screenshot", _screenshot, "Save the view (and A|B when comparing) to " + SHOT_DIR))
	bar.add_child(_button("Open folder", func(): OS.shell_open(ProjectSettings.globalize_path("user://world_studio")), "Open the Studio's output folder"))
	return bar

func _build_side() -> Control:
	var side := VSplitContainer.new()
	side.custom_minimum_size.x = 420
	var tabs := TabContainer.new()
	tabs.name = "Tabs"
	tabs.size_flags_vertical = Control.SIZE_EXPAND_FILL
	side.add_child(tabs)
	var insp := VBoxContainer.new()
	insp.custom_minimum_size.y = 220
	insp.add_child(_label("Inspector: left-click the map"))
	_inspect = RichTextLabel.new()
	_inspect.bbcode_enabled = true
	_inspect.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_inspect.selection_enabled = true
	insp.add_child(_inspect)
	side.add_child(insp)
	return side

func _tabs() -> TabContainer:
	return find_child("Tabs", true, false) as TabContainer

func _build_param_tabs() -> void:
	var by_studio := {}
	for p in view.world.get_params():
		if not by_studio.has(p.studio):
			by_studio[p.studio] = []
		by_studio[p.studio].append(p)
	for studio in STUDIOS:
		var box := _tab(studio)
		if studio == "Simulation":
			_build_simulation(box)
			box.add_child(HSeparator.new())
			box.add_child(_label("Mock simulation (all locations)"))
		for p in by_studio.get(studio, []):
			_param_row(box, p)
		box.add_child(_button("Reset %s" % studio, func(): _reset_studio(studio), "Back to the backend's defaults"))
	_build_lighting(_tab("Lighting"))
	_build_debug(_tab("Debug"))
	_build_assets(_tab("Assets"))
	_build_performance(_tab("Performance"))

func _tab(title: String) -> VBoxContainer:
	var scroll := ScrollContainer.new()
	scroll.name = title
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	var box := VBoxContainer.new()
	box.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	scroll.add_child(box)
	_tabs().add_child(scroll)
	return box

func _param_row(box: VBoxContainer, p: Dictionary) -> void:
	var head := HBoxContainer.new()
	var title := _label(p.label)
	title.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	title.tooltip_text = "%s\nChanging it reruns the backend from: %s" % [p.key, STAGES[clampi(p.stage, 0, STAGES.size() - 1)]]
	title.mouse_filter = Control.MOUSE_FILTER_PASS
	head.add_child(title)
	var value := _label("")
	head.add_child(value)
	box.add_child(head)
	var row := HBoxContainer.new()
	var low := _label(p.low)
	low.add_theme_font_size_override("font_size", 11)
	low.custom_minimum_size.x = 70
	row.add_child(low)
	var s := HSlider.new()
	s.min_value = p.min
	s.max_value = p.max
	s.step = p.step
	s.value = p.value
	s.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	s.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	var key: String = p.key
	s.value_changed.connect(func(v):
		value.text = _fmt(v)
		view.queue_param(key, v))
	row.add_child(s)
	var high := _label(p.high)
	high.add_theme_font_size_override("font_size", 11)
	high.custom_minimum_size.x = 70
	high.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	row.add_child(high)
	box.add_child(row)
	value.text = _fmt(p.value)
	_param_rows[key] = {"slider": s, "value": value, "def": p.default, "studio": p.studio}

func _build_simulation(box: VBoxContainer) -> void:
	box.add_child(_label("Scenarios"))
	var grid := GridContainer.new()
	grid.columns = 2
	for sc in SCENARIOS:
		var b := _button(sc[0], func(): _apply_changes(sc[1]), _describe(sc[1]))
		b.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		grid.add_child(b)
	box.add_child(grid)
	box.add_child(HSeparator.new())
	box.add_child(_label("Rise and fall: one secular cycle"))
	var phases := HFlowContainer.new()
	for i in HISTORY.size():
		phases.add_child(_button(HISTORY[i][0], func(): _history_step(i), _describe_set(HISTORY[i][1])))
	box.add_child(phases)
	_history_button = _button("▶ Play the cycle", _toggle_history, "Steps through the phases, holding each once it has been generated")
	box.add_child(_history_button)
	box.add_child(HSeparator.new())
	_loc_title = _label("Location: click the map to pick one")
	box.add_child(_loc_title)
	_loc_box = VBoxContainer.new()
	_loc_box.visible = false
	box.add_child(_loc_box)
	var pop_row := HBoxContainer.new()
	pop_row.add_child(_label("People"))
	var pop := SpinBox.new()
	pop.max_value = 5e6
	pop.step = 1
	pop.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	pop_row.add_child(pop)
	for k in [0.5, 2.0, 10.0]:
		pop_row.add_child(_button("×%s" % _fmt(k), func(): pop.value = roundf(pop.value * k), ""))
	_loc_box.add_child(pop_row)
	_loc_controls["population"] = pop
	for field in ["agriculture", "forestry", "infrastructure", "industry", "wealth"]:
		var r := HBoxContainer.new()
		var l := _label(field.capitalize())
		l.custom_minimum_size.x = 110
		r.add_child(l)
		var s := HSlider.new()
		s.max_value = 1.0
		s.step = 0.01
		s.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		r.add_child(s)
		_loc_box.add_child(r)
		_loc_controls[field] = s
	var actions := HBoxContainer.new()
	actions.add_child(_button("Apply to this location", _apply_location, "Override the mock state here; only the changed area regenerates"))
	actions.add_child(_button("Clear overrides", func(): view.queue_world_change(view.world.clear_location_overrides), "Back to the mock state everywhere"))
	_loc_box.add_child(actions)

func _build_lighting(box: VBoxContainer) -> void:
	_slider_row(box, "Hour", 0.0, 24.0, 0.25, view.hour, func(v): view.hour = v)
	_slider_row(box, "Sun direction (relative to view)", -180.0, 180.0, 5.0, view.sun_offset, func(v): view.sun_offset = v)
	_slider_row(box, "Camera pitch", 25.0, 89.0, 1.0, view.pitch, func(v): view.pitch = v)
	_slider_row(box, "Camera yaw (Q/E)", 0.0, 315.0, 45.0, view.yaw, func(v): view.yaw = v)
	_slider_row(box, "Vertical exaggeration (0 = automatic)", 0.0, 6.0, 0.1, view.exag_override, func(v): view.exag_override = v)
	_slider_row(box, "Outline strength", 0.0, 1.0, 0.05, view.outline_strength, func(v): view.outline_strength = v)
	_slider_row(box, "Pixel scale", 1.0, 6.0, 1.0, view.pixel_scale, func(v): view.set_pixel_scale(int(v)))
	_check(box, "Shadows", view.shadows, func(on): view.shadows = on)
	_check(box, "Animation (water, sway, traffic)", view.animate, func(on): view.animate = on)
	_check(box, "Place labels", view.show_labels, func(on): view.show_labels = on)

func _build_debug(box: VBoxContainer) -> void:
	box.add_child(_label("Debug layer over the terrain"))
	_debug_layer = OptionButton.new()
	_debug_layer.add_item("none")
	for n in view.world.debug_layer_names():
		_debug_layer.add_item(n)
	_debug_layer.item_selected.connect(func(_i): _apply_debug())
	box.add_child(_debug_layer)
	_debug_mix = _slider_row(box, "Layer opacity", 0.0, 1.0, 0.05, 0.85, func(_v): _apply_debug())
	_check(box, "Chunk outlines (colour = symbol level)", view.show_chunks, func(on): view.show_chunks = on)
	_check(box, "Location borders", false, func(on): view.set_uniform("show_borders", on))
	_check(box, "Objects (trees, buildings, props)", view.show_objects, func(on): view.show_objects = on)
	_check(box, "Traffic", view.show_traffic, func(on): view.show_traffic = on)
	box.add_child(HSeparator.new())
	box.add_child(_button("Reload world", _load_source, "Load the world again and rerun every stage"))

func _build_assets(box: VBoxContainer) -> void:
	box.add_child(_label("Archetypes: near (detail 1), near (detail 0), far"))
	_asset_viewport = SubViewport.new()
	_asset_viewport.own_world_3d = true
	_asset_viewport.size = Vector2i(132, 60)
	_asset_viewport.transparent_bg = false
	var env := WorldEnvironment.new()
	env.environment = Environment.new()
	env.environment.background_mode = Environment.BG_COLOR
	env.environment.background_color = Color(0.62, 0.66, 0.46)
	env.environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.environment.ambient_light_color = Color(0.58, 0.56, 0.78)
	env.environment.ambient_light_energy = 0.5
	env.environment.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	_asset_viewport.add_child(env)
	var sun := DirectionalLight3D.new()
	sun.rotation_degrees = Vector3(-50, -135, 0)
	sun.light_energy = 0.82
	sun.shadow_enabled = true
	_asset_viewport.add_child(sun)
	var cam := Camera3D.new()
	cam.name = "Camera"
	cam.projection = Camera3D.PROJECTION_ORTHOGONAL
	_asset_viewport.add_child(cam)
	var ground := MeshInstance3D.new()
	var plane := PlaneMesh.new()
	plane.size = Vector2(400, 400)
	ground.mesh = plane
	var gm := StandardMaterial3D.new()
	gm.albedo_color = Color(0.62, 0.66, 0.46)
	ground.material_override = gm
	ground.name = "Ground"
	_asset_viewport.add_child(ground)
	for i in 3:
		var mmi := MultiMeshInstance3D.new()
		_asset_viewport.add_child(mmi)
		_asset_nodes.append(mmi)
	var container := SubViewportContainer.new()
	container.stretch = true
	container.stretch_shrink = 3
	container.custom_minimum_size = Vector2(396, 180)
	container.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	container.add_child(_asset_viewport)
	box.add_child(container)
	_asset_info = _label("")
	_asset_info.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	box.add_child(_asset_info)
	_slider_row(box, "Turn", 0.0, 360.0, 15.0, _asset_yaw, func(v):
		_asset_yaw = v
		_show_asset())
	_slider_row(box, "Variant seed", 1.0, 32.0, 1.0, _asset_seed, func(v):
		_asset_seed = int(v)
		_show_asset())
	_asset_list = ItemList.new()
	_asset_list.custom_minimum_size.y = 260
	_asset_list.size_flags_vertical = Control.SIZE_EXPAND_FILL
	for a in view.world.archetype_count():
		var info: Dictionary = view.world.archetype_info(a)
		_asset_list.add_item("%d  %s" % [a, info.name])
	_asset_list.item_selected.connect(func(_i): _show_asset())
	box.add_child(_asset_list)
	_asset_list.select(0)
	_show_asset()

func _build_performance(box: VBoxContainer) -> void:
	_perf = _label("")
	_perf.add_theme_font_size_override("font_size", 12)
	box.add_child(_perf)
	box.add_child(HSeparator.new())
	box.add_child(_label("Benchmark: every named view of this world, still and panning, vsync off"))
	var row := HBoxContainer.new()
	for s in WorldBenchmark.SETTINGS:
		var c := CheckBox.new()
		c.text = s
		c.button_pressed = s == "medium"
		c.tooltip_text = str(WorldBenchmark.SETTINGS[s])
		row.add_child(c)
		_bench_settings[s] = c
	box.add_child(row)
	var fr := HBoxContainer.new()
	fr.add_child(_label("Frames per measurement"))
	_bench_frames = SpinBox.new()
	_bench_frames.min_value = 30
	_bench_frames.max_value = 2000
	_bench_frames.value = 240
	fr.add_child(_bench_frames)
	box.add_child(fr)
	_bench_button = _button("Run benchmark", _run_benchmark, "Writes CSV and JSON to " + BENCH_DIR)
	box.add_child(_bench_button)
	_bench_result = _label("")
	_bench_result.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_bench_result.add_theme_font_size_override("font_size", 12)
	box.add_child(_bench_result)

func _build_compare() -> Control:
	_compare = Control.new()
	_compare.set_anchors_preset(Control.PRESET_FULL_RECT)
	_compare.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_compare.visible = false
	_compare_clip = Control.new()
	_compare_clip.clip_contents = true
	_compare_clip.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_compare.add_child(_compare_clip)
	_compare_tex = TextureRect.new()
	_compare_tex.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_compare_tex.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_compare_clip.add_child(_compare_tex)
	_compare_handle = ColorRect.new()
	_compare_handle.color = Color(1, 1, 1, 0.85)
	_compare_handle.mouse_default_cursor_shape = Control.CURSOR_HSPLIT
	_compare_handle.gui_input.connect(_on_handle_input)
	_compare.add_child(_compare_handle)
	for side in [["A", 8.0], ["B", -24.0]]:
		var l := _label(side[0])
		l.add_theme_font_size_override("font_size", 20)
		l.add_theme_color_override("font_outline_color", Color.BLACK)
		l.add_theme_constant_override("outline_size", 6)
		l.mouse_filter = Control.MOUSE_FILTER_IGNORE
		l.name = "Label" + side[0]
		_compare.add_child(l)
	_compare.resized.connect(_layout_compare)
	return _compare

# ---------------------------------------------------------------- actions

func _load_source() -> void:
	_history_playing = false
	_location = -1
	_loc_box.visible = false
	var source := _source.get_item_text(_source.selected)
	var climate := _climate.get_item_text(_climate.selected)
	var seed := int(_seed.value)
	_status.text = "Loading %s…" % source
	if source == "procedural":
		view.load_procedural(seed, climate)
	else:
		view.queue_world_change(func(): view.world.set_seed(seed))
		view.load_region(source)

func _apply_climate() -> void:
	var preset: Dictionary = RegionLoader.CLIMATES[_climate.get_item_text(_climate.selected)]
	for key in preset:
		_param_rows[key].slider.value = preset[key]

func _apply_seed() -> void:
	if _source.get_item_text(_source.selected) == "procedural":
		_load_source()
	else:
		var seed := int(_seed.value)
		view.queue_world_change(func(): view.world.set_seed(seed))

func _apply_changes(changes: Dictionary) -> void:
	for key in changes:
		var op: Array = changes[key]
		var s: HSlider = _param_rows[key].slider
		s.value = s.value * op[1] if op[0] == "*" else op[1]

func _history_step(i: int) -> void:
	_history_index = i
	var phase: Dictionary = HISTORY[i][1]
	for key in phase:
		_param_rows[key].slider.value = phase[key]
	_status.text = "Phase: %s — generating…" % HISTORY[i][0]

func _toggle_history() -> void:
	_history_playing = not _history_playing
	_history_button.text = "■ Stop" if _history_playing else "▶ Play the cycle"
	if _history_playing:
		_history_step((_history_index + 1) % HISTORY.size())

func _reset_studio(studio: String) -> void:
	for key in _param_rows:
		var r: Dictionary = _param_rows[key]
		if r.studio == studio:
			r.slider.value = r.def

func _apply_location() -> void:
	if _location < 0:
		return
	var values := {}
	for k in _loc_controls:
		values[k] = _loc_controls[k].value
	var loc := _location
	view.queue_world_change(func(): view.world.set_location_override(loc, values))
	_status.text = "Location #%d overridden — regenerating its area…" % _location

func _apply_debug() -> void:
	var layer := "" if _debug_layer.selected <= 0 else _debug_layer.get_item_text(_debug_layer.selected)
	view.set_debug_layer(layer, _debug_mix.value)

func _snapshot_a() -> void:
	_shot_a = view.capture()
	_compare_tex.texture = ImageTexture.create_from_image(_shot_a)
	_compare_toggle.disabled = false
	_compare_toggle.button_pressed = true
	_layout_compare()

func _screenshot() -> void:
	DirAccess.make_dir_recursive_absolute(SHOT_DIR)
	var stamp := Time.get_datetime_string_from_system().replace(":", "-")
	var b := view.capture()
	var path := "%s/%s.png" % [SHOT_DIR, stamp]
	b.save_png(path)
	var msg := "Saved " + ProjectSettings.globalize_path(path)
	if _shot_a != null and _compare.visible:
		var w := mini(_shot_a.get_width(), b.get_width())
		var h := mini(_shot_a.get_height(), b.get_height())
		var ab := Image.create(w * 2 + 4, h, false, Image.FORMAT_RGBA8)
		ab.fill(Color.WHITE)
		for part in [[_shot_a, 0], [b, w + 4]]:
			var img: Image = (part[0] as Image).get_region(Rect2i(0, 0, w, h))
			img.convert(Image.FORMAT_RGBA8)
			ab.blit_rect(img, Rect2i(0, 0, w, h), Vector2i(part[1], 0))
		var ab_path := "%s/%s_AB.png" % [SHOT_DIR, stamp]
		ab.save_png(ab_path)
		msg += " and " + ProjectSettings.globalize_path(ab_path)
	_status.text = msg

func _save_preset() -> void:
	var preset := _preset_name.text.strip_edges().validate_filename()
	if preset == "":
		_status.text = "Name the preset first"
		return
	var params := {}
	for p in view.world.get_params():
		params[p.key] = p.value
	var data := {
		"world": _source.get_item_text(_source.selected), "climate": _climate.get_item_text(_climate.selected),
		"seed": int(_seed.value), "params": params,
	}
	DirAccess.make_dir_recursive_absolute(PRESET_DIR)
	var f := FileAccess.open("%s/%s.json" % [PRESET_DIR, preset], FileAccess.WRITE)
	f.store_string(JSON.stringify(data, "  "))
	f.close()
	_refresh_presets()
	_select(_presets, preset)
	_status.text = "Saved preset " + preset

func _load_preset() -> void:
	if _presets.selected < 0:
		return
	var preset := _presets.get_item_text(_presets.selected)
	var data = JSON.parse_string(FileAccess.get_file_as_string("%s/%s.json" % [PRESET_DIR, preset]))
	if typeof(data) != TYPE_DICTIONARY:
		_status.text = "Preset %s is unreadable" % preset
		return
	_select(_source, data.world)
	_select(_climate, data.climate)
	_seed.set_value_no_signal(data.seed)
	for key in data.params:
		view.queue_param(key, data.params[key])
	_load_source()

func _refresh_presets() -> void:
	_presets.clear()
	var dir := DirAccess.open(PRESET_DIR)
	if dir == null:
		return
	for f in dir.get_files():
		if f.ends_with(".json"):
			_presets.add_item(f.get_basename())

func _run_benchmark() -> void:
	var settings: Array = []
	for s in _bench_settings:
		if _bench_settings[s].button_pressed:
			settings.append(s)
	if settings.is_empty() or view.generating:
		return
	_bench_button.disabled = true
	var bench := WorldBenchmark.new()
	bench.frames = int(_bench_frames.value)
	bench.progress.connect(func(t): _status.text = "Benchmark: " + t)
	var result: Dictionary = await bench.run(view, RegionLoader.views(view.world, view.meta), settings, BENCH_DIR)
	var lines: Array = []
	for r in result.rows:
		lines.append("%s %s %s: mean %.2f ms, p99 %.2f, gpu %.2f" % [r.setting, r.view, r.motion, r.mean_ms, r.p99_ms, r.gpu_ms])
	_bench_result.text = "\n".join(lines) + "\n\n" + ProjectSettings.globalize_path(result.csv)
	_status.text = "Benchmark written to " + ProjectSettings.globalize_path(result.csv)
	_bench_button.disabled = false

# ---------------------------------------------------------------- events

func _on_generated(info: Dictionary) -> void:
	_sync_params()
	var stages: Array = info.get("stages", [])
	var ms: Array = info.get("ms", [])
	var parts: Array = []
	for i in stages.size():
		if not (stages[i] as String).begins_with(" "):
			parts.append("%s %.0f" % [stages[i], ms[i]])
	var rects: Array = view.world.dirty_rects()
	var changed := 0.0
	for r in rects:
		changed += (r as Rect2).get_area()
	var share := changed / maxf(view.world.width_m() * view.world.depth_m(), 1.0)
	_status.text = "%s · generated in %d ms (%s) · %s · hash %s" % [
		view.meta.get("name", ""), view.last_generate_ms, ", ".join(parts) if not parts.is_empty() else "render only",
		"objects rebuilt in %d areas (%.1f%% of the map)" % [rects.size(), share * 100.0] if not rects.is_empty() else "no area changed",
		view.world.content_hash()]
	if _history_index >= 0:
		_status.text = "Phase: %s · " % HISTORY[_history_index][0] + _status.text
	if _location >= 0:
		_show_location()
	if _history_playing:
		await get_tree().create_timer(HISTORY_HOLD_S).timeout
		if _history_playing and not view.generating:
			_history_step((_history_index + 1) % HISTORY.size())

func _on_inspected(p: Vector3, rows: Array) -> void:
	var text := "[b]%.0f, %.0f m[/b] · height %.0f m\n" % [p.x, p.z, view.world.height_at(p.x, p.z)]
	for r in rows:
		text += "[b]%s[/b]: %s\n" % [r[0], r[1]]
	_inspect.text = text
	_location = view.world.location_at(p.x, p.z)
	_show_location()

func _show_location() -> void:
	if _location < 0:
		_loc_title.text = "Location: none here"
		_loc_box.visible = false
		return
	var st: Dictionary = view.world.location_state(_location)
	_loc_title.text = "Location #%d (%d people)" % [_location, st.population]
	for k in _loc_controls:
		_loc_controls[k].set_value_no_signal(st[k])
	_loc_box.visible = true

func _on_handle_input(event: InputEvent) -> void:
	if event is InputEventMouseMotion and (event as InputEventMouseMotion).button_mask & MOUSE_BUTTON_MASK_LEFT:
		_split = clampf(_split + (event as InputEventMouseMotion).relative.x / maxf(_compare.size.x, 1.0), 0.0, 1.0)
		_layout_compare()

func _layout_compare() -> void:
	var w := _compare.size.x
	_compare_clip.position = Vector2.ZERO
	_compare_clip.size = Vector2(w * _split, _compare.size.y)
	_compare_tex.position = Vector2.ZERO
	if _compare_tex.texture != null:
		_compare_tex.size = _compare_tex.texture.get_size()
	_compare_handle.position = Vector2(w * _split - 3.0, 0.0)
	_compare_handle.size = Vector2(6.0, _compare.size.y)
	_compare.get_node("LabelA").position = Vector2(8, 4)
	_compare.get_node("LabelB").position = Vector2(w - 24, 4)

func _process(delta: float) -> void:
	_perf_timer -= delta
	if _perf_timer > 0.0 or _perf == null or not _perf.is_visible_in_tree():
		return
	_perf_timer = 0.25
	var st := view.render_stats()
	var lines := [
		"%d fps · frame %.2f ms · view script %.2f ms" % [Engine.get_frames_per_second(), 1000.0 / maxf(Engine.get_frames_per_second(), 1), st.script_ms],
		"GPU %.2f ms · render CPU %.2f ms (view only)" % [st.gpu_ms, st.cpu_ms],
		"draw calls %d (+%d shadow) · primitives %d" % [st.draw_calls, st.shadow_draw_calls, st.primitives],
		"VRAM %.0f MB (textures %.0f, buffers %.0f)" % [st.vram_mb, st.texture_mb, st.buffer_mb],
		"internal %dx%d · level %d · %.2f m/px" % [st.internal.x, st.internal.y, st.level, st.mpp],
		"chunks %d cached, %d visible, %d pending · %d instances" % [st.chunks, st.chunks_visible, st.chunks_pending, st.instances_visible],
		"chunk builds %d, %.2f ms average (worker threads)" % [st.chunk_builds, st.chunk_build_ms_avg],
		"traffic %d movers, %.2f ms" % [st.traffic, st.traffic_ms],
		"", "Last generation (ms):",
	]
	var stages: Array = view.last_timings.get("stages", [])
	var ms: Array = view.last_timings.get("ms", [])
	for i in stages.size():
		lines.append("  %-14s %8.1f" % [stages[i], ms[i]])
	lines.append("  %-14s %8.1f" % ["upload", view.last_timings.get("upload_ms", 0.0)])
	lines.append("")
	var stats: Dictionary = view.world.stats() if not view.generating else {}
	for k in stats:
		lines.append("%s: %s" % [k, _fmt(stats[k])])
	_perf.text = "\n".join(lines)

# ---------------------------------------------------------------- assets

func _show_asset() -> void:
	var sel := _asset_list.get_selected_items()
	if sel.is_empty():
		return
	var a: int = sel[0]
	var info: Dictionary = view.world.archetype_info(a)
	var meshes: Array = [_detail_mesh(a, info.family), view.archetype_mesh(a, false), view.archetype_mesh(a, true)]
	var sample: PackedFloat32Array = view.world.archetype_sample(a)
	var fp: float = info.footprint
	var tris: Array = []
	for i in 3:
		var mm := MultiMesh.new()
		mm.transform_format = MultiMesh.TRANSFORM_3D
		mm.use_custom_data = true
		mm.mesh = meshes[i]
		mm.instance_count = 1
		mm.buffer = sample
		var node: MultiMeshInstance3D = _asset_nodes[i]
		node.multimesh = mm
		node.position = Vector3((i - 1) * fp * 1.5, 0, 0)
		node.rotation_degrees.y = _asset_yaw
		tris.append(meshes[i].get_faces().size() / 3 if meshes[i].get_surface_count() > 0 else 0)
	var cam: Camera3D = _asset_viewport.get_node("Camera")
	cam.size = fp * 2.0
	var pitch := deg_to_rad(52.0)
	cam.position = Vector3(0, sin(pitch), cos(pitch)) * fp * 20.0 + Vector3(0, fp * 0.4, 0)
	cam.look_at(Vector3(0, fp * 0.4, 0))
	cam.far = fp * 60.0
	_asset_info.text = "%s · %s · footprint %.1f m · shadow %s\ntriangles: %d near (detail 1), %d near (detail 0), %d far" % [
		info.name, ["foliage", "building", "prop", "smoke"][clampi(info.family, 0, 3)], fp, "yes" if info.casts_shadow else "no", tris[0], tris[1], tris[2]]

func _detail_mesh(a: int, family: int) -> ArrayMesh:
	var arrays: Array = view.world.archetype_arrays(a, _asset_seed, 1.0)
	var mesh := ArrayMesh.new()
	if not arrays.is_empty():
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
		mesh.surface_set_material(0, view.family_material(family))
	return mesh

# ---------------------------------------------------------------- helpers

func _sync_params() -> void:
	for p in view.world.get_params():
		var r = _param_rows.get(p.key)
		if r != null and not view.has_queued_param(p.key):
			r.slider.set_value_no_signal(p.value)
			r.value.text = _fmt(p.value)

func _select(opt: OptionButton, text: String) -> void:
	for i in opt.item_count:
		if opt.get_item_text(i) == text:
			opt.select(i)

func _describe(changes: Dictionary) -> String:
	var parts: Array = []
	for k in changes:
		parts.append("%s %s %s" % [k, "×" if changes[k][0] == "*" else "=", _fmt(changes[k][1])])
	return ", ".join(parts)

func _describe_set(values: Dictionary) -> String:
	var parts: Array = []
	for k in values:
		parts.append("%s = %s" % [k, _fmt(values[k])])
	return ", ".join(parts)

static func _fmt(v) -> String:
	if v is float:
		return str(snappedf(v, 0.01)) if absf(v) < 1000.0 else str(roundi(v))
	return str(v)

func _label(text: String) -> Label:
	var l := Label.new()
	l.text = text
	return l

func _button(text: String, cb: Callable, tip: String) -> Button:
	var b := Button.new()
	b.text = text
	b.tooltip_text = tip
	b.pressed.connect(cb)
	return b

func _check(box: Container, text: String, on: bool, cb: Callable) -> CheckBox:
	var c := CheckBox.new()
	c.text = text
	c.button_pressed = on
	c.toggled.connect(cb)
	box.add_child(c)
	return c

func _slider_row(box: Container, text: String, lo: float, hi: float, step: float, value: float, cb: Callable) -> HSlider:
	var head := HBoxContainer.new()
	var l := _label(text)
	l.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	head.add_child(l)
	var v := _label(_fmt(value))
	head.add_child(v)
	box.add_child(head)
	var s := HSlider.new()
	s.min_value = lo
	s.max_value = hi
	s.step = step
	s.value = value
	s.value_changed.connect(func(x):
		v.text = _fmt(x)
		cb.call(x))
	box.add_child(s)
	return s
