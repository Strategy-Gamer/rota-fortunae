// Buildings and props: the body of object.gdshader and object_planet.gdshader. Vertex alpha picks the
// part's colour: fixed (the mesh's own), wall (instance colour b) or tint (instance colour a: roofs,
// sails, hulls). With RF_OUTLINE it is instead their outline pass (outline.gdshader).

instance uniform float fade = 1.0;
uniform bool windows = true;

const float SYMBOL_BASE_MPP = 3.0;  // world_view.gd's
// chunk.cpp's: how planet settlements are drawn larger than life
const float REF_MPP = 96.0;
const float UNIT_PX = 8.0;
const float SHRINK = 0.25;

varying vec3 v_tint;
varying vec3 v_wall;
varying float v_lit;
varying float v_temp;
varying float v_season;
varying float v_swing;
varying float v_hash;
varying vec3 v_wnormal;
varying vec2 v_size;

void vertex() {
	v_hash = fract(INSTANCE_CUSTOM.x);
	v_tint = unpack_rgb(INSTANCE_CUSTOM.z);
	v_lit = unpack_extra(INSTANCE_CUSTOM.z);
	v_wall = unpack_rgb(INSTANCE_CUSTOM.w);
	v_temp = unpack_extra(INSTANCE_CUSTOM.w) * 40.0 - 10.0;
	v_season = season_at(MODEL_MATRIX[3].z);
	v_swing = rf_temp_swing(MODEL_MATRIX[3].xz);
	float scale = INSTANCE_CUSTOM.y;
	if (scale < 0.0) {
		// a planet settlement's building: it and its offset from the settlement's anchor scale with the view,
		// so the settlement shrinks smoothly on screen between symbol levels, and it keeps its footing on the
		// ground it moves onto
		uint q = uint(-scale); // exact: adding a half would round odd values past 2^23 up
		scale = exp2(float(q & 15u));
		float mpp_k = SYMBOL_BASE_MPP * scale;
		float unit_k = UNIT_PX * mpp_k * pow(max(mpp_k / REF_MPP, 1.0), -SHRINK);
		vec2 off = (vec2(float((q >> 4u) & 1023u), float(q >> 14u)) - 512.0) * 0.25 * unit_k;
		float f = pow(rf_mpp / mpp_k, 1.0 - SHRINK);
		vec2 at = MODEL_MATRIX[3].xz;
		vec2 shift = off * (f - 1.0);
		float rise = rf_hw(at + shift, rf_mpp * 2.0).x - rf_hw(at, rf_mpp * 2.0).x;
		VERTEX = VERTEX * f + inverse(mat3(MODEL_MATRIX)) * vec3(shift.x, rise * rf_exag, shift.y);
	}
	v_size = vec2(max(length(MODEL_MATRIX[0].xyz), length(MODEL_MATRIX[2].xyz)), MODEL_MATRIX[1].y) / max(scale, 1.0);
	VERTEX.y += MODEL_MATRIX[3].y * (rf_exag - 1.0) / max(MODEL_MATRIX[1].y, 1e-4);
	v_wnormal = normalize((MODEL_MATRIX * vec4(NORMAL, 0.0)).xyz);
}

#ifdef RF_OUTLINE
uniform sampler2D depth_tex : hint_depth_texture, filter_nearest;
uniform float strength = 1.0;
uniform float threshold = 3.0; // metres of depth that make an edge

float view_depth(vec2 uv, mat4 inv_proj) {
	float d = texture(depth_tex, uv).r;
	vec4 v = inv_proj * vec4(uv * 2.0 - 1.0, d, 1.0);
	return -v.z / v.w;
}

// Object pixels on a silhouette against something farther away are darkened, giving the one-pixel
// outlines of hand-made pixel art. Only the right and lower edges are drawn, away from the sun, so a
// two-pixel tree keeps a lit side. Drawn over the object's own pixels, so terrain is never outlined.
void fragment() {
	if (fade < 0.999 && bayer4(FRAGCOORD.xy) >= fade) discard;
	vec2 px = 1.0 / VIEWPORT_SIZE;
	float edge = 0.0;
	if (strength > 0.0) {
		float d = view_depth(SCREEN_UV, INV_PROJECTION_MATRIX);
		vec2 offs[2] = vec2[2](vec2(px.x, 0.0), vec2(0.0, px.y));
		for (int i = 0; i < 2; i++) {
			float dn = view_depth(SCREEN_UV + offs[i], INV_PROJECTION_MATRIX);
			if (dn - d > threshold) edge = 1.0;
		}
	}
	ALBEDO = mix(vec3(1.0), vec3(0.42, 0.40, 0.48), edge * strength);
}
#else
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
	if (slot > 0.75 && v_wnormal.y > 0.3 && temperature_now(v_temp, v_season, v_swing) + rf_snow_shift < -1.0) col = vec3(0.92, 0.94, 0.98);
	ALBEDO = to_linear(col);
	SPECULAR = 0.0;
}
#endif
