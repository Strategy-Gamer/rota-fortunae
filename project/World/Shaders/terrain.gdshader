// Ground, sea and lakes. One camera-following grid displaced by the height texture; everything the
// ground shows (biomes, fields, snow, shores, water depth) is decided per pixel from the backend's
// layers, so it stays sharp at any zoom without per-chunk textures.
shader_type spatial;
render_mode depth_draw_opaque, cull_back;

#include "res://World/Shaders/rf_common.gdshaderinc"

uniform sampler2D rf_height : filter_linear_mipmap, repeat_disable;
uniform sampler2D rf_water : filter_linear, repeat_disable;
uniform sampler2D rf_ground_a : filter_linear_mipmap, repeat_disable; // cultivated, forest, urban, pasture
uniform sampler2D rf_ground_b : filter_linear_mipmap, repeat_disable; // temperature, aridity, wetness, rock
uniform sampler2D rf_ground_c : filter_nearest, repeat_disable;       // crops, field angle, location hash, access
uniform sampler2D debug_tex : filter_nearest, repeat_disable;
uniform vec2 rf_world_size = vec2(1000.0);
uniform vec2 rf_base_size = vec2(16.0);
uniform float rf_base_spacing = 60.0;
uniform float rf_fine_spacing = 30.0;
uniform float rf_sea_level = 0.0;
uniform float rf_field_size = 1.0;
uniform float rf_drought = 0.7;
uniform float rf_symbol_level = 0.0;
uniform float debug_mix = 0.0;
uniform bool show_borders = false;
uniform vec2 grid_origin = vec2(0.0);
uniform float grid_spacing = 10.0;

varying vec3 v_world;

const uint SALT_PARCEL = 8193u;
const float LANE_HALF_WIDTH = 1.25; // mirrors physical_world.cpp

struct Parcel {
	uint bh;
	uint ph;
	vec2 c;
	float u;
	float v;
	float len;
	float wid;
	float edge;
};

// Mirrors parcel_at in src/physical/human.cpp.
Parcel parcel_at(vec2 p, float block, float strip) {
	vec2 b = p / block;
	ivec2 i0 = ivec2(floor(b));
	float best = 1e30;
	ivec2 bi = i0;
	vec2 seed = vec2(0.0);
	for (int j = -1; j <= 1; j++) {
		for (int i = -1; i <= 1; i++) {
			ivec2 c = i0 + ivec2(i, j);
			uint hh = hash2(c.x, c.y, SALT_PARCEL);
			vec2 q = vec2(c) + vec2(0.15) + 0.7 * vec2(unit(hh), unit(rehash(hh, 1u)));
			float d = dot(q - b, q - b);
			if (d < best) {
				best = d;
				bi = c;
				seed = q * block;
			}
		}
	}
	Parcel r;
	vec2 q0 = seed / block;
	r.edge = 1e30;
	for (int j = -1; j <= 1; j++) {
		for (int i = -1; i <= 1; i++) {
			if (i == 0 && j == 0) continue;
			ivec2 c = bi + ivec2(i, j);
			uint hh = hash2(c.x, c.y, SALT_PARCEL);
			vec2 o = vec2(c) + vec2(0.15) + 0.7 * vec2(unit(hh), unit(rehash(hh, 1u)));
			r.edge = min(r.edge, dot((q0 + o) * 0.5 - b, normalize(o - q0)));
		}
	}
	r.edge *= block;
	r.bh = hash2(bi.x, bi.y, SALT_PARCEL);
	ivec2 t = clamp(ivec2(seed / rf_base_spacing), ivec2(0), ivec2(rf_base_size) - 1);
	float fa = floor(texelFetch(rf_ground_c, t, 0).g * 255.0 + 0.5);
	float angle = fa * (PI / 256.0) + (unit(rehash(r.bh, 2u)) - 0.5) * 0.25;
	float ca = cos(angle);
	float sa = sin(angle);
	vec2 l = p - seed;
	float u = l.x * ca + l.y * sa;
	float v = -l.x * sa + l.y * ca;
	float ws = strip * (0.6 + 0.8 * unit(rehash(r.bh, 3u)));
	float k = floor(v / ws);
	uint sh = hash2(int(r.bh), int(k), SALT_PARCEL + 1u);
	float ls = ws * (2.0 + 4.0 * unit(sh));
	float off = unit(rehash(sh, 1u)) * ls;
	float m = floor((u + off) / ls);
	r.ph = hash2(int(sh), int(m), SALT_PARCEL + 2u);
	float pu = (m + 0.5) * ls - off;
	float pv = (k + 0.5) * ws;
	r.c = seed + vec2(pu * ca - pv * sa, pu * sa + pv * ca);
	r.u = u - pu;
	r.v = v - pv;
	r.len = ls;
	r.wid = ws;
	return r;
}

