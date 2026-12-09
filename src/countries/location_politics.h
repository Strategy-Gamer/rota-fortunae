#pragma once

#include "countries/countries.h"
#include "map/geography.h"

#include <cstdint>
#include <vector>

namespace rota::core {
class Hasher;
struct World;
}

namespace rota::countries {

// Who owns and who holds each location. Only set_location_owner and set_occupier write it, so the
// owner's location_count, capital and the location's faction support stay in step.
class LocationPolitics {
public:
    void initialize(std::uint32_t location_count);
    void clear();
    void feed_hash(rota::core::Hasher& h) const;

    [[nodiscard]] CountryID owner(rota::map::LocationID loc) const noexcept { return owner_country_[loc]; }

    // Who holds it in war, if not its owner; else INVALID_COUNTRY_ID
    [[nodiscard]] CountryID occupier(rota::map::LocationID loc) const noexcept { return occupier_[loc]; }

    // Who actually holds the location: its occupier, else its owner
    [[nodiscard]] CountryID controller(rota::map::LocationID loc) const noexcept {
        return occupier_[loc] != INVALID_COUNTRY_ID ? occupier_[loc] : owner_country_[loc];
    }

    [[nodiscard]] std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(owner_country_.size()); }

private:
    friend void set_location_owner(rota::core::World& w, rota::map::LocationID location_id, CountryID country_id);
    friend void set_occupier(rota::core::World& w, rota::map::LocationID location_id, CountryID country_id);

    template <typename Self, typename F>
    static void for_each_field(Self& s, F&& f) {
        f(s.owner_country_, INVALID_COUNTRY_ID);
        f(s.occupier_, INVALID_COUNTRY_ID);
    }

    // Indexed by LocationID
    std::vector<CountryID> owner_country_;
    std::vector<CountryID> occupier_;
};
static_assert(sizeof(LocationPolitics) == 2 * sizeof(std::vector<int>), "a new field goes in for_each_field");

}
