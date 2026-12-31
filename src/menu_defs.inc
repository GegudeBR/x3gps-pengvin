// Menu definitions for 0.5.0 (included inside x3gps.cpp's anonymous namespace).
constexpr int kZoomStep = 10, kZoomLeast = 30, kZoomMost = 300;
constexpr int kTabCount = 6;
const char* const kTabs[kTabCount] = {"Routes", "Stops", "Arrows", "Style", "Turns", "Minimap"};
const int kToggleDefaults[] = {1, 1, 0};
struct Preset {
    const char* name;
    int values[3];
};
constexpr Preset kPresets[] = {
    {"Default", {0, 0, 0}}, // the game's own routes
    {"Smart", {1, 1, 0}},
    {"Shortest", {1, 1, 1}},
    {"Legal", {0, 1, 0}},
};
constexpr int kPresetCount = static_cast<int>(std::size(kPresets));
const char* const kPresetNames[] = {"Default", "Smart", "Shortest", "Legal"};
struct StylePreset {
    const char* name;
    int opacity, size, far_fade, show;
};
constexpr StylePreset kStylePresets[] = {
    {"Subtle", 50, 80, 1, 1},
    {"Normal", 100, 100, 0, 0},
    {"Bold", 100, 140, 0, 0},
};
constexpr int kStyleCount = static_cast<int>(std::size(kStylePresets));
const char* const kStyleNames[] = {"Subtle", "Normal", "Bold"};
const char* const kArrowColourNames[] = {"Route", "White", "Yellow", "Orange", "Red", "Pink", "Purple", "Blue", "Green", "Race pink"};
const char* const kHighways[] = {"Off", "Bicycles, scooters", "Always"};
const char* const kClicks[] = {"Off", "Every click", "With T held"};
const char* const kLooks[] = {"Arrows", "Line"};
const char* const kShows[] = {"All", "Fewer", "Near turns"};
const char* const kVoiceNames[] = {"Off", "Calm", "Dry", "Vice"};
constexpr int kPlaceKindCount = 19;
const char* const kPlaceNames[kPlaceKindCount] = {
    "Gun store", "Gas station", "Garage", "Car workshop", "Pay 'n' Spray", "Car wash", "Food", "Convenience store",
    "Liquor store", "Bar", "Clothes and shoes", "Hairdresser", "Tattoo parlor", "Pawn shop", "Jewelry store",
    "Electronics", "Shooting range", "Home", "Hotel or motel"};
struct Look {
    float r, g, b;
};
// Roughly how each arrow colour looks, for the swatch beside the colour name (the game's own
// colours are its to change with colour-blind settings).
constexpr Look kArrowLooks[] = {{168 / 255.f, 84 / 255.f, 243 / 255.f},  {240 / 255.f, 240 / 255.f, 240 / 255.f},
                                {240 / 255.f, 200 / 255.f, 80 / 255.f},  {255 / 255.f, 133 / 255.f, 85 / 255.f},
                                {224 / 255.f, 50 / 255.f, 50 / 255.f},   {255 / 255.f, 142 / 255.f, 200 / 255.f},
                                {132 / 255.f, 102 / 255.f, 226 / 255.f}, {93 / 255.f, 182 / 255.f, 229 / 255.f},
                                {114 / 255.f, 204 / 255.f, 114 / 255.f}, {255 / 255.f, 60 / 255.f, 170 / 255.f}};
static_assert(std::size(kArrowLooks) == std::size(kArrowColourNames));

// Stops/police planning needs upstream route.inc and stops.inc; not ported yet.
constexpr int kStopsOn = 0, kStopsNoClicks = 1, kStopsOff = 2;
std::atomic<int> g_stops_state{kStopsOff};
enum { kAutoOff = 0, kAutoOn = 1, kAutoNoCar = 2, kAutoNoRoute = 3, kAutoNotHere = 4 };
enum class Do { Nothing, Clear, Order, Nearest, Along, Drive };
std::atomic<Do> g_do{Do::Nothing};
std::atomic<int> g_auto_said{kAutoOff};

