// Ground, sea and lakes: the body of terrain.gdshader and terrain_planet.gdshader. One camera-following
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
uniform sampler2D rf_noise : filter_linear, repeat_enable; // NOISE_N square of random bytes
uniform vec2 grid_origin = vec2(0.0);
uniform float grid_spacing = 10.0;
#ifdef RF_PLANET
uniform int rf_vt_debug = 0; // 1 tints each page level, 2 also outlines the pages
#else
uniform sampler2D debug_tex : filter_nearest, repeat_disable;
uniform float debug_mix = 0.0;
#endif

varying vec3 v_world;
varying float v_swing;

const uint SALT_PARCEL = 8193u;
const float LANE_HALF_WIDTH = 1.25;
const float BLOCK_M = 380.0;        // field blocks and strips at field size 1
const float STRIP_M = 34.0;
const float PATCH_M = 128.0;        // the land noise's finest octave; each next is four times wider
const float CROP_A_SHARE = 0.62;    // the share of fields growing the first of a place's two crops
#ifdef RF_PLANET
const float FADE_PX = 1.0;          // an octave of it fades out between this many pixels per lattice step
const float FULL_PX = 2.67;         // and this many: on the map, woods break up into masses only far out
const float MAP_FIELD_K = 8.0;      // the map draws fields this many times life size, at every zoom
const float FIELD_PX = 1.67;        // strips of fields narrower than this give way one by one to their block's crop
const float FIELD_GONE_PX = 0.67;   // and all have below this
#else
const float FIELD_PX = 2.5;         // the narrowest a strip of fields is drawn
const float FADE_PX = 3.0;
const float FULL_PX = 8.0;
#endif
const int NOISE_N = 256;
const float NOISE_WRAP_M = 1048576.0; // the planet's rf_detail period, so the noise has no seam where it wraps
const float LAND_W[4] = float[4](0.1408, 0.1971, 0.2759, 0.3863);
const float NOISE_SIGMA = 0.2153;   // standard deviation of one octave of tnoise
// the distribution of land_noise's normalised sum at -3, -2.75 .. 3, which maps it to uniform; within
// two hundredths for any octaves faded out
const float LAND_CDF[25] = float[25](0.0, 0.0014, 0.0041, 0.0098, 0.0207, 0.0394, 0.0684, 0.1098, 0.1652, 0.2341, 0.3151, 0.4052, 0.5,
	0.5948, 0.6849, 0.7659, 0.8348, 0.8902, 0.9316, 0.9606, 0.9793, 0.9902, 0.9959, 0.9986, 1.0);

// How many lattice points of this spacing the noise repeats after: a power of two, as the spacings are.
int noise_period(float spacing_m) {
	return min(NOISE_N, int(NOISE_WRAP_M / spacing_m + 0.5));
}

// Four independent value noises on a lattice of spacing_m, read from rf_noise: its texels are the
// lattice points. Smoothing the position within a texel gives the hardware's bilinear blend a
// smoothstep's shape; a lattice repeating sooner than the texture blends its corners by hand.
vec4 tnoise(vec2 p, float spacing_m, vec2 shift) {
	vec2 q = p / spacing_m + shift;
	vec2 i = floor(q);
	vec2 f = q - i;
	f = f * f * (3.0 - 2.0 * f);
	int n = noise_period(spacing_m);
	if (n == NOISE_N) return textureLod(rf_noise, (mod(i, float(NOISE_N)) + f + 0.5) / float(NOISE_N), 0.0);
	ivec2 c = ivec2(i) & ivec2(n - 1);
	ivec2 c1 = (c + 1) & ivec2(n - 1);
	vec4 a = texelFetch(rf_noise, c, 0);
	vec4 b = texelFetch(rf_noise, ivec2(c1.x, c.y), 0);
	vec4 d = texelFetch(rf_noise, ivec2(c.x, c1.y), 0);
	vec4 e = texelFetch(rf_noise, c1, 0);
	return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
}

float land_cdf(float z) {
	float x = clamp((z + 3.0) / 6.0, 0.0, 1.0) * 24.0;
	int i = min(int(x), 23);
	return mix(LAND_CDF[i], LAND_CDF[i + 1], x - float(i));
}

