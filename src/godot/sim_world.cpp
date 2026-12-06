#include "sim_world.h"

#include "../map/map_builder.h"
#include "../map/map_images.h"
#include "../map/map_modes.h"
#include "../core/command.h"
#include "../time/time_progression.h"
#include "../queries/location_summary.h"
#include "../queries/country_summary.h"
#include "../scenario/random_scenario.h"

#include <algorithm>
#include <utility>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/utility_functions.hpp>


namespace {

godot::Color unpack_color(
    std::uint32_t packed
) {
    const float r =
        static_cast<float>(
            packed & 0xFFU
        ) / 255.0F;

    const float g =
        static_cast<float>(
            (packed >> 8U) & 0xFFU
        ) / 255.0F;

    const float b =
        static_cast<float>(
            (packed >> 16U) & 0xFFU
        ) / 255.0F;

    return godot::Color(r, g, b);
}

godot::Ref<godot::Image> image_from_rgb_data(
    const rota::map::RGBImageData& data
) {
    godot::PackedByteArray bytes;

    bytes.resize(
        static_cast<std::int64_t>(
            data.bytes.size()
        )
    );

    std::copy(
        data.bytes.begin(),
        data.bytes.end(),
        bytes.ptrw()
    );

    return godot::Image::create_from_data(
        static_cast<int>(data.width),
        static_cast<int>(data.height),
        false,
        godot::Image::FORMAT_RGB8,
        bytes
    );
}
}

