// Rivers, roads and railways of the planet (see rf_ribbon.gdshaderinc).
shader_type spatial;
render_mode cull_disabled, depth_draw_opaque;
stencil_mode write, compare_always, 0; // unmarks objects it hides from the outline

#define RF_PLANET
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_ribbon.gdshaderinc"