// Six keyframes a year (Jan, Mar, May, Jul, Sep, Nov); stages hold, then turn over quickly.
vec3 cycle6(vec3 c0, vec3 c1, vec3 c2, vec3 c3, vec3 c4, vec3 c5, float month) {
	float m = mod(month, 12.0) / 2.0;
	int i = int(floor(m));
	float t = smoothstep(0.55, 0.9, fract(m));
	vec3 k[7] = vec3[7](c0, c1, c2, c3, c4, c5, c0);
	return mix(k[i], k[i + 1], t);
}

vec3 crop_colour(int crop, float month) {
	if (crop == 0) return cycle6(vec3(0.53, 0.54, 0.34), vec3(0.42, 0.61, 0.27), vec3(0.74, 0.71, 0.34), vec3(0.87, 0.79, 0.52), vec3(0.56, 0.43, 0.31), vec3(0.55, 0.50, 0.34), month); // grain
	if (crop == 1) return cycle6(vec3(0.56, 0.57, 0.36), vec3(0.50, 0.67, 0.31), vec3(0.85, 0.79, 0.45), vec3(0.89, 0.83, 0.60), vec3(0.60, 0.47, 0.33), vec3(0.58, 0.54, 0.36), month); // barley
	if (crop == 2) return cycle6(vec3(0.50, 0.42, 0.33), vec3(0.53, 0.47, 0.34), vec3(0.42, 0.57, 0.28), vec3(0.31, 0.49, 0.22), vec3(0.40, 0.47, 0.22), vec3(0.64, 0.44, 0.22), month); // vineyard
	if (crop == 3) return cycle6(vec3(0.57, 0.57, 0.38), vec3(0.55, 0.58, 0.36), vec3(0.63, 0.58, 0.40), vec3(0.66, 0.58, 0.42), vec3(0.64, 0.57, 0.41), vec3(0.58, 0.57, 0.38), month); // olive grove floor
	if (crop == 4) return cycle6(vec3(0.50, 0.56, 0.34), vec3(0.50, 0.64, 0.32), vec3(0.46, 0.62, 0.30), vec3(0.52, 0.58, 0.32), vec3(0.52, 0.58, 0.32), vec3(0.52, 0.55, 0.34), month); // orchard floor
	if (crop == 5) return cycle6(vec3(0.50, 0.44, 0.33), vec3(0.47, 0.55, 0.32), vec3(0.40, 0.60, 0.30), vec3(0.42, 0.58, 0.28), vec3(0.55, 0.55, 0.32), vec3(0.50, 0.46, 0.33), month); // gardens
	if (crop == 6) return cycle6(vec3(0.50, 0.44, 0.34), vec3(0.42, 0.56, 0.60), vec3(0.45, 0.70, 0.35), vec3(0.36, 0.66, 0.26), vec3(0.80, 0.74, 0.38), vec3(0.70, 0.62, 0.44), month); // rice
	if (crop == 7) return cycle6(vec3(0.55, 0.45, 0.33), vec3(0.58, 0.46, 0.32), vec3(0.52, 0.60, 0.34), vec3(0.36, 0.56, 0.26), vec3(0.87, 0.86, 0.80), vec3(0.60, 0.52, 0.40), month); // cotton
	if (crop == 8) return cycle6(vec3(0.55, 0.60, 0.38), vec3(0.48, 0.66, 0.32), vec3(0.46, 0.68, 0.30), vec3(0.74, 0.73, 0.44), vec3(0.55, 0.64, 0.34), vec3(0.56, 0.60, 0.38), month); // hay
	if (crop == 9) return cycle6(vec3(0.64, 0.56, 0.40), vec3(0.54, 0.42, 0.30), vec3(0.52, 0.56, 0.32), vec3(0.30, 0.52, 0.20), vec3(0.76, 0.66, 0.40), vec3(0.66, 0.58, 0.42), month); // maize
	if (crop == 10) return cycle6(vec3(0.40, 0.60, 0.26), vec3(0.42, 0.62, 0.26), vec3(0.40, 0.64, 0.26), vec3(0.38, 0.62, 0.24), vec3(0.55, 0.62, 0.32), vec3(0.62, 0.58, 0.36), month); // sugar cane
	return vec3(0.24, 0.44, 0.22); // tea
}

