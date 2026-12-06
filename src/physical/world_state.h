#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rota::physical {

// What the renderer reads from the simulation: a snapshot of per-location facts plus the
// settlements large enough to have names. This is the whole seam between the two. The sim never
// sees anything the renderer derives (villages, fields, trees, roads), and the renderer never writes
// back. During the prototype a mock fills it; see docs/WORLD_RENDERER.md for the eventual mapping
// from rota::core::World.
struct WorldState {
    // Indexed by renderer location id (the renderer's partition of its region; see Locations).
    struct Location {
        float population = 0.f;      // people
        float agriculture = 0.5f;    // 0 subsistence .. 1 intensive, improved farming
        float forestry = 0.6f;       // share of the natural forest still standing far from people
        float infrastructure = 0.4f; // 0 tracks .. 1 paved roads and rail where the era allows
        float industry = 0.f;        // 0 none .. 1 heavy
        float wealth = 0.4f;         // 0 poor .. 1 rich
    };
    struct Settlement {
        std::string name;
        float x = 0.f;               // world metres
        float z = 0.f;
        float population = 0.f;
        bool port = false;
        bool fortified = false;
        bool capital = false;
    };

    std::vector<Location> locations;
    std::vector<Settlement> settlements;
    float era = 1.f;                 // 0 ancient, 1 medieval, 2 early modern, 3 industrial, 4 modern
    float season = 0.45f;            // 0..1 through the year from 1 January
    float traffic = 0.5f;            // decorative movement on roads, rails and sea lanes
};

}
