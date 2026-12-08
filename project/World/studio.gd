extends Control

## Rota World Studio: the physical-world renderer on its real backend. The world is either the
## sim's whole map, streamed around the camera (PlanetView), or one region generated whole
## (WorldView). Every backend parameter is live, grouped by studio. Scenarios and a secular-cycle
## timeline stand in for the simulation. Also here: A/B comparison, the "why" inspector, debug
## layers and streaming diagnostics, archetype previews, lighting, screenshots and benchmarks.
##
## godot --path project res://World/studio.tscn

const PRESET_DIR := "user://world_studio/presets"
const SHOT_DIR := "user://world_studio/shots"
const BENCH_DIR := "user://world_studio/benchmarks"
const PLANET := "Rota world"
const STUDIOS := ["Terrain", "Vegetation", "Agriculture", "Settlement", "Infrastructure", "Simulation"]
const STAGES := ["terrain", "ecology", "locations", "settlements", "network", "layouts", "land use", "objects", "nothing (render only)"]
const LOCATION_FIELDS := ["agriculture", "forestry", "infrastructure", "industry", "wealth"]
# [button, metres per pixel]; 0 fits the map
const ZOOMS := [["Whole map", 0.0], ["Continent", 8000.0], ["Country", 2500.0], ["Region", 1000.0], ["Province", 400.0], ["Closest", PlanetView.PLANET_MIN_MPP]]
const GRAPH_FRAMES := 300        # frames the frame-time graph shows
const GRAPH_MAX_MS := 40.0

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
# the planet
var _stage: Control
var _planet_diag: Label
var _graph: Control
var _graph_ms := PackedFloat32Array()
var _graph_at := 0
var _change_label: Label
var _goto: LineEdit
var _goto_list: ItemList
var _location_names: PackedStringArray = []
var _base_state := {}           # location -> its mock state before the Studio first changed it
var _preset_params := {}

func _ready() -> void:
	set_anchors_preset(Control.PRESET_FULL_RECT)
	var root := VBoxContainer.new()
	root.set_anchors_preset(Control.PRESET_FULL_RECT)
	add_child(root)
	root.add_child(_build_top_bar())
	var split := HSplitContainer.new()
	split.size_flags_vertical = Control.SIZE_EXPAND_FILL
	root.add_child(split)
	_stage = Control.new()
	_stage.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_stage.clip_contents = true
	split.add_child(_stage)
	_stage.add_child(_build_compare())
	split.add_child(_build_side())
	_status = Label.new()
	_status.text = "Loading…"
	root.add_child(_status)
	_refresh_presets()
	_load_source()

func _planet() -> PlanetView:
	return view as PlanetView

## Replaces the view with a fresh one for the kind of world chosen, and rebuilds the tabs around it.
func _make_view(planet: bool) -> void:
	if view != null:
		_stage.remove_child(view)
		view.queue_free()
	view = PlanetView.new() if planet else WorldView.new()
	view.set_anchors_preset(Control.PRESET_FULL_RECT)
	_stage.add_child(view)
	_stage.move_child(view, 0)
	view.generation_finished.connect(_on_generated)
	view.inspected.connect(_on_inspected)
	if planet:
		_planet().change_settled.connect(_on_change_settled)
	else:
		view.build_archetypes()
	for c in _tabs().get_children():
		_tabs().remove_child(c)
		c.queue_free()
	_param_rows.clear()
	_loc_controls.clear()
	_bench_settings.clear()
	_asset_nodes.clear()
	_base_state.clear()
	_location_names = []
	_build_param_tabs()

# ---------------------------------------------------------------- layout

