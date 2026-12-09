class_name ObjectChunks
extends RefCounted

## Scattered objects (buildings, props) as MultiMesh chunks straight on the RenderingServer:
## no nodes per chunk. Chunks are built on worker threads, cached least-recently-used, crossfaded
## between symbol levels with a dither, and rebuilt only where the backend reports a change.
## A planet wraps east-west and builds each chunk around its own corner, which is drawn relative to
## the view's floating origin.

const FADE_SECONDS := 0.3
const KEY_BIAS := 1 << 23       # a planet's chunk columns run negative west of the date line

var world                        # PhysicalWorld or PlanetWorld
var scenario: RID
var meshes: Array = []          # RID per archetype
var casts_shadow: Array = []    # bool per archetype
var max_chunks := 360
var max_builds_in_flight := 6
var apply_budget_ms := 4.0
var level := 0
var paused := false             # true while the backend regenerates
var wrap_width := 0.0           # metres around the world, 0 if it doesn't wrap
var reach := PackedFloat64Array()  # per level, how far past a chunk its content reads; empty if changes come widened
var local_positions := false    # the backend places instances relative to the chunk's corner
var origin_x := 0.0             # world position drawn at the render origin
var origin_z := 0.0

# key -> chunk dictionary: level, cx, cz, items (see _make_item), fade, ready, stale, used, count
var _chunks := {}
var _pending := {}              # key -> WorkerThreadPool task id
var _redo := {}                 # pending keys invalidated mid-build: their result arrives stale
var _results: Array = []
var _mutex := Mutex.new()
var _needed := {}
var _prev_level := -1
var _frame := 0
var _view := Vector4i(0, 0, -1, -1)  # chunk range of the last set_view; empty after want_nothing
var _quiet := false             # settled, and nothing has changed since
var worked := false             # this frame's update did more than find nothing changed
var build_ms_total := 0.0
var builds := 0
var instances_visible := 0
var chunks_visible := 0
var settled := false            # every needed chunk built and every fade at rest

static func key_of(lvl: int, cx: int, cz: int) -> int:
	return (lvl << 48) | ((cx + KEY_BIAS) << 24) | (cz + KEY_BIAS)

static func coords_of(key: int) -> Vector3i:
	return Vector3i(key >> 48, ((key >> 24) & 0xFFFFFF) - KEY_BIAS, (key & 0xFFFFFF) - KEY_BIAS)

func setup(w: Object, scen: RID, archetype_meshes: Array, shadows: Array) -> void:
	world = w
	scenario = scen
	meshes = archetype_meshes
	casts_shadow = shadows

func set_view(lvl: int, rect: Rect2) -> void:
	if lvl != level:
		_prev_level = level
		level = lvl
		_quiet = false
	var size: float = world.chunk_size(level)
	var margin := size * 0.5
	var x0 := floori((origin_x + rect.position.x - margin) / size)
	var x1 := floori((origin_x + rect.end.x + margin) / size)
	var z0 := floori((origin_z + rect.position.y - margin) / size)
	var z1 := floori((origin_z + rect.end.y + margin) / size)
	if wrap_width > 0.0:
		x1 = mini(x1, x0 + ceili(wrap_width / size) - 1)
	else:
		x0 = maxi(x0, 0)
		x1 = mini(x1, int(world.width_m() / size))
	z0 = maxi(z0, 0)
	z1 = mini(z1, int(world.depth_m() / size))
	var view := Vector4i(x0, z0, x1, z1)
	if view == _view and _quiet:
		return
	_view = view
	_quiet = false
	_needed.clear()
	for cz in range(z0, z1 + 1):
		for cx in range(x0, x1 + 1):
			_needed[key_of(level, cx, cz)] = Vector3i(level, cx, cz)

## Fades every chunk out, as when the view is too far out for objects; they stay cached.
func want_nothing() -> void:
	if _needed.is_empty() and _quiet:
		return
	_view = Vector4i(0, 0, -1, -1)
	_quiet = false
	_needed.clear()

func update(delta: float) -> void:
	worked = not _quiet
	if not worked:
		return
	_frame += 1
	_apply_results()
	if not paused:
		_request_builds()
	_update_fades(delta)
	_evict()
	_quiet = settled

