extends SceneTree

# Compiles every project script, so a dead reference fails here rather than when its scene first loads.
# Run headless: -s res://Tools/parse_check.gd. Prints "parse check: PASS" or names each script that failed.

# Warnings the project has no instances of, made errors here only, so the editor still runs a draft with one.
# The typed-code warnings (untyped_declaration, unsafe_*) have too many instances to join yet.
const STRICT := [
	"unused_variable", "unused_local_constant", "unused_private_class_variable", "shadowed_variable",
	"unreachable_code", "standalone_expression", "narrowing_conversion", "incompatible_ternary",
	"static_called_on_instance", "redundant_await", "unassigned_variable", "unassigned_variable_op_assign",
	"confusable_local_usage", "int_as_enum_without_cast", "enum_variable_without_default",
	"get_node_default_without_onready",
]
const ERROR_LEVEL := 2


func _process(_delta: float) -> bool:
	ProjectSettings.set_setting("debug/gdscript/warnings/enable", true)
	for warning in STRICT:
		ProjectSettings.set_setting("debug/gdscript/warnings/" + warning, ERROR_LEVEL)
	var failed: Array[String] = []
	var checked := 0
	for path in _scripts("res://"):
		if path == get_script().resource_path:
			continue  # reloading the running script breaks it
		checked += 1
		var script := ResourceLoader.load(path, "GDScript", ResourceLoader.CACHE_MODE_IGNORE) as GDScript
		if script == null or not script.can_instantiate():
			failed.append(path)
	if failed.is_empty():
		print("parse check: PASS (%d scripts)" % checked)
	else:
		print("parse check: FAIL in %s" % ", ".join(failed))
	quit(1 if failed else 0)
	return true


func _scripts(dir: String) -> Array[String]:
	var found: Array[String] = []
	for sub in DirAccess.get_directories_at(dir):
		if not sub.begins_with("."):
			found.append_array(_scripts(dir.path_join(sub)))
	for file in DirAccess.get_files_at(dir):
		if file.get_extension() == "gd":
			found.append(dir.path_join(file))
	return found
