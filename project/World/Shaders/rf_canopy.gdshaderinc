// Trees seen from above, drawn into the ground: woods, scrub, lone trees and gardens. Crowns stand on
// a jittered lattice, each a species the climate favours; the visible one at a point is the highest,
// so crowns overlap as a canopy does. The lattice is never finer than CROWN_PX pixels: further out the
// same pattern is drawn larger, so woods keep the colour they have up close, and over each octave of
// zoom the crowns of the finer lattice replace those of the coarser one by one. The planet, a map, draws
// trees flat instead: one colour over the share of the ground their crowns would cover.

uniform sampler2D rf_noise : filter_linear, repeat_enable; // 256x256 random bytes
uniform float rf_lone_trees = 0.035;  // share of sites in open country that grow a tree

vec4 tnoise256(vec2 p, float inv_s, vec2 shift) {
	vec2 q = p * inv_s + shift;
	vec2 i = floor(q);
	vec2 f = q - i;
	f = f * f * (3.0 - 2.0 * f);
	return textureLod(rf_noise, (i + f + 0.5) * (1.0 / 256.0), 0.0);
}
uniform float rf_shrubs = 0.5;
uniform float rf_garden_trees = 0.5;
uniform vec3 rf_sun_dir = vec3(0.0, 1.0, 0.0);

const int SP_SHRUB = 6;
const vec3 SP_COLOUR[11] = vec3[11](vec3(0.302, 0.478, 0.173), vec3(0.176, 0.322, 0.212), vec3(0.247, 0.400, 0.204), vec3(0.169, 0.290, 0.180),
	vec3(0.486, 0.549, 0.353), vec3(0.365, 0.541, 0.220), vec3(0.416, 0.478, 0.235), vec3(0.361, 0.541, 0.220), vec3(0.247, 0.549, 0.165),
	vec3(0.478, 0.533, 0.220), vec3(0.353, 0.541, 0.345));

float bell(float x, float centre, float half_width) {
	float d = (x - centre) / half_width;
	return exp(-d * d);
}

// The power of two a pattern of this size is scaled by so it spans at least min_px pixels.
float lod_k(float size_m, float min_px) {
	return exp2(max(0.0, ceil(log2(min_px * rf_mpp / size_m))));
}

// Light on a surface tilted to n, against flat ground under the same sun: the bands relief is drawn in.
float relief_light(vec3 n) {
	float k = dot(n, rf_sun_dir) - rf_sun_dir.y;
	return k < -0.12 ? 0.76 : (k < -0.04 ? 0.88 : (k > 0.08 ? 1.1 : 1.0));
}

uniform float rf_canopy_shade = 0.9;  // a canopy's own shade and shadows, on average
uniform float rf_canopy_mottle = 0.06; // how much lighter or darker the patches a wood is mottled in are
uniform float rf_sp_area[11];          // SP_STAND[s] * min(1, PI * r^2 / spacing^2) at full leaf
uniform vec2 rf_sp_area0_cold;         // broadleaf cold-winter area (north, south)
uniform vec2 rf_sp_area7_cold;         // poplar cold-winter area (north, south)
uniform vec3 rf_sp_col0_n;
uniform vec3 rf_sp_col0_s;
uniform vec3 rf_sp_col7_n;
uniform vec3 rf_sp_col7_s;
uniform float rf_shrub_area;           // min(1, PI * shrub_r^2 / spacing^2)
uniform vec3 rf_mottle_a;              // smoothstep(1.5, 4.0, size / rf_mpp) for the 3 mottle octaves
const float MOTTLE_M = 384.0;       // the mottling's finest octave; each next is four times wider