void x3gps_do(Do what)
{
    if (what == Do::Drive) {
        g_do = Do::Drive;
        return;
    }
    logf("stops: this build does not port multi-stop routes or the place finder yet");
}

int x3gps_find_metres() { return -1; }
int x3gps_auto();

// The menu's options: a new one is a line here. With `choices` the value is one of those names,
// without and `most` 1 it is a switch, else a number. `needs` is the switch without which the row
// does nothing (its control is greyed out and the help line says so). `act` is an action done on Enter.
struct Row {
    int tab;
    const char* label;
    const char* help;
    pengvin_config_id_t ConfigIds::*setting; // null is the preset, or an action
    int otherwise, least, most, step;
    const char* const* choices;
    const char* unit;
    pengvin_config_id_t ConfigIds::*needs;
    Do act = Do::Nothing;
    bool arrows_only = false;
};
constexpr Row kRows[] = {
    {0, "Preset", "Sets the three switches below together. Default leaves routes to the game.", nullptr, 1, 0, kPresetCount - 1, 1,
     kPresetNames, nullptr, nullptr},
    {0, "Wrong-way roads", "Routes may go against one-way streets.", &ConfigIds::ignore_one_way, 1, 0, 1, 1, nullptr, nullptr, nullptr},
    {0, "Better side of the pin", "Goes to a spot a few metres from your pin when the way there is much shorter.", &ConfigIds::best_side,
     1, 0, 1, 1, nullptr, nullptr, nullptr},
    {0, "Shortest distance", "Plans by metres. Off plans by time, as the game does.", &ConfigIds::shortest_distance, 0, 0, 1, 1, nullptr,
     nullptr, nullptr},
    {0, "Avoid highways", "Keeps routes off highways, unless there is no other way.", &ConfigIds::avoid_highways, 1, 0, 2, 1, kHighways,
     nullptr, nullptr},
    {0, "Avoid the police", "Routes go round red wanted areas and the circle the police search in.", &ConfigIds::avoid_police, 1, 0, 1, 1,
     nullptr, nullptr, nullptr},
    {0, "Auto drive", nullptr, nullptr, 0, 0, 0, 1, nullptr, "drive", nullptr, Do::Drive},
    {1, "Clicks add stops", "A click on the map adds a stop, a click on a stop removes it. Hold the mouse button to put a stop where it fits best.",
     &ConfigIds::stops, 1, 0, 2, 1, kClicks, nullptr, nullptr},
    {1, "Shortest order", "Puts your stops in the order that makes the shortest drive.", nullptr, 0, 0, 0, 1, nullptr, "order", nullptr,
     Do::Order},
    {1, "Clear the route", "Takes away your waypoint and all stops.", nullptr, 0, 0, 0, 1, nullptr, "clear", nullptr, Do::Clear},
    {1, "Place to find", nullptr, &ConfigIds::find_kind, 0, 0, kPlaceKindCount - 1, 1, kPlaceNames, nullptr, nullptr},
    {1, "Go to the nearest", "The nearest one becomes your next stop.", nullptr, 0, 0, 0, 1, nullptr, "nearest", nullptr, Do::Nearest},
    {1, "Add one on the way", "The one that costs the least detour becomes a stop on your route.", nullptr, 0, 0, 0, 1, nullptr, "along",
     nullptr, Do::Along},
    {2, "Route on the road", "Shows your route on the road ahead, while you drive.", &ConfigIds::arrows, 1, 0, 1, 1, nullptr, nullptr, nullptr},
    {2, "Look", "Separate arrows, or one solid line on the road.", &ConfigIds::arrows_look, 0, 0, 1, 1, kLooks, nullptr, &ConfigIds::arrows},
    {2, "Colour", "Their colour. Route is the colour of the minimap's line.", &ConfigIds::arrows_colour, 7, 0, kArrowColourCount - 1, 1,
     kArrowColourNames, nullptr, nullptr},
    {2, "Spacing", "From one arrow to the next. Wider spacing lets them reach further.", &ConfigIds::arrows_spacing, 5, 3, 10, 1, nullptr,
     " m", &ConfigIds::arrows, Do::Nothing, true},
    {2, "Distance", "How far ahead the arrows reach. At 5 m spacing the game has enough for 320 m.", &ConfigIds::arrows_distance, 200, 50,
     600, 50, nullptr, " m", &ConfigIds::arrows, Do::Nothing, true},
    {2, "Pulse", "A wave runs along the arrows, away from you. Off keeps them still.", &ConfigIds::arrows_pulse, 1, 0, 1, 1, nullptr,
     nullptr, &ConfigIds::arrows, Do::Nothing, true},
    {2, "On mission routes", "Shows a mission's route too, when you have no waypoint of your own.", &ConfigIds::arrows_mission, 1, 0, 1, 1,
     nullptr, nullptr, nullptr},
    {2, "Mission colour", "The colour on a mission's route.", &ConfigIds::arrows_mission_colour, 9, 0, kArrowColourCount - 1, 1,
     kArrowColourNames, nullptr, nullptr},
    {3, "Arrow style", "Sets the four options below together.", nullptr, 1, 0, kStyleCount - 1, 1, kStyleNames, nullptr, nullptr},
    {3, "Opacity", "Lower lets the road show through. For the floating arrows and the line too.", &ConfigIds::arrows_opacity, 100, 10, 100,
     10, nullptr, "%", nullptr},
    {3, "Size", "How big the arrows on the road are.", &ConfigIds::arrows_size, 100, 50, 200, 10, nullptr, "%", &ConfigIds::arrows,
     Do::Nothing, true},
    {3, "Far arrows fade", "The further ahead an arrow is, the fainter.", &ConfigIds::arrows_far_fade, 0, 0, 1, 1, nullptr, nullptr,
     &ConfigIds::arrows, Do::Nothing, true},
    {3, "Arrows show", "All of the route, fewer on its straights, or only near turns.", &ConfigIds::arrows_show, 0, 0, 2, 1, kShows, nullptr,
     &ConfigIds::arrows, Do::Nothing, true},
    {4, "Floating arrows", "Arrows in the air over the turns ahead.", &ConfigIds::turn_signs, 1, 0, 1, 1, nullptr, nullptr, nullptr},
    {4, "Automatic turn signals", "Your vehicle signals by itself before a turn on the route.", &ConfigIds::turn_signals, 1, 0, 1, 1,
     nullptr, nullptr, nullptr},
    {4, "Spoken directions", "A voice calls the turns while you drive. Each says a line as you choose it.", &ConfigIds::voice, 1, 0, kVoices,
     1, kVoiceNames, nullptr, nullptr},
    {4, "Voice volume", "How loud the voice and its chime are.", &ConfigIds::voice_volume, 20, 0, 100, 10, nullptr, "%", &ConfigIds::voice},
    {4, "Corner chime", "Two notes as you reach a turn that was called.", &ConfigIds::voice_chime, 1, 0, 1, 1, nullptr, nullptr,
     &ConfigIds::voice},
    {5, "Zoom on foot", "100% is the game's own. Higher is closer, lower shows more of the map.", &ConfigIds::minimap_zoom, 100, 30, 300,
     10, nullptr, "%", nullptr},
    {5, "Zoom while driving", "100% is the game's own. Higher is closer, lower shows more of the map.", &ConfigIds::minimap_zoom_driving,
     100, 30, 300, 10, nullptr, "%", nullptr},
    {5, "Move right", "0% is the game's own place, 100% is the right edge of the screen.", &ConfigIds::minimap_across, 0, 0, 100, 5, nullptr,
     "%", nullptr},
    {5, "Move up", "0% is the game's own place, 100% is the top of the screen.", &ConfigIds::minimap_up, 0, 0, 100, 5, nullptr, "%", nullptr},
    {5, "Size", "100% is the game's own.", &ConfigIds::minimap_size, 100, 50, 200, 5, nullptr, "%", nullptr},
    {5, "Keep north up", "The map stays still and your arrow turns.", &ConfigIds::minimap_north, 0, 0, 1, 1, nullptr, nullptr, nullptr},
};

