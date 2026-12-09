// How the ground shaders read the backend: the planet's virtual texture of pages. Positions are render
// space; rf_detail turns one into the world-anchored coordinate procedural detail is drawn with, so
// detail holds still when the planet's origin moves.

uniform float rf_fine_spacing = 30.0; // metres between the finest ground samples drawn

// One layer per resident page: PAGE_DATA texels plus a gutter of PAGE_GUTTER texels from its neighbours.
uniform sampler2DArray rf_vt_hw : filter_linear, repeat_disable; // RGBA16F: height, water depth (wl - h), gx, gz (gx=1000 on open ocean)
uniform sampler2DArray rf_vt_a : filter_linear, repeat_disable;  // cultivated, forest, urban, pasture
uniform sampler2DArray rf_vt_b : filter_linear, repeat_disable;  // temperature, aridity, wetness, rock
uniform sampler2DArray rf_vt_c : filter_nearest, repeat_disable; // crops, field angle, location hash, temperature swing
// Per level, a toroidal window of (layer, page x, page z, resident), rf_vt_window_x by VT_WINDOW pages.
uniform sampler2D rf_vt_table : filter_nearest, repeat_disable;
uniform vec2 rf_origin_tiles;       // the floating origin in VT_ORIGIN_TILE units
uniform vec2 rf_detail_origin;      // the origin modulo DETAIL_PERIOD
uniform int rf_vt_level = 0;        // the page level the view draws
uniform float rf_vt_blend = 0.0;    // how far the view has zoomed out towards the next level's land use
uniform int rf_vt_pages_x = 1;      // level-0 pages around the world
uniform float rf_depth_m = 1.0;     // the map's north-south extent

// mirror src/physical/planet/planet.h
const float VT_TEXEL0 = 16.0;
const float VT_PAGE_DATA = 64.0;
const float VT_PAGE_GUTTER = 2.0;
const float VT_PAGE_SIDE = 68.0;
const int VT_LEVELS = 11;
uniform int rf_vt_window_x[VT_LEVELS]; // per level, table columns: a divisor of its pages around the world
uniform vec2 rf_vt_oi[VT_LEVELS];      // floor(rf_origin_tiles * (VT_ORIGIN_TILE / page[L]))
uniform vec2 rf_vt_of[VT_LEVELS];      // fract(rf_origin_tiles * (VT_ORIGIN_TILE / page[L]))
uniform int rf_vt_nmask[VT_LEVELS];    // (pages_x(L) - 1) if power of two, else -1
uniform int rf_vt_wmask[VT_LEVELS];    // (window_x[L] - 1) if power of two, else -1
// Scalar uniforms for the active view level (L0) and its parent (L1), avoiding dynamic array indexing on hits.
uniform vec2 rf_vt0_oi = vec2(0.0);
uniform vec2 rf_vt0_of = vec2(0.0);
uniform float rf_vt0_inv_page = 0.0009765625;
uniform float rf_vt0_inv_side = 0.00091911765;
uniform int rf_vt0_nmask = -1;
uniform int rf_vt0_wmask = -1;
uniform int rf_vt0_row = 0;
uniform float rf_vt1_inv_side = 0.00045955882;
uniform int rf_vt1_wmask = -1;
uniform int rf_vt1_row = 64;
const float DETAIL_PERIOD = 1048576.0;
const float SWING_MAX = 32.0;
// mirror planet_pages.gd
const int VT_WINDOW = 64;
const float VT_ORIGIN_TILE = 16384.0;

const float VT_INV_PAGE[11] = float[11](
	1.0 / 1024.0, 1.0 / 2048.0, 1.0 / 4096.0, 1.0 / 8192.0, 1.0 / 16384.0, 1.0 / 32768.0,
	1.0 / 65536.0, 1.0 / 131072.0, 1.0 / 262144.0, 1.0 / 524288.0, 1.0 / 1048576.0
);
const float VT_INV_SIDE_M[11] = float[11](
	1.0 / 1088.0, 1.0 / 2176.0, 1.0 / 4352.0, 1.0 / 8704.0, 1.0 / 17408.0, 1.0 / 34816.0,
	1.0 / 69632.0, 1.0 / 139264.0, 1.0 / 278528.0, 1.0 / 557056.0, 1.0 / 1114112.0
);
const float VT_GUTTER_UV = VT_PAGE_GUTTER / VT_PAGE_SIDE;
const float VT_DATA_UV = VT_PAGE_DATA / VT_PAGE_SIDE;

struct VtHit {
	vec3 uvw;
	int level;
	vec2 in_page; // 0..1 across the page
	ivec2 pg;
};

