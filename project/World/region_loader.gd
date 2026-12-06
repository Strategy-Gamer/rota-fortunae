class_name RegionLoader
extends RefCounted

## Feeds a PhysicalWorld from a real region (World/Regions/<name>: height.png + region.json, made by
## tools/world_import/fetch_region.py) or from the backend's procedural continent with a climate preset.

const REGIONS_DIR := "res://World/Regions"

## Climate presets for evaluating the same generator in other environments.
const CLIMATES := {
	"temperate": {"sea_level_temperature": 11.0, "precipitation": 850.0, "summer_drought": 0.15, "orographic": 0.6, "forest_cover": 1.1},
	"mediterranean": {"sea_level_temperature": 16.0, "precipitation": 560.0, "summer_drought": 0.75, "orographic": 0.5, "forest_cover": 0.9},
	"arid": {"sea_level_temperature": 22.0, "precipitation": 140.0, "summer_drought": 0.6, "orographic": 0.25, "forest_cover": 0.5},
	"tropical": {"sea_level_temperature": 26.0, "precipitation": 2200.0, "summer_drought": 0.1, "orographic": 0.8, "forest_cover": 1.4},
	"cold": {"sea_level_temperature": 1.0, "precipitation": 600.0, "summer_drought": 0.05, "orographic": 0.5, "forest_cover": 1.0},
}

static func region_names() -> PackedStringArray:
	var out := PackedStringArray()
	var dir := DirAccess.open(REGIONS_DIR)
	if dir == null:
		return out
	for name in dir.get_directories():
		if FileAccess.file_exists("%s/%s/region.json" % [REGIONS_DIR, name]):
			out.append(name)
	return out

## Loads heights, inflows and named places. Returns the region's metadata, or {} on failure.
static func load_region(world: PhysicalWorld, name: String) -> Dictionary:
	var base := "%s/%s" % [REGIONS_DIR, name]
	var meta = JSON.parse_string(FileAccess.get_file_as_string(base + "/region.json"))
	if typeof(meta) != TYPE_DICTIONARY:
		push_error("region.json missing or invalid in " + base)
		return {}
	# the folder is .gdignore'd (it's data, not an asset), so load the PNG directly
	var img := Image.load_from_file(ProjectSettings.globalize_path(base + "/height.png"))
	if img == null:
		push_error("height.png missing in " + base)
		return {}
	img.convert(Image.FORMAT_RGB8)
	var w: int = meta.width
	var h: int = meta.height
	var spacing: float = meta.metres_per_sample
	world.load_heights_rgb8(w, h, spacing, img.get_data(), meta.height_offset, meta.height_scale)
	for f in meta.get("inflows", []):
		var p := lonlat_to_world(meta, f.lon, f.lat)
		world.add_inflow(p.x, p.y, f.area_km2, f.name)
	var places: Array = []
	for p in meta.get("places", []):
		var q := lonlat_to_world(meta, p.lon, p.lat)
		places.append({"name": p.name, "x": q.x, "z": q.y, "population": p.population,
			"port": p.get("port", false), "fortified": p.get("fortified", false), "capital": p.get("capital", false)})
	world.set_places(places)
	return meta

## The import resamples to a grid linear in longitude and latitude (see fetch_region.py).
static func lonlat_to_world(meta: Dictionary, lon: float, lat: float) -> Vector2:
	var w: float = meta.width * meta.metres_per_sample
	var h: float = meta.height * meta.metres_per_sample
	return Vector2((lon - meta.lon[0]) / (meta.lon[1] - meta.lon[0]) * w, (meta.lat[1] - lat) / (meta.lat[1] - meta.lat[0]) * h)

static func load_procedural(world: PhysicalWorld, seed: int, climate: String) -> Dictionary:
	world.generate_procedural({"seed": seed, "width": 1600, "height": 1200, "spacing": 90.0})
	apply_climate(world, climate)
	return {"name": "Procedural continent (%s, seed %d)" % [climate, seed], "procedural": true, "climate": climate}

static func apply_climate(world: PhysicalWorld, climate: String) -> void:
	var preset: Dictionary = CLIMATES.get(climate, {})
	for key in preset:
		world.set_param(key, preset[key])