vec3 natural_ground(float T, float ai, float wet, vec2 p) {
	vec3 desert = vec3(0.86, 0.75, 0.53);
	vec3 steppe = vec3(0.76, 0.70, 0.47);
	vec3 dry = vec3(0.66, 0.63, 0.40);
	vec3 meadow = vec3(0.52, 0.64, 0.31);
	vec3 lush = vec3(0.38, 0.58, 0.25);
	vec3 tundra = vec3(0.56, 0.55, 0.42);
	float a = ai + wet * 0.6;
	vec3 c = mix(desert, steppe, smoothstep(0.06, 0.22, a));
	c = mix(c, dry, smoothstep(0.22, 0.5, a));
	c = mix(c, meadow, smoothstep(0.5, 0.95, a));
	c = mix(c, lush, smoothstep(0.95, 1.7, a));
	float summer = smoothstep(0.4, 0.52, rf_season) * (1.0 - smoothstep(0.75, 0.86, rf_season));
	c = mix(c, dry * 1.06, summer * rf_drought * (1.0 - wet) * smoothstep(0.3, 1.1, ai) * 0.75);
	float winter = 1.0 - smoothstep(0.12, 0.28, rf_season) + smoothstep(0.86, 0.98, rf_season);
	c = mix(c, c * vec3(0.92, 0.88, 0.8) + vec3(0.04, 0.03, 0.02), winter * smoothstep(14.0, 6.0, T) * 0.6);
	c = mix(c, tundra, smoothstep(3.0, -3.0, T));
	return c * (0.94 + 0.12 * vnoise(p / (24.0 * rf_level_scale), 11u));
}

void vertex() {
	vec2 xz = grid_origin + VERTEX.xz * grid_spacing;
	vec2 uvf = xz / rf_world_size;
	float lod = max(0.0, log2(grid_spacing / rf_fine_spacing));
	float h = textureLod(rf_height, uvf, lod).r;
	float wl = textureLod(rf_water, uvf, 0.0).r;
	bool inside = uvf.x >= 0.0 && uvf.y >= 0.0 && uvf.x <= 1.0 && uvf.y <= 1.0;
	float y = inside ? max(h, wl) : rf_sea_level - 40.0;
	VERTEX = vec3(xz.x, y * rf_exag, xz.y);
	v_world = vec3(xz.x, h, xz.y);
}

