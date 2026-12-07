extends SceneTree

## Streaming benchmark of the planet from the command line (see PlanetBenchmark). Needs a real window.
##
## godot --path project -s res://World/Tools/planet_bench.gd -- out=C:/tmp/bench [size=1600x900] [scale=2]
##     [scenarios=dive,climb,travel,repeat,pan_fast,pan_far,dateline,change]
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
	view.set_pixel_scale(int(args.get("scale", "2")))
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
		print("%-16s %-22s %5d fr  mean %6.2f  p99 %6.2f  max %7.2f  hitch %3d  settle %6d  pages %4d (%7.0f ms)  chunks %4d (%7.0f ms)  tiles %4d  resident %4d  cache %5.0f MB" % [
			r.scenario, r.leg, r.frames, r.mean_ms, r.p99_ms, r.max_ms, r.hitches, r.settle_ms, r.pages_built, r.page_ms,
			r.chunks_built, r.chunk_ms, r.ribbons_built, r.pages_resident_max, r.page_cache_mb])
		print("%-16s %-22s backend: pages %4d (%7.0f ms)  towns %3d (%6.0f ms)  routes %3d (%6.0f ms)" % [
			r.scenario, r.leg, r.backend_pages, r.backend_page_ms, r.towns, r.town_ms, r.routes, r.route_ms])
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
