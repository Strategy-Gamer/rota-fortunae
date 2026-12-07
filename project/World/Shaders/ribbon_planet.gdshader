// Rivers, roads and railways of the planet (see rf_ribbon.gdshaderinc).
shader_type spatial;
render_mode cull_disabled, depth_draw_opaque;

#define RF_PLANET
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_ribbon.gdshaderinc"
