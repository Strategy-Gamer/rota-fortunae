// Trees and shrubs. Seasons are drawn here: deciduous crowns colour and thin out, snow settles on
// top in cold places, and everything sways a little.
shader_type spatial;
render_mode cull_back, depth_draw_opaque;

#include "res://World/Shaders/rf_common.gdshaderinc"

instance uniform float fade = 1.0;
uniform sampler2D rf_height : filter_linear_mipmap, repeat_disable;
uniform vec2 rf_world_size = vec2(1000.0);
uniform float rf_fine_spacing = 30.0;
uniform vec3 rf_sun_dir = vec3(0.0, 1.0, 0.0);

varying vec3 v_tint;
varying float v_temp;
varying float v_hash;
varying float v_species;
varying vec3 v_wnormal;
varying float v_relief;

// 1 in full leaf, 0 bare (deciduous species only)
float leafiness(float species, float temp) {
	bool deciduous = species == 0.0 || species == 7.0;
	if (!deciduous || temp > 17.0) return 1.0;
	float s = rf_season;
	float spring = smoothstep(0.22, 0.36, s);
	float fall = 1.0 - smoothstep(0.84, 0.95, s);
	return min(spring, fall);
}

void vertex() {
	float idh = INSTANCE_CUSTOM.x;
	v_species = floor(idh);
	v_hash = fract(idh);
	v_tint = unpack_rgb(INSTANCE_CUSTOM.z);
	v_temp = unpack_extra(INSTANCE_CUSTOM.z) * 40.0 - 10.0;
	bool crown = COLOR.a > 0.75;
	float leaf = leafiness(v_species, v_temp);
	if (crown) {
		// bare crowns pull in towards the trunk top
		float k = mix(0.55, 1.0, leaf);
		VERTEX.xz *= k;
		VERTEX.y = mix(VERTEX.y * 0.92, VERTEX.y, leaf);
		float sway = sin(TIME * 1.4 + v_hash * 6.2831 + MODEL_MATRIX[3].x * 0.03) * 0.025 * max(VERTEX.y, 0.0);
		VERTEX.x += sway;
	}
	VERTEX.y += MODEL_MATRIX[3].y * (rf_exag - 1.0) / max(MODEL_MATRIX[1].y, 1e-4);
	// a closed canopy would hide the relief, so crowns take the light of the slope they stand on
	vec2 uvf = MODEL_MATRIX[3].xz / rf_world_size;
	float d = max(rf_fine_spacing, rf_mpp * 2.0);
	float lod = log2(d / rf_fine_spacing);
	vec2 dx = vec2(d / rf_world_size.x, 0.0);
	vec2 dz = vec2(0.0, d / rf_world_size.y);
	vec3 gn = normalize(vec3((textureLod(rf_height, uvf - dx, lod).r - textureLod(rf_height, uvf + dx, lod).r) * rf_exag, 2.0 * d,
		(textureLod(rf_height, uvf - dz, lod).r - textureLod(rf_height, uvf + dz, lod).r) * rf_exag));
	float k = dot(gn, rf_sun_dir) - rf_sun_dir.y;
	v_relief = k < -0.12 ? 0.76 : (k < -0.04 ? 0.88 : (k > 0.08 ? 1.1 : 1.0));
	v_wnormal = normalize((MODEL_MATRIX * vec4(NORMAL, 0.0)).xyz);
}

void fragment() {
	if (fade < 0.999 && bayer4(FRAGCOORD.xy) >= fade) discard;
	vec3 col;
	if (COLOR.a > 0.75) {
		col = v_tint;
		bool deciduous = v_species == 0.0 || v_species == 7.0;
		if (deciduous && v_temp < 17.0) {
			float s = rf_season;
			vec3 spring = col * vec3(1.12, 1.18, 0.9);
			vec3 autumn = mix(vec3(0.80, 0.48, 0.16), vec3(0.86, 0.70, 0.22), v_hash);
			if (v_hash > 0.82) autumn = vec3(0.66, 0.24, 0.14);
			vec3 bare = vec3(0.44, 0.38, 0.32);
			col = mix(col, spring, smoothstep(0.24, 0.32, s) * (1.0 - smoothstep(0.38, 0.46, s)));
			col = mix(col, autumn, smoothstep(0.74, 0.8, s + v_hash * 0.04) * (1.0 - smoothstep(0.92, 0.97, s)));
			col = mix(col, bare, 1.0 - leafiness(v_species, v_temp));
		}
		col *= v_relief;
		float tn = temperature_now(v_temp) + rf_snow_shift;
		if (tn < -1.0 && v_wnormal.y > 0.35 + 0.3 * v_hash) col = vec3(0.92, 0.94, 0.98);
	} else {
		col = COLOR.rgb;
	}
	ALBEDO = to_linear(col);
	ROUGHNESS = 0.5;
	SPECULAR = 0.0;
}