// Trees over the ground colour g (or for forest, mixing g with floor_col by canopy closure first).
// A share `stand` of sites grows a tree of the climate's species and a share `scrub` a shrub: drawn as
// the mean colour of their crowns over the share of ground those cover.
vec3 trees(vec2 p, vec3 g, vec3 floor_col, bool is_forest, float T, float ai, float wet, float rock, float stand, float scrub, bool garden, bool south, float temp_now) {
	float warm = smoothstep(12.0, 16.0, T);
	float dry = 1.0 - smoothstep(0.55, 1.1, ai);
	float wd = warm * dry;

	float w0 = ai > 0.45 ? bell(T, 10.0, 6.0) * smoothstep(0.45, 0.9, ai) * (1.0 - 0.5 * wd) : 0.0;
	float w1 = ai > 0.7 ? bell(T, 4.5, 4.0) * smoothstep(0.7, 1.2, ai) : 0.0;
	float w2 = (bell(T, 6.0, 6.0) * 0.8 + 0.7 * warm * smoothstep(0.25, 0.5, ai)) * (0.6 + 0.8 * rock);
	float w3_wild = 0.12 * wd;
	float w3 = garden ? 1.32 * wd : w3_wild;
	float w4 = garden ? 0.6 * wd : 0.0;
	float w5 = T > 19.0 ? smoothstep(19.0, 23.0, T) * (0.3 + 0.7 * wet) : 0.0;
	float w6_clim = T > 8.0 ? 0.35 * smoothstep(8.0, 14.0, T) * bell(ai, 0.55, 0.35) : 0.0;
	float w6 = (w6_clim + 0.1 * smoothstep(0.0, 1.0, rock)) * (stand < 0.5 ? 0.3 : 1.0);
	float w7 = (T > 3.0 ? 0.9 * wet * smoothstep(3.0, 8.0, T) : 0.0)
		+ (ai > 0.4 && T < 16.0 ? 0.6 * bell(T, 1.0, 3.0) * smoothstep(0.4, 0.8, ai) : 0.0);
	float w8 = (T > 20.0 && ai > 1.1) ? smoothstep(20.0, 24.0, T) * smoothstep(1.1, 1.6, ai) * 2.0 : 0.0;
	float w9 = T > 18.0 ? smoothstep(18.0, 22.0, T) * bell(ai, 0.35, 0.2) : 0.0;
	float w10 = (T > 14.0 && ai < 0.3) ? smoothstep(14.0, 20.0, T) * (1.0 - smoothstep(0.12, 0.3, ai)) * 0.6 : 0.0;

	if (is_forest) {
		float closed = w0 + w1 + w7 + w8;
		float open = w3_wild + w5 + w6_clim + w9 + w10;
		g = mix(g, floor_col, closed / max(closed + open, 1e-3));
	}

	bool cold_decid = T < 17.0;
	float a0 = cold_decid ? (south ? rf_sp_area0_cold.y : rf_sp_area0_cold.x) : rf_sp_area[0];
	vec3 col0 = cold_decid ? (south ? rf_sp_col0_s : rf_sp_col0_n) : SP_COLOUR[0];
	float a7 = cold_decid ? (south ? rf_sp_area7_cold.y : rf_sp_area7_cold.x) : rf_sp_area[7];
	vec3 col7 = cold_decid ? (south ? rf_sp_col7_s : rf_sp_col7_n) : SP_COLOUR[7];

	float total = w0 + w1 + w2 + w3 + w4 + w5 + w6 + w7 + w8 + w9 + w10;
	float c0 = w0 * a0, c1 = w1 * rf_sp_area[1], c2 = w2 * rf_sp_area[2], c3 = w3 * rf_sp_area[3];
	float c4 = w4 * rf_sp_area[4], c5 = w5 * rf_sp_area[5], c6 = w6 * rf_sp_area[6], c7 = w7 * a7;
	float c8 = w8 * rf_sp_area[8], c9 = w9 * rf_sp_area[9], c10 = w10 * rf_sp_area[10];
	float cover = c0 + c1 + c2 + c3 + c4 + c5 + c6 + c7 + c8 + c9 + c10;
	vec3 sum = c0 * col0 + c1 * SP_COLOUR[1] + c2 * SP_COLOUR[2] + c3 * SP_COLOUR[3] + c4 * SP_COLOUR[4]
		+ c5 * SP_COLOUR[5] + c6 * SP_COLOUR[6] + c7 * col7 + c8 * SP_COLOUR[8] + c9 * SP_COLOUR[9] + c10 * SP_COLOUR[10];

	float per_tree = total < 1e-4 ? 0.0 : stand / total;
	float shrubs = scrub * rf_shrub_area;
	cover = cover * per_tree + shrubs;
	if (cover <= 0.0) return g;
	vec3 col = (sum * per_tree + shrubs * SP_COLOUR[SP_SHRUB]) / cover;
	// drier ground greys the foliage a little
	col = mix(col, col * vec3(1.08, 1.02, 0.9) + vec3(0.04, 0.0, 0.0), 1.0 - smoothstep(0.3, 1.0, ai));
	if (temp_now < -1.0) col = mix(col, vec3(0.92, 0.94, 0.98), 0.6);
	// mottling in three tones, from world-fixed octaves that fade as they shrink to a few pixels; the
	// sum isn't rescaled to the octaves left, or the last would sharpen into speckle as it fades
	float tone = 1.0;
	if (cover >= 0.1 && rf_canopy_mottle > 0.0) {
		float m = 0.0;
		if (rf_mottle_a.x > 0.0) m += rf_mottle_a.x * (tnoise256(p, 1.0 / MOTTLE_M, vec2(13.7, 29.3)).r - 0.5);
		if (rf_mottle_a.y > 0.0) m += rf_mottle_a.y * (tnoise256(p, 1.0 / (MOTTLE_M * 4.0), vec2(57.1, 11.9)).g - 0.5);
		if (rf_mottle_a.z > 0.0) m += rf_mottle_a.z * (tnoise256(p, 1.0 / (MOTTLE_M * 16.0), vec2(91.3, 43.7)).b - 0.5);
		m *= 0.57735027;
		tone = 1.0 + rf_canopy_mottle * (step(0.1, m) - step(m, -0.1));
	}
	return mix(g, col * rf_canopy_shade * tone, min(cover, 1.0));
}
