#include "countries/location_politics.h"

#include "core/hash.h"

namespace rota::countries {

void LocationPolitics::initialize(std::uint32_t location_count) {
    for_each_field(*this, [location_count](auto& values, const auto& init) { values.assign(location_count, init); });
}

void LocationPolitics::clear() {
    for_each_field(*this, [](auto& values, const auto&) { values.clear(); });
}

void LocationPolitics::feed_hash(rota::core::Hasher& h) const {
    for_each_field(*this, [&h](const auto& values, const auto&) { rota::core::feed_values(h, values); });
}

}
