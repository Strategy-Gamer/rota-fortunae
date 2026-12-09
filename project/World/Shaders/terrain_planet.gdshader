// Ground, sea and lakes of the planet, read from its virtual texture (see rf_terrain.gdshaderinc).
shader_type spatial;
render_mode depth_draw_opaque, cull_back;
stencil_mode write, compare_always, 0; // unmarks objects it hides from the outline

#define RF_PLANET
#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_canopy.gdshaderinc"
#include "res://World/Shaders/rf_terrain.gdshaderinc"
