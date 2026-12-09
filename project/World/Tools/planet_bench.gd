extends SceneTree

## Streaming benchmark of the planet from the command line (see PlanetBenchmark). Needs a real window.
##
## godot --path project -s res://World/Tools/planet_bench.gd -- out=C:/tmp/bench [size=1600x900] [scale=2]
##     [scenarios=europe,continents,zoom,unseen,revisit,terrain,change,dateline]

var args := {}

func _initialize() -> void:
	for a in OS.get_cmdline_user_args():
		var kv := a.split("=", true, 1)
		if kv.size() == 2:
			args[kv[0]] = kv[1]
	var d: PackedStringArray = args.get("size", "1600x900").split("x")
	root.mode = Window.MODE_WINDOWED
	root.size = Vector2i(d[0].to_int(), d[1].to_int())
	_run.call_deferred()

func _run() -> void:
	var out: String = args.get("out", "")
	if out == "":
		push_error("Pass out=<directory>")
		quit(1)
		return
	var view := PlanetView.new()
	view.set_anchors_preset(Control.PRESET_FULL_RECT)
	root.add_child(view)
	view.set_pixel_scale(int(args.get("scale", "1")))
	var err := view.load_planet()
	if err != "":
		push_error(err)
		quit(1)
		return
	print("loaded in ", view.load_ms, " ms: ", view.world.load_timings())
	var bench := PlanetBenchmark.new()
	bench.progress.connect(func(t): print(t))
	var names: Array = Array(args.get("scenarios", ",".join(PlanetBenchmark.SCENARIOS.keys())).split(","))
	var result: Dictionary = await bench.run(view, names, out)
	print(result.info)
	for r in result.rows:
		print("%-10s %-28s %5d fr %5.1fs  frame mean %5.2f p95 %5.2f p99 %5.2f max %6.2f  late %3d hitch %2d  gpu %5.2f/%5.2f  script %5.2f/%6.2f  cover %4.2f  latency %5d/%5d  settle %5d" % [
			r.scenario, r.leg, r.frames, r.seconds, r.mean_ms, r.p95_ms, r.p99_ms, r.max_ms, r.late, r.hitches, r.gpu_mean_ms, r.gpu_max_ms,
			r.script_mean_ms, r.script_max_ms, r.coverage, r.latency_mean_ms, r.latency_p95_ms, r.settle_ms])
		print("%-10s %-28s   main max: pages %5.2f chunks %5.2f ribbons %5.2f labels %5.2f upload %5.2f | built: pages %4d (%6.0f ms, %3d wasted) chunks %4d (%6.0f ms) tiles %4d (%5.0f ms) | pending %2d resident %4d vram %4.0f MB" % [
			r.scenario, r.leg, r.pages_max_ms, r.chunks_max_ms, r.ribbons_max_ms, r.labels_max_ms, r.upload_ms_max, r.pages_built, r.page_ms,
			r.pages_wasted, r.chunks_built, r.chunk_ms, r.ribbons_built, r.ribbon_ms, r.pending_max, r.pages_resident_max, r.vram_mb])
	print("wrote ", result.csv, " and ", result.json)
	quit(0)
