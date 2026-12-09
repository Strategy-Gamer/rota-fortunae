// Rivers, roads and railways of the planet (see rf_ribbon.gdshaderinc).
shader_type spatial;
render_mode unshaded, cull_disabled, depth_draw_opaque, fog_disabled, shadows_disabled;

#define RF_UNSHADED
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_ribbon.gdshaderinc"
