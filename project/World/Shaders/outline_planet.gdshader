// The outline pass of the planet's buildings and props (see rf_object.gdshaderinc), multiplied over them.
shader_type spatial;
render_mode unshaded, blend_mul, depth_draw_never, cull_back, fog_disabled, shadows_disabled;

#define RF_PLANET
#define RF_OUTLINE
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_object.gdshaderinc"