void fragment() {
	vec2 p = v_world.xz;
	vec2 uvf = p / rf_world_size;
	if (uvf.x < 0.0 || uvf.y < 0.0 || uvf.x > 1.0 || uvf.y > 1.0) {
		discard;
	}
	float lodf = max(0.0, log2(rf_mpp / rf_fine_spacing));
	float h = textureLod(rf_height, uvf, lodf).r;
	float wl = texture(rf_water, uvf).r;
	float d = max(rf_fine_spacing * 0.75, rf_mpp);
	vec2 dx = vec2(d / rf_world_size.x, 0.0);
	vec2 dz = vec2(0.0, d / rf_world_size.y);
	float hl = textureLod(rf_height, uvf - dx, lodf).r;
	float hr = textureLod(rf_height, uvf + dx, lodf).r;
	float hu = textureLod(rf_height, uvf - dz, lodf).r;
	float hd = textureLod(rf_height, uvf + dz, lodf).r;
	vec3 n = normalize(vec3((hl - hr) * rf_exag, 2.0 * d, (hu - hd) * rf_exag));
	float slope = length(vec2(hl - hr, hu - hd)) / (2.0 * d);

	vec4 A = texture(rf_ground_a, uvf);
	vec4 B = texture(rf_ground_b, uvf);
	float T = B.r * 60.0 - 25.0;
	float ai = B.g * 2.0;
	float wet = B.b;
	float rock = B.a;
	float px = rf_mpp;
	// thresholds against world-anchored noise give land-use patches crisp, organic edges
	float n1 = vnoise(p / (9.0 * rf_level_scale), 21u);
	float n2 = vnoise(p / (37.0 * rf_level_scale), 22u);
	float edge_noise = mix(n1, n2, 0.5);

	float depth = wl - h;
	vec3 col;
	float id = 1.0;
	if (depth > 0.0) {
		bool lake = wl > rf_sea_level + 0.5;
		vec3 shallow = lake ? vec3(0.34, 0.62, 0.58) : vec3(0.36, 0.73, 0.71);
		vec3 mid = lake ? vec3(0.22, 0.46, 0.52) : vec3(0.19, 0.51, 0.63);
		vec3 deep = vec3(0.11, 0.30, 0.50);
		vec3 abyss = vec3(0.07, 0.18, 0.37);
		col = mix(shallow, mid, smoothstep(0.0, 7.0, depth));
		col = mix(col, deep, smoothstep(7.0, 70.0, depth));
		col = mix(col, abyss, smoothstep(70.0, 700.0, depth));
		// banded depth, like a chart
		col *= 0.96 + 0.04 * step(0.5, fract(log2(depth + 1.0) * 1.5));
		// surf: within a pixel or two of the waterline, breathing with the waves
		float wave = sin(TIME * 1.3 + p.x * 0.013 + p.y * 0.017) * 0.5 + 0.5;
		float shore_px = depth / max(slope, 1e-3) / px;
		if (shore_px < 0.8 + 1.2 * wave * step(px, 6.0)) col = mix(col, vec3(0.93, 0.96, 0.95), 0.85);
		float glint = unit(hash2(int(floor(p.x / (px * 2.0))), int(floor(p.y / (px * 2.0))), uint(floor(TIME * 2.0))));
		if (glint > 0.997 && depth > 3.0) col += vec3(0.25);
		if (!lake && wl - rf_sea_level < 0.5) {
			float ripple = vnoise(vec2(p.x * 0.02 + TIME * 0.4, p.y * 0.05), 31u);
			col *= 0.97 + 0.06 * step(0.62, ripple);
		}
		n = vec3(0.0, 1.0, 0.0);
	} else {
		vec3 natural = natural_ground(T, ai, wet, p);
		// red tropical earth wherever it isn't desert
		float laterite = smoothstep(19.0, 24.0, T) * smoothstep(0.35, 0.8, ai);
		// bare rock on steep or rocky ground, and above the treeline
		vec3 rock_col = mix(vec3(0.55, 0.52, 0.48), vec3(0.66, 0.62, 0.56), vnoise(p / (14.0 * rf_level_scale), 41u));
		rock_col = mix(rock_col, vec3(0.45, 0.42, 0.40), smoothstep(0.9, 1.6, slope));
		float rockiness = clamp(rock * 1.25 + smoothstep(0.6, 1.1, slope) * 0.6, 0.0, 1.0);
		col = mix(natural, rock_col, step(edge_noise, rockiness * 0.9));

		// forest floor and, at a distance, the canopy itself
		float canopy_far = smoothstep(1.0, 3.0, rf_symbol_level);
		vec3 floor_col = mix(vec3(0.26, 0.39, 0.19), vec3(0.20, 0.33, 0.17), vnoise(p / (6.0 * rf_level_scale), 51u));
		floor_col = mix(floor_col, mix(vec3(0.30, 0.42, 0.22), vec3(0.17, 0.30, 0.16), step(0.5, vnoise(p / (3.0 * px), 52u))), canopy_far * 0.5);
		floor_col = mix(floor_col, floor_col * vec3(1.05, 1.22, 0.85), laterite);
		if (A.g > edge_noise * 0.85 + 0.08) col = mix(col, floor_col, 0.85);

		// grazing
		if (A.a > edge_noise * 0.9 + 0.1) {
			vec3 graze = mix(vec3(0.60, 0.66, 0.36), vec3(0.66, 0.64, 0.42), smoothstep(0.4, 1.2, ai) * rf_drought * 0.5 + 0.2);
			col = mix(col, graze * (0.95 + 0.1 * step(0.7, vnoise(p / (2.0 * px), 61u))), 0.8);
		}

		// fields: the same parcels the backend lines orchards up with
		if (A.r > 0.02) {
			float fscale = exp2(max(0.0, rf_symbol_level - 1.0));
			Parcel P = parcel_at(p, 380.0 * rf_field_size * fscale, 34.0 * rf_field_size * fscale);
			float cult = texture(rf_ground_a, P.c / rf_world_size).r;
			if (unit(P.ph) < cult) {
				ivec2 ct = clamp(ivec2(P.c / rf_base_spacing), ivec2(0), ivec2(rf_base_size) - 1);
				int cb = int(floor(texelFetch(rf_ground_c, ct, 0).r * 255.0 + 0.5));
				int crop = unit(rehash(P.ph, 5u)) < 0.62 ? (cb & 15) : (cb >> 4);
				// cooler land ripens later, and every farmer keeps his own calendar
				float month = rf_season * 12.0 + (12.0 - T) * 0.08 + (unit(rehash(P.ph, 6u)) - 0.5) * 1.1;
				vec3 fc = crop_colour(crop, month) * (0.93 + 0.14 * unit(rehash(P.ph, 7u)));
				if (crop == 5) fc *= 0.9 + 0.2 * step(0.5, fract(P.v / 6.0 + unit(rehash(P.ph, 8u))));
				bool rows = crop == 2 || crop == 4 || crop == 7 || crop == 9 || crop == 11;
				if (rows && px < 1.4) fc *= 0.86 + 0.14 * step(0.45, fract(P.v / 2.6));
				// furrows along the strip, and soil patches that keep a field from reading as flat paint
				else if (px * 14.0 < P.wid) fc *= 0.965 + 0.05 * step(0.5, fract(P.v / max(2.6, px * 2.5) + unit(rehash(P.ph, 9u))));
				fc *= 0.97 + 0.05 * step(0.55, vnoise(p / (11.0 * rf_level_scale), 101u + (P.ph & 7u)));
				float border = max(px * 0.9, 1.0) * rf_level_scale * 0.7;
				bool baulk = abs(P.v) > P.wid * 0.5 - border || abs(P.u) > P.len * 0.5 - border;
				if (baulk && px * 8.0 < P.wid) fc = mix(fc, vec3(0.46, 0.52, 0.30), 0.55);
				if (P.edge < max(LANE_HALF_WIDTH * fscale, px * 0.6)) fc = mix(vec3(0.61, 0.57, 0.41), vec3(0.66, 0.40, 0.26), laterite);
				col = fc;
			}
		}

		// built-up ground
		// only dense built-up land keeps its ground at coarse levels, where small places lose their symbols
		if (A.b > edge_noise * 0.7 + 0.15 + 0.08 * max(0.0, rf_symbol_level - 1.0)) col = mix(mix(vec3(0.63, 0.58, 0.50), vec3(0.55, 0.52, 0.48), step(0.6, vnoise(p / (4.0 * rf_level_scale), 71u))), vec3(0.64, 0.42, 0.30), laterite * 0.8);

		// beaches where low ground meets the sea
		// beaches: a strip above the sea's edge, as wide as the shore is gentle
		float above = h - wl;
		float beach_m = above / max(slope, 1e-3);
		if (abs(wl - rf_sea_level) < 0.5 && beach_m < 25.0 + 30.0 * n2 + px * 1.5 && slope < 0.35) col = mix(col, vec3(0.89, 0.82, 0.62), 0.9);

		// snow by the temperature now; steep faces shed it
		float tn = temperature_now(T) + rf_snow_shift + (n1 - 0.5) * 3.0;
		float snow = step(tn, -1.0) * (1.0 - step(1.25, slope));
		if (snow > 0.5) col = mix(vec3(0.93, 0.95, 0.99), vec3(0.83, 0.87, 0.95), step(0.6, vnoise(p / (10.0 * rf_level_scale), 81u)));
		else if (tn < 0.5 && tn > -1.0) col = mix(col, vec3(0.86, 0.88, 0.92), 0.45);

		if (show_borders) {
			float here = texelFetch(rf_ground_c, clamp(ivec2(p / rf_base_spacing), ivec2(0), ivec2(rf_base_size) - 1), 0).b;
			vec2 q = p + vec2(px, px) * 1.5;
			float there = texelFetch(rf_ground_c, clamp(ivec2(q / rf_base_spacing), ivec2(0), ivec2(rf_base_size) - 1), 0).b;
			if (here != there) col = mix(col, vec3(0.85, 0.2, 0.2), 0.8);
		}

		// towns glow faintly at night
		EMISSION = vec3(1.0, 0.72, 0.38) * A.b * rf_night * 0.25 * step(0.55, vnoise(p / (3.0 * rf_level_scale), 91u));
	}
	if (debug_mix > 0.0) col = mix(col, texture(debug_tex, uvf).rgb, debug_mix);

	ALBEDO = to_linear(col);
	NORMAL = normalize((VIEW_MATRIX * vec4(n, 0.0)).xyz);
	ROUGHNESS = id;
	SPECULAR = 0.0;
}
