class_name PlanetPages
extends RefCounted

## The planet's ground as a virtual texture. Pages of every level are generated around the view on
## worker threads and uploaded into texture-array layers; a page table tells the shaders which layer
## holds which page (rf_ground.gdshaderinc). The coarsest level covers the whole map and stays
## resident, so the ground is never missing, only coarser while finer pages arrive.

const LAYERS := 2048
const WINDOW := 64              # page-table entries per level and side; mirrors rf_ground.gdshaderinc
const COARSER_LEVELS := 2       # levels above the view's kept around it, for zooming out and as fallback
const RING := 1                 # pages kept beyond the view's edge at its own level

var planet                      # PlanetWorld
var max_in_flight := 8
var upload_budget_ms := 3.0

var hw: Texture2DArray          # height, water surface
var layer_a: Texture2DArray
var layer_b: Texture2DArray
var layer_c: Texture2DArray
var table: ImageTexture

var _levels := 0
var _top := 0
var window_x := PackedInt32Array()  # per level, table columns: a divisor of its pages around the world, so pages across the date line never share a slot
var _reach := PackedFloat64Array()  # per level: how far past a page its content reads
var _page_sizes := PackedFloat64Array()
var _pages_x := PackedInt32Array()
var _pages_z := PackedInt32Array()
var _table: Image
var _table_dirty := false
var _slot_key := PackedInt64Array()  # table slot -> key of the page it points at, -1 if none
var _layer_of := {}                  # key -> layer
var _key_at := PackedInt64Array()    # layer -> key, -1 if free
var _used := PackedInt64Array()      # layer -> frame it was last wanted
var _free: Array[int] = []
var _stale := {}                     # resident keys whose content is out of date
var _pending := {}                   # key -> WorkerThreadPool task id
var _redo := {}                      # pending keys invalidated mid-build: their result arrives stale
var _results: Array = []
var _mutex := Mutex.new()
var _frame := 0
var _victims: Array = []
var _want: Array = []
var _want_idx := 0
var _last_level := -1
var _need_scan := true
var _base: Array = []                # keys of the top level
var _base_ready := false
var _ranges := PackedInt64Array()    # per wanted level: level, i0, i1, j0, j1 of the last update
var _quiet := false                  # the last update wanted nothing it lacked, and nothing is in flight
var worked := false                  # this frame's update did more than find nothing changed

# diagnostics
var needed := 0                 # pages the view wants
var needed_level := 0           # of those, how many are at the view's own level
var missing := 0                # of those at the view's own level, how many aren't resident
var outdated := 0               # pages the view wants that are resident but stale
var requests := 0
var generated := 0
var generate_ms := 0.0
var uploads := 0
var upload_ms := 0.0
var evictions := 0
var wasted := 0                 # pages that arrived when the view no longer wanted them
var latencies := PackedFloat64Array()  # ms from a view-level page first missing to it being drawn
var _missing_since := {}        # key -> usec it was first wanted and missing at the view's level
var _wanted := {}               # keys the view wants this frame

static func key_of(level: int, px: int, pz: int) -> int:
	return (level << 40) | (px << 20) | pz

