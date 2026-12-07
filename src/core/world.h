#pragma once

#include "../map/geography.h"
#include "../countries/countries.h"
#include "../countries/country_state.h"
#include "../countries/factions.h"
#include "../countries/location_politics.h"
#include "../economy/location_economy.h"
#include "../economy/cycle_ledger.h"
#include "../economy/location_secular_cycle.h"
#include "../time/calendar.h"
#include "../time/synch_clock.h"

#include <cstdint>
#include <string>
#include <vector>

// Master World Store

namespace rota::map { struct LocationData; }

namespace rota::core {

    // The only definition: SimWorld binds these as its DIRTY_* constants for GDScript
    enum RenderDirty : std::uint32_t {
        DIRTY_ALL = 1 << 0,
        DIRTY_POLITICAL = 1 << 1
    };

    struct World{
        std::uint32_t render_dirty = 0;
        std::uint64_t seed = 0; // keys every random draw in the sim

        rota::map::Geography geography;
        rota::countries::CountryStore countries;
        rota::countries::CountryState country_state;
        rota::countries::FactionStore factions;
        rota::countries::LocationPolitics location_politics;
        rota::economy::LocationEconomy location_economy;
        rota::economy::LocationSecularCycle location_secular_cycle;
        rota::economy::CycleLedger cycle_ledger; // derived diagnostics, never hashed

        rota::time::Calendar calendar; 
        rota::time::SynchClock synch_clock; 
        
        // Builds the geography and sizes every per-location store to it
        bool load_map(
            std::uint32_t width,
            std::uint32_t height,
            const std::uint8_t* rgb_bytes,
            std::size_t rgb_byte_count,
            const rota::map::LocationData& data,
            std::string* error = nullptr
        );
        void clear();
    };

    // Every authoritative store, for desync checks
    std::uint64_t state_hash(const World& world);
}