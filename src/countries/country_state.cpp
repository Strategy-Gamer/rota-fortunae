#include "countries/country_state.h"

#include "core/hash.h"

namespace rota::countries {

void CountryState::reset(CountryID id) {
    for_each_field(*this, [id](auto& values, const auto& init) {
        if (values.size() <= id) values.resize(static_cast<std::size_t>(id) + 1);
        values[id] = init;
    });
}

void CountryState::clear() {
    for_each_field(*this, [](auto& values, const auto&) { values.clear(); });
}

void CountryState::feed_hash(rota::core::Hasher& h) const {
    h.feed(static_cast<std::uint32_t>(legitimacy.size()));
    for_each_field(*this, [&h](const auto& values, const auto&) { rota::core::feed_values(h, values); });
}

void feed_value(rota::core::Hasher& h, const Crisis& c) {
    h.feed(c.active);
    h.feed(c.age);
    h.feed(c.duration);
    h.feed(c.cooldown);
    h.feed(c.intensity.raw_value());
}

}
