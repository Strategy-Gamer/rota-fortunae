#pragma once

#include "ecology.h"
#include "human.h"
#include "terrain.h"
#include "world_state.h"

#include <vector>

namespace rota::physical {

struct NetworkParams {
    float link_reach = 1.f;       // scales how far settlements look for neighbours to link
    float road_reuse = 0.4f;      // cost of travelling an existing road (1 = no preference)
    float rail_min_population = 6000.f;
    float rail_era = 2.8f;        // era from which railways are built
    float mines = 0.5f;           // how many mine sites get worked
};

enum RouteKind : int { ROUTE_TRACK = 0, ROUTE_ROAD = 1, ROUTE_HIGHWAY = 2, ROUTE_RAIL = 3, ROUTE_SEA = 4 };

struct Route {
    std::vector<float> x, z; // world metres, smoothed
    int kind = ROUTE_TRACK;
    float importance = 0.f;
    int from = -1, to = -1;  // settlement indices; -1 for a mine spur's far end
};

struct Bridge {
    float x, z, angle, length;
    int route_kind;
};

struct Mine {
    float x, z, angle;
    float size;
};

struct Network {
    std::vector<Route> routes;
    std::vector<Bridge> bridges;
    std::vector<Mine> mines;

    void build(const Terrain& t, const Ecology& e, const Human& hu, const WorldState& st, const NetworkParams& p, std::uint32_t seed);
    // Smoothed road points passing within reach of a settlement, for laying out its main streets.
    std::vector<std::vector<float>> roads_near(float x, float z, float radius) const;

    double build_ms = 0.0;
};

}
