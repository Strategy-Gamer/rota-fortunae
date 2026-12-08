// Shared by every physical-world shader. The hashes match src/physical/core/hash.h bit for bit.


uniform float rf_exag = 1.0;          // vertical exaggeration (grows as the camera pulls back)
uniform float rf_mpp = 1.5;           // metres per internal pixel
uniform float rf_season = 0.45;       // 0..1 from 1 January
uniform float rf_equator_z = 1e30;    // render z of the equator; south of it the seasons run half a year apart
uniform float rf_temp_amp = 9.0;      // half the summer-winter swing, degrees C, where the ground doesn't give its own
uniform float rf_snow_shift = 0.0;    // degrees added to the snow threshold
uniform float rf_night = 0.0;         // 0 day .. 1 night
uniform float rf_era = 1.0;

uint hash_u32(uint x) {
	x ^= x >> 16u;
	x *= 2146121005u;
	x ^= x >> 15u;
	x *= 2221713035u;
	x ^= x >> 16u;
	return x;
}

uint hash2(int x, int y, uint salt) {
	return hash_u32(uint(x) * 2376512323u ^ hash_u32(uint(y) * 3625334849u ^ salt));
}

float unit(uint h) {
	return float(h >> 8u) * (1.0 / 16777216.0);
}

uint rehash(uint h, uint salt) {
	return hash_u32(h ^ (salt * 2654435769u));
}

// Two numbers in 0..1 from the halves of one hash.
vec2 halves(uint h) {
	return vec2(float(h & 65535u), float(h >> 16u)) * (1.0 / 65536.0);
}

// Value noise on a world-anchored lattice.
float vnoise(vec2 p, uint salt) {
	vec2 i = floor(p);
	vec2 f = p - i;
	f = f * f * (3.0 - 2.0 * f);
	ivec2 c = ivec2(i);
	float a = unit(hash2(c.x, c.y, salt));
	float b = unit(hash2(c.x + 1, c.y, salt));
	float d = unit(hash2(c.x, c.y + 1, salt));
	float e = unit(hash2(c.x + 1, c.y + 1, salt));
	return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
}

float bayer4(vec2 frag) {
	ivec2 p = ivec2(mod(frag, 4.0));
	int i = p.x + p.y * 4;
	int m[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
	return (float(m[i]) + 0.5) / 16.0;
}

// Instance custom data: id + hash fraction, symbol scale, and two packed colours (6 bits a channel
// plus a 6-bit extra); see PhysicalWorld::build_chunk.
vec3 unpack_rgb(float packed) {
	uint p = uint(packed + 0.5);
	return vec3(float((p >> 18u) & 63u), float((p >> 12u) & 63u), float((p >> 6u) & 63u)) / 63.0;
}

float unpack_extra(float packed) {
	return float(uint(packed + 0.5) & 63u) / 63.0;
}

// Palette colours are written in sRGB; lighting happens in linear space.
vec3 to_linear(vec3 c) {
	return pow(max(c, vec3(0.0)), vec3(2.2));
}

// The season at render z, as rf_season counts it: the time of year it feels like there.
float season_at(float z) {
	return z > rf_equator_z ? fract(rf_season + 0.5) : rf_season;
}

// Temperature right now from the annual mean and half its yearly swing, coldest a few days into the season's year.
float temperature_now(float annual, float season, float swing) {
	return annual - swing * cos(2.0 * PI * (season - 0.04));
}

// Toon lighting: a few hard bands, so terrain and objects read as pixel art. Shadowed parts keep
// only the (cool) ambient light.
void light() {
	float l = clamp(dot(NORMAL, LIGHT), 0.0, 1.0) * ATTENUATION;
	float band = l > 0.5 ? 1.0 : (l > 0.2 ? 0.66 : (l > 0.03 ? 0.36 : 0.0));
	DIFFUSE_LIGHT += LIGHT_COLOR * band / PI;
}
