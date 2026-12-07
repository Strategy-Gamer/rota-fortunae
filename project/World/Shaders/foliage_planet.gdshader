// Trees and shrubs of the planet (see rf_foliage.gdshaderinc).
shader_type spatial;
render_mode cull_back, depth_draw_opaque;

#define RF_PLANET
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_foliage.gdshaderinc"
