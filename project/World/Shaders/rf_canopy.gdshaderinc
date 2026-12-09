// Trees seen from above, drawn into the ground: woods, scrub, lone trees and gardens. Crowns stand on
// a jittered lattice, each a species the climate favours; the visible one at a point is the highest,
// so crowns overlap as a canopy does. The lattice is never finer than CROWN_PX pixels: further out the
// same pattern is drawn larger, so woods keep the colour they have up close, and over each octave of
// zoom the crowns of the finer lattice replace those of the coarser one by one. The planet, a map, draws
// trees flat instead: one colour over the share of the ground their crowns would cover.

uniform float rf_tree_spacing = 8.0;  // metres between crown sites
uniform float rf_tree_size = 1.0;
uniform float rf_lone_trees = 0.035;  // share of sites in open country that grow a tree
uniform float rf_shrubs = 0.5;
uniform float rf_garden_trees = 0.5;
uniform vec3 rf_sun_dir = vec3(0.0, 1.0, 0.0);

const float CROWN_PX = 2.5;
const int SP_SHRUB = 6;
const vec3 SP_COLOUR[11] = vec3[11](vec3(0.302, 0.478, 0.173), vec3(0.176, 0.322, 0.212), vec3(0.247, 0.400, 0.204), vec3(0.169, 0.290, 0.180),
	vec3(0.486, 0.549, 0.353), vec3(0.365, 0.541, 0.220), vec3(0.416, 0.478, 0.235), vec3(0.361, 0.541, 0.220), vec3(0.247, 0.549, 0.165),
	vec3(0.478, 0.533, 0.220), vec3(0.353, 0.541, 0.345));
// broadleaf, fir, pine, cypress, olive, palm, shrub, poplar, jungle, acacia, cactus
const float SP_CROWN[11] = float[11](13.0, 10.0, 12.0, 5.0, 8.0, 9.0, 5.0, 6.0, 16.0, 12.0, 4.0); // crown across, metres
const float SP_STAND[11] = float[11](0.95, 0.9, 0.7, 0.6, 0.8, 0.55, 0.6, 0.85, 1.0, 0.3, 0.25);   // share of sites a wood of it fills
const float SP_TALL[11] = float[11](2.2, 3.0, 2.4, 4.0, 1.3, 2.6, 0.8, 3.2, 2.6, 1.4, 1.5);       // height over crown radius
const int SP_SHAPE[11] = int[11](0, 1, 2, 1, 0, 3, 0, 0, 0, 4, 5); // round, cone, clumped, fronds, flat-topped, star
const vec3 BLOOM[3] = vec3[3](vec3(0.851, 0.722, 0.227), vec3(0.769, 0.322, 0.478), vec3(0.847, 0.455, 0.180));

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

// 1 in full leaf, 0 bare: broadleaf and poplar drop their leaves where winters are cold.
float leafiness(int s, float T, float season) {
	if ((s != 0 && s != 7) || T > 17.0) return 1.0;
	return min(smoothstep(0.22, 0.36, season), 1.0 - smoothstep(0.84, 0.95, season));
}

// How much the climate favours species s among the trees where a share `stand` of sites grows one;
// `garden` adds the cypress and olive of warm dry gardens.
float species_weight(int s, float T, float ai, float wet, float rock, float stand, bool garden) {
	float warm = smoothstep(12.0, 16.0, T);
	float dry = 1.0 - smoothstep(0.55, 1.1, ai);
	if (s == 0) return bell(T, 10.0, 6.0) * smoothstep(0.45, 0.9, ai) * (1.0 - 0.5 * warm * dry);
	if (s == 1) return bell(T, 4.5, 4.0) * smoothstep(0.7, 1.2, ai);
	if (s == 2) return (bell(T, 6.0, 6.0) * 0.8 + 0.7 * warm * smoothstep(0.25, 0.5, ai)) * (0.6 + 0.8 * rock);
	if (s == 3) return 0.12 * warm * dry + (garden ? 1.2 * warm * dry : 0.0);
	if (s == 4) return garden ? 0.6 * warm * dry : 0.0; // olives are planted, not wild
	if (s == 5) return smoothstep(19.0, 23.0, T) * (0.3 + 0.7 * wet);
	if (s == 6) return (0.35 * smoothstep(8.0, 14.0, T) * bell(ai, 0.55, 0.35) + 0.1 * smoothstep(0.0, 1.0, rock)) * (stand < 0.5 ? 0.3 : 1.0); // lone trees are trees
	if (s == 7) return 0.9 * wet * smoothstep(3.0, 8.0, T) + 0.6 * bell(T, 1.0, 3.0) * smoothstep(0.4, 0.8, ai);
	if (s == 8) return smoothstep(20.0, 24.0, T) * smoothstep(1.1, 1.6, ai) * 2.0;
	if (s == 9) return smoothstep(18.0, 22.0, T) * bell(ai, 0.35, 0.2);
	return smoothstep(14.0, 20.0, T) * (1.0 - smoothstep(0.12, 0.3, ai)) * 0.6;
}

