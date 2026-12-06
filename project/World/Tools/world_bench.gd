extends SceneTree

## Repeatable render benchmark from the command line (see WorldBenchmark). Needs a real window.
##
## godot --path project -s res://World/Tools/world_bench.gd -- out=C:/tmp/bench [region=olympus | procedural=7 climate=arid]
##     [size=1920x1080] [settings=low,medium,high,native] [views=overview,name@lon/lat/mpp,...] [frames=240]

var view: WorldView
var args := {}

func _initialize() -> void:
	for a in OS.get_cmdline_user_args():
		var kv := a.split("=", true, 1)
		if kv.size() == 2:
			args[kv[0]] = kv[1]
	var d: PackedStringArray = args.get("size", "1920x1080").split("x")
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
	view.build_archetypes()
	if args.has("procedural"):
		view.load_procedural(int(args.procedural), args.get("climate", "mediterranean"))
	else:
		view.load_region(args.get("region", "olympus"))
	await WorldBenchmark.settle(view)
	print("generated in ", view.last_generate_ms, " ms: ", view.last_timings)
	var all := RegionLoader.views(view.world, view.meta)
	var views := {}
	for name in args.get("views", ",".join(all.keys())).split(","):
		if name.contains("@"):
			var parts: PackedStringArray = name.split("@")
			var spec: Array = Array(parts[1].split("/")).map(func(x): return float(x))
			var p := RegionLoader.lonlat_to_world(view.meta, spec[0], spec[1])
			views[parts[0]] = [p.x, p.y, spec[2]]
		elif all.has(name):
			views[name] = all[name]
		else:
			push_error("unknown view " + name)
	var bench := WorldBenchmark.new()
	bench.frames = int(args.get("frames", "240"))
	bench.progress.connect(func(t): print(t))
	var settings: Array = Array(args.get("settings", "low,medium,high,native").split(","))
	var result: Dictionary = await bench.run(view, views, settings, out)
	print(result.info)
	for r in result.rows:
		print("%-7s %-17s %-5s lvl %d  mean %6.2f  p99 %6.2f  max %6.2f  gpu %5.2f  prims %8d  draws %4d" % [
			r.setting, r.view, r.motion, r.level, r.mean_ms, r.p99_ms, r.max_ms, r.gpu_ms, r.primitives, r.draw_calls])
	print("wrote ", result.csv, " and ", result.json)
	quit(0)