func setup(p) -> void:
	planet = p
	_levels = planet.page_levels()
	_top = _levels - 1
	_reach.clear()
	window_x.clear()
	_page_sizes.clear()
	_pages_x.clear()
	_pages_z.clear()
	for l in _levels:
		_reach.append(planet.page_reach(l))
		_page_sizes.append(planet.page_size(l))
		var nx: int = planet.pages_x(l)
		_pages_x.append(nx)
		_pages_z.append(planet.pages_z(l))
		var w := WINDOW
		while nx % w != 0:
			w -= 1
		window_x.append(w)
	var side: int = planet.page_side()
	var blank_hw := Image.create_empty(side, side, false, Image.FORMAT_RGBAH)
	var blank := Image.create_empty(side, side, false, Image.FORMAT_RGBA8)
	var hw_images: Array[Image] = []
	var images: Array[Image] = []
	for i in LAYERS:
		hw_images.append(blank_hw)
		images.append(blank)
	hw = Texture2DArray.new()
	hw.create_from_images(hw_images)
	layer_a = Texture2DArray.new()
	layer_a.create_from_images(images)
	layer_b = Texture2DArray.new()
	layer_b.create_from_images(images)
	layer_c = Texture2DArray.new()
	layer_c.create_from_images(images)
	_table = Image.create_empty(WINDOW, WINDOW * _levels, false, Image.FORMAT_RGBAF)
	table = ImageTexture.create_from_image(_table)
	_slot_key.resize(WINDOW * WINDOW * _levels)
	_slot_key.fill(-1)
	_key_at.resize(LAYERS)
	_key_at.fill(-1)
	_used.resize(LAYERS)
	_used.fill(0)
	_free.clear()
	for layer in range(LAYERS - 1, -1, -1):
		_free.append(layer)
	_base.clear()
	for pz in planet.pages_z(_top):
		for px in planet.pages_x(_top):
			_base.append(key_of(_top, px, pz))
	_base_ready = false
	_quiet = false
	_need_scan = true
	_want.clear()
	_want_idx = 0
	_victims.clear()

## True once the whole coarsest level is resident: from then on every point of the map draws, as
## base pages are never evicted.
func base_ready() -> bool:
	if not _base_ready:
		_base_ready = _base.all(func(key): return _layer_of.has(key))
	return _base_ready

## Wants the pages that draw the world rectangle [x0, x1) x [z0, z1) at a page level: the view's own
## level with a ring around it, and the coarser levels under it. Coarse pages and pages near the
## centre are made first, and out-of-date pages of the coarsest level last.
func update(x0: float, z0: float, x1: float, z1: float, level: int) -> void:
	var ranges := PackedInt64Array()
	for l in range(mini(level + COARSER_LEVELS, _top - 1), level - 1, -1):
		var size: float = _page_sizes[l]
		var ring := RING if l == level else 0
		var i0 := floori(x0 / size) - ring
		var i1 := floori(x1 / size) + ring
		var j0 := maxi(floori(z0 / size) - ring, 0)
		var j1 := mini(floori(z1 / size) + ring, _pages_z[l] - 1)
		i1 = mini(i1, i0 + _pages_x[l] - 1)
		ranges.append_array([l, i0, i1, j0, j1])
	var ranges_changed := ranges != _ranges or level != _last_level
	if not _need_scan and not ranges_changed and _quiet:
		worked = false
		return
	var uploaded_before := uploads
	if _need_scan or ranges_changed or not base_ready():
		_ranges = ranges
		_last_level = level
		_need_scan = false
		_frame += 1
		_want.clear()
		_want_idx = 0
		var stale_base: Array = []           # still drawing, so refreshed after the view's own pages
		if not base_ready() or _stale_base():
			for key in _base:
				var layer: int = _layer_of.get(key, -1)
				if layer < 0:
					_want.append(key)
					continue
				_point(key, layer)
				if _stale.has(key):
					stale_base.append(key)
		var cx := (x0 + x1) * 0.5
		var cz := (z0 + z1) * 0.5
		var now := Time.get_ticks_usec()
		_wanted.clear()
		needed = 0
		needed_level = 0
		missing = 0
		outdated = 0
		for r in range(0, ranges.size(), 5):
			var l := ranges[r]
			var i0 := ranges[r + 1]
			var i1 := ranges[r + 2]
			var j0 := ranges[r + 3]
			var j1 := ranges[r + 4]
			var size: float = _page_sizes[l]
			var nx: int = _pages_x[l]
			var near: Array = []
			for j in range(j0, j1 + 1):
				for i in range(i0, i1 + 1):
					var key := key_of(l, posmod(i, nx), j)
					needed += 1
					_wanted[key] = true
					if l == level:
						needed_level += 1
					var layer: int = _layer_of.get(key, -1)
					if layer >= 0:
						_used[layer] = _frame
						_point(key, layer)
						if not _stale.has(key):
							continue
						outdated += 1
					elif l == level:
						missing += 1
						if not _missing_since.has(key):
							_missing_since[key] = now
					var dx := (i + 0.5) * size - cx
					var dz := (j + 0.5) * size - cz
					near.append([dx * dx + dz * dz, key])
			near.sort()
			for e in near:
				_want.append(e[1])
		if level + COARSER_LEVELS >= _top:
			outdated += stale_base.size()  # the coarsest level is one the view draws
		_want.append_array(stale_base)
		for key in _missing_since.keys():
			if not _wanted.has(key):
				_missing_since.erase(key)
	_apply_results()
	while _want_idx < _want.size() and _pending.size() < max_in_flight:
		var key: int = _want[_want_idx]
		_want_idx += 1
		# a result applied above may have made it resident
		if not _pending.has(key) and (not _layer_of.has(key) or _stale.has(key)):
			_request(key)
	_quiet = _want_idx >= _want.size() and _pending.is_empty() and base_ready()
	worked = ranges_changed or uploads != uploaded_before or _table_dirty
	if _table_dirty:
		table.update(_table)
		_table_dirty = false