uniform float rf_canopy_shade = 0.9;  // a canopy's own shade and shadows, on average
uniform float rf_canopy_mottle = 0.06; // how much lighter or darker the patches a wood is mottled in are
const float MOTTLE_M = 384.0;       // the mottling's finest octave; each next is four times wider

// Trees over the ground colour g. A share `stand` of sites grows a tree of the climate's species and a
// share `scrub` a shrub: drawn as the mean colour of their crowns over the share of ground those cover.
vec3 trees(vec2 p, vec3 g, float T, float ai, float wet, float rock, float stand, float scrub, bool garden, float season, float swing) {
	float total = 0.0, cover = 0.0;
	vec3 sum = vec3(0.0);
	for (int s = 0; s < 11; s++) {
		float w = species_weight(s, T, ai, wet, rock, stand, garden);
		float r = 0.5 * SP_CROWN[s] * rf_tree_size * mix(0.55, 1.0, leafiness(s, T, season));
		float c = w * SP_STAND[s] * min(1.0, PI * r * r / (rf_tree_spacing * rf_tree_spacing));
		vec3 col = SP_COLOUR[s];
		if ((s == 0 || s == 7) && T < 17.0) {
			float t = season;
			col = mix(col, col * vec3(1.12, 1.18, 0.9), smoothstep(0.24, 0.32, t) * (1.0 - smoothstep(0.38, 0.46, t)));
			col = mix(col, vec3(0.8, 0.5, 0.17), smoothstep(0.76, 0.82, t) * (1.0 - smoothstep(0.92, 0.97, t))); // the wood's autumn colours, mixed
			col = mix(col, vec3(0.44, 0.38, 0.32), 1.0 - leafiness(s, T, season));
		}
		total += w;
		cover += c;
		sum += c * col;
	}
	float per_tree = total < 1e-4 ? 0.0 : stand / total;
	float shrub_r = 0.5 * SP_CROWN[SP_SHRUB] * rf_tree_size;
	float shrubs = scrub * min(1.0, PI * shrub_r * shrub_r / (rf_tree_spacing * rf_tree_spacing));
	cover = cover * per_tree + shrubs;
	if (cover <= 0.0) return g;
	vec3 col = (sum * per_tree + shrubs * SP_COLOUR[SP_SHRUB]) / cover;
	// drier ground greys the foliage a little
	col = mix(col, col * vec3(1.08, 1.02, 0.9) + vec3(0.04, 0.0, 0.0), 1.0 - smoothstep(0.3, 1.0, ai));
	if (temperature_now(T, season, swing) + rf_snow_shift < -1.0) col = mix(col, vec3(0.92, 0.94, 0.98), 0.6);
	// mottling in three tones, from world-fixed octaves that fade as they shrink to a few pixels; the
	// sum isn't rescaled to the octaves left, or the last would sharpen into speckle as it fades
	float m = 0.0, size = MOTTLE_M;
	for (int j = 0; j < 3; j++) {
		float a = smoothstep(1.5, 4.0, size / rf_mpp);
		if (a > 0.0) m += a * (vnoise(p / size, 7001u + uint(j)) - 0.5);
		size *= 4.0;
	}
	m /= sqrt(3.0);
	float tone = 1.0 + rf_canopy_mottle * (step(0.1, m) - step(m, -0.1));
	return mix(g, col * rf_canopy_shade * tone, min(cover, 1.0));
}

float canopy_closure(float T, float ai, float wet, float rock) {
	float warm = smoothstep(12.0, 16.0, T);
	float dry = 1.0 - smoothstep(0.55, 1.1, ai);
	// the closed woods: broadleaf, fir and pine, poplar, jungle; the rest leave the ground open
	float closed = bell(T, 10.0, 6.0) * smoothstep(0.45, 0.9, ai) * (1.0 - 0.5 * warm * dry) + bell(T, 4.5, 4.0) * smoothstep(0.7, 1.2, ai)
		+ 0.9 * wet * smoothstep(3.0, 8.0, T) + 0.6 * bell(T, 1.0, 3.0) * smoothstep(0.4, 0.8, ai) + smoothstep(20.0, 24.0, T) * smoothstep(1.1, 1.6, ai) * 2.0;
	float open = 0.12 * warm * dry + smoothstep(19.0, 23.0, T) * (0.3 + 0.7 * wet) + 0.35 * smoothstep(8.0, 14.0, T) * bell(ai, 0.55, 0.35)
		+ smoothstep(18.0, 22.0, T) * bell(ai, 0.35, 0.2) + smoothstep(14.0, 20.0, T) * (1.0 - smoothstep(0.12, 0.3, ai)) * 0.6;
	return closed / max(closed + open, 1e-3);
}