constexpr int rows_in(int tab)
{
    int count = 0;
    for (const Row& row : kRows)
        count += row.tab == tab;
    return count;
}
constexpr int most_rows()
{
    int most = 0;
    for (int t = 0; t < kTabCount; ++t)
        most = std::max(most, rows_in(t));
    return most;
}
static_assert(rows_in(0) == 7 && rows_in(1) == 6 && rows_in(2) == 8 && rows_in(3) == 5 && rows_in(4) == 5 && rows_in(5) == 6,
              "menu rows per tab");
constexpr int kMenuWidth = 500, kHeader = 44, kTabBar = 38, kRowHeight = 40, kHelp = 58, kFooter = 32, kLeft = 20, kRight = 16;
constexpr int kHeight = kHeader + kTabBar + most_rows() * kRowHeight + kHelp + kFooter;

pengvin_config_id_t toggle_id(int i)
{
    return i == 0 ? cfg.ignore_one_way : i == 1 ? cfg.best_side : cfg.shortest_distance;
}
int get_toggle(int i) { return cfg_bool(toggle_id(i), kToggleDefaults[i]) ? 1 : 0; }
void set_toggle(int i, int value) { cfg_set_bool(toggle_id(i), value != 0); }

int preset()
{
    for (int p = 0; p < kPresetCount; ++p) {
        bool same = true;
        for (int i = 0; i < 3; ++i)
            same = same && (get_toggle(i) != 0) == (kPresets[p].values[i] != 0);
        if (same)
            return p;
    }
    return -1;
}

