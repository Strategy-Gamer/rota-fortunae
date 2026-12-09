// Ground, sea and lakes: the body of terrain.gdshader. One camera-following
// grid displaced by the height; everything the ground shows (land use, fields, woods, snow, shores, water
// depth) is decided per pixel from the backend's layers. Each land use covers the share of the ground its
// layer gives it, in patches of a noise fixed in the world, so the same places are wooded at every zoom;
// octaves of it too small to see fade out as the view pulls back. Every pattern is drawn at its own size
// or at the power of two of it that spans a few pixels, blending into the next as the view zooms, so an
// area keeps its look.

uniform float rf_sea_level = 0.0;
uniform float rf_field_size = 1.0;
uniform float rf_field_tone = 1.0;    // how strongly fields stand out from the grass around them
uniform float rf_drought = 0.7;
uniform float rf_hedgerows = 0.3;     // share of field sides a hedge runs along
uniform float rf_orchard_spacing = 7.0;
uniform bool show_borders = false;
uniform sampler2D rf_noise_128 : filter_linear, repeat_enable; // top-left 128x128 of rf_noise for octave 3
uniform sampler2D rf_crop_lut : filter_linear, repeat_enable;  // 128x12 pre-baked seasonal crop colours (x: month/12, y: crop)
uniform vec2 grid_origin = vec2(0.0);
uniform float grid_spacing = 10.0;
uniform bool rf_grid_swap = false;
uniform vec4 rf_grid_clip = vec4(-1e12, -1e12, 1e12, 1e12);
uniform int rf_grid_vt_level = 0;
uniform vec4 rf_land_a = vec4(0.0);
uniform float rf_land_inv_norm = 1.0;
uniform vec2 rf_grass_summer = vec2(0.0);
uniform vec2 rf_grass_winter = vec2(0.0);
uniform vec2 rf_season_cos = vec2(0.0);
uniform float rf_grain_inv[7]; // 1 / (size * lod_k(size, 2.0)) for 24, 14, 11, 10, 6, 4, 3 m
uniform vec3 rf_sun_light = vec3(1.0);
uniform vec3 rf_ambient_light = vec3(0.3);
uniform int rf_vt_debug = 0; // 1 tints each page level, 2 also outlines the pages

varying vec3 v_world;
varying float v_swing;

const uint SALT_PARCEL = 8193u;
const float LANE_HALF_WIDTH = 1.25;
const float BLOCK_M = 380.0;        // field blocks and strips at field size 1
const float STRIP_M = 34.0;
const float PATCH_M = 128.0;        // the land noise's finest octave; each next is four times wider
const float CROP_A_SHARE = 0.62;    // the share of fields growing the first of a place's two crops
const float FADE_PX = 1.0;          // an octave of it fades out between this many pixels per lattice step
const float FULL_PX = 2.67;         // and this many: on the map, woods break up into masses only far out
const float MAP_FIELD_K = 8.0;      // the map draws fields this many times life size, at every zoom
const float FIELD_PX = 1.67;        // strips of fields narrower than this give way one by one to their block's crop
const float FIELD_GONE_PX = 0.67;   // and all have below this
const int NOISE_N = 256;

// Four independent value noises on a lattice of spacing 1/inv_s (128 period, for the widest octave).
vec4 tnoise128(vec2 p, float inv_s, vec2 shift) {
	vec2 q = p * inv_s + shift;
	vec2 i = floor(q);
	vec2 f = q - i;
	f = f * f * (3.0 - 2.0 * f);
	return textureLod(rf_noise_128, (i + f + 0.5) * (1.0 / 128.0), 0.0);
}

// Vectorized standard normal CDF approximation (max error < 2e-4 on [-3, 3]), replacing a 25-entry LUT.
vec3 land_cdf3(vec3 z) {
	vec3 x = clamp(z, vec3(-3.0), vec3(3.0));
	vec3 t = x * (0.79788456 + 0.0356774 * x * x);
	return vec3(1.0) / (vec3(1.0) + exp(-2.0 * t));
}

