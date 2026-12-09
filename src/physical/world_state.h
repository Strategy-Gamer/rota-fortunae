#pragma once

namespace rota::physical {

// What the renderer reads from the simulation: a snapshot of per-location facts. This is the whole
// seam between the two. The sim never sees anything the renderer derives (villages, fields, trees,
// roads), and the renderer never writes back. During the prototype a mock fills it; see
// docs/WORLD_RENDERER.md for the eventual mapping from rota::core::World.
struct WorldState {
    // Indexed by location id.
    struct Location {
        float population = 0.f;      // people
        float agriculture = 0.5f;    // 0 subsistence .. 1 intensive, improved farming
        float forestry = 0.6f;       // share of the natural forest still standing far from people
        float infrastructure = 0.4f; // 0 tracks .. 1 paved roads and rail where the era allows
        float industry = 0.f;        // 0 none .. 1 heavy
        float wealth = 0.4f;         // 0 poor .. 1 rich
    };
};

}
