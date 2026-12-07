#!/usr/bin/env python
import os
import sys

from methods import print_error


libname = "rota_fortunae"
projectdir = "project"

localEnv = Environment(tools=["default"], PLATFORM="")

# Build profiles can be used to decrease compile times.
# You can either specify "disabled_classes", OR
# explicitly specify "enabled_classes" which disables all other classes.
# Modify the example file as needed and uncomment the line below or
# manually specify the build_profile parameter when running SCons.

# localEnv["build_profile"] = "build_profile.json"

customs = ["custom.py"]
customs = [os.path.abspath(path) for path in customs]

opts = Variables(customs, ARGUMENTS)
opts.Update(localEnv)

Help(opts.GenerateHelpText(localEnv))

env = localEnv.Clone()

if not (os.path.isdir("godot-cpp") and os.listdir("godot-cpp")):
    print_error("""godot-cpp is not available within this folder, as Git submodules haven't been initialized.
Run the following command to download godot-cpp:

    git submodule update --init --recursive""")
    sys.exit(1)

env = SConscript("godot-cpp/SConstruct", {"env": env, "customs": customs})

env.Append(CPPPATH=["src/"])
sources = []
sources += Glob("src/*.cpp")
sources += Glob("src/countries/*.cpp")
sources += Glob("src/map/*.cpp")
sources += Glob("src/godot/*.cpp")
sources += Glob("src/time/*.cpp")
sources += Glob("src/core/*.cpp")
sources += Glob("src/utility/*.cpp")
sources += Glob("src/economy/*.cpp")
sources += Glob("src/queries/*.cpp")
sources += Glob("src/scenario/*.cpp")

if env["target"] in ["editor", "template_debug"]:
    try:
        doc_data = env.GodotCPPDocData("src/gen/doc_data.gen.cpp", source=Glob("doc_classes/*.xml"))
        sources.append(doc_data)
    except AttributeError:
        print("Not including class reference as we're targeting a pre-4.3 baseline.")

# .dev doesn't inhibit compatibility, so we don't need to key it.
# .universal just means "compatible with all relevant arches" so we don't need to key it.
suffix = env['suffix'].replace(".dev", "").replace(".universal", "")

lib_filename = "{}{}{}{}".format(env.subst('$SHLIBPREFIX'), libname, suffix, env.subst('$SHLIBSUFFIX'))

library = env.SharedLibrary(
    "bin/{}/{}".format(env['platform'], lib_filename),
    source=sources,
)

copy = env.Install("{}/bin/{}/".format(projectdir, env["platform"]), library)

# The physical-world renderer's backend is a library of its own, independent of the simulation.
physical_env = env.Clone()
physical_sources = Glob("src/physical/*.cpp") + Glob("src/physical/planet/*.cpp") + Glob("src/physical/godot/*.cpp")
# the planet reads the sim's map with the sim's own loader, built again under names of its own
for src in ["src/map/geography.cpp", "src/map/map_builder.cpp", "src/utility/FixedMath.cpp"]:
    physical_sources.append(physical_env.SharedObject(target=src.replace(".cpp", "_physical"), source=src))
physical_filename = "{}rota_physical{}{}".format(env.subst('$SHLIBPREFIX'), suffix, env.subst('$SHLIBSUFFIX'))
physical_library = physical_env.SharedLibrary(
    "bin/{}/{}".format(env['platform'], physical_filename),
    source=physical_sources,
)
physical_copy = physical_env.Install("{}/bin/{}/".format(projectdir, env["platform"]), physical_library)

default_args = [library, copy, physical_library, physical_copy]
Default(*default_args)
