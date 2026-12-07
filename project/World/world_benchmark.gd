class_name WorldBenchmark
extends RefCounted

## Repeatable render benchmark for a WorldView. For each quality setting and view it waits until
## generation and every chunk have settled, then times frames with vsync off: once holding still,
## and once panning, so chunk streaming shows up in the spikes. Writes CSV and JSON. Used by the
## Studio and by Tools/world_bench.gd.

signal progress(text: String)

const SETTINGS := {
	"low": {"pixel_scale": 4, "shadows": false, "outline": 0.0},
	"medium": {"pixel_scale": 3, "shadows": true, "outline": 1.0},
	"high": {"pixel_scale": 2, "shadows": true, "outline": 1.0},
	"native": {"pixel_scale": 1, "shadows": true, "outline": 1.0},
}
const COLUMNS := ["setting", "view", "motion", "mpp", "level", "internal", "frames", "mean_ms", "p50_ms", "p95_ms", "p99_ms", "max_ms",
	"gpu_ms", "render_cpu_ms", "script_ms", "draw_calls", "shadow_draw_calls", "primitives", "vram_mb", "instances", "chunks",
	"chunk_builds", "chunk_build_ms_avg"]

var frames := 240

## Runs every setting over every view ({name: [x, z, mpp]}). Returns {rows, info, csv, json}.
func run(view: WorldView, views: Dictionary, settings: Array, out_dir: String) -> Dictionary:
	var tree := view.get_tree()
	var vsync := DisplayServer.window_get_vsync_mode()
	var max_fps := Engine.max_fps
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	var saved := [view.pixel_scale, view.shadows, view.outline_strength, view.target, view.mpp]
	var rows: Array = []
	for s in settings:
		var cfg: Dictionary = SETTINGS[s]
		view.set_pixel_scale(cfg.pixel_scale)
		view.shadows = cfg.shadows
		view.outline_strength = cfg.outline
		for name in views:
			var spec: Array = views[name]
			view.frame(Vector2(spec[0], spec[1]), spec[2])
			progress.emit("%s / %s: settling" % [s, name])
			await settle(view)
			progress.emit("%s / %s: still" % [s, name])
			rows.append(await _measure(view, tree, s, name, false))
			progress.emit("%s / %s: panning" % [s, name])
			rows.append(await _measure(view, tree, s, name, true))
	view.set_pixel_scale(saved[0])
	view.shadows = saved[1]
	view.outline_strength = saved[2]
	view.target = saved[3]
	view.mpp = saved[4]
	DisplayServer.window_set_vsync_mode(vsync)
	Engine.max_fps = max_fps
	var info := environment_info(view)
	var stamp := Time.get_datetime_string_from_system().replace(":", "-")
	DirAccess.make_dir_recursive_absolute(out_dir)
	var csv_path := "%s/bench_%s.csv" % [out_dir, stamp]
	var json_path := "%s/bench_%s.json" % [out_dir, stamp]
	var f := FileAccess.open(csv_path, FileAccess.WRITE)
	f.store_line(",".join(COLUMNS))
	for r in rows:
		f.store_line(",".join(COLUMNS.map(func(c): return str(r[c]))))
	f.close()
	f = FileAccess.open(json_path, FileAccess.WRITE)
	f.store_string(JSON.stringify({"info": info, "rows": rows}, "  "))
	f.close()
	return {"rows": rows, "info": info, "csv": csv_path, "json": json_path}

## Waits for the backend to finish and every chunk the view needs to be built and faded in.
static func settle(view: WorldView, timeout_ms := 60000) -> void:
	var tree := view.get_tree()
	for i in 4:
		await tree.process_frame
	while view.busy():
		await tree.process_frame
	var start := Time.get_ticks_msec()
	while Time.get_ticks_msec() - start < timeout_ms:
		await tree.process_frame
		if view.chunks.settled:
			break
	for i in 10:
		await tree.process_frame

func _measure(view: WorldView, tree: SceneTree, setting: String, name: String, panning: bool) -> Dictionary:
	var start_target := view.target
	for i in 20:
		await tree.process_frame
	var times := PackedFloat64Array()
	var gpu := 0.0
	var cpu := 0.0
	var script := 0.0
	var last := Time.get_ticks_usec()
	for i in frames:
		if panning:
			view.pan_screen(Vector2(2.0, 0.6))
		await tree.process_frame
		var now := Time.get_ticks_usec()
		times.append((now - last) / 1000.0)
		last = now
		var st := view.render_stats()
		gpu += st.gpu_ms
		cpu += st.cpu_ms
		script += st.script_ms
	var st := view.render_stats()
	view.target = start_target
	var sorted := times.duplicate()
	sorted.sort()
	var total := 0.0
	for t in times:
		total += t
	var n := times.size()
	return {
		"setting": setting, "view": name, "motion": "pan" if panning else "still",
		"mpp": snappedf(view.mpp, 0.01), "level": st.level, "internal": "%dx%d" % [st.internal.x, st.internal.y], "frames": n,
		"mean_ms": snappedf(total / n, 0.01), "p50_ms": snappedf(sorted[n / 2], 0.01),
		"p95_ms": snappedf(sorted[mini(n - 1, int(n * 0.95))], 0.01), "p99_ms": snappedf(sorted[mini(n - 1, int(n * 0.99))], 0.01),
		"max_ms": snappedf(sorted[n - 1], 0.01), "gpu_ms": snappedf(gpu / n, 0.01), "render_cpu_ms": snappedf(cpu / n, 0.01),
		"script_ms": snappedf(script / n, 0.01), "draw_calls": st.draw_calls, "shadow_draw_calls": st.shadow_draw_calls,
		"primitives": st.primitives, "vram_mb": snappedf(st.vram_mb, 0.1), "instances": st.instances_visible,
		"chunks": st.chunks_visible, "chunk_builds": st.chunk_builds, "chunk_build_ms_avg": snappedf(st.chunk_build_ms_avg, 0.01),
	}

## What a result depends on: hardware, driver, engine, build, window, world and its parameters.
static func environment_info(view: WorldView) -> Dictionary:
	var info := machine_info()
	info.merge({
		"window": view.get_viewport_rect().size,
		"world": view.meta.get("name", ""),
		"seed": view.world.get_seed(),
		"params": view.world.get_params().map(func(p): return [p.key, p.value]),
	})
	return info

## The machine, engine and build a result was measured on.
static func machine_info() -> Dictionary:
	var repo := ProjectSettings.globalize_path("res://")
	var commit := []
	OS.execute("git", ["-C", repo, "rev-parse", "--short", "HEAD"], commit)
	var changes := []
	OS.execute("git", ["-C", repo, "status", "--porcelain", "--untracked-files=no"], changes)
	return {
		"adapter": RenderingServer.get_video_adapter_name(),
		"vendor": RenderingServer.get_video_adapter_vendor(),
		"api": RenderingServer.get_video_adapter_api_version(),
		"cpu": OS.get_processor_name(),
		"cores": OS.get_processor_count(),
		"os": "%s %s" % [OS.get_name(), OS.get_version()],
		"engine": Engine.get_version_info().string,
		"debug_build": OS.is_debug_build(),
		"commit": ((commit[0] as String).strip_edges() if not commit.is_empty() else "")
			+ ("+uncommitted" if not changes.is_empty() and (changes[0] as String).strip_edges() != "" else ""),
		"time": Time.get_datetime_string_from_system(),
	}
