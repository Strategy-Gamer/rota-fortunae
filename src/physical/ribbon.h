#pragma once

#include <vector>

namespace rota::physical {

// A route's kind, which its ribbon carries to the shader.
enum RouteKind : int { ROUTE_ROAD = 1, ROUTE_HIGHWAY = 2, ROUTE_RAIL = 3 };

// Centre lines the ribbon shader widens and drapes on the ground: rivers, roads, railways, streets.
struct Ribbon {
    std::vector<float> pos;    // centre line xyz (y: water level for rivers, 0 otherwise)
    std::vector<float> side;   // unit side vector xz, and signed side in w
    std::vector<float> data;   // width_m, distance along, kind, importance
    std::vector<int> idx;

    // Appends one polyline as a strip of quads.
    void emit(const std::vector<float>& xs, const std::vector<float>& zs, const std::vector<float>* levels, const std::vector<float>* widths,
        float width, int kind, float importance);
};

}
