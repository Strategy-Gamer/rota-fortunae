#include "physical_world_api.h"
#include "planet_world_api.h"

#include <gdextension_interface.h>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

static void initialize_physical_types(ModuleInitializationLevel level) {
    if (level != MODULE_INITIALIZATION_LEVEL_SCENE) return;
    GDREGISTER_CLASS(PhysicalWorld);
    GDREGISTER_CLASS(PlanetWorld);
}

static void uninitialize_physical_types(ModuleInitializationLevel) {}

extern "C" {
// A library of its own, so the renderer's backend never shares a binary or an API with the sim.
GDExtensionBool GDE_EXPORT rota_physical_init(GDExtensionInterfaceGetProcAddress get_proc_address, GDExtensionClassLibraryPtr library,
    GDExtensionInitialization* initialization) {
    GDExtensionBinding::InitObject init(get_proc_address, library, initialization);
    init.register_initializer(initialize_physical_types);
    init.register_terminator(uninitialize_physical_types);
    init.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
    return init.init();
}
}
