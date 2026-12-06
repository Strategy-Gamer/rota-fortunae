extends SceneTree

## Captures the physical-world renderer. Loads a region (or the procedural continent), waits for
## generation and for every visible chunk, then saves one PNG per view. Needs a real window.
##
## godot --path project -s res://World/Tools/world_shots.gd -- out=C:/tmp/shots [region=olympus | procedural=7 climate=arid]
##     [size=1600x900] [views=overview,thessaloniki] [set=key:value,key:value] [scale=1] [hour=15]
##
## A view is name@lon/lat/mpp[/yaw/pitch] or one of the region's named views (RegionLoader.views).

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
	view.set_pixel_scale(int(args.get("scale", "1")))
	view.hour = float(args.get("hour", "14"))
	view.shadows = args.get("shadows", "1") == "1"
	view.outline_strength = float(args.get("outline", "1"))
	view.build_archetypes()
	var procedural := args.has("procedural")
	if procedural:
		view.load_procedural(int(args.procedural), args.get("climate", "mediterranean"))
	else:
		view.load_region(args.get("region", "olympus"))
	await WorldBenchmark.settle(view)
	if args.has("set"):
		for kv in args.set.split(","):
			var p: PackedStringArray = kv.split(":")
			view.world.set_param(p[0], float(p[1]))
		view.start_generate()
		await WorldBenchmark.settle(view)
	print("generated: ", view.last_timings, " total ", view.last_generate_ms, " ms")
	print("stats: ", view.world.stats())
	print("content hash: ", view.world.content_hash())
	var names: PackedStringArray = args.get("views", "overview").split(",")
	var named := RegionLoader.views(view.world, view.meta)
	for name in names:
		var label := name
		if name.contains("@"):
			var parts := name.split("@")
			label = parts[0]
			var spec: Array = Array(parts[1].split("/")).map(func(x): return float(x))
			var p := RegionLoader.lonlat_to_world(view.meta, spec[0], spec[1])
			spec[0] = p.x
			spec[1] = p.y
			_frame(spec)
		elif named.has(name):
			_frame(named[name])
		else:
			push_error("unknown view " + name)
			continue
		await WorldBenchmark.settle(view)
		var img := view.capture()
		var path := "%s/%s.png" % [out, label]
		img.save_png(path)
		print("saved ", path, " mpp ", view.mpp, " level ", view.symbol_level(), " ", view.render_stats())
	quit(0)

func _frame(spec: Array) -> void:
	view.frame(Vector2(spec[0], spec[1]), spec[2])
	if spec.size() > 3:
		view.yaw = spec[3]
	if spec.size() > 4:
		view.pitch = spec[4]
