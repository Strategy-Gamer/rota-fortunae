// Buildings and props of a region (see rf_object.gdshaderinc).
shader_type spatial;
render_mode cull_back, depth_draw_opaque;
stencil_mode write, compare_always, 1; // marks the pixels the outline may darken

#include "res://World/Shaders/rf_common.gdshaderinc"
#include "res://World/Shaders/rf_ground.gdshaderinc"
#include "res://World/Shaders/rf_object.gdshaderinc"
