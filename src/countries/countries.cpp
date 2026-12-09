#include "countries/countries.h"

#include "core/hash.h"

namespace rota::countries {

CountryID CountryStore::allocate(
    const std::string& name,
    std::uint32_t display_color,
    std::uint32_t founded
) {
    CountryID id;

    if (!free_list.empty()) {
        id = free_list.back();
        free_list.pop_back();
    } else {
        id = static_cast<CountryID>(alive.size());
        for_each_slot_field(*this, [](auto& values, const auto& init, std::uint8_t) { values.push_back(init); });
    }

    alive[id] = 1;
    founded_year[id] = founded;
    names[id] = name;
    display_color_rgb[id] = display_color;

    return id;
}

void CountryStore::free(CountryID id) {
    if (!is_valid(id)) {
        return;
    }

    for_each_slot_field(*this, [id](auto& values, const auto& init, std::uint8_t flags) {
        if (flags & RESET_ON_FREE) values[id] = init;
    });
    generation[id] += 1; // stale {id, generation} handles stop matching

    free_list.push_back(id);
}

bool CountryStore::is_valid(CountryID id) const noexcept {
    return id < alive.size() && alive[id] != 0;
}

std::uint32_t CountryStore::count() const noexcept {
    return static_cast<std::uint32_t>(alive.size() - free_list.size());
}

void CountryStore::clear() {
    for_each_slot_field(*this, [](auto& values, const auto&, std::uint8_t) { values.clear(); });
    free_list.clear();
    dead_countries.clear();
}

void CountryStore::feed_hash(rota::core::Hasher& h) const {
    h.feed(static_cast<std::uint32_t>(alive.size()));
    for_each_slot_field(*this, [&h](const auto& values, const auto&, std::uint8_t flags) {
        if (flags & HASHED) rota::core::feed_values(h, values);
    });

    // Order decides which slot the next country takes
    for (CountryID id : free_list) h.feed(id);
}

}