namespace godot {

void SimWorld::_bind_methods() {
    // Dirty bits and command IDs: bound from rota::core, their only definition
    ClassDB::bind_integer_constant(get_class_static(), "RenderDirty", "DIRTY_ALL", rota::core::DIRTY_ALL);
    ClassDB::bind_integer_constant(get_class_static(), "RenderDirty", "DIRTY_POLITICAL", rota::core::DIRTY_POLITICAL);

    namespace cmd = rota::core::Command;
    const std::pair<const char*, cmd::CommandType> commands[] = {
        { "CMD_NONE", cmd::CMD_NONE },
        { "CMD_STEP_CLOCK", cmd::CMD_STEP_CLOCK },
        { "CMD_TOGGLE_PAUSE", cmd::CMD_TOGGLE_PAUSE },
        { "CMD_SET_GAME_SPEED", cmd::CMD_SET_GAME_SPEED },
        { "CMD_ADD_DATE", cmd::CMD_ADD_DATE },
        { "CMD_SET_DATE", cmd::CMD_SET_DATE },
        { "CMD_SET_LOCATION_OWNER", cmd::CMD_SET_LOCATION_OWNER },
        { "CMD_CONCEDE_FACTION", cmd::CMD_CONCEDE_FACTION },
        { "CMD_INJECT_GRIEVANCE", cmd::CMD_INJECT_GRIEVANCE },
    };
    for (const auto& [name, type] : commands) {
        ClassDB::bind_integer_constant(get_class_static(), "CommandType", name, type);
    }

    // Map modes: bound from rota::map::MapMode, their only definition
    using rota::map::MapMode;
    const std::pair<const char*, MapMode> map_modes[] = {
        { "MAP_LOCATION_COLOR", MapMode::LocationColor },
        { "MAP_POLITICAL", MapMode::Political },
        { "MAP_PHASE", MapMode::Phase },
        { "MAP_RADICALISM", MapMode::Radicalism },
        { "MAP_POPULATION_PRESSURE", MapMode::PopulationPressure },
        { "MAP_ELITE_OVERPRODUCTION", MapMode::EliteOverproduction },
        { "MAP_LEGITIMACY", MapMode::Legitimacy },
        { "MAP_CONTROL", MapMode::Control },
        { "MAP_WAR", MapMode::War },
        { "MAP_SATISFACTION", MapMode::Satisfaction },
    };
    static_assert(sizeof(map_modes) / sizeof(map_modes[0]) == static_cast<std::size_t>(MapMode::Count), "bind every map mode");
    for (const auto& [name, mode] : map_modes) {
        ClassDB::bind_integer_constant(get_class_static(), "MapMode", name, static_cast<int>(mode));
    }

    // Secular-cycle read-outs: phase values, and active_crises bit positions
    namespace rc = rota::countries;
    ClassDB::bind_integer_constant(get_class_static(), "Phase", "PHASE_PROSPERITY", rc::PHASE_PROSPERITY);
    ClassDB::bind_integer_constant(get_class_static(), "Phase", "PHASE_STRAIN", rc::PHASE_STRAIN);
    ClassDB::bind_integer_constant(get_class_static(), "Phase", "PHASE_FRACTURE", rc::PHASE_FRACTURE);
    ClassDB::bind_integer_constant(get_class_static(), "CrisisType", "CRISIS_REVOLT", rc::CRISIS_REVOLT);
    ClassDB::bind_integer_constant(get_class_static(), "CrisisType", "CRISIS_CIVIL_WAR", rc::CRISIS_CIVIL_WAR);
    ClassDB::bind_integer_constant(get_class_static(), "CrisisType", "CRISIS_COUP", rc::CRISIS_COUP);
    static_assert(rc::CRISIS_COUNT == 3, "bind every crisis type");

    // Faction enums
    ClassDB::bind_integer_constant(get_class_static(), "FactionAim", "AIM_EXPAND_ELITE_POSITIONS", rc::AIM_EXPAND_ELITE_POSITIONS);
    ClassDB::bind_integer_constant(get_class_static(), "FactionAim", "AIM_LAND_REFORM", rc::AIM_LAND_REFORM);
    ClassDB::bind_integer_constant(get_class_static(), "FactionAim", "AIM_CHANGE_REGIME", rc::AIM_CHANGE_REGIME);
    static_assert(rc::FACTION_AIM_COUNT == 3, "bind every faction aim");
    ClassDB::bind_integer_constant(get_class_static(), "FactionActivity", "ACTIVITY_NONE", rc::ACTIVITY_NONE);
    ClassDB::bind_integer_constant(get_class_static(), "FactionActivity", "ACTIVITY_ADVOCACY", rc::ACTIVITY_ADVOCACY);
    ClassDB::bind_integer_constant(get_class_static(), "FactionActivity", "ACTIVITY_PROTEST", rc::ACTIVITY_PROTEST);
    ClassDB::bind_integer_constant(get_class_static(), "FactionActivity", "ACTIVITY_VIOLENCE", rc::ACTIVITY_VIOLENCE);
    ClassDB::bind_integer_constant(get_class_static(), "FactionActivity", "ACTIVITY_REBELLION", rc::ACTIVITY_REBELLION);

    // Method Binds
    ClassDB::bind_method( D_METHOD("build_from_image", "image", "location_data", "strait_data"), &SimWorld::build_from_image);

    ClassDB::bind_method(D_METHOD("clear"), &SimWorld::clear);

    ClassDB::bind_method(D_METHOD("execute_command", "type_id", "actor_civ", "payload"), &SimWorld::execute_command);
    
    ClassDB::bind_method(D_METHOD("step_tick"), &SimWorld::step_tick);
    ClassDB::bind_method(D_METHOD("advance_years", "years"), &SimWorld::advance_years);
    ClassDB::bind_method(D_METHOD("get_tick"), &SimWorld::get_tick);
    
    ClassDB::bind_method(D_METHOD("get_year"), &SimWorld::get_year);
    ClassDB::bind_method(D_METHOD("get_day"), &SimWorld::get_day);
    ClassDB::bind_method(D_METHOD("get_tick_accumulation"), &SimWorld::get_tick_accumulation);
    ClassDB::bind_method(D_METHOD("get_speed"), &SimWorld::get_speed);
    ClassDB::bind_method(D_METHOD("is_paused"), &SimWorld::is_paused);


    ClassDB::bind_method(D_METHOD("is_loaded"), &SimWorld::is_loaded);

    ClassDB::bind_method(D_METHOD("get_width"), &SimWorld::get_width);

    ClassDB::bind_method(D_METHOD("get_height"), &SimWorld::get_height);

    ClassDB::bind_method(D_METHOD("get_location_count"), &SimWorld::get_location_count);

    ClassDB::bind_method(D_METHOD("get_location_id_at_pixel", "pixel"), &SimWorld::get_location_id_at_pixel);

    ClassDB::bind_method(D_METHOD("get_location_color", "location_id"), &SimWorld::get_location_color);

    ClassDB::bind_method(D_METHOD("generate_random_scenario", "seed", "country_count"), &SimWorld::generate_random_scenario);

    ClassDB::bind_method(D_METHOD("get_country_ids"), &SimWorld::get_country_ids);

    ClassDB::bind_method(D_METHOD("get_country_name","country_id"), &SimWorld::get_country_name);

    ClassDB::bind_method(D_METHOD("get_country_color","country_id"), &SimWorld::get_country_color);

    ClassDB::bind_method(D_METHOD("get_location_owner","location_id"), &SimWorld::get_location_owner);

    ClassDB::bind_method(D_METHOD("create_map_mode_palette","map_mode"), &SimWorld::create_map_mode_palette);

    ClassDB::bind_method(D_METHOD("get_location_area", "location_id"), &SimWorld::get_location_area);

    ClassDB::bind_method(D_METHOD("get_location_centroid", "location_id"), &SimWorld::get_location_centroid);

    ClassDB::bind_method(D_METHOD("create_id_image"), &SimWorld::create_id_image);

    ClassDB::bind_method(D_METHOD("get_location_summary", "location_id"), &SimWorld::get_location_summary);
    ClassDB::bind_method(D_METHOD("get_country_summary", "country_id"), &SimWorld::get_country_summary);
    ClassDB::bind_method(D_METHOD("get_country_summaries"), &SimWorld::get_country_summaries);

    ClassDB::bind_method(D_METHOD("take_render_dirty"), &SimWorld::take_render_dirty);
    ClassDB::bind_method(D_METHOD("get_state_hash"), &SimWorld::get_state_hash);
}



bool SimWorld::execute_command(int type_id, int actor_civ, const Dictionary& payload){
    rota::core::Command::Payload fields;
    const Array keys = payload.keys();
    for (int64_t i = 0; i < keys.size(); i++) {
        const Variant& key = keys[i];
        const Variant value = payload[key];
        if (key.get_type() != Variant::STRING && key.get_type() != Variant::STRING_NAME) return false;

        int32_t decoded;
        if (value.get_type() == Variant::BOOL) {
            decoded = static_cast<bool>(value) ? 1 : 0;
        } else if (value.get_type() == Variant::INT) {
            const int64_t v = value;
            if (v < INT32_MIN || v > INT32_MAX) return false;
            decoded = static_cast<int32_t>(v);
        } else {
            return false;
        }
        fields[String(key).utf8().get_data()] = decoded;
    }
    return rota::core::Command::execute_command(world, actor_civ, type_id, fields);
}

bool SimWorld::step_tick(){
    world.synch_clock.step();
    rota::time::TimeProgression::on_tick(world);
    return true;
}

bool SimWorld::advance_years(int years){
    if (years < 1) return false;
    rota::time::TimeProgression::advance_years(world, static_cast<uint32_t>(years));
    return true;
}

int SimWorld::get_tick(){
    return static_cast<int>(world.synch_clock.get_current_tick());
}


int SimWorld::get_year(){
    return static_cast<int>(world.calendar.get_year());
}
int SimWorld::get_day(){
    return static_cast<int>(world.calendar.get_day_of_year());
}
int SimWorld::get_tick_accumulation(){
    return static_cast<int>(world.calendar.get_tick_accumulation());
}
int SimWorld::get_speed(){
    return static_cast<int>(world.calendar.get_tick_multiplier());
}
bool SimWorld::is_paused(){
    return world.calendar.is_paused();
}

bool SimWorld::generate_random_scenario(int seed, int country_count) {
    const auto& kinds = world.geography.kind;
    const auto land_count = std::count(kinds.begin(), kinds.end(), rota::map::LocationKind::Land);
    if (world.countries.count() != 0 || country_count < 1 || country_count > land_count) {
        return false;
    }

    rota::scenario::generate_random_scenario(
        world,
        static_cast<std::uint64_t>(seed),
        static_cast<std::uint32_t>(country_count)
    );
    return true;
}

PackedInt32Array SimWorld::get_country_ids() const {
    PackedInt32Array ids;
    const std::uint32_t slot_count = static_cast<std::uint32_t>(world.countries.alive.size());
    for (std::uint32_t id = 0; id < slot_count; id++) {
        if (world.countries.is_valid(id)) ids.push_back(static_cast<int32_t>(id));
    }
    return ids;
}

String SimWorld::get_country_name(
    int country_id
) const {
    if (!validate_country_id(country_id)) {
        return String();
    }

    return String(
        world.countries.names[country_id].c_str()
    );
}

Color SimWorld::get_country_color(
    int country_id
) const {
    if (!validate_country_id(country_id)) {
        return Color();
    }

    return unpack_color(
        world.countries.display_color_rgb[country_id]
    );
}

int SimWorld::get_location_owner(
    int location_id
) const {
    if (!validate_location_id(location_id)) {
        return -1;
    }

    const rota::countries::CountryID owner =
        world.location_politics.get_owner(
            static_cast<rota::map::LocationID>(
                location_id
            )
        );

    if (
        owner ==
        rota::countries::INVALID_COUNTRY_ID
    ) {
        return -1;
    }

    return static_cast<int>(owner);
}

Ref<Image> SimWorld::create_map_mode_palette(
    int map_mode
) const {
    if (map_mode < 0 || map_mode >= static_cast<int>(rota::map::MapMode::Count)) {
        return Ref<Image>();
    }

    const rota::map::RGBImageData data = rota::map::create_map_mode_palette(
        world, static_cast<rota::map::MapMode>(map_mode));

    return image_from_rgb_data(data);
}

bool SimWorld::validate_country_id(
    int country_id
) const {
    if (country_id < 0) {
        return false;
    }

    return world.countries.is_valid(
        static_cast<rota::countries::CountryID>(
            country_id
        )
    );
}

void SimWorld::build_from_image(const Ref<Image>& image, const String& location_data, const String& strait_data) {
    if (image.is_null() || image->is_empty()) {
        UtilityFunctions::push_error(
            "SimWorld received an empty image."
        );
        return;
    }

    if (image->get_format() != Image::FORMAT_RGB8) {
        UtilityFunctions::push_error(
            "SimWorld requires an RGB8 image."
        );
        return;
    }

    const PackedByteArray godot_bytes = image->get_data();

    try {
        world.load_map(
            static_cast<std::uint32_t>(image->get_width()),
            static_cast<std::uint32_t>(image->get_height()),
            godot_bytes.ptr(),
            static_cast<std::size_t>(godot_bytes.size()),
            rota::map::MapBuilder::parse_location_data(
                location_data.utf8().get_data(),
                strait_data.utf8().get_data()
            )
        );
    } catch (const std::exception& exception) {
        world.geography.clear(); // so is_loaded() doesn't report a half-built map
        UtilityFunctions::push_error(exception.what());
    }
}

void SimWorld::clear() {
    world.clear();
}

bool SimWorld::is_loaded() const {
    return world.geography.width > 0 &&
           world.geography.height > 0 &&
           !world.geography.pixel_location.empty();
}

int SimWorld::get_width() const {
    return static_cast<int>(world.geography.width);
}

int SimWorld::get_height() const {
    return static_cast<int>(world.geography.height);
}

int SimWorld::get_location_count() const {
    return static_cast<int>(world.geography.location_count());
}

int SimWorld::get_location_id_at_pixel(Vector2i pixel) const {
    const rota::map::LocationID id =
        world.geography.location_at(pixel.x, pixel.y);

    if (id == rota::map::INVALID_LOCATION_ID) {
        return -1;
    }

    return static_cast<int>(id);
}

Color SimWorld::get_location_color(int location_id) const {
    if (!validate_location_id(location_id)) {
        return Color();
    }

    const std::uint32_t packed =
        world.geography.display_color_rgb[location_id];

    const float r =
        static_cast<float>(packed & 0xFFU) / 255.0F;

    const float g =
        static_cast<float>((packed >> 8U) & 0xFFU) / 255.0F;

    const float b =
        static_cast<float>((packed >> 16U) & 0xFFU) / 255.0F;

    return Color(r, g, b);
}


int SimWorld::get_location_area(int location_id) const {
    if (!validate_location_id(location_id)) {
        return 0;
    }

    return static_cast<int>(
        world.geography.area[location_id]
    );
}

Vector2i SimWorld::get_location_centroid(
    int location_id
) const {
    if (!validate_location_id(location_id)) {
        return Vector2i();
    }

    return Vector2i(
        world.geography.centroid_x[location_id],
        world.geography.centroid_y[location_id]
    );
}

Ref<Image> SimWorld::create_id_image() const {
    const rota::map::RGBImageData data =
        rota::map::MapImages::create_id_image(world.geography);

    PackedByteArray bytes;
    bytes.resize(static_cast<int64_t>(data.bytes.size()));

    std::copy(
        data.bytes.begin(),
        data.bytes.end(),
        bytes.ptrw()
    );

    return Image::create_from_data(
        static_cast<int>(data.width),
        static_cast<int>(data.height),
        false,
        Image::FORMAT_RGB8,
        bytes
    );
}

bool SimWorld::validate_location_id(
    int location_id
) const {
    if (location_id < 0) {
        return false;
    }

    return world.geography.is_valid_location(
        static_cast<rota::map::LocationID>(location_id)
    );
}

Dictionary SimWorld::get_location_summary(int location_id) const {
    if (!validate_location_id(location_id))
        return Dictionary();
    auto s = rota::queries::build_location_summary(world, location_id);
    Dictionary d;
    d["population"]           = (int64_t)s.population;
    d["commoners"]            = (int64_t)s.commoners;
    d["elites"]               = (int64_t)s.elites;
    d["capacity"]             = (int64_t)s.capacity;
    d["wealth"]               = s.wealth.to_double();
    d["wealth_per_capita"]    = s.wealth_per_capita.to_double();
    d["population_density"]   = s.population_density.to_double();
    d["elite_positions"]      = s.elite_positions.to_double();
    d["elite_overproduction"] = s.elite_overproduction.to_double();
    d["commoner_satisfaction"] = s.commoner_satisfaction.to_double();
    d["elite_satisfaction"]   = s.elite_satisfaction.to_double();
    d["effective_radicalism"] = s.effective_radicalism.to_double();
    d["local_violence"]       = s.local_violence.to_double();
    d["commoner_exhaustion"]  = s.commoner_exhaustion.to_double();
    d["elite_exhaustion"]     = s.elite_exhaustion.to_double();
    d["security"]             = s.security.to_double();
    d["control"]              = s.control.to_double();
    d["owner_country"]        = s.owner_country;
    d["controller"]           = s.controller;
    return d;
}

Dictionary SimWorld::country_summary_to_dictionary(int country_id, const rota::queries::CountrySummary& s) const {
    Dictionary d;
    d["name"]                 = String(world.countries.names[country_id].c_str());
    d["location_count"]       = (int64_t)s.location_count;
    d["occupied"]             = (int64_t)s.occupied;
    d["generation"]           = (int64_t)s.generation;
    d["rebels_against"]       = s.rebels_against;
    d["population"]           = (int64_t)s.population;
    d["elites"]               = (int64_t)s.elites;
    d["capacity"]             = (int64_t)s.capacity;
    d["wealth"]               = s.wealth.to_double();
    d["wealth_per_capita"]    = s.wealth_per_capita.to_double();
    d["phase"]                = (int64_t)s.phase;
    d["population_pressure"]  = s.population_pressure.to_double();
    d["elite_overproduction"] = s.elite_overproduction.to_double();
    d["commoner_satisfaction"] = s.commoner_satisfaction.to_double();
    d["elite_satisfaction"]   = s.elite_satisfaction.to_double();
    d["radicalism"]           = s.radicalism.to_double();
    d["effective_radicalism"] = s.effective_radicalism.to_double();
    d["legitimacy"]           = s.legitimacy.to_double();
    d["resilience"]           = s.resilience.to_double();
    d["exhaustion"]           = s.exhaustion.to_double();
    d["treasury"]             = s.treasury.to_double();
    d["patronage_boost"]      = s.patronage_boost.to_double();
    d["land_reform_level"]    = s.land_reform_level.to_double();
    d["active_crises"]        = (int64_t)s.active_crises;
    Array factions;
    for (const auto& f : s.factions) {
        Dictionary fd;
        fd["aim"]                 = (int64_t)f.aim;
        fd["active"]              = f.active != 0;
        fd["activity"]            = (int64_t)f.activity;
        fd["in_rebellion"]        = f.in_rebellion != 0;
        fd["commoner_support"]    = f.commoner_support.to_double();
        fd["elite_support"]       = f.elite_support.to_double();
        fd["radicalism"]          = f.radicalism.to_double();
        fd["political_influence"] = f.political_influence.to_double();
        factions.push_back(fd);
    }
    d["factions"]             = factions;
    return d;
}

Dictionary SimWorld::get_country_summary(int country_id) const {
    if (!validate_country_id(country_id))
        return Dictionary();
    const auto summaries = rota::queries::build_country_summaries(world);
    return country_summary_to_dictionary(country_id, summaries[country_id]);
}

Dictionary SimWorld::get_country_summaries() const {
    const auto summaries = rota::queries::build_country_summaries(world);
    Dictionary out;
    for (int id = 0; id < static_cast<int>(summaries.size()); id++) {
        if (validate_country_id(id)) out[id] = country_summary_to_dictionary(id, summaries[id]);
    }
    return out;
}

int SimWorld::take_render_dirty(){
    int d = world.render_dirty;
    world.render_dirty = 0;
    return d;
}

int64_t SimWorld::get_state_hash(){
    return static_cast<int64_t>(rota::core::state_hash(world));
}

}