func _stale_base() -> bool:
	for key in _stale:
		if key >> 40 == _top:
			return true
	return false

func _request(key: int) -> void:
	requests += 1
	_pending[key] = WorkerThreadPool.add_task(_generate.bind(key, key >> 40, (key >> 20) & 0xFFFFF, key & 0xFFFFF))

func _generate(key: int, level: int, px: int, pz: int) -> void:
	var t := Time.get_ticks_usec()
	var images: Array = planet.page_images(level, px, pz)
	var ms := (Time.get_ticks_usec() - t) / 1000.0
	_mutex.lock()
	_results.append([key, images, ms])
	_mutex.unlock()

func _apply_results() -> void:
	var start := Time.get_ticks_usec()
	while (Time.get_ticks_usec() - start) / 1000.0 < upload_budget_ms:
		_mutex.lock()
		var r = _results.pop_front() if not _results.is_empty() else null
		_mutex.unlock()
		if r == null:
			break
		var key: int = r[0]
		WorkerThreadPool.wait_for_task_completion(_pending[key])
		_pending.erase(key)
		generated += 1
		generate_ms += r[2]
		if _redo.has(key):
			_redo.erase(key)
			_need_scan = true
			continue
		var images: Array = r[1]
		if images.is_empty():
			continue
		var layer: int = _layer_of.get(key, -1)
		var was_resident := layer >= 0
		if not was_resident:
			layer = _allocate()
			if layer < 0:
				continue
			_layer_of[key] = layer
			_key_at[layer] = key
		_used[layer] = _frame if _wanted.has(key) else maxi(_used[layer], _frame - 1)
		var t := Time.get_ticks_usec()
		hw.update_layer(images[0], layer)
		layer_a.update_layer(images[1], layer)
		layer_b.update_layer(images[2], layer)
		layer_c.update_layer(images[3], layer)
		upload_ms += (Time.get_ticks_usec() - t) / 1000.0
		uploads += 1
		var was_stale := _stale.has(key)
		_stale.erase(key)
		_point(key, layer)
		if not was_resident and _wanted.has(key) and (key >> 40) == _last_level:
			missing = maxi(0, missing - 1)
		if was_stale and (_wanted.has(key) or ((key >> 40) == _top and _last_level + COARSER_LEVELS >= _top)):
			outdated = maxi(0, outdated - 1)
		if not _wanted.has(key) and (key >> 40) != _top:
			wasted += 1
		if _missing_since.has(key):
			latencies.append((Time.get_ticks_usec() - _missing_since[key]) / 1000.0)
			_missing_since.erase(key)