func _build_top_bar() -> Control:
	var bar := HBoxContainer.new()
	_source = OptionButton.new()
	_source.add_item(PLANET)
	for r in RegionLoader.region_names():
		_source.add_item(r)
	_source.add_item("procedural")
	_source.tooltip_text = "The sim's whole map, streamed; a real region (measured heights); or the procedural continent"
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
	if _planet():
		_build_planet(_tab("Planet"))
	for studio in STUDIOS:
		var box := _tab(studio)
		if studio == "Simulation":
			_build_simulation(box)
			if by_studio.has(studio):
				box.add_child(HSeparator.new())
				box.add_child(_label("Mock simulation (all locations)"))
		for p in by_studio.get(studio, []):
			_param_row(box, p)
		if by_studio.has(studio):
			box.add_child(_button("Reset %s" % studio, func(): _reset_studio(studio), "Back to the backend's defaults"))
	_build_lighting(_tab("Lighting"))
	_build_debug(_tab("Debug"))
	if not _planet():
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
	if p.has("stage"):
		title.tooltip_text = "%s\nChanging it reruns the backend from: %s" % [p.key, STAGES[clampi(p.stage, 0, STAGES.size() - 1)]]
	else:
		title.tooltip_text = "%s\nChanging it remakes every page, chunk and ribbon tile as the view comes to need them" % p.key
	title.mouse_filter = Control.MOUSE_FILTER_PASS
	head.add_child(title)
	var value := _label("")
	head.add_child(value)
	box.add_child(head)
	var row := HBoxContainer.new()
	var low := _label(p.get("low", ""))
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
	var high := _label(p.get("high", ""))
	high.add_theme_font_size_override("font_size", 11)
	high.custom_minimum_size.x = 70
	high.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	row.add_child(high)
	box.add_child(row)
	value.text = _fmt(p.value)
	_param_rows[key] = {"slider": s, "value": value, "def": p.default, "studio": p.studio}

func _build_simulation(box: VBoxContainer) -> void:
	var planet := _planet()
	if planet:
		_slider_row(box, "Era (whole world)", 0.0, 5.0, 0.1, view.world.get_era(), func(v): planet.set_era(v))
		_slider_row(box, "Season", 0.0, 1.0, 0.01, planet.season, func(v): planet.season = v)
		box.add_child(HSeparator.new())
	box.add_child(_label("Scenarios" + (" (on the picked location; era and season everywhere)" if planet else "")))
	var grid := GridContainer.new()
	grid.columns = 2
	for sc in SCENARIOS:
		var b := _button(sc[0], func(): _apply_changes(sc[1]), _describe(sc[1]))
		b.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		grid.add_child(b)
	box.add_child(grid)
	box.add_child(HSeparator.new())
	box.add_child(_label("Rise and fall: one secular cycle" + (" (on the picked location)" if planet else "")))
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
	for field in LOCATION_FIELDS:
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
	if planet:
		actions.add_child(_button("Reset this location", _reset_location, "Back to its mock state"))
	else:
		actions.add_child(_button("Clear overrides", func(): view.queue_world_change(view.world.clear_location_overrides), "Back to the mock state everywhere"))
	_loc_box.add_child(actions)

