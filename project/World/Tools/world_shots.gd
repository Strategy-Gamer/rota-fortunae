extends SceneTree

## Captures the physical-world renderer. Loads a region (or the procedural continent), waits for
## generation and for every visible chunk, then saves one PNG per view. Needs a real window.
##
## godot --path project -s res://World/Tools/world_shots.gd -- out=C:/tmp/shots [region=olympus | procedural=7 climate=arid]
##     [size=1600x900] [views=overview,thessaloniki] [set=key:value,key:value] [scale=3] [hour=15]
##
## A view is name@lon/lat/mpp[/yaw/pitch] or one of the named views below (lon/lat, or fractions of
## the map for procedural worlds).

const VIEWS := {
	"overview": [0.5, 0.5, 0.0],
	"thessaloniki": [22.94, 40.63, 2.0],
	"thessaloniki_far": [22.94, 40.63, 8.0],
	"olympus": [22.36, 40.09, 14.0],
	"olympus_near": [22.45, 40.10, 4.0],
	"delta": [22.70, 40.55, 10.0],
	"veria": [22.20, 40.52, 1.5],
	"village": [22.53, 40.27, 1.0],
	"katerini": [22.50, 40.27, 3.0],
	"lakes": [23.25, 40.67, 24.0],
	"kassandra": [23.40, 40.05, 12.0],
	"plain": [22.55, 40.70, 5.0],
}

var view: WorldView
var args := {}

func _initialize() -> void:
	for a in OS.get_cmdline_user_args():
		var kv := a.split("=", true, 1)
		if kv.size() == 2:
			args[kv[0]] = kv[1]
	if args.has("size"):
		var d: PackedStringArray = args.size.split("x")
		root.mode = Window.MODE_WINDOWED
		root.size = Vector2i(d[0].to_int(), d[1].to_int())
	view = WorldView.new()
	view.set_anchors_preset(Control.PRESET_FULL_RECT)
	root.add_child(view)
	_run.call_deferred()

func _run() -> void:
	var out: String = args.get("out", "")
	if out == "":
		push_error("Pass out=<directory>")
		quit(1)
		return
	DirAccess.make_dir_recursive_absolute(out)
	view.set_pixel_scale(int(args.get("scale", "3")))
	view.hour = float(args.get("hour", "14"))
	view.shadows = args.get("shadows", "1") == "1"
	view.outline_strength = float(args.get("outline", "1"))
	view.build_archetypes()
	var procedural := args.has("procedural")
	if procedural:
		view.load_procedural(int(args.procedural), args.get("climate", "mediterranean"))
	else:
		view.load_region(args.get("region", "olympus"))
	await _settle()
	if args.has("set"):
		for kv in args.set.split(","):
			var p: PackedStringArray = kv.split(":")
			view.world.set_param(p[0], float(p[1]))
		view.start_generate()
		await _settle()
	print("generated: ", view.last_timings, " total ", view.last_generate_ms, " ms")
	print("stats: ", view.world.stats())
	var names: PackedStringArray = args.get("views", "overview").split(",")
	for name in names:
		var spec: Array
		var label := name
		if name.contains("@"):
			var parts := name.split("@")
			label = parts[0]
			spec = Array(parts[1].split("/")).map(func(x): return float(x))
		else:
			spec = VIEWS.get(name, [0.5, 0.5, 0.0])
		_frame(spec, procedural or name == "overview")
		await _settle()
		var img := view.capture()
		var path := "%s/%s.png" % [out, label]
		img.save_png(path)
		print("saved ", path, " mpp ", view.mpp, " level ", view.symbol_level(), " ", view.render_stats())
	quit(0)

func _frame(spec: Array, fractional: bool) -> void:
	var p: Vector2
	if fractional:
		p = Vector2(spec[0] * view.world.width_m(), spec[1] * view.world.depth_m())
	else:
		p = RegionLoader.lonlat_to_world(view.meta, spec[0], spec[1])
	view.target = p
	var mpp: float = spec[2]
	if mpp <= 0.0:
		mpp = view.world.width_m() / (view.size.x / view.pixel_scale) * 1.02
	view.mpp = mpp
	if spec.size() > 3:
		view.yaw = spec[3]
	if spec.size() > 4:
		view.pitch = spec[4]

func _settle() -> void:
	for i in 4:
		await process_frame
	while view.generating:
		await process_frame
	var start := Time.get_ticks_msec()
	while Time.get_ticks_msec() - start < 60000:
		await process_frame
		if view.chunks.settled:
			break
	for i in 10:
		await process_frame