## A free layer, or the one least recently wanted outside the base and the current view; -1 if none.
func _allocate() -> int:
	if not _free.is_empty():
		return _free.pop_back()
	for pass_i in 2:
		while not _victims.is_empty():
			var layer: int = _victims.pop_back() % LAYERS
			if _key_at[layer] >= 0 and _used[layer] < _frame:
				_evict(layer)
				return layer
		if pass_i == 1:
			break
		for layer in LAYERS:
			var key := _key_at[layer]
			if key >= 0 and _used[layer] < _frame and (key >> 40) != _top:
				_victims.append(_used[layer] * LAYERS + layer)
		_victims.sort()
		_victims.reverse()
	return -1

func _evict(layer: int) -> void:
	var key := _key_at[layer]
	_layer_of.erase(key)
	_stale.erase(key)
	_key_at[layer] = -1
	var slot := _slot_of(key)
	if _slot_key[slot] == key:
		_slot_key[slot] = -1
		_table.set_pixel(slot % WINDOW, slot / WINDOW, Color(0, 0, 0, 0))
		_table_dirty = true
	evictions += 1

func _slot_of(key: int) -> int:
	var level := key >> 40
	return (level * WINDOW + (key & (WINDOW - 1))) * WINDOW + ((key >> 20) & 0xFFFFF) % window_x[level]

## Points the page table's slot for a resident page at its layer.
func _point(key: int, layer: int) -> void:
	var slot := _slot_of(key)
	if _slot_key[slot] == key:
		return
	_slot_key[slot] = key
	_table.set_pixel(slot % WINDOW, slot / WINDOW, Color(layer, (key >> 20) & 0xFFFFF, key & 0xFFFFF, 1.0))
	_table_dirty = true

## Marks pages the world rectangles reach out of date: they keep drawing until their replacements
## arrive. Returns how many resident or in-flight pages they reached.
func invalidate(rects: Array[Rect2]) -> int:
	_quiet = false
	_need_scan = true
	var w: float = planet.width_m()
	var box := rects[0]
	for r in rects:
		box = box.merge(r)
	var n := 0
	for key in _layer_of:
		if _touches(key, rects, box, w):
			_stale[key] = true
			n += 1
	for key in _pending:
		if _touches(key, rects, box, w):
			_redo[key] = true
			n += 1
	return n

## Whether a page, widened by how far its content reads (PlanetWorld.page_reach), meets any rectangle.
func _touches(key: int, rects: Array[Rect2], box: Rect2, w: float) -> bool:
	var size: float = _page_sizes[key >> 40]
	var page := Rect2(((key >> 20) & 0xFFFFF) * size, (key & 0xFFFFF) * size, size, size).grow(_reach[key >> 40])
	for shift in [0.0, -w, w]:
		var p := Rect2(page.position + Vector2(shift, 0.0), page.size)
		if not p.intersects(box):
			continue
		for r in rects:
			if p.intersects(r):
				return true
	return false

func wait_idle() -> void:
	for key in _pending:
		WorkerThreadPool.wait_for_task_completion(_pending[key])
	_pending.clear()
	_redo.clear()
	_mutex.lock()
	_results.clear()
	_mutex.unlock()

func pending_count() -> int:
	return _pending.size()

func resident_count() -> int:
	return _layer_of.size()

func stale_count() -> int:
	return _stale.size()

## Resident pages per level, for the diagnostics panel.
func resident_by_level() -> PackedInt32Array:
	var out := PackedInt32Array()
	out.resize(_levels)
	for key in _layer_of:
		out[key >> 40] += 1
	return out

## GPU memory the page arrays and the table take, in bytes.
func vram_bytes() -> int:
	var side: int = planet.page_side()
	return LAYERS * side * side * (8 + 3 * 4) + _table.get_data().size()
