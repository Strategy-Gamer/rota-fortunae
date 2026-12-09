// Ground, sea and lakes of the planet, read from its virtual texture (see rf_terrain.gdshaderinc).
shader_type spatial;
render_mode unshaded, depth_draw_opaque, cull_back, fog_disabled, shadows_disabled;

#define RF_UNSHADED
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_canopy.gdshaderinc"
#include "res://World/Shaders/rf_terrain.gdshaderinc"