// Three independent land noises, each mapped through its distribution so a threshold t covers a share t:
// octaves of value noise from PATCH_M up, with weights precomputed on the CPU.
vec3 land_noise(vec2 p) {
	if (rf_land_a == vec4(0.0)) return vec3(0.5);
	vec3 n = vec3(0.0);
	if (rf_land_a.x > 0.0) {
		const vec2 sh = vec2(17.31, 5.79);
		vec2 warp = tnoise256(p, 1.0 / 128.0, sh + vec2(41.0, 23.0)).ba - 0.5;
		n += rf_land_a.x * (tnoise256(p + warp * (128.0 * 0.8), 1.0 / 128.0, sh).rgb - 0.5);
	}
	if (rf_land_a.y > 0.0) {
		const vec2 sh = vec2(17.31, 5.79) * 2.0;
		vec2 warp = tnoise256(p, 1.0 / 512.0, sh + vec2(41.0, 23.0)).ba - 0.5;
		n += rf_land_a.y * (tnoise256(p + warp * (512.0 * 0.8), 1.0 / 512.0, sh).rgb - 0.5);
	}
	if (rf_land_a.z > 0.0) {
		const vec2 sh = vec2(17.31, 5.79) * 3.0;
		vec2 warp = tnoise256(p, 1.0 / 2048.0, sh + vec2(41.0, 23.0)).ba - 0.5;
		n += rf_land_a.z * (tnoise256(p + warp * (2048.0 * 0.8), 1.0 / 2048.0, sh).rgb - 0.5);
	}
	if (rf_land_a.w > 0.0) {
		const vec2 sh = vec2(17.31, 5.79) * 4.0;
		vec2 warp = tnoise128(p, 1.0 / 8192.0, sh + vec2(41.0, 23.0)).ba - 0.5;
		n += rf_land_a.w * (tnoise128(p + warp * (8192.0 * 0.8), 1.0 / 8192.0, sh).rgb - 0.5);
	}
	return land_cdf3(n * rf_land_inv_norm);
}

// Value noise for texture of a given size index (0:24, 1:14, 2:11, 3:10, 4:6, 5:4, 6:3 m), read from rf_noise.
float tgrain(vec2 p, int idx, vec2 shift) {
	return tnoise256(p, rf_grain_inv[idx], shift).r;
}

struct Parcel {
	uint bh;
	uint ph;
	vec2 c;
	float u;
	float v;
	float len;
	float wid;
	float edge;
	vec2 seed; // the block's
};

// Whether the lanes between field blocks of layout fk span a pixel, and are drawn as lines.
bool lanes_drawn(float fk) {
	return LANE_HALF_WIDTH * fk * 2.0 >= rf_mpp;
}

// The nearest jittered Voronoi field block at p: its hash, grid cell and seed position.
void block_at(vec2 p, float block, out uint bh, out ivec2 bi, out vec2 seed) {
	vec2 b = p / block;
	ivec2 i0 = ivec2(floor(b));
	float best = 1e30;
	bi = i0;
	bh = 0u;
	seed = vec2(0.0);
	for (int j = -1; j <= 1; j++) {
		for (int i = -1; i <= 1; i++) {
			ivec2 c = i0 + ivec2(i, j);
			uint hh = hash2(c.x, c.y, SALT_PARCEL);
			vec2 q = vec2(c) + vec2(0.15) + 0.7 * halves(hh);
			float d = dot(q - b, q - b);
			if (d < best) {
				best = d;
				bi = c;
				bh = hh;
				seed = q * block;
			}
		}
	}
}