func _build_planet(box: VBoxContainer) -> void:
	box.add_child(_label("Go to a location"))
	_goto = LineEdit.new()
	_goto.placeholder_text = "name, e.g. Innsbruck"
	_goto.text_changed.connect(_filter_locations)
	_goto.text_submitted.connect(func(t): _go_to(t))
	box.add_child(_goto)
	_goto_list = ItemList.new()
	_goto_list.custom_minimum_size.y = 110
	_goto_list.item_activated.connect(func(i): _go_to(_goto_list.get_item_text(i)))
	_goto_list.item_selected.connect(func(i): _go_to(_goto_list.get_item_text(i)))
	box.add_child(_goto_list)
	var zooms := HFlowContainer.new()
	for z in ZOOMS:
		zooms.add_child(_button(z[0], func(): _zoom_to(z[1]), "%s m/px" % _fmt(z[1]) if z[1] > 0.0 else "Fit the whole map"))
	box.add_child(zooms)
	var help := _label("Right-drag or WASD pans, the wheel zooms, Q/E turn, R/F tilt. Left-click inspects and picks a location.")
	help.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	help.add_theme_font_size_override("font_size", 11)
	box.add_child(help)
	box.add_child(HSeparator.new())
	box.add_child(_label("Map style"))
	_slider_row(box, "Forest shade", 0.6, 1.2, 0.01, 0.9, func(v): view.set_uniform("rf_canopy_shade", v))
	_slider_row(box, "Forest mottle", 0.0, 0.2, 0.005, 0.06, func(v): view.set_uniform("rf_canopy_mottle", v))
	box.add_child(HSeparator.new())
	box.add_child(_label("Streaming"))
	_planet_diag = _label("")
	_planet_diag.add_theme_font_size_override("font_size", 12)
	box.add_child(_planet_diag)
	box.add_child(HSeparator.new())
	box.add_child(_label("Last change"))
	_change_label = _label("Change a location (Simulation tab) to see what it costs.")
	_change_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_change_label.add_theme_font_size_override("font_size", 12)
	box.add_child(_change_label)
	box.add_child(_button("Regenerate everything", func(): _planet().regenerate_all(),
		"Throws away every page, chunk and ribbon tile and remakes what the view needs: the cost a change without a known reach would have"))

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
	var planet := _planet()
	if planet:
		box.add_child(_label("Ground pages over the terrain"))
		var pages := OptionButton.new()
		for item in ["none", "page level (tint)", "page level and page borders"]:
			pages.add_item(item)
		pages.tooltip_text = "Each tint is one page level: where a finer page is still missing, the coarser one under it shows through"
		pages.item_selected.connect(func(i): planet.vt_debug = i)
		box.add_child(pages)
		var dirty := _check(box, "Changed areas (the last %d changes)" % PlanetView.DIRTY_KEPT, planet.show_dirty, func(on): planet.show_dirty = on)
		dirty.tooltip_text = "Red: everything there was remade. Amber: only roads and towns, where a neighbour's road changed class"
	else:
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
	_check(box, "Objects (buildings, props)", view.show_objects, func(on): view.show_objects = on)
	if not planet:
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
	_graph = Control.new()
	_graph.custom_minimum_size.y = 90
	_graph.tooltip_text = "Frame times, newest on the right. Lines at 16.7 ms (60 Hz) and 33.3 ms (a hitch)"
	_graph.draw.connect(_draw_graph)
	box.add_child(_graph)
	_perf = _label("")
	_perf.add_theme_font_size_override("font_size", 12)
	box.add_child(_perf)
	box.add_child(HSeparator.new())
	if _planet():
		box.add_child(_label("Benchmark: camera paths at a steady speed, vsync off"))
		var flow := HFlowContainer.new()
		for s in PlanetBenchmark.SCENARIOS:
			var c := CheckBox.new()
			c.text = s
			c.button_pressed = s in ["europe", "zoom"]
			c.tooltip_text = PlanetBenchmark.SCENARIOS[s]
			flow.add_child(c)
			_bench_settings[s] = c
		box.add_child(flow)
		_bench_button = _button("Run benchmark", _run_benchmark, "Writes CSV and JSON to " + BENCH_DIR)
		box.add_child(_bench_button)
		_bench_result = _label("")
		_bench_result.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		_bench_result.add_theme_font_size_override("font_size", 12)
		box.add_child(_bench_result)
		return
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
	var source := _source.get_item_text(_source.selected)
	var planet := source == PLANET
	if planet or view == null or _planet():
		_make_view(planet)
	_loc_box.visible = false
	_climate.disabled = planet
	_seed.editable = not planet
	var climate := _climate.get_item_text(_climate.selected)
	var seed := int(_seed.value)
	_status.text = "Loading %s…" % source
	if planet:
		# two frames, so the status shows before the load blocks
		await get_tree().process_frame
		await get_tree().process_frame
		var err := _planet().load_planet()
		if err != "":
			_status.text = err
			return
		_apply_preset_params()
		_status.text = "%s · %d locations · loaded in %d ms: %s" % [PLANET, view.world.location_count(), _planet().load_ms, view.world.load_timings()]
		return
	_apply_preset_params()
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
	if _planet():
		_apply_planet_changes(changes)
		return
	for key in changes:
		var op: Array = changes[key]
		var s: HSlider = _param_rows[key].slider
		s.value = s.value * op[1] if op[0] == "*" else op[1]

## On the planet a scenario changes the picked location; era and season are the world's.
func _apply_planet_changes(changes: Dictionary) -> void:
	if changes.has("era"):
		_planet().set_era(changes.era[1])
	if changes.has("season"):
		_planet().season = changes.season[1]
	var keys := changes.keys().filter(func(k): return k == "population" or k in LOCATION_FIELDS)
	if keys.is_empty():
		return
	if _location < 0:
		_status.text = "Pick a location on the map first"
		return
	var st: Dictionary = view.world.location_state(_location)
	for key in keys:
		var op: Array = changes[key]
		var v: float = st[key] * op[1] if op[0] == "*" else op[1]
		st[key] = roundf(v) if key == "population" else clampf(v, 0.0, 1.0)
	_set_planet_location(st)