// The finest resident page at or above level that covers p. Level 10 is always resident.
VtHit vt_find(vec2 p, int level) {
	VtHit hit = VtHit(vec3(0.5, 0.5, 0.0), VT_LEVELS - 1, vec2(0.5), ivec2(0));
	for (int L = level; L < VT_LEVELS; L++) {
		vec2 loc = rf_vt_of[L] + p * VT_INV_PAGE[L];
		vec2 li = floor(loc);
		ivec2 pg = ivec2(rf_vt_oi[L] + li);
		int nmask = rf_vt_nmask[L];
		if (nmask >= 0) {
			pg.x &= nmask;
		} else {
			int n = rf_vt_pages_x >> L;
			pg.x -= n * int(floor((float(pg.x) + 0.5) / float(n))); // the page's centre, as GPUs divide by a reciprocal and n / n can floor to 0
		}
		int wmask = rf_vt_wmask[L];
		int tx = wmask >= 0 ? (pg.x & wmask) : (pg.x % rf_vt_window_x[L]);
		vec4 e = texelFetch(rf_vt_table, ivec2(tx, (L << 6) | (pg.y & (VT_WINDOW - 1))), 0);
		if (e.a > 0.5 && int(e.g) == pg.x && int(e.b) == pg.y) {
			vec2 f = loc - li;
			hit = VtHit(vec3(VT_GUTTER_UV + f * VT_DATA_UV, e.r), L, f, pg);
			break;
		}
	}
	return hit;
}

// The page level whose texels are about scale_m apart, never finer than the view's.
int rf_level_for(float scale_m) {
	return clamp(int(round(log2(max(scale_m, 1e-3) / VT_TEXEL0))), rf_vt_level, VT_LEVELS - 1);
}

vec2 rf_hw(vec2 p, float scale_m) {
	int level = rf_level_for(scale_m);
	VtHit h = vt_find(p, level);
	vec2 hd = textureLod(rf_vt_hw, h.uvw, 0.0).rg;
	if (level == rf_vt_level && rf_vt_blend > 0.0 && h.level == rf_vt_level) {
		hd = mix(hd, textureLod(rf_vt_hw, vt_find(p, level + 1).uvw, 0.0).rg, rf_vt_blend);
	}
	return vec2(hd.x, hd.x + hd.y);
}

vec4 rf_layer_c(vec2 p) {
	return textureLod(rf_vt_c, vt_find(p, rf_vt_level).uvw, 0.0);
}

// Half the yearly temperature swing, which the planet's pages give per place.
float rf_temp_swing(vec2 p) {
	return rf_layer_c(p).a * SWING_MAX;
}

// The page a pixel's ground is read from, found once for every sample it takes about its point.
struct RfSite {
	vec2 p;
	vec3 uvw;
	float inv_side_m; // 1 / layer width in metres, gutters included
	vec3 uvw_up;      // on the next coarser level
	float inv_side_up_m;
	int level;
	bool blended;
};

// Its ground eases into the next level's over each octave of zoom, so a level change moves edges a
// little at a time rather than all at once. Fast path checks the active level and its parent using
// scalar uniforms before falling back to the multi-level search on streaming misses.
RfSite rf_site(vec2 p) {
	vec2 loc = rf_vt0_of + p * rf_vt0_inv_page;
	vec2 li = floor(loc);
	ivec2 pg = ivec2(rf_vt0_oi + li);
	if (rf_vt0_nmask >= 0) {
		pg.x &= rf_vt0_nmask;
	} else {
		int n = rf_vt_pages_x >> rf_vt_level;
		pg.x -= n * int(floor((float(pg.x) + 0.5) / float(n)));
	}
	int tx = rf_vt0_wmask >= 0 ? (pg.x & rf_vt0_wmask) : (pg.x % rf_vt_window_x[rf_vt_level]);
	vec4 e = texelFetch(rf_vt_table, ivec2(tx, rf_vt0_row | (pg.y & (VT_WINDOW - 1))), 0);
	if (e.a > 0.5 && int(e.g) == pg.x && int(e.b) == pg.y) {
		vec2 f = loc - li;
		vec3 uvw = vec3(VT_GUTTER_UV + f * VT_DATA_UV, e.r);
		if (rf_vt_blend <= 0.0) {
			return RfSite(p, uvw, rf_vt0_inv_side, uvw, rf_vt0_inv_side, rf_vt_level, false);
		}
		ivec2 pg1 = pg >> ivec2(1);
		int tx1 = rf_vt1_wmask >= 0 ? (pg1.x & rf_vt1_wmask) : (pg1.x % rf_vt_window_x[rf_vt_level + 1]);
		vec4 e1 = texelFetch(rf_vt_table, ivec2(tx1, rf_vt1_row | (pg1.y & (VT_WINDOW - 1))), 0);
		if (e1.a > 0.5 && int(e1.g) == pg1.x && int(e1.b) == pg1.y) {
			vec2 f1 = (vec2(pg & ivec2(1)) + f) * 0.5;
			return RfSite(p, uvw, rf_vt0_inv_side, vec3(VT_GUTTER_UV + f1 * VT_DATA_UV, e1.r), rf_vt1_inv_side, rf_vt_level, true);
		}
		VtHit up = vt_find(p, rf_vt_level + 2);
		return RfSite(p, uvw, rf_vt0_inv_side, up.uvw, VT_INV_SIDE_M[up.level], rf_vt_level, true);
	}
	VtHit h = vt_find(p, rf_vt_level + 1);
	return RfSite(p, h.uvw, VT_INV_SIDE_M[h.level], h.uvw, VT_INV_SIDE_M[h.level], h.level, false);
}