// Three independent land noises, each mapped through its distribution so a threshold t covers a share t:
// octaves of value noise from PATCH_M up. An octave fades out as its lattice shrinks to a few pixels,
// so it never aliases and nothing jumps as the view zooms; the sum is rescaled to the octaves left, so
// the shares still hold. The widest octave isn't rescaled for: as it fades too, every point tends to the
// middle of the noise, and shows the land use with the most of the ground there.
vec3 land_noise(vec2 p, float px) {
	vec3 n = vec3(0.0);
	float var = 0.0;
	float s = PATCH_M;
	for (int j = 0; j < 4; j++) {
		float a = LAND_W[j] * smoothstep(FADE_PX, FULL_PX, s / px);
		if (a > 0.0) {
			vec2 shift = vec2(17.31, 5.79) * float(j + 1);
			// a noise of the octave's own size wiggles it, so its blobs don't line up with the lattice
			vec2 warp = tnoise(p, s, shift + vec2(41.0, 23.0)).ba - 0.5;
			n += a * (tnoise(p + warp * s * 0.8, s, shift).rgb - 0.5);
		}
		var += j == 3 ? LAND_W[j] * LAND_W[j] : a * a;
		s *= 4.0;
	}
	n /= NOISE_SIGMA * sqrt(var);
	return vec3(land_cdf(n.x), land_cdf(n.y), land_cdf(n.z));
}

