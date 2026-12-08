extends SceneTree

## Streaming benchmark of the planet from the command line (see PlanetBenchmark). Needs a real window.
##
## godot --path project -s res://World/Tools/planet_bench.gd -- out=C:/tmp/bench [size=1600x900] [scale=2]
##     [scenarios=europe,continents,zoom,unseen,revisit,terrain,change,dateline]
##
## With region=<name> it measures the region renderer instead: loading the region, then changing the
## people of the location around its largest town, which is what the planet's "change" scenario does.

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
	if args.has("region"):
		await _region(args.region)
		quit(0)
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
		print("%-10s %-28s   main max: pages %5.2f chunks %5.2f ribbons %5.2f labels %5.2f upload %5.2f | built: pages %4d (%6.0f ms, %3d wasted) chunks %4d (%6.0f ms) tiles %4d (%5.0f ms) towns %3d (%5.0f ms) | pending %2d resident %4d vram %4.0f MB" % [
			r.scenario, r.leg, r.pages_max_ms, r.chunks_max_ms, r.ribbons_max_ms, r.labels_max_ms, r.upload_ms_max, r.pages_built, r.page_ms,
			r.pages_wasted, r.chunks_built, r.chunk_ms, r.ribbons_built, r.ribbon_ms, r.towns, r.town_ms, r.pending_max, r.pages_resident_max, r.vram_mb])
	print("wrote ", result.csv, " and ", result.json)
	quit(0)

## The region renderer: load, then one location's people x3 and back, as in the planet's change scenario.
func _region(name: String) -> void:
	var view := WorldView.new()
	view.set_anchors_preset(Control.PRESET_FULL_RECT)
	root.add_child(view)
	view.set_pixel_scale(int(args.get("scale", "2")))
	view.build_archetypes()
	var t := Time.get_ticks_msec()
	view.load_region(name)
	await WorldBenchmark.settle(view)
	print("region %s: generated in %d ms, drawn after %d ms: %s" % [name, view.last_generate_ms, Time.get_ticks_msec() - t, view.last_timings])
	var c := Vector2()
	var biggest := 0.0
	for st: Dictionary in view.world.settlements():
		if st.population > biggest:
			biggest = st.population
			c = Vector2(st.x, st.z)
	var loc: int = view.world.location_at(c.x, c.y)
	var before: Dictionary = view.world.location_state(loc)
	for mpp in [120.0, 24.0, 6.0]:
		view.frame(c, mpp)
		await WorldBenchmark.settle(view)
		var more := before.duplicate()
		more.population = before.population * 3.0
		for step in [["people x3", more], ["people back", before]]:
			var b0 := view.chunks.builds
			var ms0 := view.chunks.build_ms_total
			var values: Dictionary = step[1]
			var t0 := Time.get_ticks_usec()
			view.queue_world_change(func(): view.world.set_location_override(loc, values))
			var times := PackedFloat64Array()
			var last := t0
			var calm := 0
			while calm < 3:
				await process_frame
				var now := Time.get_ticks_usec()
				times.append((now - last) / 1000.0)
				last = now
				calm = calm + 1 if not view.busy() and view.chunks.settled else 0
			times.sort()
			var rects: Array = view.world.dirty_rects()
			var area := 0.0
			for r in rects:
				area += (r as Rect2).get_area()
			print("region @%s m/px %s: drawn in %.0f ms, generation %d ms %s, region share rebuilt %.1f%%, chunks %d (%.0f ms), frames %d max %.1f ms" % [
				mpp, step[0], (Time.get_ticks_usec() - t0) / 1000.0, view.last_generate_ms, view.last_timings,
				100.0 * area / (view.world.width_m() * view.world.depth_m()), view.chunks.builds - b0, view.chunks.build_ms_total - ms0,
				times.size(), times[times.size() - 1]])