// (height, depth = wl - h, gx, gz), plus whether any texel within 3 of here is land.
vec4 rf_site_hwg(RfSite s, out bool near_land) {
	vec4 h0 = textureLod(rf_vt_hw, s.uvw, 0.0);
	near_land = h0.b < 500.0;
	if (!s.blended) return h0;
	vec4 h1 = textureLod(rf_vt_hw, s.uvw_up, 0.0);
	near_land = near_land || h1.b < 500.0;
	return mix(h0, h1, rf_vt_blend);
}

vec4 rf_page_depth_taps(vec3 uvw, float du) {
	return vec4(textureLod(rf_vt_hw, uvw - vec3(du, 0.0, 0.0), 0.0).g, textureLod(rf_vt_hw, uvw + vec3(du, 0.0, 0.0), 0.0).g,
		textureLod(rf_vt_hw, uvw - vec3(0.0, du, 0.0), 0.0).g, textureLod(rf_vt_hw, uvw + vec3(0.0, du, 0.0), 0.0).g);
}

// True when any point d metres west, east, north or south is land (depth < 0): draws the shore's surf line.
bool rf_site_surf(RfSite s, float d) {
	float du = d * s.inv_side_m;
	if (du * VT_PAGE_SIDE <= VT_PAGE_GUTTER - 0.5) {
		vec4 taps = rf_page_depth_taps(s.uvw, du);
		if (s.blended) taps = mix(taps, rf_page_depth_taps(s.uvw_up, d * s.inv_side_up_m), rf_vt_blend);
		return min(min(taps.x, taps.y), min(taps.z, taps.w)) < 0.0;
	}
	vec2 a = rf_hw(s.p - vec2(d, 0.0), rf_mpp);
	vec2 b = rf_hw(s.p + vec2(d, 0.0), rf_mpp);
	vec2 c = rf_hw(s.p - vec2(0.0, d), rf_mpp);
	vec2 e = rf_hw(s.p + vec2(0.0, d), rf_mpp);
	return a.x > a.y || b.x > b.y || c.x > c.y || e.x > e.y;
}

vec4 rf_site_a(RfSite s) {
	vec4 a = textureLod(rf_vt_a, s.uvw, 0.0);
	return s.blended ? mix(a, textureLod(rf_vt_a, s.uvw_up, 0.0), rf_vt_blend) : a;
}

vec4 rf_site_b(RfSite s) {
	vec4 b = textureLod(rf_vt_b, s.uvw, 0.0);
	return s.blended ? mix(b, textureLod(rf_vt_b, s.uvw_up, 0.0), rf_vt_blend) : b;
}

vec4 rf_site_c_off(RfSite s, vec2 off) {
	if (s.level == rf_vt_level) {
		vec2 uv = s.uvw.xy + off * s.inv_side_m;
		if (min(uv.x, uv.y) >= 0.5 / VT_PAGE_SIDE && max(uv.x, uv.y) <= (VT_PAGE_SIDE - 0.5) / VT_PAGE_SIDE) {
			return textureLod(rf_vt_c, vec3(uv, s.uvw.z), 0.0);
		}
	}
	return rf_layer_c(s.p + off);
}

bool rf_inside(vec2 p) {
	float z = rf_origin_tiles.y * VT_ORIGIN_TILE + p.y;
	return z >= 0.0 && z <= rf_depth_m;
}

vec2 rf_detail(vec2 p) {
	return mod(rf_detail_origin + p, DETAIL_PERIOD);
}