// The strip parcel inside a known field block. The distance to the block's edge is found only where lanes are drawn.
Parcel strip_in_block(RfSite site, vec2 p, uint bh, ivec2 bi, vec2 seed, float block, float strip, bool edges) {
	Parcel r;
	r.edge = 1e30;
	if (edges) {
		vec2 b = p / block;
		vec2 q0 = seed / block;
		for (int j = -1; j <= 1; j++) {
			for (int i = -1; i <= 1; i++) {
				if (i == 0 && j == 0) continue;
				ivec2 c = bi + ivec2(i, j);
				uint hh = hash2(c.x, c.y, SALT_PARCEL);
				vec2 o = vec2(c) + vec2(0.15) + 0.7 * halves(hh);
				r.edge = min(r.edge, dot((q0 + o) * 0.5 - b, normalize(o - q0)));
			}
		}
		r.edge *= block;
	}
	r.bh = bh;
	r.seed = seed;
	float fa = floor(rf_site_c_off(site, seed - p).g * 255.0 + 0.5);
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

vec3 crop_colour(int crop, float month) {
	return textureLod(rf_crop_lut, vec2(month * (1.0 / 12.0), (float(min(crop, 11)) + 0.5) * (1.0 / 12.0)), 0.0).rgb;
}

vec3 wild_grass(float T, float ai, float wet, bool south) {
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
	float summer = south ? rf_grass_summer.y : rf_grass_summer.x;
	c = mix(c, dry * 1.06, summer * rf_drought * (1.0 - wet) * smoothstep(0.3, 1.1, ai) * 0.75);
	float winter = south ? rf_grass_winter.y : rf_grass_winter.x;
	c = mix(c, c * vec3(0.92, 0.88, 0.8) + vec3(0.04, 0.03, 0.02), winter * smoothstep(14.0, 6.0, T) * 0.6);
	return mix(c, tundra, smoothstep(3.0, -3.0, T));
}

vec3 natural_ground(float T, float ai, float wet, vec2 p, bool south) {
	return wild_grass(T, ai, wet, south) * (0.94 + 0.12 * tgrain(p, 0, vec2(11.3, 37.1)));
}

// A field's colour: its crop in season, its rows, and the orchards, hedges, baulks and lanes it has,
// each drawn once it spans a pixel and otherwise blended in by the share of the field it covers.
// share is the chance it grows the first of its two crops, and tone its block's brightness.
vec3 field_colour(RfSite site, Parcel P, vec2 p, float T, float laterite, float fk, float px, float season, float share, float tone) {
	int cb = int(floor(rf_site_c_off(site, P.c - p).r * 255.0 + 0.5));
	int crop = unit(rehash(P.ph, 5u)) < share ? (cb & 15) : (cb >> 4);
	// cooler land ripens later, and every farmer keeps his own calendar
	float month = season * 12.0 + (12.0 - T) * 0.08 + (unit(rehash(P.ph, 6u)) - 0.5) * 1.1;
	vec3 fc = crop_colour(crop, month) * (0.93 + 0.14 * unit(rehash(P.ph, 7u))) * tone;
	if (crop == 5) fc *= 0.9 + 0.2 * step(0.5, fract(P.v / (6.0 * fk) + unit(rehash(P.ph, 8u))));
	bool rows = crop == 2 || crop == 4 || crop == 7 || crop == 9 || crop == 11;
	if (rows && px < 1.4) fc *= 0.86 + 0.14 * step(0.45, fract(P.v / 2.6));
	// furrows along the strip, and soil patches that keep a field from reading as flat paint
	else if (px * 14.0 < P.wid) fc *= 0.965 + 0.05 * step(0.5, fract(P.v / max(2.6, px * 2.5) + unit(rehash(P.ph, 9u))));
	fc *= 0.97 + 0.05 * step(0.55, tgrain(p, 2, vec2(float(P.ph & 7u) * 19.7 + 3.1, float((P.ph >> 3u) & 7u) * 13.3 + 7.9)));

	// olive groves and orchards: crowns in rows across the parcel
	if (crop == 3 || crop == 4) {
		float sp = rf_orchard_spacing * fk;
		float rad = crop == 3 ? 0.36 : 0.4;
		vec3 cc = crop == 3 ? vec3(0.486, 0.549, 0.353) : vec3(0.424, 0.604, 0.227);
		if (sp >= 2.0 * px) {
			vec2 f = vec2(P.u, P.v) / sp;
			f -= floor(f) + 0.5;
			float rr = length(f) / rad;
			bool inner = abs(P.v) < P.wid * 0.5 - sp * 0.6 && abs(P.u) < P.len * 0.5 - sp * 0.6;
			if (inner && rr < 1.0) fc = cc * (1.04 - 0.16 * rr * rr);
		} else {
			fc = mix(fc, cc * 0.96, PI * rad * rad * max(0.0, 1.0 - 1.2 * sp * (1.0 / P.wid + 1.0 / P.len)));
		}
	}
	// a hedge runs the whole length of a field's side, or not at all
	if (unit(rehash(P.ph, P.v > 0.0 ? 11u : 12u)) < rf_hedgerows * 0.3) {
		float hedge = 3.0 * fk;
		vec3 hc = vec3(0.302, 0.478, 0.173) * (0.85 + 0.25 * step(0.5, fract(P.u / (5.0 * fk))));
		if (hedge >= px) {
			if (abs(P.v) > P.wid * 0.5 - hedge) fc = hc;
		} else {
			fc = mix(fc, hc, hedge / (P.wid * 0.5));
		}
	}
	vec3 baulk = vec3(0.46, 0.52, 0.30);
	float bw = fk;
	if (bw >= px * 0.8) {
		if (abs(P.v) > P.wid * 0.5 - bw || abs(P.u) > P.len * 0.5 - bw) fc = mix(fc, baulk, 0.55);
	} else {
		fc = mix(fc, baulk, 0.55 * 2.0 * bw * (1.0 / P.wid + 1.0 / P.len));
	}
	vec3 lane = mix(vec3(0.61, 0.57, 0.41), vec3(0.66, 0.40, 0.26), laterite);
	float lw = LANE_HALF_WIDTH * fk;
	if (lanes_drawn(fk)) {
		if (P.edge < lw) fc = lane;
	} else {
		fc = mix(fc, lane, 4.0 * lw / (BLOCK_M * rf_field_size * fk));
	}
	return fc;
}

// The ground around c, a block's seed or a point, drawn as one field with strips of this width.
Parcel whole(vec2 c, uint h, float strip) {
	Parcel q;
	q.bh = h;
	q.ph = h;
	q.c = c;
	q.u = 0.0;
	q.v = 0.0;
	q.wid = strip;
	q.len = 4.0 * strip; // a strip's fields run two to six strips long
	q.edge = 1e30;
	q.seed = c;
	return q;
}

// Fields at the map's one size, so they hold still as the view zooms. Pulling back, fields too thin to
// draw give way one by one to their block's main crop, and blocks too small to draw to the place's.
vec3 map_fields(RfSite site, vec2 p, float T, float laterite, float px, float season) {
	float fk = MAP_FIELD_K;
	float strip = STRIP_M * rf_field_size * fk;
	float block = BLOCK_M * rf_field_size * fk;
	float show_block = smoothstep(FADE_PX, FULL_PX, block / px);
	if (show_block > 0.0) {
		uint bh;
		ivec2 bi;
		vec2 seed;
		block_at(p, block, bh, bi, seed);
		if (unit(rehash(bh, 16u)) < show_block) {
			// each block has its own mix of the two crops and its own brightness
			float share = CROP_A_SHARE + (unit(rehash(bh, 14u)) - 0.5) * 0.64;
			float tone = 0.96 + 0.08 * unit(rehash(bh, 15u));
			float strip_show = smoothstep(FIELD_GONE_PX, FIELD_PX, strip / px);
			Parcel P;
			if (strip_show > 0.0) {
				P = strip_in_block(site, p, bh, bi, seed, block, strip, lanes_drawn(fk));
				if (unit(rehash(P.ph, 16u)) >= strip_show) {
					P = whole(seed, rehash(bh, 17u), strip);
					share = step(0.5, share);
				}
			} else {
				P = whole(seed, rehash(bh, 17u), strip);
				share = step(0.5, share);
			}
			return field_colour(site, P, p, T, laterite, fk, px, season, share, tone);
		}
	}
	return field_colour(site, whole(p, 0u, strip), p, T, laterite, fk, px, season, 1.0, 1.0);
}

void vertex() {
	vec2 vxz = rf_grid_swap ? vec2(VERTEX.z, -VERTEX.x) : VERTEX.xz;
	vec2 xz = grid_origin + vxz * grid_spacing;
	if (xz.x < rf_grid_clip.x || xz.x > rf_grid_clip.z || xz.y < rf_grid_clip.y || xz.y > rf_grid_clip.w || !rf_inside(xz)) {
		float y = rf_sea_level - 40.0;
		VERTEX = vec3(xz.x, y * rf_exag, xz.y);
		v_world = vec3(xz.x, y, xz.y);
		v_swing = 0.0;
	} else {
		VtHit vh = vt_find(xz, rf_grid_vt_level);
		vec2 hd = textureLod(rf_vt_hw, vh.uvw, 0.0).rg;
		if (rf_grid_vt_level == rf_vt_level && rf_vt_blend > 0.0 && vh.level == rf_vt_level) {
			hd = mix(hd, textureLod(rf_vt_hw, vt_find(xz, rf_vt_level + 1).uvw, 0.0).rg, rf_vt_blend);
		}
		VERTEX = vec3(xz.x, (hd.x + max(hd.y, 0.0)) * rf_exag, xz.y);
		v_world = vec3(xz.x, hd.x, xz.y);
		v_swing = textureLod(rf_vt_c, vh.uvw, 0.0).a * SWING_MAX;
	}
}

void fragment() {
	vec2 r = v_world.xz;
	if (!rf_inside(r)) {
		discard;
	}
	RfSite site = rf_site(r);
	bool near_land;
	vec4 hwg = rf_site_hwg(site, near_land);
	float h = hwg.x;
	float depth = hwg.y;
	float px = rf_mpp;
	vec3 n;
	vec3 col;
	vec3 emit = vec3(0.0);
	if (depth > 0.0) {
		bool lake = depth < 70.0 && (h + depth) > rf_sea_level + 0.5;
		vec3 shallow = lake ? vec3(0.34, 0.62, 0.58) : vec3(0.36, 0.73, 0.71);
		vec3 mid = lake ? vec3(0.22, 0.46, 0.52) : vec3(0.19, 0.51, 0.63);
		vec3 deep = vec3(0.11, 0.30, 0.50);
		vec3 abyss = vec3(0.07, 0.18, 0.37);
		col = mix(shallow, mid, smoothstep(0.0, 7.0, depth));
		col = mix(col, deep, smoothstep(7.0, 70.0, depth));
		col = mix(col, abyss, smoothstep(70.0, 700.0, depth));
		// banded depth, like a chart
		col *= 0.96 + 0.04 * step(0.5, fract(log2(depth + 1.0) * 1.5));
		// the map's water is calm: only a line of surf, wherever the next pixel over is land
		if (near_land && rf_site_surf(site, max(rf_fine_spacing * 0.75, px))) col = mix(col, vec3(0.93, 0.96, 0.95), 0.85);
		n = vec3(0.0, 1.0, 0.0);
	} else {
		vec2 grad = hwg.zw;
		n = normalize(vec3(-grad.x * rf_exag, 1.0, -grad.y * rf_exag));
		float slope = length(grad);
		float wl = h + depth;

		vec4 A = rf_site_a(site);
		vec4 B = rf_site_b(site);
		float T = B.r * 60.0 - 25.0;
		float ai = B.g * 2.0;
		float wet = B.b;
		float rock = B.a;
		bool south = r.y > rf_equator_z;
		float season = south ? fract(rf_season + 0.5) : rf_season;
		float temp_now = T - v_swing * (south ? rf_season_cos.y : rf_season_cos.x) + rf_snow_shift;
		vec2 p = rf_detail(r);

		// three independent land noises: fields and woods take the two ends of one, so they keep apart in
		// masses; one sorts the other land uses; one places rock, sand and snow edges
		vec3 land = land_noise(p);
		float v = land.y;
		float v2 = land.z;
		// red tropical earth wherever it isn't desert
		float laterite = smoothstep(19.0, 24.0, T) * smoothstep(0.35, 0.8, ai);
		// woods yield to fields, built-up ground and pasture where the layers overlap
		float woods = max(min(A.g, 1.0 - A.r - A.b - A.a), 0.0);
		// every land use but fields has trees over its ground: a share `stand` of sites grows one
		float stand = -1.0;
		float scrub = 0.0;
		bool garden = false;
		bool is_forest = false;
		vec3 floor_col = vec3(0.0);
		if (land.x < A.r) {
			col = map_fields(site, p, T, laterite, px, season);
			col = mix(wild_grass(T, ai, wet, south), col, rf_field_tone);
		} else if (land.x > 1.0 - woods) {
			floor_col = mix(vec3(0.26, 0.39, 0.19), vec3(0.20, 0.33, 0.17), tgrain(p, 4, vec2(51.7, 17.3)));
			floor_col = mix(floor_col, floor_col * vec3(1.05, 1.22, 0.85), laterite);
			col = natural_ground(T, ai, wet, p, south) * 0.8;
			is_forest = true;
			stand = 1.0;
		} else {
			// the ground between, in proportion to what the fields and woods leave of it
			float rest = max(1.0 - A.r - woods, 0.05);
			float to_urban = A.b / rest;
			float to_pasture = to_urban + A.a / rest;
			if (v < to_urban) {
				col = mix(mix(vec3(0.63, 0.58, 0.50), vec3(0.55, 0.52, 0.48), step(0.6, tgrain(p, 5, vec2(71.1, 23.9)))), vec3(0.64, 0.42, 0.30), laterite * 0.8);
				stand = rf_garden_trees * 0.3;
				garden = true;
			} else if (v < to_pasture) {
				vec3 graze = mix(vec3(0.60, 0.66, 0.36), vec3(0.66, 0.64, 0.42), smoothstep(0.4, 1.2, ai) * rf_drought * 0.5 + 0.2);
				col = graze * (0.95 + 0.1 * step(0.7, tgrain(p, 5, vec2(61.3, 41.7))));
				stand = rf_lone_trees;
			} else {
				// open country: bare rock where the ground is rocky, scrub and the odd tree elsewhere
				scrub = rf_shrubs * 0.35 * smoothstep(0.15, 0.5, ai) * smoothstep(4.0, 12.0, T);
				if (v2 < rock) {
					vec3 rock_col = mix(vec3(0.55, 0.52, 0.48), vec3(0.66, 0.62, 0.56), tgrain(p, 1, vec2(41.9, 59.3)));
					col = mix(rock_col, vec3(0.45, 0.42, 0.40), smoothstep(0.9, 1.6, slope));
				} else {
					col = natural_ground(T, ai, wet, p, south);
				}
				stand = rf_lone_trees;
			}
		}
		// one call for every land use, so the shader carries it once
		if (stand >= 0.0) col = trees(p, col, floor_col, is_forest, T, ai, wet, rock, stand, scrub, garden, south, temp_now);

		// beaches: a strip above the sea's edge, as wide as the shore is gentle, where the ground downhill
		// does run into the sea (low inland ground otherwise reads as shore)
		float above = h - wl;
		float beach_m = above / max(slope, 1e-3);
		if (abs(wl - rf_sea_level) < 0.5 && beach_m < 25.0 + 30.0 * v2 && slope < 0.35) {
			vec2 shore = rf_hw(r + normalize(n.xz + vec2(1e-6, 0.0)) * (beach_m * 1.5 + px), rf_mpp);
			if (shore.y > shore.x) col = mix(col, vec3(0.89, 0.82, 0.62), 0.9);
		}

		// snow by the temperature now; steep faces shed it
		float tn = temp_now + (v2 - 0.5) * 3.0;
		float snow = step(tn, -1.0) * (1.0 - step(1.25, slope));
		if (snow > 0.5) col = mix(vec3(0.93, 0.95, 0.99), vec3(0.83, 0.87, 0.95), step(0.6, tgrain(p, 3, vec2(81.7, 13.1))));
		else if (tn < 0.5 && tn > -1.0) col = mix(col, vec3(0.86, 0.88, 0.92), 0.45);
		// hillshade: the toon light leaves every slope that faces the sun as bright as the plain
		col *= relief_light(n);

		if (show_borders) {
			float here = rf_site_c_off(site, vec2(0.0)).b;
			float there = rf_site_c_off(site, vec2(px, px) * 1.5).b;
			if (here != there) col = mix(col, vec3(0.85, 0.2, 0.2), 0.8);
		}

		// towns glow faintly at night
		if (rf_night > 0.0 && A.b > 0.0) {
			emit = vec3(1.0, 0.72, 0.38) * A.b * rf_night * 0.25 * step(0.55, tgrain(p, 6, vec2(91.3, 67.1)));
		}
	}
	if (rf_vt_debug > 0) {
		VtHit vt = vt_find(r, rf_vt_level);
		const vec3 tint[4] = vec3[4](vec3(0.2, 0.5, 1.0), vec3(0.2, 0.9, 0.3), vec3(1.0, 0.8, 0.1), vec3(1.0, 0.25, 0.2));
		col = mix(col, tint[(vt.level - rf_vt_level) % 4], vt.level == rf_vt_level ? 0.15 : 0.45);
		vec2 edge = min(vt.in_page, 1.0 - vt.in_page) * VT_TEXEL0 * VT_PAGE_DATA * exp2(float(vt.level)) / px;
		if (rf_vt_debug > 1 && min(edge.x, edge.y) < 1.0) col = vec3(1.0, 0.1, 0.6);
	}

#ifdef RF_UNSHADED
	float l = clamp(dot(n, rf_sun_dir), 0.0, 1.0);
	float band = l > 0.5 ? 1.0 : (l > 0.2 ? 0.66 : (l > 0.03 ? 0.36 : 0.0));
	ALBEDO = to_linear(col) * (rf_ambient_light + rf_sun_light * band) + emit;
#else
	ALBEDO = to_linear(col);
	EMISSION = emit;
	NORMAL = normalize((VIEW_MATRIX * vec4(n, 0.0)).xyz);
	SPECULAR = 0.0;
#endif
}
