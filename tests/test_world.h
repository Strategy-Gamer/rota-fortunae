#pragma once

// A small synthetic map for tests that need a whole World without the game's map files: a grid of
// square locations, with a keyed scatter of sea and impassable cells.

#include "core/rng.h"
#include "core/world.h"

#include <cstdint>

namespace test_world {

inline void build_grid(rota::core::World& w, std::uint32_t width, std::uint32_t height, std::uint64_t seed) {
    namespace rm = rota::map;
    w.clear();
    w.seed = seed;
    auto& g = w.geography;
    const std::uint32_t n = width * height;
    g.width = width;
    g.height = height;
    g.pixel_location.resize(n);
    g.area.assign(n, 1);
    g.centroid_x.resize(n);
    g.centroid_y.resize(n);
    g.display_color_rgb.resize(n);
    g.kind.resize(n);
    g.terrain.resize(n);
    g.metres_per_pixel_x.assign(n, 40'000);
    g.metres_per_pixel_y.assign(n, 40'000);

    rota::core::Rng rng{ seed };
    for (std::uint32_t id = 0; id < n; id++) {
        const std::uint32_t roll = rng.below(10);
        g.kind[id] = roll == 0 ? rm::LocationKind::Sea : roll == 1 ? rm::LocationKind::Impassable : rm::LocationKind::Land;
        g.terrain[id] = g.kind[id] == rm::LocationKind::Land ? rm::Terrain::Grasslands : rm::Terrain::None;
        g.pixel_location[id] = id;
        g.centroid_x[id] = static_cast<std::int32_t>(id % width);
        g.centroid_y[id] = static_cast<std::int32_t>(id / width);
        g.display_color_rgb[id] = id + 1;
    }

    for (std::uint32_t id = 0; id < n; id++) {
        g.neighbor_offset.push_back(static_cast<std::uint32_t>(g.neighbors.size()));
        const std::uint32_t x = id % width;
        const std::uint32_t y = id / width;
        const auto link = [&](std::uint32_t other) {
            g.neighbors.push_back(other);
            g.neighbor_distance.push_back(40);
        };
        if (y > 0) link(id - width); // ascending order, as Geography promises
        if (x > 0) link(id - 1);
        if (x + 1 < width) link(id + 1);
        if (y + 1 < height) link(id + width);
    }
    g.neighbor_offset.push_back(static_cast<std::uint32_t>(g.neighbors.size()));

    w.location_politics.initialize(n);
    w.location_economy.initialize(n);
    w.location_secular_cycle.initialize(n);
    w.factions.initialize_locations(n);
}

}
