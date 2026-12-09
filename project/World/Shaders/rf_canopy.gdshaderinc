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

const uint SALT_CROWN = 4099u;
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

// lod_k, and how far the view has zoomed towards the next finer power: a pattern shows each element of
// the finer scale with that probability, so it changes gradually instead of all at once. The change
// takes the second half of each octave, so the first draws one scale only.
vec2 lod_blend(float size_m, float min_px) {
	float l = log2(min_px * rf_mpp / size_m);
	float n = max(0.0, ceil(l));
	return vec2(exp2(n), n > 0.0 ? clamp(2.0 * (n - l) - 1.0, 0.0, 1.0) : 0.0);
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

#ifdef RF_PLANET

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

#else

// Crowns over the ground colour g. A share `stand` of sites grows a tree of the climate's species and
// a share `scrub` grows a shrub; `garden` adds the cypress and olive of warm dry gardens.
vec3 trees(vec2 p, vec3 g, float T, float ai, float wet, float rock, float stand, float scrub, bool garden, float season, float swing) {
	float w[11];
	float total = 0.0;
	for (int s = 0; s < 11; s++) w[s] = species_weight(s, T, ai, wet, rock, stand, garden);
	for (int s = 0; s < 11; s++) total += w[s];
	if (total < 1e-4 && scrub <= 0.0) return g;

	vec2 kt = lod_blend(rf_tree_spacing, CROWN_PX);
	// shadows fall away from the sun, by a crown's height, kept near the sites searched
	vec2 away = -rf_sun_dir.xz / max(rf_sun_dir.y, 0.2);
	float best = -1.0, shade = 1.0;
	int bs = 0;
	uint bh = 0u;
	vec2 bd = vec2(0.0);
	float br = 1.0, bR = 1.0;
	for (int lv = 0; lv < 2 && (lv == 0 || kt.y > 0.0); lv++) {
		float k = kt.x * (lv == 0 ? 1.0 : 0.5);
		float c = rf_tree_spacing * k;
		vec2 b = p / c;
		// the four sites nearest p: crowns are a few pixels across, so one reaching in from further is never missed
		ivec2 i0 = ivec2(floor(b - 0.5));
		for (int j = 0; j <= 1; j++) {
			for (int i = 0; i <= 1; i++) {
				ivec2 ci = i0 + ivec2(i, j);
				uint h = hash2(ci.x, ci.y, SALT_CROWN + uint(k));
				// the coarser lattice keeps the sites the finer one hasn't taken over yet
				if ((unit(rehash(h, 3u)) < kt.y) == (lv == 0)) continue;
				vec2 u1 = halves(rehash(h, 1u)); // whether a site grows anything, and whether it is a shrub
				int s = SP_SHRUB;
				float occ = stand + scrub;
				if (u1.y * (stand + scrub) >= scrub) {
					float pick = unit(h) * total;
					s = 10;
					for (int q = 0; q < 10; q++) {
						pick -= w[q];
						if (pick <= 0.0) {
							s = q;
							break;
						}
					}
					occ = total < 1e-4 ? 0.0 : occ * SP_STAND[s];
				}
				if (u1.x >= occ) continue;
				vec2 centre = (vec2(ci) + 0.15 + 0.7 * halves(rehash(h, 2u))) * c;
				vec2 u5 = halves(rehash(h, 5u)); // size and turn
				float R = min(0.5 * SP_CROWN[s] * rf_tree_size * (0.7 + 0.6 * u5.x) * k * mix(0.55, 1.0, leafiness(s, T, season)), 1.1 * c);
				float tall = R * SP_TALL[s];
				vec2 d = p - centre;
				vec2 off = away * tall;
				off *= min(1.0, 0.9 * c / max(length(off), 1e-3));
				vec2 ds = d - off;
				if (dot(ds, ds) < R * R) shade = 0.62;
				float dd = dot(d, d);
				if (dd >= R * R * 1.21) continue;
				int shape = SP_SHAPE[s];
				float r = sqrt(dd) / R;
				if (shape != 1 && shape != 4) {
					float a = atan(d.y, d.x) + u5.y * 6.2832;
					if (shape == 0) r /= 1.0 + 0.1 * sin(5.0 * a);
					else if (shape == 2) r /= 1.0 + 0.18 * sin(3.0 * a);
					else if (shape == 3) r /= 0.3 + 0.7 * pow(abs(cos(3.5 * a)), 2.0);
					else r /= 0.35 + 0.65 * pow(abs(cos(2.0 * a)), 6.0);
				}
				if (r >= 1.0) continue;
				float top = tall + R * (shape == 1 ? 1.5 * (1.0 - r) : (shape == 4 ? 0.0 : sqrt(1.0 - r * r)));
				if (top > best) {
					best = top;
					bs = s;
					bh = h;
					bd = d;
					br = r;
					bR = R;
				}
			}
		}
	}
	if (best < 0.0) return g * shade;

	int shape = SP_SHAPE[bs];
	vec2 dn = bd / max(length(bd), 1e-3);
	float tilt = shape == 4 ? smoothstep(0.75, 1.0, br) : br;
	vec3 n = shape == 1 ? normalize(vec3(dn.x, 0.7, dn.y)) : normalize(vec3(dn.x * tilt, shape == 4 ? 1.0 : sqrt(1.0 - br * br) + 0.15, dn.y * tilt));
	vec3 col = SP_COLOUR[bs] * (1.0 + (bs == 8 ? 0.6 : 0.32) * (unit(rehash(bh, 7u)) - 0.5));
	if (bs == 8 && unit(rehash(bh, 8u)) < 0.04) col = BLOOM[int(rehash(bh, 9u) % 3u)];
	// drier ground greys the foliage a little
	float grey = 1.0 - smoothstep(0.3, 1.0, ai);
	col = mix(col, col * vec3(1.08, 1.02, 0.9) + vec3(0.04, 0.0, 0.0), grey);
	if ((bs == 0 || bs == 7) && T < 17.0) {
		float s = season;
		float hv = unit(rehash(bh, 10u));
		vec3 autumn = hv > 0.82 ? vec3(0.66, 0.24, 0.14) : mix(vec3(0.80, 0.48, 0.16), vec3(0.86, 0.70, 0.22), hv);
		col = mix(col, col * vec3(1.12, 1.18, 0.9), smoothstep(0.24, 0.32, s) * (1.0 - smoothstep(0.38, 0.46, s)));
		col = mix(col, autumn, smoothstep(0.74, 0.8, s + hv * 0.04) * (1.0 - smoothstep(0.92, 0.97, s)));
		col = mix(col, vec3(0.44, 0.38, 0.32), 1.0 - leafiness(bs, T, season));
	}
	col *= relief_light(n) * (br > 0.86 ? 0.88 : 1.0);
	if (temperature_now(T, season, swing) + rf_snow_shift < -1.0 && n.y > 0.35 + 0.3 * unit(rehash(bh, 11u))) col = vec3(0.92, 0.94, 0.98);
	return col;
}

#endif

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
