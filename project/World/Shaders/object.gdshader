// Buildings and props. Vertex alpha picks the part's colour: fixed (the mesh's own), wall (instance
// colour b) or tint (instance colour a: roofs, sails, hulls).
shader_type spatial;
render_mode cull_back, depth_draw_opaque;

#include "res://World/Shaders/rf_common.gdshaderinc"

instance uniform float fade = 1.0;
uniform bool windows = true;

varying vec3 v_tint;
varying vec3 v_wall;
varying float v_lit;
varying float v_temp;
varying float v_hash;
varying vec3 v_wnormal;
varying vec2 v_size;

void vertex() {
	v_hash = fract(INSTANCE_CUSTOM.x);
	v_tint = unpack_rgb(INSTANCE_CUSTOM.z);
	v_lit = unpack_extra(INSTANCE_CUSTOM.z);
	v_wall = unpack_rgb(INSTANCE_CUSTOM.w);
	v_temp = unpack_extra(INSTANCE_CUSTOM.w) * 40.0 - 10.0;
	v_size = vec2(max(length(MODEL_MATRIX[0].xyz), length(MODEL_MATRIX[2].xyz)), MODEL_MATRIX[1].y) / max(INSTANCE_CUSTOM.y, 1.0);
	VERTEX.y += MODEL_MATRIX[3].y * (rf_exag - 1.0) / max(MODEL_MATRIX[1].y, 1e-4);
	v_wnormal = normalize((MODEL_MATRIX * vec4(NORMAL, 0.0)).xyz);
}

void fragment() {
	if (fade < 0.999 && bayer4(FRAGCOORD.xy) >= fade) discard;
	float slot = COLOR.a;
	vec3 col = slot < 0.25 ? COLOR.rgb : (slot < 0.75 ? v_wall : v_tint);
	if (slot > 0.25 && slot < 0.75 && windows) {
		// windows on a grid of metres along and up the wall
		vec2 m = UV * v_size;
		vec2 cell = floor(m / vec2(3.2, 3.0));
		vec2 f = fract(m / vec2(3.2, 3.0));
		bool pane = f.x > 0.36 && f.x < 0.64 && f.y > 0.38 && f.y < 0.72 && m.y > 1.0;
		if (pane && rf_mpp < 2.2) {
			col = vec3(0.24, 0.26, 0.30);
			float on = unit(hash2(int(cell.x) + int(v_hash * 9973.0), int(cell.y), 77u));
			if (on < v_lit) EMISSION = vec3(1.0, 0.78, 0.42) * 2.2 * rf_night;
		} else if (rf_night > 0.5 && m.y > 1.0 && unit(hash2(int(cell.x) + int(v_hash * 9973.0), int(cell.y), 77u)) < v_lit * 0.6) {
			// too small to draw panes: light the wall pixel itself
			EMISSION = vec3(1.0, 0.78, 0.42) * 0.7 * rf_night;
		}
	}
	if (slot > 0.75 && v_wnormal.y > 0.3 && temperature_now(v_temp) + rf_snow_shift < -1.0) col = vec3(0.92, 0.94, 0.98);
	ALBEDO = to_linear(col);
	ROUGHNESS = 0.5;
	SPECULAR = 0.0;
}
