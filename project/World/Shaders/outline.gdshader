// Post-process in the low-resolution viewport: object pixels on a silhouette against something
// farther away are darkened, giving the one-pixel outlines of hand-made pixel art. Only the right
// and lower edges are drawn, away from the sun, so a two-pixel tree keeps a lit side. Terrain and
// ribbons write roughness 1 and are never outlined.
shader_type spatial;
render_mode unshaded, fog_disabled, cull_disabled;

uniform sampler2D depth_tex : hint_depth_texture, filter_nearest;
uniform sampler2D normal_tex : hint_normal_roughness_texture, filter_nearest;
uniform sampler2D screen_tex : hint_screen_texture, filter_nearest;
uniform float strength = 1.0;
uniform float threshold = 3.0; // metres of depth that make an edge

void vertex() {
	POSITION = vec4(VERTEX.xy * 2.0, 1.0, 1.0);
}

float view_depth(vec2 uv, mat4 inv_proj) {
	float d = texture(depth_tex, uv).r;
	vec4 v = inv_proj * vec4(uv * 2.0 - 1.0, d, 1.0);
	return -v.z / v.w;
}

void fragment() {
	vec2 px = 1.0 / VIEWPORT_SIZE;
	vec3 col = texture(screen_tex, SCREEN_UV).rgb;
	float rough = texture(normal_tex, SCREEN_UV).a;
	float edge = 0.0;
	if (strength > 0.0 && rough < 0.75) {
		float d = view_depth(SCREEN_UV, INV_PROJECTION_MATRIX);
		vec2 offs[2] = vec2[2](vec2(px.x, 0.0), vec2(0.0, px.y));
		for (int i = 0; i < 2; i++) {
			float dn = view_depth(SCREEN_UV + offs[i], INV_PROJECTION_MATRIX);
			if (dn - d > threshold) edge = 1.0;
		}
	}
	ALBEDO = mix(col, col * vec3(0.42, 0.40, 0.48), edge * strength);
}
