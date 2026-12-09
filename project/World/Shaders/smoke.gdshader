// Chimney and factory smoke: each puff rises, swells and thins on its own phase. House smoke only
// shows in the cold months.
shader_type spatial;
render_mode cull_back, depth_draw_opaque, shadows_disabled;
stencil_mode write, compare_always, 0; // unmarks objects it hides from the outline

#include "res://World/Shaders/rf_common.gdshaderinc"

instance uniform float fade = 1.0;

varying float v_life;
varying vec3 v_tint;

void vertex() {
	bool factory = floor(INSTANCE_CUSTOM.x) > 0.5;
	float hash = fract(INSTANCE_CUSTOM.x);
	float phase = unpack_extra(INSTANCE_CUSTOM.z);
	v_tint = unpack_rgb(INSTANCE_CUSTOM.z);
	float season = season_at(MODEL_MATRIX[3].z);
	float cold = 1.0 - smoothstep(0.2, 0.32, season) + smoothstep(0.8, 0.9, season);
	float show = factory ? 1.0 : cold;
	float life = fract(TIME * 0.09 + phase + hash);
	v_life = life;
	float grow = (0.5 + life * 1.3) * show;
	VERTEX *= grow;
	VERTEX.y += life * 5.0;
	VERTEX.x += life * life * 3.0;
	VERTEX.y += MODEL_MATRIX[3].y * (rf_exag - 1.0) / max(MODEL_MATRIX[1].y, 1e-4);
}

void fragment() {
	float keep = (1.0 - v_life) * fade;
	if (bayer4(FRAGCOORD.xy) >= keep * 0.9) discard;
	ALBEDO = to_linear(v_tint);
	SPECULAR = 0.0;
}
