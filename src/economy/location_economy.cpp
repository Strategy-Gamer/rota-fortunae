#include "location_economy.h"

#include "../core/hash.h"

namespace rota::economy {

void LocationEconomy::initialize(std::uint32_t count) {
    for_each_field(*this, [count](auto& values, const auto& init) { values.assign(count, init); });
}

void LocationEconomy::clear() {
    for_each_field(*this, [](auto& values, const auto&) { values.clear(); });
}

void LocationEconomy::feed_hash(rota::core::Hasher& h) const {
    for_each_field(*this, [&h](const auto& values, const auto&) { rota::core::feed_values(h, values); });
}

}