func _history_step(i: int) -> void:
	_history_index = i
	var phase: Dictionary = HISTORY[i][1]
	if _planet():
		if _location < 0:
			_history_playing = false
			_history_button.text = "▶ Play the cycle"
			_status.text = "Pick a location on the map first"
			return
		var base: Dictionary = _base_state.get(_location, view.world.location_state(_location))
		var st := {}
		for key in phase:
			st[key] = roundf(base[key] * phase[key]) if key == "population" else clampf(base[key] * phase[key], 0.0, 1.0)
		_set_planet_location(st)
		_status.text = "Phase: %s — regenerating %s…" % [HISTORY[i][0], _location_name(_location)]
		return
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
	if _planet():
		_set_planet_location(values)
		return
	var loc := _location
	view.queue_world_change(func(): view.world.set_location_override(loc, values))
	_status.text = "Location #%d overridden — regenerating its area…" % _location

func _reset_location() -> void:
	if _location >= 0 and _base_state.has(_location):
		_history_index = -1
		_set_planet_location(_base_state[_location])

func _set_planet_location(values: Dictionary) -> void:
	if not _base_state.has(_location):
		_base_state[_location] = view.world.location_state(_location)
	var area := 0.0
	for r in _planet().set_location_state(_location, values):
		area += r.get_area()
	_status.text = "%s changed — regenerating what its %.0f km² reach…" % [_location_name(_location), area * 1e-6]
	_show_location()

func _location_name(id: int) -> String:
	return view.world.location_info(id).name if _planet() else "Location #%d" % id

func _go_to(text: String) -> void:
	var name := text.strip_edges()
	var mpp := _planet().mpp
	if not _planet().frame_location(name, mpp if mpp <= 400.0 else 200.0):
		_status.text = "No location called \"%s\"" % name
		return
	_location = view.world.find_location(name)
	_show_location()
	_status.text = "%s · %s" % [name, _describe_location(_location)]

func _zoom_to(mpp: float) -> void:
	var c := _planet().world_centre()
	_planet().frame_world(c.x, c.y, mpp)

func _filter_locations(text: String) -> void:
	if _location_names.is_empty():
		for i in view.world.location_count():
			_location_names.append(view.world.location_info(i).name)
	_goto_list.clear()
	var q := text.strip_edges().to_lower()
	if q.length() < 2:
		return
	for n in _location_names:
		if n.to_lower().contains(q):
			_goto_list.add_item(n)
			if _goto_list.item_count >= 40:
				break

func _describe_location(id: int) -> String:
	var i: Dictionary = view.world.location_info(id)
	return "%s · %s, %s, %s · %.0f km² · %.1f°, %.1f°" % ["land" if i.land else "sea", i.climate, i.vegetation, i.topography, i.land_km2, i.lat, i.lon]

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
	_preset_params = data.params
	_load_source()

## Queues the parameters of the preset being loaded on the view it loaded into.
func _apply_preset_params() -> void:
	for key in _preset_params:
		view.queue_param(key, _preset_params[key])
	_preset_params = {}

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
	if _planet():
		var pb := PlanetBenchmark.new()
		pb.progress.connect(func(t): _status.text = "Benchmark: " + t)
		var res: Dictionary = await pb.run(_planet(), settings, BENCH_DIR)
		var out: Array = []
		for r in res.rows:
			out.append("%s / %s: mean %.1f ms, p99 %.1f, max %.1f, %d hitches · settle %d ms · %d pages, %d chunks, %d tiles" % [
				r.scenario, r.leg, r.mean_ms, r.p99_ms, r.max_ms, r.hitches, r.settle_ms, r.pages_built, r.chunks_built, r.ribbons_built])
		_bench_result.text = "\n".join(out) + "\n\n" + ProjectSettings.globalize_path(res.csv)
		_status.text = "Benchmark written to " + ProjectSettings.globalize_path(res.csv)
		_bench_button.disabled = false
		return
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