void choose_preset(int p)
{
    for (int i = 0; i < 3; ++i)
        set_toggle(i, kPresets[p].values[i]);
}

int style_preset()
{
    const int opacity = cfg_int(cfg.arrows_opacity, 100), size = cfg_int(cfg.arrows_size, 100);
    const int far_fade = cfg_bool(cfg.arrows_far_fade, false) ? 1 : 0, show = cfg_choice(cfg.arrows_show, kShowAll);
    for (int p = 0; p < kStyleCount; ++p)
        if (kStylePresets[p].opacity == opacity && kStylePresets[p].size == size && kStylePresets[p].far_fade == far_fade
            && kStylePresets[p].show == show)
            return p;
    return -1;
}

void choose_style(int p)
{
    cfg_set_int(cfg.arrows_opacity, kStylePresets[p].opacity);
    cfg_set_int(cfg.arrows_size, kStylePresets[p].size);
    cfg_set_bool(cfg.arrows_far_fade, kStylePresets[p].far_fade != 0);
    cfg_set_choice(cfg.arrows_show, kStylePresets[p].show);
}

bool is_action(const Row& row) { return row.act != Do::Nothing && !row.setting; }
bool is_preset_row(const Row& row) { return !row.setting && !is_action(row); }
bool is_style_row(const Row& row) { return is_preset_row(row) && row.tab == 3; }

// The nth row of a tab.
const Row& row_at(int tab, int n)
{
    for (const Row& row : kRows)
        if (row.tab == tab && n-- == 0)
            return row;
    return kRows[0];
}

bool is_switch(const Row& row) { return !row.choices && row.most == 1; }

// The row's value; a preset's is -1 when nothing matches.
int value_of(const Row& row)
{
    if (!row.setting) {
        if (is_action(row))
            return 0;
        return is_style_row(row) ? style_preset() : preset();
    }
    if (is_switch(row))
        return cfg_bool(cfg.*(row.setting), row.otherwise != 0) ? 1 : 0;
    if (row.choices) {
        const int value = cfg_choice(cfg.*(row.setting), row.otherwise);
        return value < row.least || value > row.most ? row.otherwise : value;
    }
    return cfg_int(cfg.*(row.setting), row.otherwise);
}

void set_row(const Row& row, int value)
{
    if (!row.setting)
        return;
    if (is_switch(row))
        cfg_set_bool(cfg.*(row.setting), value != 0);
    else if (row.choices)
        cfg_set_choice(cfg.*(row.setting), value);
    else
        cfg_set_int(cfg.*(row.setting), value);
}

