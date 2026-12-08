extends SceneTree

## Captures the planet renderer along a camera path. Each view waits until every page, chunk and
## ribbon tile it wants is on screen, then saves a PNG and prints how long that took. Needs a real window.
##
## godot --path project -s res://World/Tools/planet_shots.gd -- out=C:/tmp/shots [size=1600x900]
##     [views=world@0,Innsbruck@600,Innsbruck@100] [scale=1] [hour=14] [debug=0|1|2] [overlay=0|1]
##     [season=0.45] [set=field_tone:0.6,forest_cover:1.2]
##
## overlay=1 saves the window instead of the 3D view, with the labels drawn over it.
##
## A view is Location@mpp[/yaw/pitch], with Location a name from the sim's map; world@0 fits the map.

var view: PlanetView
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
	view = PlanetView.new()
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
	view.vt_debug = int(args.get("debug", "0"))
	var err := view.load_planet()
	if err != "":
		push_error(err)
		quit(1)
		return
	print("loaded in ", view.load_ms, " ms: ", view.world.load_timings())
	for kv: String in args.get("set", "").split(",", false):
		var pair := kv.split(":")
		if not view.world.set_param(pair[0], pair[1].to_float()):
			push_error("no parameter " + pair[0])
	if args.has("season"):
		view.season = float(args.season)
	for spec: String in args.get("views", "world@0").split(","):
		var parts := spec.split("@")
		var nums: Array = Array(parts[1].split("/")).map(func(x): return float(x))
		if parts[0] == "world":
			view.frame_world(view.world.width_m() * 0.5, view.world.depth_m() * 0.5, nums[0])
		elif not view.frame_location(parts[0], nums[0]):
			push_error("no location " + parts[0])
			continue
		if nums.size() > 1:
			view.yaw = nums[1]
		if nums.size() > 2:
			view.pitch = nums[2]
		var ms := await settle(view)
		var path := "%s/%s_%s.png" % [out, parts[0], parts[1].replace("/", "_")]
		if args.get("overlay", "0") == "1":
			await create_timer(PlanetView.LABEL_FADE_S + PlanetView.LABEL_SECONDS).timeout
			await process_frame
			root.get_texture().get_image().save_png(path)
		else:
			view.capture().save_png(path)
		print("saved %s settled in %.0f ms %s" % [path, ms, view.render_stats()])
	print("backend: ", view.world.stats())
	quit(0)

## Waits until the view has everything it wants on screen (or 60 s); returns how long that took.
static func settle(v: PlanetView) -> float:
	var t := Time.get_ticks_msec()
	var calm := 0
	while calm < 3 and Time.get_ticks_msec() - t < 60000:
		await v.get_tree().process_frame
		calm = calm + 1 if v.settled() else 0
	return Time.get_ticks_msec() - t