func _on_change_settled(c: Dictionary) -> void:
	var pct := func(a: int, b: int) -> String: return "%.0f%%" % (100.0 * a / b) if b > 0 else "-"
	_change_label.text = "\n".join([
		"%s: changed %.3f%% of the map" % [c.what, c.map_share * 100.0],
		"drawn in %.0f ms" % c.settle_ms,
		"pages remade %d (%.0f ms of work), %s of the %d the view wants" % [c.pages_built, c.page_ms, pct.call(c.pages_built, c.view_pages), c.view_pages],
		"chunks remade %d (%.0f ms), %s of %d" % [c.chunks_built, c.chunk_ms, pct.call(c.chunks_built, c.view_chunks), c.view_chunks],
		"ribbon tiles remade %d (%.0f ms), %s of %d" % [c.ribbons_built, c.ribbon_ms, pct.call(c.ribbons_built, c.view_ribbons), c.view_ribbons],
		"cached content marked stale: %d pages, %d chunks, %d tiles" % [c.pages_reached, c.chunks_reached, c.ribbons_reached],
	])
	_status.text = "%s drawn in %.0f ms: %d pages, %d chunks and %d ribbon tiles remade" % [c.what, c.settle_ms, c.pages_built, c.chunks_built, c.ribbons_built]
	if _history_index >= 0:
		_status.text = "Phase: %s · " % HISTORY[_history_index][0] + _status.text
	if _history_playing:
		await get_tree().create_timer(HISTORY_HOLD_S).timeout
		if _history_playing:
			_history_step((_history_index + 1) % HISTORY.size())

func _show_location() -> void:
	if _location < 0:
		_loc_title.text = "Location: none here"
		_loc_box.visible = false
		return
	var st: Dictionary = view.world.location_state(_location)
	_loc_title.text = "%s (%d people)" % [_location_name(_location), st.population]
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
	if _graph_ms.size() != GRAPH_FRAMES:
		_graph_ms.resize(GRAPH_FRAMES)
	_graph_ms[_graph_at] = delta * 1000.0
	_graph_at = (_graph_at + 1) % GRAPH_FRAMES
	if _graph != null and _graph.is_visible_in_tree():
		_graph.queue_redraw()
	_perf_timer -= delta
	if _perf_timer > 0.0 or view == null or (_planet() and not _planet().loaded):
		return
	_perf_timer = 0.25
	if _planet() and _planet_diag != null and _planet_diag.is_visible_in_tree():
		_planet_diag.text = "\n".join(_streaming_lines(view.render_stats()))
	if _perf == null or not _perf.is_visible_in_tree():
		return
	var st := view.render_stats()
	if _planet():
		var recent := _graph_ms.duplicate()
		recent.sort()
		_perf.text = "\n".join([
			"%d fps · frame %.2f ms · view script %.2f ms" % [Engine.get_frames_per_second(), 1000.0 / maxf(Engine.get_frames_per_second(), 1), st.script_ms],
			"last %d frames: p95 %.1f ms · worst %.1f ms" % [GRAPH_FRAMES, recent[int(GRAPH_FRAMES * 0.95)], recent[GRAPH_FRAMES - 1]],
			"GPU %.2f ms · render CPU %.2f ms (view only)" % [st.gpu_ms, st.cpu_ms],
			"draw calls %d (+%d shadow) · primitives %d" % [st.draw_calls, st.shadow_draw_calls, st.primitives],
			"VRAM %.0f MB (textures %.0f, buffers %.0f)" % [st.vram_mb, st.texture_mb, st.buffer_mb],
			"internal %dx%d · %.2f m/px" % [st.internal.x, st.internal.y, st.mpp],
			"%d CPU threads; streaming may use %.0f%% of them (low_priority_thread_ratio)" % [OS.get_processor_count(),
				100.0 * ProjectSettings.get_setting("threading/worker_pool/low_priority_thread_ratio", 0.3)], ""] + _streaming_lines(st))
		return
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

## Recent frame times as bars against the 60 Hz and hitch lines.
func _draw_graph() -> void:
	var w := _graph.size.x
	var h := _graph.size.y
	_graph.draw_rect(Rect2(Vector2(), _graph.size), Color(0.08, 0.08, 0.1))
	var bw := w / GRAPH_FRAMES
	for i in GRAPH_FRAMES:
		var ms: float = _graph_ms[(_graph_at + i) % GRAPH_FRAMES]
		var bh := minf(ms / GRAPH_MAX_MS, 1.0) * h
		var c := Color(0.4, 0.8, 0.45) if ms <= 16.7 else (Color(0.95, 0.75, 0.2) if ms <= 33.3 else Color(0.95, 0.3, 0.25))
		_graph.draw_rect(Rect2(i * bw, h - bh, maxf(bw, 1.0), bh), c)
	for ms: float in [16.7, 33.3]:
		var y := h - ms / GRAPH_MAX_MS * h
		_graph.draw_line(Vector2(0, y), Vector2(w, y), Color(1, 1, 1, 0.35))