// Value noise for texture of a given size, drawn larger as the view pulls back.
float grain(vec2 p, float size_m, uint salt) {
	return vnoise(p / (size_m * lod_k(size_m, 2.0)), salt);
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

// The field block (a jittered Voronoi cell) and the strip parcel p falls in. pr is p in render space.
// The distance to the block's edge is found only where lanes are drawn.
Parcel parcel_at(vec2 p, vec2 pr, float block, float strip, bool edges) {
	vec2 b = p / block;
	ivec2 i0 = ivec2(floor(b));
	float best = 1e30;
	ivec2 bi = i0;
	uint bh = 0u;
	vec2 seed = vec2(0.0);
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
	Parcel r;
	vec2 q0 = seed / block;
	r.edge = 1e30;
	if (edges) {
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
	float fa = floor(rf_layer_c(pr + (seed - p)).g * 255.0 + 0.5);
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

// Each crop's colour at six keyframes a year (Jan, Mar, May, Jul, Sep, Nov); stages hold, then turn over quickly.
const vec3 CROP_KEYS[66] = vec3[66](
	vec3(0.53, 0.54, 0.34), vec3(0.42, 0.61, 0.27), vec3(0.74, 0.71, 0.34), vec3(0.87, 0.79, 0.52), vec3(0.56, 0.43, 0.31), vec3(0.55, 0.50, 0.34), // grain
	vec3(0.56, 0.57, 0.36), vec3(0.50, 0.67, 0.31), vec3(0.85, 0.79, 0.45), vec3(0.89, 0.83, 0.60), vec3(0.60, 0.47, 0.33), vec3(0.58, 0.54, 0.36), // barley
	vec3(0.50, 0.42, 0.33), vec3(0.53, 0.47, 0.34), vec3(0.42, 0.57, 0.28), vec3(0.31, 0.49, 0.22), vec3(0.40, 0.47, 0.22), vec3(0.64, 0.44, 0.22), // vineyard
	vec3(0.57, 0.57, 0.38), vec3(0.55, 0.58, 0.36), vec3(0.63, 0.58, 0.40), vec3(0.66, 0.58, 0.42), vec3(0.64, 0.57, 0.41), vec3(0.58, 0.57, 0.38), // olive grove floor
	vec3(0.50, 0.56, 0.34), vec3(0.50, 0.64, 0.32), vec3(0.46, 0.62, 0.30), vec3(0.52, 0.58, 0.32), vec3(0.52, 0.58, 0.32), vec3(0.52, 0.55, 0.34), // orchard floor
	vec3(0.50, 0.44, 0.33), vec3(0.47, 0.55, 0.32), vec3(0.40, 0.60, 0.30), vec3(0.42, 0.58, 0.28), vec3(0.55, 0.55, 0.32), vec3(0.50, 0.46, 0.33), // gardens
	vec3(0.50, 0.44, 0.34), vec3(0.42, 0.56, 0.60), vec3(0.45, 0.70, 0.35), vec3(0.36, 0.66, 0.26), vec3(0.80, 0.74, 0.38), vec3(0.70, 0.62, 0.44), // rice
	vec3(0.55, 0.45, 0.33), vec3(0.58, 0.46, 0.32), vec3(0.52, 0.60, 0.34), vec3(0.36, 0.56, 0.26), vec3(0.87, 0.86, 0.80), vec3(0.60, 0.52, 0.40), // cotton
	vec3(0.55, 0.60, 0.38), vec3(0.48, 0.66, 0.32), vec3(0.46, 0.68, 0.30), vec3(0.74, 0.73, 0.44), vec3(0.55, 0.64, 0.34), vec3(0.56, 0.60, 0.38), // hay
	vec3(0.64, 0.56, 0.40), vec3(0.54, 0.42, 0.30), vec3(0.52, 0.56, 0.32), vec3(0.30, 0.52, 0.20), vec3(0.76, 0.66, 0.40), vec3(0.66, 0.58, 0.42), // maize
	vec3(0.40, 0.60, 0.26), vec3(0.42, 0.62, 0.26), vec3(0.40, 0.64, 0.26), vec3(0.38, 0.62, 0.24), vec3(0.55, 0.62, 0.32), vec3(0.62, 0.58, 0.36) // sugar cane
);

vec3 crop_colour(int crop, float month) {
	if (crop > 10) return vec3(0.24, 0.44, 0.22); // tea
	float m = mod(month, 12.0) / 2.0;
	int i = int(floor(m));
	float t = smoothstep(0.55, 0.9, fract(m));
	return mix(CROP_KEYS[crop * 6 + i], CROP_KEYS[crop * 6 + (i + 1) % 6], t);
}

vec3 wild_grass(float T, float ai, float wet, float season) {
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
	float summer = smoothstep(0.4, 0.52, season) * (1.0 - smoothstep(0.75, 0.86, season));
	c = mix(c, dry * 1.06, summer * rf_drought * (1.0 - wet) * smoothstep(0.3, 1.1, ai) * 0.75);
	float winter = 1.0 - smoothstep(0.12, 0.28, season) + smoothstep(0.86, 0.98, season);
	c = mix(c, c * vec3(0.92, 0.88, 0.8) + vec3(0.04, 0.03, 0.02), winter * smoothstep(14.0, 6.0, T) * 0.6);
	return mix(c, tundra, smoothstep(3.0, -3.0, T));
}

vec3 natural_ground(float T, float ai, float wet, vec2 p, float season) {
	return wild_grass(T, ai, wet, season) * (0.94 + 0.12 * grain(p, 24.0, 11u));
}

// A field's colour: its crop in season, its rows, and the orchards, hedges, baulks and lanes it has,
// each drawn once it spans a pixel and otherwise blended in by the share of the field it covers.
// share is the chance it grows the first of its two crops, and tone its block's brightness.
vec3 field_colour(Parcel P, vec2 p, vec2 r, float T, float laterite, float fk, float px, float season, float share, float tone) {
	int cb = int(floor(rf_layer_c(r + (P.c - p)).r * 255.0 + 0.5));
	int crop = unit(rehash(P.ph, 5u)) < share ? (cb & 15) : (cb >> 4);
	// cooler land ripens later, and every farmer keeps his own calendar
	float month = season * 12.0 + (12.0 - T) * 0.08 + (unit(rehash(P.ph, 6u)) - 0.5) * 1.1;
	vec3 fc = crop_colour(crop, month) * (0.93 + 0.14 * unit(rehash(P.ph, 7u))) * tone;
	if (crop == 5) fc *= 0.9 + 0.2 * step(0.5, fract(P.v / (6.0 * fk) + unit(rehash(P.ph, 8u))));
	bool rows = crop == 2 || crop == 4 || crop == 7 || crop == 9 || crop == 11;
	if (rows && px < 1.4) fc *= 0.86 + 0.14 * step(0.45, fract(P.v / 2.6));
	// furrows along the strip, and soil patches that keep a field from reading as flat paint
	else if (px * 14.0 < P.wid) fc *= 0.965 + 0.05 * step(0.5, fract(P.v / max(2.6, px * 2.5) + unit(rehash(P.ph, 9u))));
	fc *= 0.97 + 0.05 * step(0.55, grain(p, 11.0, 101u + (P.ph & 7u)));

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

#ifdef RF_PLANET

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
vec3 map_fields(vec2 p, vec2 r, float T, float laterite, float px, float season) {
	float fk = MAP_FIELD_K;
	float strip = STRIP_M * rf_field_size * fk;
	float block = BLOCK_M * rf_field_size * fk;
	float show_block = smoothstep(FADE_PX, FULL_PX, block / px);
	if (show_block > 0.0) {
		Parcel P = parcel_at(p, r, block, strip, lanes_drawn(fk));
		if (unit(rehash(P.bh, 16u)) < show_block) {
			// each block has its own mix of the two crops and its own brightness
			float share = CROP_A_SHARE + (unit(rehash(P.bh, 14u)) - 0.5) * 0.64;
			float tone = 0.96 + 0.08 * unit(rehash(P.bh, 15u));
			if (unit(rehash(P.ph, 16u)) >= smoothstep(FIELD_GONE_PX, FIELD_PX, strip / px)) {
				P = whole(P.seed, rehash(P.bh, 17u), strip);
				share = step(0.5, share);
			}
			return field_colour(P, p, r, T, laterite, fk, px, season, share, tone);
		}
	}
	return field_colour(whole(p, 0u, strip), p, r, T, laterite, fk, px, season, 1.0, 1.0);
}

#endif

void vertex() {
	vec2 xz = grid_origin + VERTEX.xz * grid_spacing;
	vec2 hw = rf_hw(xz, grid_spacing);
	float y = rf_inside(xz) ? max(hw.x, hw.y) : rf_sea_level - 40.0;
	VERTEX = vec3(xz.x, y * rf_exag, xz.y);
	v_world = vec3(xz.x, hw.x, xz.y);
	v_swing = rf_temp_swing(xz);
}

void fragment() {
	vec2 r = v_world.xz;
	if (!rf_inside(r)) {
		discard;
	}
	float season = season_at(r.y);
	float swing = v_swing;
	vec2 p = rf_detail(r);
	RfSite site = rf_site(r);
	vec2 hw = rf_site_hw(site);
	float h = hw.x;
	float wl = hw.y;
	float d = max(rf_fine_spacing * 0.75, rf_mpp);
	vec4 taps = rf_site_slope_taps(site, d);
	float hl = taps.x;
	float hr = taps.y;
	float hu = taps.z;
	float hd = taps.w;
	vec3 n = normalize(vec3((hl - hr) * rf_exag, 2.0 * d, (hu - hd) * rf_exag));
	float slope = length(vec2(hl - hr, hu - hd)) / (2.0 * d);

	vec4 A = rf_site_a(site);
	vec4 B = rf_site_b(site);
	float T = B.r * 60.0 - 25.0;
	float ai = B.g * 2.0;
	float wet = B.b;
	float rock = B.a;
	float px = rf_mpp;

	float depth = wl - h;
	vec3 col;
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
#ifdef RF_PLANET
		// the map's water is calm: only a line of surf, wherever the next pixel over is land
		if (max(max(hl, hr), max(hu, hd)) > wl) col = mix(col, vec3(0.93, 0.96, 0.95), 0.85);
#else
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
#endif
		n = vec3(0.0, 1.0, 0.0);
	} else {
		// three independent land noises: fields and woods take the two ends of one, so they keep apart in
		// masses; one sorts the other land uses; one places rock, sand and snow edges
		vec3 land = land_noise(p, px);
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
		if (land.x < A.r) {
#ifdef RF_PLANET
			col = map_fields(p, r, T, laterite, px, season);
#else
			vec2 ft = lod_blend(STRIP_M * rf_field_size, FIELD_PX);
			float fk = ft.x;
			Parcel P = parcel_at(p, r, BLOCK_M * rf_field_size * fk, STRIP_M * rf_field_size * fk, lanes_drawn(fk));
			// fields of the finer layout take over the coarser one's parcel by parcel
			if (unit(rehash(P.ph, 13u)) < ft.y) {
				fk *= 0.5;
				P = parcel_at(p, r, BLOCK_M * rf_field_size * fk, STRIP_M * rf_field_size * fk, lanes_drawn(fk));
			}
			col = field_colour(P, p, r, T, laterite, fk, px, season, CROP_A_SHARE, 1.0);
#endif
			col = mix(wild_grass(T, ai, wet, season), col, rf_field_tone);
		} else if (land.x > 1.0 - woods) {
			vec3 floor_col = mix(vec3(0.26, 0.39, 0.19), vec3(0.20, 0.33, 0.17), grain(p, 6.0, 51u));
			floor_col = mix(floor_col, floor_col * vec3(1.05, 1.22, 0.85), laterite);
			col = mix(natural_ground(T, ai, wet, p, season) * 0.8, floor_col, canopy_closure(T, ai, wet, rock));
			stand = 1.0;
		} else {
			// the ground between, in proportion to what the fields and woods leave of it
			float rest = max(1.0 - A.r - woods, 0.05);
			float to_urban = A.b / rest;
			float to_pasture = to_urban + A.a / rest;
			if (v < to_urban) {
				col = mix(mix(vec3(0.63, 0.58, 0.50), vec3(0.55, 0.52, 0.48), step(0.6, grain(p, 4.0, 71u))), vec3(0.64, 0.42, 0.30), laterite * 0.8);
				stand = rf_garden_trees * 0.3;
				garden = true;
			} else if (v < to_pasture) {
				vec3 graze = mix(vec3(0.60, 0.66, 0.36), vec3(0.66, 0.64, 0.42), smoothstep(0.4, 1.2, ai) * rf_drought * 0.5 + 0.2);
				col = graze * (0.95 + 0.1 * step(0.7, grain(p, 4.0, 61u)));
				stand = rf_lone_trees;
			} else {
				// open country: bare rock where the ground is rocky, scrub and the odd tree elsewhere
				vec3 rock_col = mix(vec3(0.55, 0.52, 0.48), vec3(0.66, 0.62, 0.56), grain(p, 14.0, 41u));
				rock_col = mix(rock_col, vec3(0.45, 0.42, 0.40), smoothstep(0.9, 1.6, slope));
				scrub = rf_shrubs * 0.35 * smoothstep(0.15, 0.5, ai) * smoothstep(4.0, 12.0, T);
				col = v2 < rock ? rock_col : natural_ground(T, ai, wet, p, season);
				stand = rf_lone_trees;
			}
		}
		// one call for every land use, so the shader carries it once
		if (stand >= 0.0) col = trees(p, col, T, ai, wet, rock, stand, scrub, garden, season, swing);

		// beaches: a strip above the sea's edge, as wide as the shore is gentle, where the ground downhill
		// does run into the sea (low inland ground otherwise reads as shore)
		float above = h - wl;
		float beach_m = above / max(slope, 1e-3);
		if (abs(wl - rf_sea_level) < 0.5 && beach_m < 25.0 + 30.0 * v2 && slope < 0.35) {
			vec2 shore = rf_hw(r + normalize(n.xz + vec2(1e-6, 0.0)) * (beach_m * 1.5 + px), rf_mpp);
			if (shore.y > shore.x) col = mix(col, vec3(0.89, 0.82, 0.62), 0.9);
		}

		// snow by the temperature now; steep faces shed it
		float tn = temperature_now(T, season, swing) + rf_snow_shift + (v2 - 0.5) * 3.0;
		float snow = step(tn, -1.0) * (1.0 - step(1.25, slope));
		if (snow > 0.5) col = mix(vec3(0.93, 0.95, 0.99), vec3(0.83, 0.87, 0.95), step(0.6, grain(p, 10.0, 81u)));
		else if (tn < 0.5 && tn > -1.0) col = mix(col, vec3(0.86, 0.88, 0.92), 0.45);
		// hillshade: the toon light leaves every slope that faces the sun as bright as the plain
		col *= relief_light(n);

		if (show_borders) {
			float here = rf_layer_c(r).b;
			float there = rf_layer_c(r + vec2(px, px) * 1.5).b;
			if (here != there) col = mix(col, vec3(0.85, 0.2, 0.2), 0.8);
		}

		// towns glow faintly at night
		EMISSION = vec3(1.0, 0.72, 0.38) * A.b * rf_night * 0.25 * step(0.55, grain(p, 3.0, 91u));
	}
#ifdef RF_PLANET
	if (rf_vt_debug > 0) {
		VtHit vt = vt_find(r, rf_vt_level);
		const vec3 tint[4] = vec3[4](vec3(0.2, 0.5, 1.0), vec3(0.2, 0.9, 0.3), vec3(1.0, 0.8, 0.1), vec3(1.0, 0.25, 0.2));
		col = mix(col, tint[(vt.level - rf_vt_level) % 4], vt.level == rf_vt_level ? 0.15 : 0.45);
		vec2 edge = min(vt.in_page, 1.0 - vt.in_page) * VT_TEXEL0 * VT_PAGE_DATA * exp2(float(vt.level)) / px;
		if (rf_vt_debug > 1 && min(edge.x, edge.y) < 1.0) col = vec3(1.0, 0.1, 0.6);
	}
#else
	if (debug_mix > 0.0) col = mix(col, texture(debug_tex, r / rf_world_size).rgb, debug_mix);
#endif

	ALBEDO = to_linear(col);
	NORMAL = normalize((VIEW_MATRIX * vec4(n, 0.0)).xyz);
	SPECULAR = 0.0;
}