func _request_builds() -> void:
	# nearest-first is unnecessary at these chunk counts; stale chunks after missing ones
	var order: Array = []
	for key in _needed:
		if _pending.has(key):
			continue
		var c = _chunks.get(key)
		if c == null:
			order.push_front(key)
		elif c.stale:
			order.push_back(key)
	for key in order:
		if _pending.size() >= max_builds_in_flight:
			break
		var v: Vector3i = _needed[key]
		_pending[key] = WorkerThreadPool.add_task(_build.bind(key, v.x, v.y, v.z))

func _build(key: int, lvl: int, cx: int, cz: int) -> void:
	var t := Time.get_ticks_usec()
	var data: Dictionary = world.build_chunk(lvl, cx, cz)
	data["key"] = key
	data["v"] = Vector3i(lvl, cx, cz)
	data["ms"] = (Time.get_ticks_usec() - t) / 1000.0
	_mutex.lock()
	_results.append(data)
	_mutex.unlock()

func _apply_results() -> void:
	var start := Time.get_ticks_usec()
	while true:
		_mutex.lock()
		var data = _results.pop_front() if not _results.is_empty() else null
		_mutex.unlock()
		if data == null:
			break
		var key: int = data.key
		if _pending.has(key):
			WorkerThreadPool.wait_for_task_completion(_pending[key])
			_pending.erase(key)
		build_ms_total += data.ms
		builds += 1
		var old = _chunks.get(key)
		var fade := 0.0
		if old != null:
			fade = old.fade
			_free_chunk(old)
		var v: Vector3i = data.v
		var c := {"level": v.x, "cx": v.y, "cz": v.z, "items": [], "fade": fade, "ready": true,
			"stale": _redo.has(key), "used": _frame, "count": data.count, "shown": -1.0}
		_redo.erase(key)
		var buffers: Dictionary = data.buffers
		for a in buffers:
			var buf: PackedFloat32Array = buffers[a]
			if buf.size() > 0:
				c.items.append(_make_item(c, a, buf))
		_chunks[key] = c
		if (Time.get_ticks_usec() - start) / 1000.0 > apply_budget_ms:
			break

# An item is [multimesh, instance].
func _make_item(c: Dictionary, a: int, buf: PackedFloat32Array) -> Array:
	var size: float = world.chunk_size(c.level)
	var mm := RenderingServer.multimesh_create()
	RenderingServer.multimesh_set_mesh(mm, meshes[a])
	RenderingServer.multimesh_allocate_data(mm, buf.size() / 16, RenderingServer.MULTIMESH_TRANSFORM_3D, false, true)
	RenderingServer.multimesh_set_buffer(mm, buf)
	var inst := RenderingServer.instance_create2(mm, scenario)
	# rf_object.gdshaderinc moves the buildings of magnified places a little past their chunk
	var pad := size * 0.25
	if local_positions:
		RenderingServer.instance_set_transform(inst, _corner_transform(c, size))
		RenderingServer.instance_set_custom_aabb(inst, AABB(Vector3(-pad, -2000.0, -pad), Vector3(size + 2.0 * pad, 40000.0, size + 2.0 * pad)))
	else:
		RenderingServer.instance_set_custom_aabb(inst, AABB(Vector3(c.cx * size - pad, -2000.0, c.cz * size - pad), Vector3(size + 2.0 * pad, 40000.0, size + 2.0 * pad)))
	RenderingServer.instance_geometry_set_cast_shadows_setting(inst,
		RenderingServer.SHADOW_CASTING_SETTING_ON if casts_shadow[a] else RenderingServer.SHADOW_CASTING_SETTING_OFF)
	return [mm, inst]

func _corner_transform(c: Dictionary, size: float) -> Transform3D:
	return Transform3D(Basis(), Vector3(c.cx * size - origin_x, 0.0, c.cz * size - origin_z))

## Moves every chunk to a new floating origin (local_positions only).
func set_origin(x: float, z: float) -> void:
	origin_x = x
	origin_z = z
	for key in _chunks:
		var c: Dictionary = _chunks[key]
		var t := _corner_transform(c, world.chunk_size(c.level))
		for it in c.items:
			RenderingServer.instance_set_transform(it[1], t)

func _coverage_ready() -> bool:
	for key in _needed:
		var c = _chunks.get(key)
		if c == null:
			return false
	return true