# ---------------------------------------------------------------- assets

func _show_asset() -> void:
	var sel := _asset_list.get_selected_items()
	if sel.is_empty():
		return
	var a: int = sel[0]
	var info: Dictionary = view.world.archetype_info(a)
	var mesh := _asset_mesh(a, info.family)
	var fp: float = info.footprint
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.use_custom_data = true
	mm.mesh = mesh
	mm.instance_count = 1
	mm.buffer = view.world.archetype_sample(a)
	var node: MultiMeshInstance3D = _asset_nodes[0]
	node.multimesh = mm
	node.rotation_degrees.y = _asset_yaw
	var tris: int = mesh.get_faces().size() / 3 if mesh.get_surface_count() > 0 else 0
	var cam: Camera3D = _asset_viewport.get_node("Camera")
	cam.size = fp * 2.0
	var pitch := deg_to_rad(52.0)
	cam.position = Vector3(0, sin(pitch), cos(pitch)) * fp * 20.0 + Vector3(0, fp * 0.4, 0)
	cam.look_at(Vector3(0, fp * 0.4, 0))
	cam.far = fp * 60.0
	_asset_info.text = "%s · %s · footprint %.1f m · shadow %s · %d triangles" % [
		info.name, ["building", "smoke", "prop"][clampi(info.family, 0, 2)], fp, "yes" if info.casts_shadow else "no", tris]

func _asset_mesh(a: int, family: int) -> ArrayMesh:
	var arrays: Array = view.world.archetype_arrays(a, _asset_seed)
	var mesh := ArrayMesh.new()
	if not arrays.is_empty():
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
		mesh.surface_set_material(0, view.family_material(family))
	return mesh

# ---------------------------------------------------------------- helpers

## What the planet streams around the view, what it keeps cached, and the memory both take.
func _streaming_lines(st: Dictionary) -> Array:
	var b: Dictionary = view.world.stats()
	var levels: PackedInt32Array = st.pages_by_level
	var per_level: Array = []
	for l in levels.size():
		if levels[l] > 0:
			per_level.append("L%d %d" % [l, levels[l]])
	return [
		"symbol level %d · page level %d · %.2f m/px" % [st.level, st.vt_level, st.mpp],
		"origin %.0f, %.0f km · rebased %d times" % [st.origin.x / 1000.0, st.origin.y / 1000.0, st.rebases],
		"pages wanted %d · missing %d · in flight %d · stale %d" % [st.pages_needed, st.pages_missing, st.pages_pending, st.pages_stale],
		"detail latency, last %d pages: mean %.0f ms · worst %.0f ms" % [st.page_latency_n, st.page_latency_mean_ms, st.page_latency_max_ms],
		"resident %d of %d layers: %s" % [st.pages_resident, PlanetPages.LAYERS, " ".join(per_level)],
		"uploads %d (%.2f ms avg) · evictions %d · %.1f ms per page made" % [st.page_uploads, st.page_upload_ms_avg, st.page_evictions, st.page_generate_ms_avg],
		"backend page cache %d of %d (%.0f MB) · %d hits, %d made, %d waited on" % [b.page_cache, b.page_cache_capacity, b.page_cache_mb, b.page_hits, b.pages_generated, b.page_waits],
		"ground cache %d pages (%.0f MB) · %d hits" % [b.ground_cache, b.ground_cache_mb, b.ground_hits],
		"routes %d cached · rivers %d cached" % [b.route_cache, b.river_cache],
		"chunks %d cached, %d visible, %d pending · %d instances · %.1f ms per build" % [st.chunks, st.chunks_visible, st.chunks_pending, st.instances_visible, st.chunk_build_ms_avg],
		"ribbon tiles %d cached, %d visible, %d pending · %.1f ms per build" % [st.ribbon_tiles, st.ribbon_tiles_visible, st.ribbons_pending, st.ribbon_build_ms_avg],
		"labels drawn %d of %d known" % [st.labels_drawn, st.labels_known],
		"memory: ground pages %.0f MB VRAM · map data %.0f MB · page and ground caches %.0f MB · Godot heap %.0f MB" % [
			st.vt_mb, b.macro_mb, b.page_cache_mb + b.ground_cache_mb, OS.get_static_memory_usage() / 1048576.0],
	]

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
