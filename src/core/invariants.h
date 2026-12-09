#pragma once

#include <string>

namespace rota::core {

struct World;

// What must hold between ticks: store sizes, slot bookkeeping, ownership, and value ranges.
// Returns the first violation found, or an empty string.
std::string check_invariants(const World& world);

}