func _update_fades(delta: float) -> void:
	var covered := _coverage_ready()
	var step := delta / FADE_SECONDS
	instances_visible = 0
	chunks_visible = 0
	settled = covered and _pending.is_empty()
	for key in _chunks:
		var c: Dictionary = _chunks[key]
		var target := 0.0
		if c.level == level:
			target = 1.0 if _needed.has(key) else 0.0
		elif c.level == _prev_level and not covered:
			target = 1.0
		if _needed.has(key):
			c.used = _frame
		c.fade = move_toward(c.fade, target, step)
		if c.fade != target or c.stale and _needed.has(key):
			settled = false
		if c.fade != c.shown:
			var visible: bool = c.fade > 0.0
			for it in c.items:
				RenderingServer.instance_set_visible(it[1], visible)
				if visible:
					RenderingServer.instance_geometry_set_shader_parameter(it[1], "fade", c.fade)
			c.shown = c.fade
		if c.fade > 0.0:
			chunks_visible += 1
			instances_visible += c.count

func _evict() -> void:
	if _chunks.size() <= max_chunks:
		return
	var idle: Array = []
	for key in _chunks:
		var c: Dictionary = _chunks[key]
		if c.fade <= 0.0 and not _needed.has(key):
			idle.append([c.used, key])
	idle.sort()
	var excess := _chunks.size() - max_chunks
	for i in mini(excess, idle.size()):
		var key: int = idle[i][1]
		_free_chunk(_chunks[key])
		_chunks.erase(key)

func _free_chunk(c: Dictionary) -> void:
	for it in c.items:
		RenderingServer.free_rid(it[1])
		RenderingServer.free_rid(it[0])
	c.items.clear()

## Marks chunks overlapping the changed rectangles for rebuilding; old content stays until the new is ready.
## Returns how many cached or in-flight chunks they reach.
func invalidate(rects: Array) -> int:
	_quiet = false
	var n := 0
	var box: Rect2 = rects[0]
	for r: Rect2 in rects:
		box = box.merge(r)
	for key in _chunks.keys():
		var c: Dictionary = _chunks[key]
		if _touches(c.level, c.cx, c.cz, rects, box):
			n += 1
			if _needed.has(key):
				c.stale = true
			else:
				_free_chunk(c)
				_chunks.erase(key)
	for key in _pending:
		var v := coords_of(key)
		if _touches(v.x, v.y, v.z, rects, box):
			_redo[key] = true
			n += 1
	return n

## Whether a chunk, widened by its reach, meets any rectangle; box bounds them all.
func _touches(lvl: int, cx: int, cz: int, rects: Array, box: Rect2) -> bool:
	var size: float = world.chunk_size(lvl)
	var r := Rect2(cx * size, cz * size, size, size).grow(reach[lvl] if lvl < reach.size() else 0.0)
	if wrap_width > 0.0:
		r.position.x = fposmod(r.position.x, wrap_width)
	for shift in ([0.0, -wrap_width, wrap_width] if wrap_width > 0.0 else [0.0]):
		var s := Rect2(r.position + Vector2(shift, 0.0), r.size)
		if not s.intersects(box):
			continue
		for d: Rect2 in rects:
			if s.intersects(d):
				return true
	return false

func invalidate_all() -> void:
	invalidate([Rect2(-1e9, -1e9, 2e9, 2e9)])

## Blocks until every in-flight build has finished (before the backend regenerates).
func wait_idle() -> void:
	for key in _pending:
		WorkerThreadPool.wait_for_task_completion(_pending[key])
	_pending.clear()
	_redo.clear()
	_mutex.lock()
	_results.clear()
	_mutex.unlock()

func clear() -> void:
	wait_idle()
	_quiet = false
	for key in _chunks:
		_free_chunk(_chunks[key])
	_chunks.clear()

func chunk_count() -> int:
	return _chunks.size()

func pending_count() -> int:
	return _pending.size()

func needed_count() -> int:
	return _needed.size()

## Chunk rectangles currently drawn, in world metres, for the debug overlay.
func visible_rects() -> Array:
	var out: Array = []
	for key in _chunks:
		var c: Dictionary = _chunks[key]
		if c.fade > 0.0:
			var size: float = world.chunk_size(c.level)
			out.append([Rect2(c.cx * size, c.cz * size, size, size), c.level])
	return out
