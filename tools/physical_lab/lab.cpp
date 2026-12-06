// Runs the physical-world backend without Godot and writes preview images (PPM) and a summary.
// Built and driven by lab.py; see that file for usage.
#include "physical/physical_world.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace rota::physical;

static void write_ppm(const std::string& path, int w, int h, const std::vector<unsigned char>& rgb) {
    std::ofstream f(path, std::ios::binary);
    f << "P6\n" << w << " " << h << "\n255\n";
    f.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "lab <region_dir|procedural:seed> <out_dir> [key=value ...]\n");
        return 2;
    }
    const std::string src = argv[1];
    const std::string out = argv[2];
    std::map<std::string, std::string> kv;
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        const auto eq = a.find('=');
        if (eq != std::string::npos) kv[a.substr(0, eq)] = a.substr(eq + 1);
    }

    PhysicalWorld world;
    if (src.rfind("procedural:", 0) == 0) {
        ProceduralParams pp;
        pp.seed = static_cast<std::uint32_t>(std::atoi(src.c_str() + 11));
        world.generate_procedural(pp);
    } else {
        // lab.py converts height.png to raw little-endian float32 beside region.json
        std::ifstream meta(src + "/lab_meta.txt");
        int w = 0, h = 0;
        float spacing = 0.f;
        meta >> w >> h >> spacing;
        std::vector<float> heights(static_cast<std::size_t>(w) * h);
        std::ifstream raw(src + "/lab_height.f32", std::ios::binary);
        raw.read(reinterpret_cast<char*>(heights.data()), static_cast<std::streamsize>(heights.size() * 4));
        world.load_heights(w, h, spacing, heights);
        std::ifstream inflows(src + "/lab_inflows.txt");
        float x, z, a;
        std::string name;
        while (inflows >> x >> z >> a >> name) world.add_inflow(x, z, a, name);
        std::ifstream places_in(src + "/lab_places.txt");
        std::vector<WorldState::Settlement> places;
        WorldState::Settlement st;
        int port, fort, cap;
        while (places_in >> st.x >> st.z >> st.population >> port >> fort >> cap >> st.name) {
            st.port = port != 0;
            st.fortified = fort != 0;
            st.capital = cap != 0;
            places.push_back(st);
        }
        world.set_places(places);
    }
    for (auto& [k, v] : kv) world.set_param(k, static_cast<float>(std::atof(v.c_str())));

    const auto t0 = std::chrono::steady_clock::now();
    world.generate();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("generate: %.0f ms\n", ms);
    for (const auto& [stage, t] : world.timings()) std::printf("  %-18s %8.1f ms\n", stage.c_str(), t);

    const Terrain& T = world.terrain();
    std::printf("base %d x %d @ %.1f m, fine %d x %d @ %.1f m, rivers %zu (visible %d)\n", T.source.w, T.source.h,
        T.spacing, T.height.w, T.height.h, T.fine_spacing, T.rivers.size(),
        static_cast<int>(std::count_if(T.rivers.begin(), T.rivers.end(), [](const River& r) { return r.visible; })));
    std::printf("content hash %016llx\n", static_cast<unsigned long long>(world.content_hash()));

    // Previews at base resolution (fine heights downsampled), so they stay quick to look at.
    const int w = T.source.w;
    const int h = T.source.h;
    std::vector<unsigned char> rgb(static_cast<std::size_t>(w) * h * 3);
    for (const std::string& layer : world.debug_layer_names()) {
        std::vector<float> rgbf = world.debug_layer(layer, w, h);
        for (std::size_t i = 0; i < rgb.size(); ++i) rgb[i] = static_cast<unsigned char>(std::clamp(rgbf[i], 0.f, 1.f) * 255.f + 0.5f);
        write_ppm(out + "/" + layer + ".ppm", w, h, rgb);
    }
    return 0;
}
