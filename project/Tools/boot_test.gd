extends SceneTree

## Boots the real game scene headless, submits every command through Game.submit, and fails if one is
## missing a factory, its factory's payload differs from the fields the sim declares, or the host drops
## or refuses it for anything but the rules. Then checks the sim's invariants.
##
## godot --headless --path project -s res://Tools/boot_test.gd

const TIMEOUT_FRAMES := 600

var _game: Node
var _frames := 0
var _submitted := {}  # type_id -> cmd, for every command routed through the host
var _outcomes := {}  # type_id -> "" when it ran, or why the sim refused it
var _failures: Array[String] = []

func _initialize() -> void:
	_game = root.get_node("Game")
	change_scene_to_file(ProjectSettings.get_setting("application/run/main_scene"))

func _process(_delta: float) -> bool:
	_frames += 1
	if _frames > TIMEOUT_FRAMES:
		for type_id in _submitted:
			if not _outcomes.has(type_id):
				_failures.append("command %d was submitted but never ran or was refused" % type_id)
		return _finish()
	if _submitted.is_empty():
		if _game.world != null and _game.world.get_country_ids().size() > 0:
			_submit_all()
			if not _failures.is_empty():
				return _finish()
		return false
	if _outcomes.size() == _submitted.size():
		return _finish()
	return false

func _submit_all() -> void:
	var command: GDScript = load("res://Scripts/command.gd")  # loaded late: it names the Game autoload, which a -s script compiles before
	var world: SimWorld = _game.world
	var country: int = world.get_country_ids()[0]
	var location := -1
	for id in world.get_location_count():
		if world.get_location_owner(id) == country:
			location = id
			break

	var samples := {
		SimWorld.CMD_STEP_CLOCK: command.make_step_clock(),
		SimWorld.CMD_TOGGLE_PAUSE: command.make_toggle_pause(false),
		SimWorld.CMD_SET_GAME_SPEED: command.make_set_game_speed(2),
		SimWorld.CMD_ADD_DATE: command.make_add_date(0, 3),
		SimWorld.CMD_SET_DATE: command.make_set_date(world.get_year(), 10),
		SimWorld.CMD_SET_LOCATION_OWNER: command.make_set_location_owner(location, country),
		SimWorld.CMD_CONCEDE_FACTION: command.make_concede_faction(country, SimWorld.AIM_LAND_REFORM),
		SimWorld.CMD_INJECT_GRIEVANCE: command.make_inject_grievance(country, SimWorld.AIM_CHANGE_REGIME, 100),
	}
	var declared: Dictionary = world.describe_commands()
	for type_id in declared:
		if not samples.has(type_id):
			_failures.append("command %d has no sample here; add a Command factory and a sample" % type_id)
	for type_id in samples:
		var fields: Array = Array(declared.get(type_id, PackedStringArray()))
		var sent: Array = samples[type_id].payload.keys()
		fields.sort()
		sent.sort()
		if fields != sent:
			_failures.append("command %d: its factory sends %s, the sim declares %s" % [type_id, sent, fields])
	if not _failures.is_empty():
		return

	var session: Node = _game._session
	session.command_executed.connect(func(_tick: int, cmd: Dictionary) -> void: _outcomes[cmd.type_id] = "")
	session.command_rejected.connect(func(_tick: int, cmd: Dictionary, reason: String) -> void: _outcomes[cmd.type_id] = reason)
	for type_id in samples:
		if type_id == SimWorld.CMD_STEP_CLOCK:  # the session steps the clock itself, outside the host's queue
			var before := world.get_tick()
			_game.submit(samples[type_id])
			if world.get_tick() == before:
				_failures.append("CMD_STEP_CLOCK did not advance the tick")
			continue
		_submitted[type_id] = samples[type_id]
		_game.submit(samples[type_id])

func _finish() -> bool:
	for type_id in _outcomes:
		var reason: String = _outcomes[type_id]
		if reason == "rejected":
			print("command %d refused by the rules (allowed): %s" % [type_id, _submitted[type_id].payload])
		elif not reason.is_empty():
			_failures.append("command %d: %s" % [type_id, reason])
	if _game.world != null:
		var broken: String = _game.world.check_invariants()
		if not broken.is_empty():
			_failures.append("invariant: " + broken)
	for f in _failures:
		push_error(f)
	print("boot test: %s (%d commands ran or were refused, %d frames)" % ["PASS" if _failures.is_empty() else "FAIL", _outcomes.size(), _frames])
	quit(0 if _failures.is_empty() else 1)
	return true
