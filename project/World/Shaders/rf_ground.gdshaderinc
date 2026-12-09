// How the ground shaders read the backend: a region's whole-map textures, or (RF_PLANET) the planet's
// virtual texture of pages. Positions are render space; rf_detail turns one into the world-anchored
// coordinate procedural detail is drawn with, so detail holds still when the planet's origin moves.

uniform float rf_fine_spacing = 30.0; // metres between the finest ground samples drawn

#ifdef RF_PLANET

// One layer per resident page: PAGE_DATA texels plus a gutter of PAGE_GUTTER texels from its neighbours.
uniform sampler2DArray rf_vt_hw : filter_linear, repeat_disable; // height, water surface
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
const float DETAIL_PERIOD = 1048576.0;
const float SWING_MAX = 32.0;
// mirror planet_pages.gd
const int VT_WINDOW = 64;
const float VT_ORIGIN_TILE = 16384.0;

struct VtHit {
	vec3 uvw;
	int level;
	vec2 in_page; // 0..1 across the page
};

// The finest resident page at or above level that covers p. Level 10 is always resident.
VtHit vt_find(vec2 p, int level) {
	VtHit hit = VtHit(vec3(0.5, 0.5, 0.0), VT_LEVELS - 1, vec2(0.5));
	for (int L = level; L < VT_LEVELS; L++) {
		float page = VT_TEXEL0 * VT_PAGE_DATA * exp2(float(L));
		// whole pages and the fraction kept apart, so a level-0 page index far from the origin stays exact
		vec2 o = rf_origin_tiles * (VT_ORIGIN_TILE / page);
		vec2 oi = floor(o);
		vec2 loc = o - oi + p / page;
		vec2 li = floor(loc);
		ivec2 pg = ivec2(oi + li);
		int n = rf_vt_pages_x >> L;
		pg.x -= n * int(floor((float(pg.x) + 0.5) / float(n))); // the page's centre, as GPUs divide by a reciprocal and n / n can floor to 0
		vec4 e = texelFetch(rf_vt_table, ivec2(pg.x % rf_vt_window_x[L], L * VT_WINDOW + (pg.y & (VT_WINDOW - 1))), 0);
		if (e.a > 0.5 && int(e.g) == pg.x && int(e.b) == pg.y) {
			vec2 f = loc - li;
			hit = VtHit(vec3((VT_PAGE_GUTTER + f * VT_PAGE_DATA) / VT_PAGE_SIDE, e.r), L, f);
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
	vec2 hw = textureLod(rf_vt_hw, vt_find(p, level).uvw, 0.0).rg;
	return level == rf_vt_level && rf_vt_blend > 0.0 ? mix(hw, textureLod(rf_vt_hw, vt_find(p, level + 1).uvw, 0.0).rg, rf_vt_blend) : hw;
}

vec4 rf_layer_a(vec2 p) {
	return textureLod(rf_vt_a, vt_find(p, rf_vt_level).uvw, 0.0);
}

vec4 rf_layer_b(vec2 p) {
	return textureLod(rf_vt_b, vt_find(p, rf_vt_level).uvw, 0.0);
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
	float side_m; // the layer's width in metres, gutters included
	vec3 uvw_up;  // on the next coarser level
	float side_up_m;
};

// Its ground eases into the next level's over each octave of zoom, so a level change moves edges a
// little at a time rather than all at once.
RfSite rf_site(vec2 p) {
	VtHit h = vt_find(p, rf_vt_level);
	VtHit up = h;
	if (rf_vt_blend > 0.0) up = vt_find(p, rf_vt_level + 1);
	return RfSite(p, h.uvw, VT_TEXEL0 * VT_PAGE_SIDE * exp2(float(h.level)), up.uvw, VT_TEXEL0 * VT_PAGE_SIDE * exp2(float(up.level)));
}

vec2 rf_site_hw(RfSite s) {
	vec2 hw = textureLod(rf_vt_hw, s.uvw, 0.0).rg;
	return rf_vt_blend > 0.0 ? mix(hw, textureLod(rf_vt_hw, s.uvw_up, 0.0).rg, rf_vt_blend) : hw;
}

vec4 rf_page_taps(vec3 uvw, float du) {
	return vec4(textureLod(rf_vt_hw, uvw - vec3(du, 0.0, 0.0), 0.0).r, textureLod(rf_vt_hw, uvw + vec3(du, 0.0, 0.0), 0.0).r,
		textureLod(rf_vt_hw, uvw - vec3(0.0, du, 0.0), 0.0).r, textureLod(rf_vt_hw, uvw + vec3(0.0, du, 0.0), 0.0).r);
}

// Heights d metres west, east, north and south of the site's point: from its own page while the gutter reaches.
vec4 rf_site_slope_taps(RfSite s, float d) {
	float du = d / s.side_m;
	if (du * VT_PAGE_SIDE <= VT_PAGE_GUTTER - 0.5) {
		vec4 taps = rf_page_taps(s.uvw, du);
		return rf_vt_blend > 0.0 ? mix(taps, rf_page_taps(s.uvw_up, d / s.side_up_m), rf_vt_blend) : taps;
	}
	return vec4(rf_hw(s.p - vec2(d, 0.0), rf_mpp).x, rf_hw(s.p + vec2(d, 0.0), rf_mpp).x, rf_hw(s.p - vec2(0.0, d), rf_mpp).x, rf_hw(s.p + vec2(0.0, d), rf_mpp).x);
}

vec4 rf_site_a(RfSite s) {
	vec4 a = textureLod(rf_vt_a, s.uvw, 0.0);
	return rf_vt_blend > 0.0 ? mix(a, textureLod(rf_vt_a, s.uvw_up, 0.0), rf_vt_blend) : a;
}

vec4 rf_site_b(RfSite s) {
	vec4 b = textureLod(rf_vt_b, s.uvw, 0.0);
	return rf_vt_blend > 0.0 ? mix(b, textureLod(rf_vt_b, s.uvw_up, 0.0), rf_vt_blend) : b;
}

bool rf_inside(vec2 p) {
	float z = rf_origin_tiles.y * VT_ORIGIN_TILE + p.y;
	return z >= 0.0 && z <= rf_depth_m;
}

vec2 rf_detail(vec2 p) {
	return mod(rf_detail_origin + p, DETAIL_PERIOD);
}

#else

uniform sampler2D rf_height : filter_linear_mipmap, repeat_disable;
uniform sampler2D rf_water : filter_linear, repeat_disable;
uniform sampler2D rf_ground_a : filter_linear_mipmap, repeat_disable; // cultivated, forest, urban, pasture
uniform sampler2D rf_ground_b : filter_linear_mipmap, repeat_disable; // temperature, aridity, wetness, rock
uniform sampler2D rf_ground_c : filter_nearest, repeat_disable;       // crops, field angle, location hash, access
uniform vec2 rf_world_size = vec2(1000.0);
uniform vec2 rf_base_size = vec2(16.0);
uniform float rf_base_spacing = 60.0;

vec2 rf_hw(vec2 p, float scale_m) {
	vec2 uvf = p / rf_world_size;
	return vec2(textureLod(rf_height, uvf, max(0.0, log2(scale_m / rf_fine_spacing))).r, textureLod(rf_water, uvf, 0.0).r);
}

vec4 rf_layer_a(vec2 p) {
	return texture(rf_ground_a, p / rf_world_size);
}

vec4 rf_layer_b(vec2 p) {
	return texture(rf_ground_b, p / rf_world_size);
}

vec4 rf_layer_c(vec2 p) {
	return texelFetch(rf_ground_c, clamp(ivec2(p / rf_base_spacing), ivec2(0), ivec2(rf_base_size) - 1), 0);
}

float rf_temp_swing(vec2 p) {
	return rf_temp_amp;
}

struct RfSite {
	vec2 p;
};

RfSite rf_site(vec2 p) {
	return RfSite(p);
}

vec2 rf_site_hw(RfSite s) {
	return rf_hw(s.p, rf_mpp);
}

vec4 rf_site_slope_taps(RfSite s, float d) {
	return vec4(rf_hw(s.p - vec2(d, 0.0), rf_mpp).x, rf_hw(s.p + vec2(d, 0.0), rf_mpp).x, rf_hw(s.p - vec2(0.0, d), rf_mpp).x, rf_hw(s.p + vec2(0.0, d), rf_mpp).x);
}

vec4 rf_site_a(RfSite s) {
	return rf_layer_a(s.p);
}

vec4 rf_site_b(RfSite s) {
	return rf_layer_b(s.p);
}

bool rf_inside(vec2 p) {
	vec2 uvf = p / rf_world_size;
	return uvf.x >= 0.0 && uvf.y >= 0.0 && uvf.x <= 1.0 && uvf.y <= 1.0;
}

vec2 rf_detail(vec2 p) {
	return p;
}

#endif
