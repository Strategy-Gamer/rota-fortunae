#pragma once

#include "map/geography.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace rota::core { class Hasher; }

namespace rota::countries {

using CountryID = std::uint32_t;

inline constexpr CountryID INVALID_COUNTRY_ID =
    std::numeric_limits<CountryID>::max();

// Archived on destruction. {id, generation} is the country's permanent historical key.
struct DeadCountryRecord {
    CountryID id;
    std::uint32_t generation;
    std::string name;
    std::uint32_t display_color_rgb;
    std::uint32_t founded_year;
    std::uint32_t destroyed_year;
};

// Core country store with administrative & miscellaneous information
struct CountryStore {
    // Indexed by CountryID. Dead slots are reset to defaults so they hash the same regardless of history.

    std::vector<std::uint8_t> alive;
    std::vector<std::uint8_t> marked_destroy;
    std::vector<std::uint32_t> generation;
    std::vector<std::uint32_t> founded_year;
    std::vector<std::string> names;
    std::vector<std::uint32_t> display_color_rgb;
    std::vector<rota::map::LocationID> capital; // always owned by the country, or INVALID_LOCATION_ID
    std::vector<CountryID> rebels_against;      // the country a rebel side fights, else INVALID_COUNTRY_ID
    std::vector<std::uint32_t> location_count; // derived from owner_country

    // Not keyed by CountryID
    std::vector<CountryID> free_list;
    std::vector<DeadCountryRecord> dead_countries; // save/load only, not hashed

    [[nodiscard]]
    CountryID allocate(
        const std::string& name,
        std::uint32_t display_color,
        std::uint32_t founded
    );

    void free(CountryID id);

    [[nodiscard]]
    bool is_valid(CountryID id) const noexcept;

    // Live countries, not slots
    [[nodiscard]]
    std::uint32_t count() const noexcept;

    void clear();
    void feed_hash(rota::core::Hasher& h) const;

    enum SlotField : std::uint8_t {
        HASHED = 1,        // authoritative, so in the state hash
        RESET_ON_FREE = 2, // back to the new slot's value when the country dies
    };

    // Every per-slot field with a new slot's value: allocate, free, clear and the hash read this list
    template <typename Self, typename F>
    static void for_each_slot_field(Self& s, F&& f) {
        f(s.alive, std::uint8_t{ 0 }, HASHED | RESET_ON_FREE);
        f(s.marked_destroy, std::uint8_t{ 0 }, HASHED | RESET_ON_FREE);
        f(s.generation, std::uint32_t{ 0 }, HASHED); // bumped on free instead
        f(s.founded_year, std::uint32_t{ 0 }, HASHED | RESET_ON_FREE);
        f(s.names, std::string(), RESET_ON_FREE);
        f(s.display_color_rgb, std::uint32_t{ 0 }, HASHED | RESET_ON_FREE);
        f(s.capital, rota::map::INVALID_LOCATION_ID, HASHED | RESET_ON_FREE);
        f(s.rebels_against, INVALID_COUNTRY_ID, HASHED | RESET_ON_FREE);
        f(s.location_count, std::uint32_t{ 0 }, RESET_ON_FREE); // derived
    }
};
static_assert(sizeof(CountryStore) == 11 * sizeof(std::vector<int>), "a new field goes in for_each_slot_field");

}
