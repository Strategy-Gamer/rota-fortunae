// Rivers, roads and railways: the body of ribbon.gdshader and ribbon_planet.gdshader. Centre lines from
// the backend are widened and draped on the terrain here. Each keeps a minimum width in pixels while it
// matters at the current zoom, and vanishes when it doesn't.

uniform float rf_symbol_level = 0.0;
uniform int what = 1; // 0 rivers, 1 roads, 2 railways

const float RIVER_WIDE_KM2 = 4000.0; // drainage at which a river is drawn two pixels wide
const float RIVERS_THIN_MPP = 4000.0; // zoomed out past this, rivers start to drop out
const float RIVERS_GONE_MPP = 10000.0; // and past this, none is drawn
const float RIVER_MAX_KM2 = 6e6;      // more than any river drains

varying float v_across;
varying float v_dist;
varying float v_kind;
varying float v_width;
varying float v_core;
varying float v_line; // 1 where a road is drawn wider than it is, as a line on a map

void vertex() {
	vec2 side = UV;
	float sgn = UV2.x;
	float width = UV2.y;
	float dist = CUSTOM0.x;
	float kind = CUSTOM0.y;
	float importance = CUSTOM0.z;
	float lvl = rf_symbol_level;
	float min_px = 0.0;
	if (what == 0) {
		// importance is the drainage area at the river's end, km2; a pixel wider for every threefold of it
		float show_from = 20.0 * exp2(lvl);
#ifdef RF_PLANET
		show_from *= 0.5; // the map keeps each river an octave further out
		// zoomed out past the rivers' range they thin out, smallest first, until none is left
		float gone = clamp(log2(rf_mpp / RIVERS_THIN_MPP) / log2(RIVERS_GONE_MPP / RIVERS_THIN_MPP), 0.0, 1.0);
		show_from = exp2(mix(log2(show_from), log2(RIVER_MAX_KM2), gone));
		if (gone >= 1.0) width = 0.0;
#endif
		min_px = importance > show_from ? clamp(floor(2.0 + log2(importance / RIVER_WIDE_KM2) / log2(3.0)), 1.0, 4.0) : 0.0;
		if (importance < show_from * 0.25) width = 0.0;
	} else if (what == 1) {
		if (kind > 4.5) min_px = lvl < (kind > 6.5 ? 0.5 : 1.5) ? 1.0 : 0.0; // town streets (5 main .. 7 lane)
		else if (kind < 0.5) min_px = lvl < 3.5 ? 1.0 : 0.0;
#ifdef RF_PLANET
		// importance is the last symbol level both towns a road joins are drawn at: it goes with them, and
		// the roads between greater towns are wider
		else min_px = importance < lvl ? 0.0 : min((importance > 10.5 ? 3.0 : (importance > 8.5 ? 2.0 : 1.0)) + (kind > 1.5 ? 1.0 : 0.0), 1.0 + importance - lvl);
#else
		else if (kind < 1.5) min_px = lvl < 2.5 ? 2.0 : (lvl < 4.5 ? 3.0 : (lvl < 8.5 ? 2.0 : 0.0));
		else min_px = lvl < 2.5 ? 3.0 : (lvl < 6.5 ? 4.0 : 3.0);
#endif
		if (min_px == 0.0) width = 0.0;
	} else {
		min_px = lvl < 7.5 ? 2.0 : 1.0;
#ifdef RF_PLANET
		if (importance < lvl) width = 0.0;
#endif
	}
	float core = width > 0.0 ? max(width * 0.5, min_px * 0.5 * rf_mpp) : 0.0;
	// roads close up get a dark pixel each side so they read against fields of the same hue
	float edge_px = what == 1 && kind > 0.5 && kind < 4.5 && lvl < 2.5 ? 1.0 : 0.0;
	float w = core > 0.0 ? core + edge_px * rf_mpp : 0.0;
	v_line = what == 1 && edge_px == 0.0 && kind < 4.5 && width * 0.5 < core ? 1.0 : 0.0;
	vec2 xz = VERTEX.xz + side * sgn * w;
	// a planet tile's vertices are relative to its corner
	float h = rf_hw((MODEL_MATRIX * vec4(xz.x, 0.0, xz.y, 1.0)).xz, max(rf_mpp * 2.0, 1.0)).x;
	float y = what == 0 ? max(VERTEX.y, h + 0.3) : h;
	VERTEX = vec3(xz.x, y * rf_exag + 0.5 + rf_mpp * 1.2, xz.y);
	NORMAL = vec3(0.0, 1.0, 0.0);
	v_across = sgn;
	v_dist = dist;
	v_kind = kind;
	v_width = w * 2.0;
	v_core = core * 2.0;
}

void fragment() {
	float a = abs(v_across);
	float px = rf_mpp;
	vec3 col;
	if (what == 0) {
		col = mix(vec3(0.30, 0.62, 0.70), vec3(0.22, 0.52, 0.64), smoothstep(10.0, 60.0, v_width));
		float flow = fract((v_dist - TIME * 1.6) / max(14.0, px * 9.0) + v_across * 0.15);
		col *= 0.95 + 0.08 * step(0.85, flow) * step(a, 0.6);
		if (v_width > px * 3.0 && a > 1.0 - px * 1.2 / v_width) col = mix(col, vec3(0.62, 0.60, 0.46), 0.6);
	} else if (what == 1) {
		bool paved = v_kind > 1.5 ? rf_era > 2.5 : rf_era > 3.6;
		col = paved ? vec3(0.46, 0.46, 0.48) : vec3(0.74, 0.65, 0.48);
		if (v_kind < 0.5) col = vec3(0.68, 0.60, 0.44);
		if (v_kind > 4.5) col = rf_era > 3.6 ? vec3(0.40, 0.40, 0.42) : (rf_era > 1.5 && v_kind < 5.5 ? vec3(0.66, 0.64, 0.60) : vec3(0.76, 0.70, 0.57));
		if (a * v_width > v_core) col = paved ? vec3(0.30, 0.30, 0.32) : vec3(0.44, 0.38, 0.28);
		// drawn wider than it is: dark, so it reads against fields of its own hue, or once wide enough
		// a line of its own colour cased in dark
		if (v_line > 0.5 && (v_width < px * 2.5 || a * v_width > v_width - px * 2.0)) col = paved ? vec3(0.27, 0.26, 0.28) : vec3(0.45, 0.31, 0.21);
		if (paved && v_kind > 1.5 && v_core > px * 6.0 && a < px / v_width && fract(v_dist / 12.0) < 0.5) col = vec3(0.92, 0.9, 0.82);
	} else {
		col = vec3(0.47, 0.42, 0.38);
		if (px < 2.5) {
			if (fract(v_dist / 2.2) < 0.4) col = vec3(0.36, 0.28, 0.22);
			if (abs(a - 0.45) < 0.12) col = vec3(0.30, 0.30, 0.33);
		} else {
			col = mix(vec3(0.25, 0.24, 0.26), vec3(0.86, 0.84, 0.80), step(0.5, fract(v_dist / (px * 6.0))));
		}
	}
	ALBEDO = to_linear(col);
	SPECULAR = 0.0;
}
