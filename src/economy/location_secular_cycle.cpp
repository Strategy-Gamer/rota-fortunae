#include "location_secular_cycle.h"

#include "../core/hash.h"

namespace rota::economy {

void LocationSecularCycle::initialize(std::uint32_t count) {
    for_each_field(*this, [count](auto& values, const auto& init) { values.assign(count, init); });
}

void LocationSecularCycle::clear() {
    for_each_field(*this, [](auto& values, const auto&) { values.clear(); });
}

void LocationSecularCycle::feed_hash(rota::core::Hasher& h) const {
    for_each_field(*this, [&h](const auto& values, const auto&) { rota::core::feed_values(h, values); });
}

}