// Left (-1), right or Enter (1). Names and switches go round at the ends, numbers stop there.
void change(const Row& row, int by)
{
    if (is_action(row))
        return;
    const int now = value_of(row), count = row.most + 1;
    if (!row.setting) {
        if (is_style_row(row)) {
            if (by != 0)
                choose_style(now < 0 ? 0 : (now + by + count) % count);
        } else {
            choose_preset(now < 0 ? 0 : (now + by + count) % count);
        }
    } else if (row.choices || is_switch(row)) {
        set_row(row, (now + by + count) % count);
    } else { // to the next multiple of the step, from wherever the setting put it
        const int to = (by < 0 ? (now + row.step - 1) / row.step - 1 : now / row.step + 1) * row.step;
        set_row(row, std::clamp(to, row.least, row.most));
    }
}

bool needs_on(const Row& row)
{
    if (!row.needs)
        return true;
    if (row.needs == &ConfigIds::voice)
        return cfg_choice(cfg.voice, 1) != 0;
    return cfg_bool(cfg.*(row.needs), true);
}

bool row_idle(const Row& row)
{
    return (row.needs && !needs_on(row)) || (row.arrows_only && cfg_choice(cfg.arrows_look, 0) == 1)
        || row.setting == &ConfigIds::avoid_police;
}

const char* row_help(const Row& row)
{
    if (row.tab == 1 || row.setting == &ConfigIds::stops || row.setting == &ConfigIds::avoid_police)
        return "Does not work here: this PengVIn build does not port multi-stop routes or police avoidance yet.";
    if (row.act == Do::Drive) {
        switch (x3gps_auto()) {
        case kAutoOn: return "On. Steer or hold the brake to take over.";
        case kAutoNoCar: return "Get in the driver's seat first.";
        case kAutoNoRoute: return "Set a waypoint first.";
        case kAutoNotHere: return "The game does not drive this vehicle, or not from here.";
        default: return "The game drives your route, with the normal camera. Steer or hold the brake to take over.";
        }
    }
    if (row.setting == &ConfigIds::find_kind) {
        const int metres = x3gps_find_metres();
        if (metres == -2)
            return "You have not discovered one yet. Only places on your map are found.";
        if (metres < 0)
            return "What the two options below look for, among the places on your map.";
        static char buffer[96];
        if (metres < 1000)
            std::snprintf(buffer, sizeof buffer, "The nearest one is %d m away in a straight line.", metres);
        else
            std::snprintf(buffer, sizeof buffer, "The nearest one is %.1f km away in a straight line.", metres / 1000.0);
        return buffer;
    }
    if (row.needs && !needs_on(row)) {
        const char* label = "it";
        for (const Row& r : kRows)
            if (r.setting == row.needs) {
                label = r.label;
                break;
            }
        static char buffer[128];
        std::snprintf(buffer, sizeof buffer, "Does nothing while %s is off.", label);
        return buffer;
    }
    if (row.arrows_only && cfg_choice(cfg.arrows_look, 0) == 1)
        return "Does nothing for the line.";
    if (is_preset_row(row) && value_of(row) < 0) {
        static char buffer[192];
        std::snprintf(buffer, sizeof buffer, "Now a mix of your own. %s", row.help);
        return buffer;
    }
    return row.help;
}

void hear(const Row& row)
{
    if (!H || !H->audio.clip_play_pcm)
        return;
    if (row.setting == &ConfigIds::voice) {
        const int voice = cfg_choice(cfg.voice, 1), volume = cfg_int(cfg.voice_volume, 20);
        if (voice <= 0)
            voice_say(0, 0, -1);
        else
            voice_say(voice, volume, voice_detail::kClipStart);
    } else if (row.setting == &ConfigIds::voice_volume || row.setting == &ConfigIds::voice_chime) {
        const int voice = cfg_choice(cfg.voice, 1), volume = cfg_int(cfg.voice_volume, 20);
        const bool chime = cfg_bool(cfg.voice_chime, true);
        if (voice > 0 && volume > 0 && chime && !voice_busy())
            voice_say(voice, volume, voice_detail::kClipChime);
    }
}

void apply_preset(int index) { choose_preset(index); }

void on_preset_button(uintptr_t user, pengvin_config_id_t) { apply_preset(static_cast<int>(user)); }

void on_style_button(uintptr_t user, pengvin_config_id_t) { choose_style(static_cast<int>(user)); }
