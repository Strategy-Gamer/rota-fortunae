// Ground, sea and lakes of the planet when shadows are enabled (see rf_terrain.gdshaderinc).
shader_type spatial;
render_mode depth_draw_opaque, cull_back;

#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_canopy.gdshaderinc"
#include "res://World/Shaders/rf_terrain.gdshaderinc"
