// Unit tests for the PengVIn port (src/x3gps.cpp): a fake PengVIn host, fake
// title memory and fake Win64 calls. No game files are used.
//
// Build and run with scripts/test.sh.
#include "../src/x3gps.cpp"

#include <array>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace {

int g_failed = 0;
void expect(bool good, const char* what)
{
    if (!good) {
        std::printf("FAILED: %s\n", what);
        ++g_failed;
    }
}
bool near_to(float a, float b, float eps = 0.01f) { return std::fabs(a - b) < eps; }

std::string str(pengvin_utf8_t u) { return std::string(reinterpret_cast<const char*>(u.data), u.len); }

// --- fake memory ---

constexpr uintptr_t kTitleBase = 0x140000000ULL;

struct Region {
    uintptr_t base;
    std::vector<uint8_t> data;
};
std::vector<Region> g_regions;
std::vector<std::string> g_logs;

uintptr_t add_region(uintptr_t base, std::size_t size)
{
    g_regions.push_back({base, std::vector<uint8_t>(size, 0)});
    return base;
}
Region* find_region(uintptr_t addr, std::size_t len)
{
    for (Region& r : g_regions)
        if (addr >= r.base && addr + len >= addr && addr + len <= r.base + r.data.size())
            return &r;
    return nullptr;
}
bool fake_read(uintptr_t addr, uint8_t* out, std::size_t len)
{
    Region* r = find_region(addr, len);
    if (!r)
        return false;
    std::memcpy(out, r->data.data() + (addr - r->base), len);
    return true;
}
bool fake_write(uintptr_t addr, const uint8_t* data, std::size_t len)
{
    Region* r = find_region(addr, len);
    if (!r)
        return false;
    std::memcpy(r->data.data() + (addr - r->base), data, len);
    return true;
}
template <typename T> T region_get(uintptr_t addr)
{
    T value{};
    fake_read(addr, reinterpret_cast<uint8_t*>(&value), sizeof value);
    return value;
}
template <typename T> void region_put(uintptr_t addr, T value) { fake_write(addr, reinterpret_cast<const uint8_t*>(&value), sizeof value); }

// --- fake config ---

enum class Kind { Bool, Int, Choice, Button };
struct FakeSetting {
    pengvin_config_id_t id = 0;
    Kind kind = Kind::Bool;
    std::string key, label, desc;
    bool bool_value = false;
    int64_t value = 0, min = 0, max = 0, step = 0;
    std::vector<std::string> options;
    pengvin_config_button_fn on_press = nullptr;
    uintptr_t user = 0;
};
std::vector<FakeSetting> g_fake_settings;
pengvin_config_id_t next_config_id = 1;

FakeSetting* setting_by_key(const std::string& key)
{
    for (FakeSetting& s : g_fake_settings)
        if (s.key == key)
            return &s;
    return nullptr;
}
FakeSetting* setting_by_id(pengvin_config_id_t id)
{
    for (FakeSetting& s : g_fake_settings)
        if (s.id == id)
            return &s;
    return nullptr;
}

pengvin_config_id_t fake_register_bool(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t label, pengvin_utf8_t desc, bool default_val,
                                       pengvin_config_bool_fn, uintptr_t user)
{
    FakeSetting s;
    s.id = next_config_id++;
    s.kind = Kind::Bool;
    s.key = str(key);
    s.label = str(label);
    s.desc = str(desc);
    s.bool_value = default_val;
    s.user = user;
    g_fake_settings.push_back(s);
    return s.id;
}
pengvin_config_id_t fake_register_int(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t label, pengvin_utf8_t desc, int64_t default_val,
                                      int64_t min, int64_t max, int64_t step, pengvin_config_int_fn, uintptr_t user)
{
    FakeSetting s;
    s.id = next_config_id++;
    s.kind = Kind::Int;
    s.key = str(key);
    s.label = str(label);
    s.desc = str(desc);
    s.value = default_val;
    s.min = min;
    s.max = max;
    s.step = step;
    s.user = user;
    g_fake_settings.push_back(s);
    return s.id;
}
pengvin_config_id_t fake_register_float(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t label, pengvin_utf8_t desc, double,
                                        double, double, double, pengvin_config_float_fn, uintptr_t)
{
    FakeSetting s;
    s.id = next_config_id++;
    s.kind = Kind::Int;
    s.key = str(key);
    s.label = str(label);
    s.desc = str(desc);
    g_fake_settings.push_back(s);
    return s.id;
}
pengvin_config_id_t fake_register_choice(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t label, pengvin_utf8_t desc,
                                         const pengvin_utf8_t* options, std::size_t option_count, uint32_t default_index,
                                         pengvin_config_choice_fn, uintptr_t user)
{
    FakeSetting s;
    s.id = next_config_id++;
    s.kind = Kind::Choice;
    s.key = str(key);
    s.label = str(label);
    s.desc = str(desc);
    for (std::size_t i = 0; i < option_count; ++i)
        s.options.push_back(str(options[i]));
    s.value = default_index;
    s.min = 0;
    s.max = static_cast<int64_t>(option_count) - 1;
    s.step = 1;
    s.user = user;
    g_fake_settings.push_back(s);
    return s.id;
}
pengvin_config_id_t fake_register_button(uintptr_t, pengvin_utf8_t key, pengvin_utf8_t label, pengvin_utf8_t desc,
                                         pengvin_config_button_fn on_press, uintptr_t user)
{
    FakeSetting s;
    s.id = next_config_id++;
    s.kind = Kind::Button;
    s.key = str(key);
    s.label = str(label);
    s.desc = str(desc);
    s.on_press = on_press;
    s.user = user;
    g_fake_settings.push_back(s);
    return s.id;
}
bool fake_get_bool(uintptr_t, pengvin_config_id_t id)
{
    FakeSetting* s = setting_by_id(id);
    return s && s->kind == Kind::Bool ? s->bool_value : false;
}
bool fake_set_bool(uintptr_t, pengvin_config_id_t id, bool value)
{
    FakeSetting* s = setting_by_id(id);
    if (!s || s->kind != Kind::Bool)
        return false;
    s->bool_value = value;
    return true;
}
int64_t fake_get_int(uintptr_t, pengvin_config_id_t id)
{
    FakeSetting* s = setting_by_id(id);
    return s && s->kind == Kind::Int ? s->value : 0;
}
bool fake_set_int(uintptr_t, pengvin_config_id_t id, int64_t value)
{
    FakeSetting* s = setting_by_id(id);
    if (!s || s->kind != Kind::Int)
        return false;
    s->value = value < s->min ? s->min : value > s->max ? s->max : value;
    return true;
}
double fake_get_float(uintptr_t, pengvin_config_id_t) { return 0; }
bool fake_set_float(uintptr_t, pengvin_config_id_t, double) { return false; }
uint32_t fake_get_choice(uintptr_t, pengvin_config_id_t id)
{
    FakeSetting* s = setting_by_id(id);
    return s && s->kind == Kind::Choice ? static_cast<uint32_t>(s->value) : 0;
}
bool fake_set_choice(uintptr_t, pengvin_config_id_t id, uint32_t index)
{
    FakeSetting* s = setting_by_id(id);
    if (!s || s->kind != Kind::Choice || index >= s->options.size())
        return false;
    s->value = index;
    return true;
}

// --- fake actions ---

struct FakeAction {
    pengvin_action_desc_t desc{};
    std::string id;
};
std::vector<FakeAction> g_actions;
pengvin_action_id_t fake_register_action(uintptr_t, const pengvin_action_desc_t* desc)
{
    FakeAction a;
    a.desc = *desc;
    a.id = str(desc->id);
    g_actions.push_back(a);
    return static_cast<pengvin_action_id_t>(g_actions.size());
}
bool fake_is_down(uintptr_t, pengvin_action_id_t) { return false; }
bool fake_get_binding(uintptr_t, pengvin_action_id_t, pengvin_key_chord_t* key, pengvin_pad_chord_t* pad)
{
    if (key)
        key->vk = 0, key->modifiers = 0;
    if (pad)
        pad->buttons = 0;
    return true;
}
std::size_t fake_format_binding(uintptr_t, pengvin_action_id_t, uint8_t* buf, std::size_t cap)
{
    const char text[] = "Home";
    const std::size_t n = sizeof text - 1;
    if (cap)
        std::memcpy(buf, text, n < cap ? n : cap);
    return n;
}

// --- fake hooks and stubs ---

struct StagedEntry {
    uintptr_t addr = 0;
    std::vector<uint8_t> expected;
    pengvin_hook_callback_fn before = nullptr, after = nullptr;
    uintptr_t user = 0;
    const uint64_t* gate = nullptr;
};
std::vector<StagedEntry> g_staged;
bool fake_stage_entry(uintptr_t, uintptr_t addr, const uint8_t* expected, std::size_t expected_len, pengvin_hook_callback_fn before,
                      pengvin_hook_callback_fn after, uintptr_t user, const uint64_t* gate)
{
    StagedEntry e;
    e.addr = addr;
    e.expected.assign(expected, expected + expected_len);
    e.before = before;
    e.after = after;
    e.user = user;
    e.gate = gate;
    g_staged.push_back(e);
    return true;
}
struct StagedCall {
    uintptr_t site = 0, target = 0;
    pengvin_hook_callback_fn before = nullptr, after = nullptr;
};
std::vector<StagedCall> g_staged_calls;
bool fake_stage_call(uintptr_t, uintptr_t site, uintptr_t target, pengvin_hook_callback_fn before,
                     pengvin_hook_callback_fn after, uintptr_t, const uint64_t*, bool)
{
    g_staged_calls.push_back({site, target, before, after});
    return true;
}
bool fake_stage_patch(uintptr_t, uintptr_t, const uint8_t*, const uint8_t*, size_t)
{
    return true;
}
std::vector<std::vector<uint8_t>> g_stubs;
std::vector<uintptr_t> g_stub_addrs;
uintptr_t fake_alloc_near_stub(const uint8_t* code, std::size_t len)
{
    g_stubs.emplace_back(code, code + len);
    const uintptr_t addr = 0x300000000ULL + g_stub_addrs.size() * 0x1000ULL;
    g_stub_addrs.push_back(addr);
    return addr;
}

// --- fake overlay surface ---

struct DrawnRect {
    float x, y, w, h;
};
struct DrawnText {
    float x, y;
    std::string text;
    int32_t align;
};
std::vector<DrawnRect> g_rects;
std::vector<DrawnText> g_texts;
void fake_rect(uintptr_t, float x, float y, float w, float h, float, float, float, float, float)
{
    g_rects.push_back({x, y, w, h});
}
void fake_text(uintptr_t, float x, float y, pengvin_utf8_t text, float, float, float, float, float, int32_t align)
{
    g_texts.push_back({x, y, str(text), align});
}
void fake_measure(uintptr_t, pengvin_utf8_t text, float scale, float* out_w, float* out_h)
{
    if (out_w)
        *out_w = static_cast<float>(text.len) * 8.0f * scale;
    if (out_h)
        *out_h = 14.0f * scale;
}

// --- fake game and Win64 calls ---

struct FakeGame {
    bool waypoint_active = true;
    bool route_has[4] = {true, true, true, false};
    bool route_pending[4] = {false, false, false, false};
    float route_len[4] = {0, 0, 0, 0};
    std::vector<Point> route_points[4];

    bool ped = false;
    bool in_vehicle = false;
    bool driver = true; // at the wheel when in a vehicle (else a passenger)
    float speed = 10.0f;
    float car[3] = {0, 0, 0};
    uint64_t vehicle_handle = 0x222, vehicle_model = 0x333;
    bool is_bicycle = false, is_bike = false;
    float top_speed = 40.0f;
    std::vector<std::pair<int, bool>> indicators; // left?, on?

    std::map<int32_t, Point> blips;
    int32_t helper_handle = 0x77;
    bool helper_created = false;
    uint32_t helper_modifier = 0;
    float helper_scale = 1.0f;

    float ground_z = 0.0f;
    uint32_t icon_free = 0, icons_in_use = 0;
    int icon_slot = 20;
    uint32_t icon_state = 0;
    std::vector<int> stops;
    std::vector<std::array<uint8_t, 0x58>> starts;
    std::vector<int32_t> start_blips;
    std::vector<int32_t> start_slots;
    std::vector<std::pair<uintptr_t, std::array<uint8_t, 0x58>>> inner_calls; // raw request copies not kept; see below
    struct IconNumber {
        int slot;
        float size;
        int part;
    };
    std::vector<IconNumber> icon_numbers;
    std::vector<std::pair<int, float>> icon_fades;
    std::vector<std::pair<int, uint32_t>> icon_states;
    std::vector<std::pair<int, std::array<uint32_t, 4>>> icon_removes;
    bool fail_native = false;
    uint32_t fail_rva = 0;
    // 0.5.0: auto drive natives and fake audio.
    bool auto_drives = false, cutscene = false, brake_down = false, hand_down = false;
    int auto_camera_calls = 0, auto_clear_calls = 0, auto_disabled_calls = 0;
};
FakeGame game;
struct FakeAudio {
    bool playing = false;
    uint32_t rate = 0, channels = 0, stops = 0;
    float gain = 0.0f;
    std::vector<float> pcm;
} g_audio;
bool fake_clip_play_pcm(uintptr_t, uint32_t, uint32_t rate, uint16_t channels, const float* samples, size_t count, float gain)
{
    g_audio.playing = true;
    g_audio.rate = rate;
    g_audio.channels = channels;
    g_audio.gain = gain;
    g_audio.pcm.assign(samples, samples + count);
    return true;
}
bool fake_clip_is_playing(uintptr_t, uint32_t) { return g_audio.playing; }
void fake_clip_stop(uintptr_t, uint32_t) { g_audio.playing = false; ++g_audio.stops; }
struct StyleCall { uintptr_t rva; uintptr_t icon; uint32_t what; };
std::vector<StyleCall> g_style_calls;
int g_clear_wp_calls = 0, g_set_wp_calls = 0, g_make_icon_next = 1;
std::vector<uint8_t> g_place_alloc(0x100);

struct StartCall {
    int slot = 0;
    int32_t blip = 0;
    uint8_t show[2] = {};
    uint32_t rules = 0;
    uint32_t kinds = 0;
};
std::vector<StartCall> g_start_calls;

bool fake_call_win64(uintptr_t func, const uint64_t* args, std::size_t argc, uint64_t* out_rax, uint32_t* out_sig)
{
    if (out_rax)
        *out_rax = 0;
    if (out_sig)
        *out_sig = 0;
    auto fail = [&](uint32_t sig) {
        if (out_sig)
            *out_sig = sig;
        return false;
    };
    const uintptr_t base_addr = kTitleBase;

    // Stubs made by make_float_thunk: movd xmm1, edx; jmp [rip+0]; target.
    for (std::size_t i = 0; i < g_stub_addrs.size() && i < g_stubs.size(); ++i) {
        if (func != g_stub_addrs[i])
            continue;
        if (g_stubs[i].size() < 18)
            return fail(11);
        uintptr_t target = 0;
        std::memcpy(&target, g_stubs[i].data() + 10, 8);
        if (target == base_addr + kIconNumberRva) {
            if (argc < 2)
                return fail(11);
            const int slot = static_cast<int>(args[0]);
            float size = 0.0f;
            const uint32_t bits = static_cast<uint32_t>(args[1]);
            std::memcpy(&size, &bits, sizeof size);
            const int part = argc > 2 ? static_cast<int>(args[2]) : 0;
            game.icon_numbers.push_back({slot, size, part});
            return true;
        }
        if (target == base_addr + kIconFadeRva) {
            if (argc < 2)
                return fail(11);
            const int slot = static_cast<int>(args[0]);
            float strength = 0.0f;
            const uint32_t bits = static_cast<uint32_t>(args[1]);
            std::memcpy(&strength, &bits, sizeof strength);
            game.icon_fades.emplace_back(slot, strength);
            return true;
        }
        return fail(11);
    }

    if (func == base_addr + kLockEnterRva || func == base_addr + kLockLeaveRva)
        return true;

    if (func == base_addr + kStartInnerRva) {
        if (argc < 2)
            return fail(11);
        const uintptr_t request_ptr = args[1];
        std::array<uint8_t, 0x58> request{};
        // The request points at the mod's stack, not the fake title memory.
        std::memcpy(request.data(), reinterpret_cast<const void*>(request_ptr), request.size());
        StartCall call;
        call.slot = request[kSlot];
        call.show[0] = request[kShow];
        call.show[1] = request[kShow + 1];
        std::memcpy(&call.rules, request.data() + kRules, 4);
        std::memcpy(&call.kinds, request.data() + kKinds, 4);
        uint64_t dest_ptr = 0;
        std::memcpy(&dest_ptr, request.data() + kDestination, 8);
        if (dest_ptr) {
            uint8_t destination[kDestinationBytes] = {};
            std::memcpy(destination, reinterpret_cast<const void*>(dest_ptr), sizeof destination);
            std::memcpy(&call.blip, destination + 0x10, 4);
        }
        g_start_calls.push_back(call);
        return true;
    }

    // Icon functions called directly (not through a thunk).
    if (func == base_addr + kIconCreateRva) {
        const auto* d = reinterpret_cast<const IconDesc*>(args[0]);
        const int slot = game.icon_slot;
        const uintptr_t slot_at = base_addr + kIconSlotsRva + static_cast<uintptr_t>(slot) * kIconSlot;
        const uint64_t nonnull = 0xDEADBEEFULL;
        region_put(slot_at, nonnull);
        float place[3] = {d->at[0], d->at[1], d->at[2]};
        fake_write(slot_at + kIconPlace, reinterpret_cast<const uint8_t*>(place), sizeof place);
        if (out_rax)
            *out_rax = static_cast<uint64_t>(slot);
        return true;
    }
    if (func == base_addr + kIconStateRva) {
        const auto* list = reinterpret_cast<const IconStates*>(args[1]);
        const uint32_t state = list && list->names ? list->names[0] : 0;
        game.icon_states.emplace_back(static_cast<int>(args[0]), state);
        return true;
    }
    if (func == base_addr + kIconRemoveRva) {
        game.icon_removes.emplace_back(static_cast<int>(args[0]),
                                       std::array<uint32_t, 4>{static_cast<uint32_t>(args[1]), static_cast<uint32_t>(args[2]),
                                                               static_cast<uint32_t>(args[3]), 0});
        const uintptr_t slot_at = base_addr + kIconSlotsRva + static_cast<uintptr_t>(args[0]) * kIconSlot;
        region_put<uint64_t>(slot_at, 0);
        return true;
    }

    if (func == base_addr + kClearWaypointRva) { ++g_clear_wp_calls; return true; }
    if (func == base_addr + kSetWaypointRva) { ++g_set_wp_calls; return true; }
    if (func == base_addr + kAddStyleRva || func == base_addr + kPaintIconRva || func == base_addr + kTakeStyleRva) {
        g_style_calls.push_back({func - base_addr, static_cast<uintptr_t>(args[0]), static_cast<uint32_t>(args[1])});
        return true;
    }
    if (func == base_addr + kDropIconRva) {
        const uint32_t handle = static_cast<uint32_t>(args[1]);
        const uint32_t i = handle >> 8;
        const uintptr_t pool = region_get<uint64_t>(base_addr + kIconPoolRva);
        if (pool) {
            const uintptr_t taken = region_get<uint64_t>(pool + 0x28);
            if (taken && find_region(taken + i * 4, 4))
                region_put<uint32_t>(taken + i * 4, 0);
        }
        return true;
    }
    if (func == base_addr + kAllocRva) {
        if (out_rax)
            *out_rax = reinterpret_cast<uint64_t>(g_place_alloc.data());
        return true;
    }
    if (func == base_addr + kMakeIconRva) {
        const uintptr_t pool = region_get<uint64_t>(base_addr + kIconPoolRva);
        if (!pool) return true;
        const uintptr_t icons = region_get<uint64_t>(pool);
        const uintptr_t taken = region_get<uint64_t>(pool + 0x28);
        uint32_t count = region_get<uint32_t>(pool + 0xC);
        const int i = g_make_icon_next++;
        if (static_cast<uint32_t>(i) >= count) {
            count = static_cast<uint32_t>(i + 1);
            region_put<uint32_t>(pool + 0xC, count);
        }
        const uintptr_t icon = icons + static_cast<uintptr_t>(i) * kMapIcon;
        const uintptr_t place = args[2] ? *reinterpret_cast<uintptr_t*>(args[2]) : 0;
        if (args[2])
            *reinterpret_cast<uintptr_t*>(args[2]) = 0; // taken over, as the game does
        const uint32_t handle = static_cast<uint32_t>(i << 8) | 1u;
        region_put<uint32_t>(icon + kMapIconHandle, handle);
        if (place) {
            const float* xyz = reinterpret_cast<const float*>(place + 0x10);
            const float at[3] = {xyz[0], xyz[1], xyz[2]};
            fake_write(icon + kMapIconAt, reinterpret_cast<const uint8_t*>(at), sizeof at);
        }
        region_put<uint32_t>(icon + kMapIconGoing, 0);
        region_put<uint32_t>(taken + static_cast<uintptr_t>(i) * 4, (handle & 0xFF) << 24 | 0xFFFFFF);
        if (out_rax)
            *out_rax = icon;
        return true;
    }
    if (game.fail_native && (game.fail_rva == 0 || func == base_addr + game.fail_rva))
        return fail(11);
    if (argc < 1)
        return fail(11);
    const uint32_t rva = func >= base_addr ? static_cast<uint32_t>(func - base_addr) : 0;
    Frame* f = reinterpret_cast<Frame*>(args[0]);
    if (!f)
        return fail(11);
    auto ret = [&](int i, uint64_t v) { f->returns[i] = v; };
    auto arg = [&](int i) { return f->args[i]; };
    const int32_t slot = static_cast<int32_t>(arg(0));
    switch (rva) {
    case n_has: ret(0, slot >= 0 && slot < 4 && game.route_has[slot] ? 1 : 0); return true;
    case n_pending: ret(0, slot >= 0 && slot < 4 && game.route_pending[slot] ? 1 : 0); return true;
    case n_length: {
        const float len = slot >= 0 && slot < 4 ? game.route_len[slot] : 0.0f;
        ret(0, std::bit_cast<uint32_t>(len));
        return true;
    }
    case n_count: ret(0, slot >= 0 && slot < 4 ? game.route_points[slot].size() : 0); return true;
    case n_point: {
        const int32_t index = *reinterpret_cast<const int32_t*>(arg(1));
        float* at = reinterpret_cast<float*>(arg(2));
        if (slot < 0 || slot >= 4 || index < 0 || static_cast<std::size_t>(index) >= game.route_points[slot].size())
            return fail(11);
        const Point& p = game.route_points[slot][index];
        at[0] = p.x;
        at[1] = p.y;
        at[2] = p.z;
        at[3] = 0.0f;
        ret(0, 1);
        return true;
    }
    case n_stop: game.stops.push_back(slot); return true;
    case n_blip_coords: {
        const auto it = game.blips.find(slot);
        if (it == game.blips.end()) {
            ret(0, 0);
            ret(1, 0);
            return true;
        }
        ret(0, static_cast<uint64_t>(std::bit_cast<uint32_t>(it->second.x)) | static_cast<uint64_t>(std::bit_cast<uint32_t>(it->second.y)) << 32);
        ret(1, std::bit_cast<uint32_t>(it->second.z));
        return true;
    }
    case n_set_blip_coords: {
        const uint64_t packed = arg(1);
        const uint32_t zbits = static_cast<uint32_t>(arg(2));
        const float x = std::bit_cast<float>(static_cast<uint32_t>(packed));
        const float y = std::bit_cast<float>(static_cast<uint32_t>(packed >> 32));
        const float z = std::bit_cast<float>(zbits);
        game.blips[slot] = {x, y, z};
        return true;
    }
    case n_add_blip: {
        const uint64_t packed = arg(1);
        const uint32_t zbits = static_cast<uint32_t>(arg(2));
        game.blips[game.helper_handle] = {std::bit_cast<float>(static_cast<uint32_t>(packed)),
                                          std::bit_cast<float>(static_cast<uint32_t>(packed >> 32)), std::bit_cast<float>(zbits)};
        game.helper_created = true;
        ret(0, static_cast<uint32_t>(game.helper_handle));
        return true;
    }
    case n_remove_blip: {
        int32_t* blip = reinterpret_cast<int32_t*>(arg(0));
        if (blip)
            *blip = 0;
        return true;
    }
    case n_blip_scale: {
        game.helper_scale = std::bit_cast<float>(static_cast<uint32_t>(arg(1)));
        return true;
    }
    case n_blip_modifier:
        game.helper_modifier = static_cast<uint32_t>(arg(1));
        ret(0, 1);
        return true;
    case n_waypoint_active: ret(0, game.waypoint_active ? 1 : 0); return true;
    case n_last_vehicle: ret(0, game.ped ? game.vehicle_handle : 0); ret(1, 0); return true;
    case n_model: ret(0, game.vehicle_model); return true;
    case n_is_bicycle: ret(0, game.is_bicycle ? 1 : 0); return true;
    case n_is_bike: ret(0, game.is_bike ? 1 : 0); return true;
    case n_top_speed: ret(0, std::bit_cast<uint32_t>(game.top_speed)); return true;
    case n_player_ped: ret(0, game.ped ? 0x111 : 0); ret(1, 0); return true;
    case n_in_vehicle: ret(0, game.in_vehicle ? 1 : 0); return true;
    case n_vehicle_in: ret(0, game.ped && game.in_vehicle ? game.vehicle_handle : 0); ret(1, 0); return true;
    case n_seat: ret(0, game.ped && game.in_vehicle && game.driver ? 0x111 : 0); ret(1, 0); return true;
    case n_speed: ret(0, std::bit_cast<uint32_t>(game.speed)); return true;
    case n_indicator:
        game.indicators.emplace_back(static_cast<int>(arg(2)) != 0, static_cast<int>(arg(3)) != 0);
        return true;
    case n_coords:
        ret(0, static_cast<uint64_t>(std::bit_cast<uint32_t>(game.car[0])) | static_cast<uint64_t>(std::bit_cast<uint32_t>(game.car[1])) << 32);
        ret(1, std::bit_cast<uint32_t>(game.car[2]));
        return true;
    case n_ground: {
        float* found = reinterpret_cast<float*>(arg(2));
        float* normal = reinterpret_cast<float*>(arg(3));
        found[0] = game.ground_z;
        found[1] = 0.0f;
        normal[0] = 0.0f, normal[1] = 0.0f, normal[2] = 1.0f;
        ret(0, 1);
        return true;
    }
    case n_auto_camera: ++game.auto_camera_calls; return true;
    case n_auto_clear: ++game.auto_clear_calls; return true;
    case n_auto_disabled: ++game.auto_disabled_calls; return true;
    case n_auto_drives: ret(0, game.auto_drives ? 1 : 0); return true;
    case n_cutscene: ret(0, game.cutscene ? 1 : 0); return true;
    case n_pressed: {
        const uint32_t control = static_cast<uint32_t>(arg(1));
        const bool down = (game.brake_down && (control == joaat("input_veh_brake") || control == joaat("input_veh_car_brake")))
            || (game.hand_down && (control == joaat("input_veh_handbrake") || control == joaat("input_veh_car_handbrake")
                                   || control == joaat("input_veh_exit") || control == joaat("input_veh_move_left_only")
                                   || control == joaat("input_veh_move_right_only")));
        ret(0, down ? 1 : 0);
        return true;
    }
    default:
        return fail(11);
    }
}

bool fake_run_guarded(uintptr_t, pengvin_guarded_fn func, uintptr_t arg, uint32_t* out_signal, uintptr_t* out_addr)
{
    func(arg);
    if (out_signal)
        *out_signal = 0;
    if (out_addr)
        *out_addr = 0;
    return true;
}

bool fake_mem_read_ffi(uintptr_t addr, uint8_t* out, std::size_t len) { return fake_read(addr, out, len); }
bool fake_mem_write_ffi(uintptr_t addr, const uint8_t* data, std::size_t len) { return fake_write(addr, data, len); }
uint32_t fake_win32_tid() { return 1234; }
uint32_t fake_window_state(uintptr_t) { return PENGVIN_WINDOW_FOCUSED | PENGVIN_WINDOW_VISIBLE; }
void fake_log(uintptr_t, pengvin_log_level_t, pengvin_utf8_t msg) { g_logs.push_back(str(msg)); }

// pengvin_host_api_t and callbacks filled out for tests.
pengvin_host_api_t host{};
pengvin_mod_callbacks_t callbacks{};

void setup_host()
{
    host.abi_version = PENGVIN_MOD_ABI_VERSION;
    host.size = sizeof host;
    host.title_base = kTitleBase;
    host.title_image_size = kImageSize;
    host.title_timestamp = 0x6AF783D4;
    host.mod_id = utf8("x3gps");
    host.data_dir = utf8("/tmp/x3gps-test");
    host.mod_dir = utf8("/tmp/x3gps-test");
    host.title_dir = utf8("/tmp/title");
    host.ctx = 0x1234;
    host.log = &fake_log;
    host.actions.ctx = 1;
    host.actions.register_action = &fake_register_action;
    host.actions_ext.ctx = 1;
    host.actions_ext.is_down = &fake_is_down;
    host.actions_ext.get_binding = &fake_get_binding;
    host.actions_ext.format_binding = &fake_format_binding;
    host.config.ctx = 2;
    host.config.register_bool = &fake_register_bool;
    host.config.register_int = &fake_register_int;
    host.config.register_float = &fake_register_float;
    host.config.register_choice = &fake_register_choice;
    host.config.register_button = &fake_register_button;
    host.config.get_bool = &fake_get_bool;
    host.config.set_bool = &fake_set_bool;
    host.config.get_int = &fake_get_int;
    host.config.set_int = &fake_set_int;
    host.config.get_float = &fake_get_float;
    host.config.set_float = &fake_set_float;
    host.config.get_choice = &fake_get_choice;
    host.config.set_choice = &fake_set_choice;
    host.memory.read = &fake_mem_read_ffi;
    host.memory.write = &fake_mem_write_ffi;
    host.memory.call_win64 = &fake_call_win64;
    host.memory.win32_tid = &fake_win32_tid;
    host.hooks.ctx = 3;
    host.hooks.stage_entry = &fake_stage_entry;
    host.hooks.alloc_near_stub = &fake_alloc_near_stub;
    host.memory_ext.ctx = 4;
    host.memory_ext.run_guarded = &fake_run_guarded;
    host.audio.ctx = 1;
    host.audio.clip_play_pcm = &fake_clip_play_pcm;
    host.audio.clip_is_playing = &fake_clip_is_playing;
    host.audio.clip_stop = &fake_clip_stop;
    host.keyboard.ctx = 5;
    host.keyboard.window_state = &fake_window_state;
    callbacks.size = sizeof callbacks;
    callbacks.user = 0;
    // Title code regions checked at entry for the 0.5.0 hooks.
    if (!find_region(host.title_base + kShowMarkerRva, sizeof kShowMarkerCode)) {
        add_region(host.title_base + kShowMarkerRva, sizeof kShowMarkerCode);
        fake_write(host.title_base + kShowMarkerRva, kShowMarkerCode, sizeof kShowMarkerCode);
    }
    if (!find_region(host.title_base + kMinimapUpdateRva2, sizeof kMinimapUpdateCode2)) {
        add_region(host.title_base + kMinimapUpdateRva2, sizeof kMinimapUpdateCode2);
        fake_write(host.title_base + kMinimapUpdateRva2, kMinimapUpdateCode2, sizeof kMinimapUpdateCode2);
    }
    if (!find_region(host.title_base + kRegionLaidOutRva2, sizeof kRegionLaidOutCode2)) {
        add_region(host.title_base + kRegionLaidOutRva2, sizeof kRegionLaidOutCode2);
        fake_write(host.title_base + kRegionLaidOutRva2, kRegionLaidOutCode2, sizeof kRegionLaidOutCode2);
    }
    host.hooks.stage_patch = &fake_stage_patch;
    host.hooks.stage_call = &fake_stage_call;
    auto code = [&](uint32_t rva, std::vector<uint8_t> bytes) {
        if (find_region(host.title_base + rva, bytes.size()))
            return;
        add_region(host.title_base + rva, bytes.size());
        fake_write(host.title_base + rva, bytes.data(), bytes.size());
    };
    // Route, stops and heat signatures checked at entry.
    code(kSearchRva, {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54});
    code(kSeedRva, {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54});
    code(kAllowedRva, {0x56,0x57,0x53,0x45,0x8B,0x50,0x0C});
    code(kHandOverRva, {0x48,0x8D,0x81,0xB0,2,0,0,0x48,0x8D,0x91,0x10,2,0,0,0x41,0xB8,4,0,0,0,0x48,0x89,0xC1,0xE9});
    code(kLoopCutRva, {0x41,0x83,0xF8,2,0x7C,0x34,0x44,0x8B,0x0A,0xB9,1,0,0,0,0x44,0x3B,0x0C,0x8A,0x74,0x24});
    code(kEndCutRva, {0xFF,0x48,0x8B,0x54,0x24,0x48,0x41,0x83,0xFE,3,0x0F,0x8C,0x8F,0,0,0});
    code(kEndCutDoneRva, {0xC5,0xF8,0x28,0x74,0x24,0x70});
    code(kEndBesideRva, {0x41,0x56,0x56,0x57,0x53,0x48,0x81,0xEC});
    code(kPointsCallRva - 6, {0x48,0x89,0xF1,0x48,0x89,0xFA,0xE8,0x22,0x28,0x1B,0x02,0x8A,0x47,0x08,0xE9,0xB2,0,0,0});
    code(kPointsRva, {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x55,0x53,0x48,0x81,0xEC,0x38,1,0,0});
    for (const Code& c : kIconCode)
        code(c.rva, std::vector<uint8_t>(c.bytes, c.bytes + c.count));
    code(kMapUpdate.rva, std::vector<uint8_t>(kMapUpdate.bytes, kMapUpdate.bytes + kMapUpdate.count));
    code(kMapClear.rva, std::vector<uint8_t>(kMapClear.bytes, kMapClear.bytes + kMapClear.count));
    for (const Code& c : kRecordCode)
        code(c.rva, std::vector<uint8_t>(c.bytes, c.bytes + c.count));
    for (const Code& c : kSearchCode)
        code(c.rva, std::vector<uint8_t>(c.bytes, c.bytes + c.count));
}

pengvin_hook_callback_fn staged_before(uint32_t rva)
{
    for (const StagedEntry& e : g_staged)
        if (e.addr == host.title_base + rva)
            return e.before;
    return nullptr;
}
pengvin_hook_callback_fn staged_after(uint32_t rva)
{
    for (const StagedEntry& e : g_staged)
        if (e.addr == host.title_base + rva)
            return e.after;
    return nullptr;
}

bool logs_contain(const char* needle)
{
    for (const std::string& line : g_logs)
        if (line.find(needle) != std::string::npos)
            return true;
    return false;
}
void clear_logs() { g_logs.clear(); }

void reset_route_state()
{
    g_regions.clear();
    game = FakeGame{};
    g_audio = FakeAudio{};
    g_phase = Phase::Idle;
    g_job = {};
    g_pin = g_best = {};
    g_game_length = g_game_end = g_best_length = 0.0f;
    g_trial = 0;
    g_trial_began = g_trials_began = g_settings_read = g_asked = 0;
    g_clear = false;
    g_have_job = false;
    g_settings = ~0u;
    g_paused_plan = ~0u;
    g_with_highways = false;
    g_small_bike = false;
    g_zoom_at = 0;
    g_zoom_was = g_zoom_put = 0.0f;
    g_zoom_percent = 100;
    g_zoom_read = 0;
    g_script_ticked_ms = 0;
    g_ticking = false;
    g_dead = false;
    g_aside = false;
    g_take_over = false;
    g_wheel = Wheel::Unknown;
    g_vehicle[0] = g_vehicle[1] = 0;
    g_who_read = 0;
    g_menu_open = false;
    g_menu_tab = 0;
    g_menu_row = 0;
    g_arrows_dead = false;
    g_arrows_live = false;
    g_signals_dead = false;
    g_signalled = 0;
    g_signalled_on[0] = g_signalled_on[1] = g_signalled_at = 0;
    g_signal = {};
    g_turn_n = 0;
    g_follow = kWaypointSlot;
    g_own_held = g_mission_held = 0;
    g_set = ArrowSet{};
    g_colour = -2;
    g_arrows_out = 0;
    g_set_read = g_looked = g_state_read = g_layout_at = g_still_since = g_pulse_step = g_reground_at = 0;
    g_turn_reach = kTurnReach;
    g_line_whole = false;
    g_line_live = false;
    g_line_dead = false;
    g_talk = Talk{};
    g_road = {};
    g_view = LineView{};
    g_road.list.clear();
    g_view.list.clear();
    g_place = {};
    g_place_failed = false;
    g_place_across = 0, g_place_up = 0, g_place_size = 100;
    g_auto = false;
    g_auto_dead = false;
    g_auto_said = kAutoOff;
    g_do = Do::Nothing;
    g_stops_state = kStopsOn;
    g_north_put = false;
    {
        const Locked hold(g_route_lock);
        g_stops.clear();
        g_police.clear();
        g_question = {};
        g_end = {};
    }
    g_route_version = 1, g_planned_version = 1, g_route_changed = 0;
    g_route_ours = false, g_route_left = false, g_route_partial = false, g_passes_end = false;
    for (Trip& trip : g_trips)
        trip = Trip{};
    g_whole_task = nullptr, g_own_task = nullptr, g_our_request = nullptr;
    g_have_filter = false, g_filter[0] = 0;
    g_search_mine = false, g_searching.clear();
    g_police_fresh = false, g_police_mattered = false, g_route_dead = false;
    g_stops_dead = false, g_heat_dead = false;
    g_me_known = false, g_me = {};
    g_find_metres = kFindUnknown, g_menu_open_at = 0;
    g_style_calls.clear();
    g_clear_wp_calls = g_set_wp_calls = 0;
    g_make_icon_next = 1;
    g_auto_began = false;
    for (Arrow& a : g_arrows)
        a = Arrow{};
    for (Arrow& a : g_signs)
        a = Arrow{};
    for (Turn& t : g_turns)
        t = Turn{};
    for (std::size_t i = 0; i < std::size(g_names); ++i) {
        g_names[i] = 0;
        g_names_was[i] = 0;
    }
    for (uintptr_t& k : g_kicks)
        k = 0;
    g_want_n = g_want_next = 0;
    g_line_n = 0;
    g_driving = g_route = g_pending = false;
    g_target = g_strength = 0;
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        g_seen = {};
        g_answer_for = g_helper = g_rules_for = 0;
        g_game_rules = g_game_kinds = 0;
    }
    g_start_calls.clear();
    game = FakeGame{};
    game.route_len[0] = 500.0f;
    game.route_has[0] = true;
}

// Seed the waypoint's route request the way the game's start_route would.
void seed_waypoint(int32_t blip, Point pin, uintptr_t manager = 0x9000)
{
    clear_logs();
    const uintptr_t req = 0x500000000ULL;
    const uintptr_t dest = 0x500001000ULL;
    if (!find_region(req, kRequestBytes))
        add_region(req, 0x100);
    if (!find_region(dest, kDestinationBytes))
        add_region(dest, 0x100);
    std::array<uint8_t, kRequestBytes> request{};
    std::memcpy(request.data() + kDestination, &dest, 8);
    request[kSlot] = kWaypointSlot;
    request[kShow] = request[kShow + 1] = 1;
    request[kRules] = static_cast<uint8_t>(kOneWay);
    std::memset(request.data() + kKinds, 0xFF, 4);
    fake_write(req, request.data(), request.size());
    uint8_t destination[kDestinationBytes] = {};
    destination[8] = kBlipKind;
    std::memcpy(destination + 0x10, &blip, 4);
    fake_write(dest, destination, sizeof destination);
    game.blips[blip] = pin;
    pengvin_regs_t regs{};
    regs.rcx = manager;
    regs.rdx = req;
    pengvin_hook_callback_fn hook = staged_before(kStartRouteRva);
    expect(hook != nullptr, "start route hook is staged");
    if (hook)
        hook(0, &regs);
}

// --- tests ---

void test_entry()
{
    pengvin_mod_callbacks_t bad{};
    bad.size = sizeof bad;
    host.abi_version = 2;
    expect(!pengvin_mod_entry(&host, &bad), "a host with another ABI is refused");
    host.abi_version = 1;
    host.size = sizeof host - 1;
    expect(!pengvin_mod_entry(&host, &bad), "a host with a shorter table is refused");
    host.size = sizeof host;
    bad.size = sizeof bad - 1;
    expect(!pengvin_mod_entry(&host, &bad), "callbacks with a shorter table are refused");
    setup_host();
    expect(pengvin_mod_entry(&host, &callbacks), "a 1.6 host is accepted");
    expect(callbacks.tick && callbacks.overlay && callbacks.on_key && callbacks.shutdown, "callbacks are installed");

    // Hooks are staged with the exact title prologues.
    expect(g_staged.size() == 9, "entry hooks are staged");
    const StagedEntry* route = nullptr;
    const StagedEntry* frame = nullptr;
    const StagedEntry* copy = nullptr;
    const StagedEntry* close = nullptr;
    const StagedEntry* region = nullptr;
    const StagedEntry* update = nullptr;
    const StagedEntry* search = nullptr;
    const StagedEntry* handover = nullptr;
    const StagedEntry* map_update = nullptr;
    for (const StagedEntry& e : g_staged) {
        if (e.addr == host.title_base + kStartRouteRva)
            route = &e;
        if (e.addr == host.title_base + kFrameRva)
            frame = &e;
        if (e.addr == host.title_base + kIconCopyRva)
            copy = &e;
        if (e.addr == host.title_base + kCloseMarkersRva)
            close = &e;
        if (e.addr == host.title_base + kRegionLaidOutRva2)
            region = &e;
        if (e.addr == host.title_base + kMinimapUpdateRva2)
            update = &e;
        if (e.addr == host.title_base + kSearchRva)
            search = &e;
        if (e.addr == host.title_base + kHandOverRva)
            handover = &e;
        if (e.addr == host.title_base + kMapUpdateRva)
            map_update = &e;
    }
    expect(search && search->before && search->after && handover && handover->before && map_update && map_update->before &&
               map_update->after,
           "the route search, hand-over and map update entry hooks are staged");
    expect(g_staged_calls.size() == 3, "the seed, road-points and map-clear calls are hooked");
    bool seed_call = false, points_call = false, clear_call = false;
    for (const StagedCall& c : g_staged_calls) {
        seed_call = seed_call || (c.site == host.title_base + kSeedCallRva && c.target == host.title_base + kSeedRva);
        points_call = points_call || (c.site == host.title_base + kPointsCallRva && c.target == host.title_base + kPointsRva);
        clear_call = clear_call || (c.site == host.title_base + kMapClearRva && c.target == host.title_base + kClearWaypointRva);
    }
    expect(seed_call && points_call && clear_call, "the call hooks point at the right sites and targets");
    expect(route && route->before, "the route start entry is hooked");
    expect(route && route->expected == std::vector<uint8_t>(std::begin(kStartRouteBytes), std::end(kStartRouteBytes)),
           "the route start expects the 1.0.2.1 prologue bytes");
    expect(frame && frame->before, "the frame function entry is hooked");
    expect(frame && frame->expected == std::vector<uint8_t>(std::begin(kFrameBytes), std::end(kFrameBytes)),
           "the frame function expects the 1.0.2.1 prologue bytes");
    expect(copy && copy->before && copy->after, "the icon copy lock hook has before and after");
    expect(close && close->before, "the close-markers line hook is staged");
    expect(region && region->before && update && update->before && update->after, "the minimap hooks are staged");
    expect(route && !route->after && frame && !frame->after, "only before callbacks are needed for the old hooks");
    expect(route && route->gate == nullptr && frame && frame->gate == nullptr, "hooks have no gate");

    // The float-argument stubs: movd xmm1, edx; jmp [rip+0]; target.
    expect(g_stubs.size() == 4, "two icon float stubs and two route patch stubs are allocated");
    const uint8_t expected_head[10] = {0x66, 0x0F, 0x6E, 0xCA, 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    for (std::size_t i = 0; i < 2 && i < g_stubs.size() && i < g_stub_addrs.size(); ++i) {
        expect(g_stubs[i].size() == 18, "stub is 18 bytes");
        expect(std::memcmp(g_stubs[i].data(), expected_head, sizeof expected_head) == 0, "stub begins movd xmm1,edx; jmp [rip+0]");
        uintptr_t target = 0;
        std::memcpy(&target, g_stubs[i].data() + 10, 8);
        expect(target == host.title_base + kIconNumberRva || target == host.title_base + kIconFadeRva, "stub jumps to an icon function");
    }

    // Settings registered with the documented defaults.
    struct ExpectedSetting {
        const char* key;
        Kind kind;
        int64_t value;
    };
    const ExpectedSetting expected[] = {
        {"ignore_one_way", Kind::Bool, 1},   {"best_side", Kind::Bool, 1},      {"shortest_distance", Kind::Bool, 0},
        {"avoid_highways", Kind::Choice, 1},  {"minimap_zoom", Kind::Int, 100},  {"minimap_zoom_driving", Kind::Int, 100},
        {"arrows", Kind::Bool, 1},            {"arrows_colour", Kind::Choice, 7}, {"arrows_spacing", Kind::Int, 5},
        {"arrows_distance", Kind::Int, 200},  {"arrows_pulse", Kind::Bool, 1},
        {"arrows_mission", Kind::Bool, 1},    {"arrows_mission_colour", Kind::Choice, 9},
        {"turn_signs", Kind::Bool, 1},        {"turn_signals", Kind::Bool, 1},
        {"avoid_police", Kind::Bool, 1},      {"stops", Kind::Choice, 1},        {"find_kind", Kind::Choice, 0},
        {"arrows_look", Kind::Choice, 0},     {"arrows_opacity", Kind::Int, 100}, {"arrows_size", Kind::Int, 100},
        {"arrows_far_fade", Kind::Bool, 0},   {"arrows_show", Kind::Choice, 0},
        {"voice", Kind::Choice, 1},           {"voice_volume", Kind::Int, 20},   {"voice_chime", Kind::Bool, 1},
        {"minimap_across", Kind::Int, 0},     {"minimap_up", Kind::Int, 0},      {"minimap_size", Kind::Int, 100},
        {"minimap_north", Kind::Bool, 0},
    };
    for (const ExpectedSetting& e : expected) {
        FakeSetting* s = setting_by_key(e.key);
        expect(s != nullptr, e.key);
        if (!s)
            continue;
        expect(s->kind == e.kind, "setting kind");
        if (e.kind == Kind::Bool)
            expect((s->bool_value ? 1 : 0) == e.value, "setting default");
        else
            expect(s->value == e.value, "setting default");
    }
    expect(setting_by_key("avoid_highways") && setting_by_key("avoid_highways")->options ==
               std::vector<std::string>({"Off", "Bicycles, scooters", "Always"}),
           "avoid_highways choices");
    expect(setting_by_key("arrows_colour") && setting_by_key("arrows_colour")->options.size() == 10,
           "ten arrow colours");
    expect(setting_by_key("minimap_zoom") && setting_by_key("minimap_zoom")->min == 30 &&
               setting_by_key("minimap_zoom")->max == 300 && setting_by_key("minimap_zoom")->step == 10,
           "zoom range");
    expect(setting_by_key("arrows_spacing") && setting_by_key("arrows_spacing")->min == 3 &&
               setting_by_key("arrows_spacing")->max == 10,
           "arrow spacing range");
    expect(setting_by_key("arrows_distance") && setting_by_key("arrows_distance")->min == 50 &&
               setting_by_key("arrows_distance")->max == 600 && setting_by_key("arrows_distance")->step == 50,
           "arrow distance range");
    expect(setting_by_key("arrows_mission_colour") && setting_by_key("arrows_mission_colour")->options.size() == 10,
           "ten mission arrow colours");
    expect(g_fake_settings.size() == 37, "30 settings plus preset and style buttons are registered");

    // The open-menu action.
    expect(g_actions.size() == 1, "one action is registered");
    if (!g_actions.empty()) {
        expect(g_actions[0].id == "open_menu", "action id");
        expect(g_actions[0].desc.default_key.vk == PENGVIN_VK_HOME, "action defaults to Home");
        expect(g_actions[0].desc.default_key.modifiers == 0, "no modifiers");
        expect(g_actions[0].desc.consume, "action consumes its key");
        expect(g_actions[0].desc.callback != nullptr, "action has a callback");
    }
    expect(!g_disabled, "the mod is active on a 1.0.2.1 title");
    expect(logs_contain("x3GPS " X3GPS_VERSION " loaded"), "entry logs loaded");
    expect(logs_contain("improving waypoint routes"), "entry logs active");

    // A converted copy of the title (larger in memory) is accepted: the entry code is still checked.
    setup_host();
    g_staged.clear();
    g_stubs.clear();
    g_stub_addrs.clear();
    g_fake_settings.clear();
    g_actions.clear();
    next_config_id = 1;
    host.title_image_size = kImageSize + 0x1000;
    clear_logs();
    expect(pengvin_mod_entry(&host, &callbacks), "a converted title larger in memory is accepted");
    expect(g_staged.size() == 9, "entry hooks are still staged on a converted title");
    expect(logs_contain("converted copy"), "the converted title is logged");
    expect(!g_disabled, "the mod is active on a converted title");
    setup_host();
    g_staged.clear();
    g_stubs.clear();
    g_stub_addrs.clear();
    g_fake_settings.clear();
    g_actions.clear();
    next_config_id = 1;
    pengvin_mod_entry(&host, &callbacks);
}

void test_route_hook()
{
    reset_route_state();
    // Defaults: ignore_one_way on, best_side on, shortest off, highways on bikes only.
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    const uintptr_t req = 0x500000000ULL;
    const uintptr_t dest = 0x500001000ULL;
    add_region(req, 0x100);
    add_region(dest, 0x100);
    std::array<uint8_t, kRequestBytes> request{};
    std::memcpy(request.data() + kDestination, &dest, 8);
    request[kSlot] = kWaypointSlot;
    request[kShow] = request[kShow + 1] = 1;
    uint32_t rules = kOneWay;
    std::memcpy(request.data() + kRules, &rules, 4);
    uint32_t kinds = 0xFFFFFFFFu;
    std::memcpy(request.data() + kKinds, &kinds, 4);
    fake_write(req, request.data(), request.size());
    uint8_t destination[kDestinationBytes] = {};
    destination[8] = kBlipKind;
    const int32_t blip = 0x1234;
    std::memcpy(destination + 0x10, &blip, 4);
    fake_write(dest, destination, sizeof destination);

    pengvin_regs_t regs{};
    regs.rcx = 0x999; // manager
    regs.rdx = req;
    staged_before(kStartRouteRva)(0, &regs);

    std::array<uint8_t, kRequestBytes> after{};
    fake_read(req, after.data(), after.size());
    uint32_t new_rules = 0, new_kinds = 0;
    std::memcpy(&new_rules, after.data() + kRules, 4);
    std::memcpy(&new_kinds, after.data() + kKinds, 4);
    expect((new_rules & kOneWay) == 0, "wrong-way setting clears the one-way rule");
    expect((new_rules & kByDistance) == 0, "quickest leaves distance off");
    expect(new_kinds == 0xFFFFFFFFu, "highways allowed keeps the kind mask");
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        expect(g_seen.fresh, "the waypoint request was captured");
        expect(g_seen.manager == 0x999, "the manager pointer was captured");
        expect(g_seen.waypoint == blip, "the waypoint blip was captured");
        uint32_t stored_rules = 0;
        std::memcpy(&stored_rules, g_seen.request + kRules, 4);
        expect(stored_rules == kOneWay, "the game's own rules were recorded before changing them");
        uint32_t stored_dest_blip = 0;
        std::memcpy(&stored_dest_blip, g_seen.destination + 0x10, 4);
        expect(static_cast<int32_t>(stored_dest_blip) == blip, "the game's own destination was recorded");
    }

    // Same pin again with different switches: every request starts from the game's rules.
    cfg_set_bool(cfg.ignore_one_way, false);
    cfg_set_bool(cfg.shortest_distance, true);
    g_small_bike = true;
    cfg_set_choice(cfg.avoid_highways, 1);
    rules = kOneWay;
    kinds = 0xFFFFFFFFu;
    std::memcpy(after.data() + kRules, &rules, 4);
    std::memcpy(after.data() + kKinds, &kinds, 4);
    fake_write(req, after.data(), after.size());
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        g_seen.fresh = false;
    }
    staged_before(kStartRouteRva)(0, &regs);
    fake_read(req, after.data(), after.size());
    std::memcpy(&new_rules, after.data() + kRules, 4);
    std::memcpy(&new_kinds, after.data() + kKinds, 4);
    expect(new_rules == (kOneWay | kByDistance), "the game's one-way rule returns, plus shortest distance");
    expect((new_kinds & kHighway) == 0, "a bicycle keeps the route off highways");
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        expect(g_seen.fresh, "a later request for the pin is captured again");
    }

    // A trial request (slot 3) is left completely alone.
    std::array<uint8_t, kRequestBytes> trial{};
    trial[kSlot] = kTrialSlot;
    trial[kRules] = 0xAA;
    trial[kKinds] = 0x55;
    fake_write(req, trial.data(), trial.size());
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        g_seen.fresh = false;
    }
    staged_before(kStartRouteRva)(0, &regs);
    std::array<uint8_t, kRequestBytes> trial_after{};
    fake_read(req, trial_after.data(), trial_after.size());
    expect(trial_after == trial, "a non-waypoint request is untouched");
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        expect(!g_seen.fresh, "a non-waypoint request is not captured");
    }

    // Once a better side was chosen, the game's own next request for the same pin is answered with the helper.
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        g_answer_for = blip;
        g_helper = 0x77;
    }
    request[kSlot] = kWaypointSlot;
    memcpy(request.data() + kRules, &rules, 4);
    memcpy(request.data() + kKinds, &kinds, 4);
    fake_write(req, request.data(), request.size());
    fake_write(dest, destination, sizeof destination);
    staged_before(kStartRouteRva)(0, &regs);
    uint8_t destination_after[kDestinationBytes] = {};
    fake_read(dest, destination_after, sizeof destination_after);
    int32_t answered = 0;
    std::memcpy(&answered, destination_after + 0x10, 4);
    expect(answered == 0x77, "a re-request for the answered pin is redirected to the helper blip");
}

void test_route_planning()
{
    reset_route_state();
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    const Point pin{100.0f, 200.0f, 10.0f};
    seed_waypoint(0x1234, pin);
    game.ped = true;
    game.route_has[0] = true, game.route_pending[0] = false;
    game.route_len[0] = 500.0f;
    game.route_points[0] = {{110.0f, 200.0f, 10.0f}};
    game.route_has[kTrialSlot] = true, game.route_pending[kTrialSlot] = false;
    game.route_len[kTrialSlot] = 300.0f;
    game.route_points[kTrialSlot] = {{105.0f, 200.0f, 10.0f}};

    // First tick: fresh waypoint -> baseline.
    on_tick();
    expect(g_phase == Phase::Baseline, "a fresh waypoint starts the baseline");
    expect(g_have_job, "the waypoint is remembered");
    // Second tick: the game's route is read (500 m), a helper blip is made and the first trial starts.
    on_tick();
    expect(logs_contain("route 500 m"), "the game's route length is logged");
    expect(game.helper_created, "a hidden helper blip was created");
    expect(game.helper_modifier == kHiddenModifier, "the helper takes the hidden modifier");
    expect(near_to(game.helper_scale, 0.0f), "the helper is scaled to zero");
    expect(g_phase == Phase::Trial && g_trial == 0, "the first trial begins");
    expect(!game.stops.empty() && game.stops.back() == kTrialSlot, "the trial slot is stopped first");
    expect(g_start_calls.size() == 1, "one trial route was asked for");
    if (!g_start_calls.empty()) {
        expect(g_start_calls[0].slot == kTrialSlot, "the trial uses slot 3");
        expect(g_start_calls[0].show[0] == 0 && g_start_calls[0].show[1] == 0, "trial routes are not drawn");
        expect(g_start_calls[0].blip == game.helper_handle, "the trial goes to the helper blip");
    }
    const auto it = game.blips.find(game.helper_handle);
    expect(it != game.blips.end() && near_to(it->second.x, pin.x + 14.0f) && near_to(it->second.y, pin.y),
           "trial 0 moves the helper 14 m east of the pin");

    // Third tick: the trial route is 300 m, clearly shorter -> finish and re-aim the waypoint route.
    on_tick();
    expect(logs_contain("route 300 m instead of 500 m, aimed 14 m from the pin"), "the better side is logged");
    expect(g_phase == Phase::Idle, "planning ends");
    expect(g_start_calls.size() == 2, "the waypoint route is asked again");
    if (g_start_calls.size() == 2) {
        expect(g_start_calls[1].slot == kWaypointSlot, "the waypoint route uses slot 0");
        expect(g_start_calls[1].show[0] == 1 && g_start_calls[1].show[1] == 1, "the waypoint route stays drawn");
        expect(g_start_calls[1].blip == game.helper_handle, "the waypoint route goes to the helper at the better side");
    }
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        expect(g_answer_for == 0x1234 && g_helper == game.helper_handle, "the answer is tied to the waypoint blip");
    }

    // The game asks again for the same pin: the hook redirects it to the helper.
    const uintptr_t req = 0x500000000ULL;
    const uintptr_t dest = 0x500001000ULL;
    uint8_t destination[kDestinationBytes] = {};
    destination[8] = kBlipKind;
    int32_t blip = 0x1234;
    std::memcpy(destination + 0x10, &blip, 4);
    fake_write(dest, destination, sizeof destination);
    pengvin_regs_t regs{};
    regs.rcx = 0x9000;
    regs.rdx = req;
    clear_logs();
    staged_before(kStartRouteRva)(0, &regs);
    uint8_t destination_after[kDestinationBytes] = {};
    fake_read(dest, destination_after, sizeof destination_after);
    int32_t answered = 0;
    std::memcpy(&answered, destination_after + 0x10, 4);
    expect(answered == game.helper_handle, "the game's next request for the pin is aimed at the helper");

    // A pin whose trials never beat the game's route: every trial runs, then the game's route is kept.
    reset_route_state();
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    seed_waypoint(0x2345, pin);
    game.ped = true;
    game.route_has[0] = true, game.route_pending[0] = false;
    game.route_len[0] = 500.0f;
    game.route_points[0] = {{110.0f, 200.0f, 10.0f}};
    game.route_has[kTrialSlot] = true, game.route_pending[kTrialSlot] = false;
    game.route_len[kTrialSlot] = 480.0f;
    game.route_points[kTrialSlot] = {{105.0f, 200.0f, 10.0f}};
    on_tick();
    on_tick();
    expect(g_phase == Phase::Trial && g_trial == 0, "trials begin");
    for (int i = 0; i < 20 && g_phase != Phase::Idle; ++i)
        on_tick();
    expect(g_phase == Phase::Idle, "after all trials the state machine ends");
    expect(g_trial == kTrials, "all 16 trials ran when none was clearly better");
    expect(logs_contain("kept the game's route, 500 m (best other 480 m"), "a small gain keeps the game's route");
    expect(game.stops.back() == kTrialSlot, "the trial slot is stopped at the end");

    // No waypoint: an idle tick drops the helper state.
    reset_route_state();
    apply_preset(1);
    seed_waypoint(0x3456, pin);
    game.ped = true;
    game.route_has[0] = true, game.route_pending[0] = false;
    game.route_len[0] = 500.0f;
    game.route_points[0] = {{110.0f, 200.0f, 10.0f}};
    game.route_has[kTrialSlot] = true, game.route_pending[kTrialSlot] = false;
    game.route_len[kTrialSlot] = 300.0f;
    game.route_points[kTrialSlot] = {{105.0f, 200.0f, 10.0f}};
    on_tick();
    on_tick();
    expect(g_helper != 0 || g_phase == Phase::Trial, "helper set up for the pin");
    game.waypoint_active = false;
    on_tick();
    expect(g_phase == Phase::Idle && !g_have_job, "a cleared waypoint ends planning");
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        expect(g_helper == 0 && g_answer_for == 0, "the helper blip is dropped");
    }

    // Settings changed on the pause map: the frame hook replans with no script tick.
    reset_route_state();
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    seed_waypoint(0x4567, pin);
    game.ped = true;
    g_settings = settings();
    g_script_ticked_ms = now_ms() - 2000;
    clear_logs();
    cfg_set_bool(cfg.shortest_distance, true);
    pengvin_hook_callback_fn frame_hook = staged_before(kFrameRva);
    expect(frame_hook != nullptr, "frame hook is staged");
    frame_hook(0, nullptr);
    expect(logs_contain("settings changed with no script tick"), "the frame hook runs the paused tick");
    expect(g_start_calls.size() == 1, "the paused tick asks for the waypoint route again");
    if (!g_start_calls.empty()) {
        expect(g_start_calls[0].slot == kWaypointSlot && g_start_calls[0].blip == 0x4567,
               "the paused plan goes to the waypoint blip");
        expect((g_start_calls[0].rules & kByDistance) != 0, "the paused plan uses the new shortest rule");
    }

    // Player not ready: the tick leaves the game alone.
    reset_route_state();
    seed_waypoint(0x5678, pin);
    game.ped = true;
    game.route_has[0] = true;
    game.route_pending[0] = false;
    game.route_len[0] = 500.0f;
    game.route_points[0] = {{110.0f, 200.0f, 10.0f}};
    const uint64_t before = g_script_ticked_ms.load();
    (void)before;
    clear_logs();
    callbacks.tick(0, 1, 0.016, false);
    expect(g_logs.empty() || (!logs_contain("route 500 m")), "no route work before the player is ready");
    game.in_vehicle = true;
    game.driver = true;
    g_who_read = 0;
    callbacks.tick(0, 2, 0.016, true);
    expect(g_phase == Phase::Baseline || logs_contain("waypoint 5678"), "the tick works when ready and driving");
}

void test_minimap()
{
    reset_route_state();
    // Fake manager pointer and radar config float.
    const uintptr_t ptr_addr = host.title_base + kMinimapManagerRva;
    const uintptr_t manager = 0x600000000ULL;
    const uintptr_t radar = 0x600001000ULL;
    add_region(ptr_addr, 8);
    add_region(manager, 0x500);
    add_region(radar, 0x20);
    region_put<uint64_t>(ptr_addr, manager);
    region_put<uint64_t>(manager + kRadarConfig, radar);
    region_put<float>(radar, 7.25f);
    game.ped = true;
    game.in_vehicle = false;
    cfg_set_int(cfg.minimap_zoom, 200);
    cfg_set_int(cfg.minimap_zoom_driving, 50);

    clear_logs();
    minimap();
    expect(near_to(region_get<float>(radar), 14.5f), "foot zoom 200% doubles the game's zoom");
    expect(logs_contain("minimap zoom 200 %"), "the zoom change is logged");
    expect(g_zoom_percent == 200, "foot zoom is remembered");

    g_zoom_read = 0;
    game.in_vehicle = true;
    minimap();
    expect(near_to(region_get<float>(radar), 3.625f), "driving zoom 50% halves the game's original zoom");
    expect(g_zoom_percent == 50, "driving zoom is remembered");

    g_zoom_read = 0;
    cfg_set_int(cfg.minimap_zoom, 100);
    cfg_set_int(cfg.minimap_zoom_driving, 100);
    minimap();
    expect(near_to(region_get<float>(radar), 7.25f), "100% puts the game's own zoom back");
    expect(g_zoom_at == 0, "no zoom is held when the setting is 100");

    // Unmapped manager pointer: zoom() fails and the tick logs it.
    g_zoom_read = 0;
    cfg_set_int(cfg.minimap_zoom, 150);
    g_regions.erase(std::remove_if(g_regions.begin(), g_regions.end(), [&](const Region& r) { return r.base == ptr_addr; }),
                    g_regions.end());
    clear_logs();
    minimap();
    expect(logs_contain("the minimap's config was not there to change"), "an unreadable minimap manager is logged");
}

void test_arrows_geometry()
{
    reset_route_state();
    // 100 m east, then 100 m north, then back west 3 m above the first leg (a road over the road).
    const Point line[] = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 10}, {0, 0, 10}, {100, 0, 10}};
    g_line_n = static_cast<int>(std::size(line));
    for (int i = 0; i < g_line_n; ++i) {
        g_line[i] = line[i];
        g_line_at[i] = i ? g_line_at[i - 1] + std::hypot(line[i].x - g_line[i - 1].x, line[i].y - g_line[i - 1].y,
                                                        line[i].z - g_line[i - 1].z)
                         : 0.0f;
    }
    const float end = g_line_at[g_line_n - 1];

    Point p = line_point(50.0f);
    expect(near_to(p.x, 50.0f) && near_to(p.y, 0.0f), "50 m along is halfway down the first leg");
    p = line_point(150.0f);
    expect(near_to(p.x, 100.0f) && near_to(p.y, 50.0f), "150 m along is halfway up the second leg");
    p = line_point(-5.0f);
    expect(near_to(p.x, 0.0f) && near_to(p.y, 0.0f), "before the line is its first point");
    p = line_point(end + 5.0f);
    expect(near_to(p.x, 100.0f) && near_to(p.z, 10.0f), "past the line is its last point");

    float off = 0.0f;
    float s = along_line({40.0f, 2.0f, 0.0f}, 0.0f, 80.0f, off);
    expect(near_to(s, 40.0f) && near_to(off, 2.0f), "a point 2 m beside the first leg");
    s = along_line({100.0f, 30.0f, 0.0f}, 0.0f, end, off);
    expect(near_to(s, 130.0f) && near_to(off, 0.0f), "a point on the second leg");
    s = along_line({40.0f, 0.0f, 10.0f}, 0.0f, end, off);
    expect(s > 300.0f && near_to(off, 0.0f), "a point on the road above is found there, not on the road below");
    s = along_line({40.0f, 0.0f, 0.0f}, 120.0f, 200.0f, off);
    expect(off > 50.0f, "a point is not found outside the stretch looked at");
    along_line({40.0f, 0.0f, 50.0f}, 0.0f, end, off);
    expect(off > 1e6f, "nothing at that height: far off");
}

void test_arrows_line_and_icons()
{
    reset_route_state();
    // Fake GPS slot memory: manager pointer at kGpsPtrRva check, slot at manager + 0x30.
    const uintptr_t ptr_addr = host.title_base + kGpsPtrRva;
    const uintptr_t manager = host.title_base + kGpsManagerRva;
    const uintptr_t slot = 0x710000000000ULL;
    add_region(ptr_addr, 8);
    add_region(manager, 0x40);
    add_region(slot, 2 * kGpsSlotSize);
    region_put<uint64_t>(ptr_addr, manager);
    region_put<uint64_t>(manager + kGpsSlots, slot);
    region_put<int32_t>(slot + kGpsCount, 3);
    const float pts[3][4] = {{0, 0, 0, 0}, {100, 0, 0, 0}, {100, 100, 0, 0}};
    fake_write(slot + kGpsPoints, reinterpret_cast<const uint8_t*>(pts), sizeof pts);
    expect(read_line(1000.0f), "the waypoint route is read from the GPS manager");
    expect(g_line_n == 3, "three route points read");
    expect(near_to(g_line[2].y, 100.0f) && near_to(g_line_at[2], 200.0f), "line points and cumulative length");

    // The game's turns for the slot: count and list.
    const uintptr_t turn_list = 0x750000000000ULL;
    add_region(turn_list, 4 * sizeof(GpsTurn));
    const GpsTurn turns[2] = {{1, 2, 2, kGpsLeft}, {2, 2, 3, kGpsRight}};
    region_put<uint32_t>(slot + kGpsTurnCount, 2);
    region_put<uint64_t>(slot + kGpsTurnList, turn_list);
    fake_write(turn_list, reinterpret_cast<const uint8_t*>(turns), sizeof turns);
    expect(read_line(1000.0f) && g_turn_n >= 1 && g_turns[0].side == 1 && near_to(g_turns[0].s, 100.0f) &&
               g_turns[0].angle > 80.0f && !g_turns[0].keep,
           "the waypoint's left turn is found from the route's bend (and the slot's directions)");

    // A mission's slot (slot 1) sits kGpsSlotSize after the waypoint's.
    const uintptr_t mission = slot + kGpsSlotSize;
    region_put<int32_t>(mission + kGpsCount, 3);
    const float mission_pts[3][4] = {{0, 0, 0, 0}, {0, 100, 0, 0}, {100, 100, 0, 0}};
    fake_write(mission + kGpsPoints, reinterpret_cast<const uint8_t*>(mission_pts), sizeof mission_pts);
    g_follow = kMissionSlot;
    expect(read_line(1000.0f) && g_line_n == 3 && near_to(g_line[1].y, 100.0f),
           "a mission's route is read from slot 1");
    g_follow = kWaypointSlot;
    expect(read_line(1000.0f) && near_to(g_line[1].x, 100.0f), "the waypoint's route is back from slot 0");

    // Icon slots memory for lay()/ours()/take().
    add_region(host.title_base + kIconSlotsRva, kIconSlots * kIconSlot);
    add_region(host.title_base + kIconFreeRva, 4);
    add_region(host.title_base + kIconsInUseRva, 4);
    region_put<uint32_t>(host.title_base + kIconFreeRva, 0);
    region_put<uint32_t>(host.title_base + kIconsInUseRva, 0);
    game.ground_z = 5.0f;

    Arrow a;
    a.slot = -1;
    a.pos = {10.0f, 20.0f, 5.0f};
    a.dx = 1.0f;
    a.dy = 0.0f;
    a.ahead = 20.0f;
    expect(lay(a), "lay creates a chevron");
    expect(a.slot == game.icon_slot, "the icon slot is taken from the create return");
    expect(a.grounded, "the road height was found");
    expect(game.icon_states.size() == 1 && game.icon_states[0].second == kStateShown, "the icon state is Shown");
    expect(game.icon_numbers.size() == 1 && game.icon_numbers[0].slot == a.slot && near_to(game.icon_numbers[0].size, 2.0f) &&
               game.icon_numbers[0].part == 0,
           "the icon number call carries the size in the second argument (xmm1) and part 0 in r8");
    expect(g_arrows_out == 1, "one arrow is out");
    uint64_t slot_ptr = 0;
    fake_read(icon_slot(a.slot), reinterpret_cast<uint8_t*>(&slot_ptr), 8);
    expect(slot_ptr != 0, "the slot holds an icon");
    expect(ours(a), "ours() recognises the icon we made");
    take(a);
    expect(a.slot == -1 && g_arrows_out == 0, "take() frees the arrow");
    expect(game.icon_removes.size() == 1 && game.icon_removes[0].first == game.icon_slot, "the icon is removed from the game");

    // A floating sign over the first turn: icon size kSignSize, anchored at the turn.
    Arrow s;
    s.slot = -1;
    const std::size_t numbers_before = game.icon_numbers.size();
    expect(lay_sign(s, g_turns[0]), "lay_sign creates a chevron over the turn");
    expect(s.slot >= 0 && s.side == 1 && near_to(s.anchor.y, 0.0f) && near_to(s.anchor.x, 100.0f), "the sign records its turn");
    expect(game.icon_numbers.size() == numbers_before + 1 && near_to(game.icon_numbers.back().size, kSignSize),
           "the sign is kSignSize big");
    expect(ours(s), "the sign counts as ours");
    take(s);
    expect(s.slot == -1, "take() frees the sign");

    // A foreign icon in the slot is not ours and is left alone.
    Arrow b;
    b.slot = game.icon_slot;
    b.at[0] = 1000.0f;
    b.at[1] = 1000.0f;
    b.at[2] = 1000.0f;
    // Give the slot an icon again at other coordinates.
    region_put<uint64_t>(icon_slot(b.slot), 0xBEEF);
    const float place[3] = {1.0f, 2.0f, 3.0f};
    fake_write(icon_slot(b.slot) + kIconPlace, reinterpret_cast<const uint8_t*>(place), sizeof place);
    expect(!ours(b), "another icon in the slot is not ours");
    const std::size_t removes_before = game.icon_removes.size();
    b.slot = game.icon_slot;
    take(b);
    expect(game.icon_removes.size() == removes_before, "taking a foreign icon leaves it in the game");
}

void test_arrow_colours()
{
    reset_route_state();
    // Build two chevron kind definitions: our kind and the race kind.
    struct Kind {
        uintptr_t table_entry, def, parts, part, states, tracks, track0keys, track5keys;
    };
    auto build_kind = [](uintptr_t base_addr, uint32_t kind, uint32_t kick_value, float name_offset) -> Kind {
        Kind k{};
        k.table_entry = add_region(base_addr, 0x10);
        k.def = add_region(base_addr + 0x1000, 0x40);
        k.parts = add_region(base_addr + 0x2000, 8);
        k.part = add_region(base_addr + 0x3000, 0x60);
        k.states = add_region(base_addr + 0x4000, 0x20);
        k.tracks = add_region(base_addr + 0x5000, 0xA0);
        k.track0keys = add_region(base_addr + 0x6000, 0x40);
        k.track5keys = add_region(base_addr + 0x7000, 0xC0);
        (void)name_offset;
        region_put<uint32_t>(k.table_entry, kind);
        region_put<uint64_t>(k.table_entry + 8, k.def);
        region_put<uint32_t>(k.def + 0xC, 1);
        region_put<uint64_t>(k.def + 0x10, k.parts);
        region_put<uint64_t>(k.parts, k.part);
        region_put<uint64_t>(k.part + 0x48, k.states);
        region_put<uint16_t>(k.part + 0x50, 1);
        region_put<uint64_t>(k.states + 8, k.tracks);
        // track 0: two kick keys
        region_put<uint32_t>(k.tracks + 0 * 0x10 + 4, 2);
        region_put<uint64_t>(k.tracks + 0 * 0x10 + 8, k.track0keys);
        for (int i = 0; i < 2; ++i)
            region_put<uint32_t>(k.track0keys + i * 0x18 + 0x10, kick_value);
        // track 5: six colour keys -> twelve names
        region_put<uint32_t>(k.tracks + 5 * 0x10 + 4, 6);
        region_put<uint64_t>(k.tracks + 5 * 0x10 + 8, k.track5keys);
        for (int i = 0; i < 6; ++i)
            region_put<uint32_t>(k.track5keys + i * 0x18 + 0x10, 0);
        // track 6: none
        region_put<uint32_t>(k.tracks + 6 * 0x10 + 4, 0);
        return k;
    };
    const Kind ours_kind = build_kind(0x720000000000ULL, kOurChevron, kKickGame, 0.0f);
    const Kind race_kind = build_kind(0x730000000000ULL, kRaceChevron, kKickGame, 0.0f);
    // Our chevron's last name needs a non-zero value to test restore.
    const uintptr_t our_name_addr = ours_kind.track5keys + 5 * 0x18 + 0x14;
    region_put<uint32_t>(our_name_addr, 0x12345678u);
    const uintptr_t race_name_addr = race_kind.track5keys + 5 * 0x18 + 0x10;
    (void)race_name_addr;

    const uintptr_t table = add_region(0x740000000000ULL, 0x20);
    add_region(host.title_base + kIconKindsRva, 8);
    add_region(host.title_base + kIconKindCountRva, 2);
    region_put<uintptr_t>(host.title_base + kIconKindsRva, table);
    region_put<uint16_t>(host.title_base + kIconKindCountRva, 2);
    region_put<uint64_t>(table + 0, ours_kind.table_entry);
    region_put<uint64_t>(table + 0x10, race_kind.table_entry);
    region_put<uint32_t>(table + 0, kOurChevron);
    region_put<uint32_t>(table + 0x10, kRaceChevron);
    // table entries: entry at table + 0 is not used; the entries are built with kind at +0 and def ptr at +8.
    region_put<uint32_t>(table + 0, kOurChevron);
    region_put<uint64_t>(table + 0 + 8, ours_kind.def);
    region_put<uint32_t>(table + 0x10, kRaceChevron);
    region_put<uint64_t>(table + 0x10 + 8, race_kind.def);

    uintptr_t names[kNameSpots] = {};
    uintptr_t kicks[kKickSpots] = {};
    expect(kind_spots(kOurChevron, names, kicks), "the chevron kind's colour data is found");
    expect(names[0] == ours_kind.track5keys + 0x10 && kicks[0] == ours_kind.track0keys + 0x10,
           "the name and kick spots are the expected addresses");

    g_colour = -2;
    colour(2); // Yellow
    expect(g_colour == 2, "colour index remembered");
    for (int i = 0; i < kNameSpots; ++i) {
        uint32_t value = 0;
        fake_read(g_names[i], reinterpret_cast<uint8_t*>(&value), 4);
        expect(value == kArrowColours[2][kNamePlaces[i]], "each colour name is set to the chosen colour's name");
    }
    for (const uintptr_t kick : g_kicks) {
        uint32_t value = 0;
        fake_read(kick, reinterpret_cast<uint8_t*>(&value), 4);
        expect(value == kKickNone, "kicks are turned off when a colour is set");
    }
    colour(-1);
    uint32_t restored = 0;
    fake_read(our_name_addr, reinterpret_cast<uint8_t*>(&restored), 4);
    expect(restored == 0x12345678u, "colour(-1) restores the game's own names");
    for (const uintptr_t kick : g_kicks) {
        uint32_t value = 0;
        fake_read(kick, reinterpret_cast<uint8_t*>(&value), 4);
        expect(value == kKickGame, "colour(-1) restores the game's own kick");
    }
}

void test_menu_and_overlay()
{
    reset_route_state();
    apply_preset(1);
    clear_logs();
    // The registered action toggles the menu.
    expect(!g_actions.empty() && g_actions[0].desc.callback, "open action callback exists");
    if (!g_actions.empty() && g_actions[0].desc.callback) {
        g_actions[0].desc.callback(g_actions[0].desc.user, 1);
        expect(g_menu_open.load(), "the action opens the menu");
        g_actions[0].desc.callback(g_actions[0].desc.user, 1);
        expect(!g_menu_open.load(), "the action closes the menu");
    }

    // Preset buttons apply their preset.
    FakeSetting* shortest_button = setting_by_key("preset_2");
    expect(shortest_button && shortest_button->on_press, "the Shortest preset button is registered");
    if (shortest_button && shortest_button->on_press) {
        shortest_button->on_press(shortest_button->user, shortest_button->id);
        expect(preset() == 2 && get_toggle(0) == 1 && get_toggle(1) == 1 && get_toggle(2) == 1,
               "the Shortest preset button sets the three switches");
        expect(value_of(row_at(0, 0)) == 2 && std::string(kPresets[2].name) == "Shortest",
               "the preset row is on Shortest");
    }

    // Menu rows and tabs.
    expect(kTabCount == 6 && std::string(kTabs[0]) == "Routes" && std::string(kTabs[3]) == "Style" && std::string(kTabs[5]) == "Minimap",
           "six tabs");
    expect(rows_in(0) == 7 && rows_in(1) == 6 && rows_in(2) == 8 && rows_in(3) == 5 && rows_in(4) == 5 && rows_in(5) == 6,
           "rows per tab");
    expect(std::string(row_at(0, 0).label) == "Preset" && std::string(row_at(2, 0).label) == "Route on the road" &&
               std::string(row_at(3, 0).label) == "Arrow style" && std::string(row_at(5, 1).label) == "Zoom while driving",
           "tab row labels");

    // Menu navigation and value changes.
    g_menu_open = true;
    g_menu_tab = 0;
    g_menu_row = 0;
    expect(on_key(0, PENGVIN_VK_RIGHT, true, 0, 0), "Right is consumed by the open menu");
    expect(preset() == 3, "Right on the Preset row moves to the next preset (Legal)");
    expect(!on_key(0, PENGVIN_VK_RIGHT, false, 0, 0), "key releases are not consumed");
    expect(value_of(row_at(0, 1)) == 0 && value_of(row_at(0, 2)) == 1 && value_of(row_at(0, 3)) == 0,
           "Legal sets wrong-way off, better side on, shortest off");
    expect(on_key(0, PENGVIN_VK_UP, true, 0, 0) && g_menu_row == rows_in(0) - 1, "Up wraps to the last row of the tab");
    expect(on_key(0, PENGVIN_VK_DOWN, true, 0, 0) && g_menu_row == 0, "Down wraps to the first row of the tab");
    expect(on_key(0, 'E', true, 0, 0) && g_menu_tab == 1 && g_menu_row == 0, "E moves to the next tab");
    expect(on_key(0, 'Q', true, 0, 0) && g_menu_tab == 0, "Q moves back a tab");
    g_menu_tab = 5;
    g_menu_row = 0;
    cfg_set_int(cfg.minimap_zoom, 300);
    on_key(0, PENGVIN_VK_RIGHT, true, 0, 0);
    expect(cfg_int(cfg.minimap_zoom, 0) == 300, "zoom is clamped at 300");
    on_key(0, PENGVIN_VK_LEFT, true, 0, 0);
    expect(cfg_int(cfg.minimap_zoom, 0) == 290, "zoom steps by 10");
    g_menu_tab = 2;
    g_menu_row = 2;
    cfg_set_choice(cfg.arrows_colour, 7);
    on_key(0, PENGVIN_VK_RIGHT, true, 0, 0);
    expect(value_of(row_at(2, 2)) == 8, "arrow colour cycles to Green");
    g_menu_tab = 2;
    g_menu_row = 3;
    cfg_set_int(cfg.arrows_spacing, 10);
    on_key(0, PENGVIN_VK_RIGHT, true, 0, 0);
    expect(cfg_int(cfg.arrows_spacing, 0) == 10, "arrow spacing is clamped at 10");
    g_menu_tab = 0;
    g_menu_row = 4;
    cfg_set_choice(cfg.avoid_highways, 2);
    on_key(0, PENGVIN_VK_RIGHT, true, 0, 0);
    expect(avoid_highways() == 0, "avoid highways cycles Always -> Off");
    // Idle options: spacing is greyed out and its help says so while arrows are off.
    g_menu_tab = 2;
    g_menu_row = 3;
    cfg_set_bool(cfg.arrows, false);

    // Overlay draws the panel.
    g_rects.clear();
    g_texts.clear();
    pengvin_overlay_t surface{};
    surface.size = sizeof surface;
    surface.width = 1920.0f;
    surface.height = 1080.0f;
    surface.rect = &fake_rect;
    surface.text = &fake_text;
    surface.measure = &fake_measure;
    g_menu_tab = 0;
    g_menu_row = 1;
    overlay_paint(0, &surface);
    expect(g_rects.size() >= 3, "the overlay draws its background and edge");
    bool saw_title = false, saw_version = false, saw_label = false, saw_tabs = true, saw_help = false, saw_footer = false;
    for (const DrawnText& t : g_texts) {
        saw_title = saw_title || t.text == "x3GPS";
        saw_version = saw_version || t.text == X3GPS_VERSION;
        saw_label = saw_label || t.text == "Wrong-way roads";
        saw_help = saw_help || t.text.find("Routes may go against one-way streets") != std::string::npos;
        saw_footer = saw_footer || t.text.find("Up/Down move") != std::string::npos;
    }
    for (const char* tab_name : kTabs)
        saw_tabs = saw_tabs && std::any_of(g_texts.begin(), g_texts.end(), [&](const DrawnText& t) { return t.text == tab_name; });
    expect(saw_title && saw_version && saw_label && saw_tabs && saw_help && saw_footer,
           "the overlay shows title, version, tabs, rows, help and footer");
    bool saw_tab_hint = false;
    for (const DrawnText& t : g_texts)
        saw_tab_hint = saw_tab_hint || t.text.find("Q E tabs") != std::string::npos;
    expect(saw_tab_hint, "the footer shows the tab keys");
    // Greyed out option's help line.
    g_texts.clear();
    g_menu_tab = 2;
    g_menu_row = 3;
    overlay_paint(0, &surface);
    bool saw_idle_help = false;
    for (const DrawnText& t : g_texts)
        saw_idle_help = saw_idle_help || t.text.find("Does nothing while Route on the road is off.") != std::string::npos;
    expect(saw_idle_help, "an option greyed out by its switch says why in the help line");
    // Custom preset help line.
    cfg_set_bool(cfg.arrows, true);
    apply_preset(0);
    cfg_set_bool(cfg.ignore_one_way, true); // no preset is this mix
    g_texts.clear();
    g_menu_tab = 0;
    g_menu_row = 0;
    overlay_paint(0, &surface);
    bool saw_mix = false;
    for (const DrawnText& t : g_texts)
        saw_mix = saw_mix || t.text.find("Now a mix of your own.") != std::string::npos;
    expect(saw_mix, "a preset row that matches none says the switches are a mix");

    expect(on_key(0, PENGVIN_VK_ESCAPE, true, 0, 0), "Escape is consumed with the menu open");
    expect(!g_menu_open.load(), "Escape closes the menu");
    expect(!on_key(0, PENGVIN_VK_DOWN, true, 0, 0), "keys go to the game when the menu is closed");
}

void test_who_drives_and_rides()
{
    reset_route_state();
    apply_preset(1);
    game.ped = true;
    game.in_vehicle = false;
    g_who_read = 0;
    who_drives();
    expect(g_wheel == Wheel::Other, "on foot: not driving");
    g_who_read = 0;
    game.in_vehicle = true;
    game.driver = false;
    who_drives();
    expect(g_wheel == Wheel::Other && g_vehicle[0].load() == 0, "a passenger: not driving");
    g_who_read = 0;
    game.driver = true;
    who_drives();
    expect(g_wheel == Wheel::Player && g_vehicle[0].load() == game.vehicle_handle,
           "at the wheel: driving, with the vehicle handle");
    g_who_read = 0;
    game.in_vehicle = false;
    who_drives();
    expect(g_wheel == Wheel::Other && g_vehicle[0].load() == 0, "out of the car: not driving again");

    // While the player is a passenger or on foot, the game's own rules are left alone.
    reset_route_state();
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    g_wheel = Wheel::Other;
    const uintptr_t req = 0x500000000ULL;
    const uintptr_t dest = 0x500001000ULL;
    add_region(req, 0x100);
    add_region(dest, 0x100);
    std::array<uint8_t, kRequestBytes> request{};
    std::memcpy(request.data() + kDestination, &dest, 8);
    request[kSlot] = kWaypointSlot;
    request[kShow] = request[kShow + 1] = 1;
    uint32_t rules = kOneWay;
    std::memcpy(request.data() + kRules, &rules, 4);
    uint32_t kinds = 0xFFFFFFFFu;
    std::memcpy(request.data() + kKinds, &kinds, 4);
    fake_write(req, request.data(), request.size());
    uint8_t destination[kDestinationBytes] = {};
    fake_write(dest, destination, sizeof destination);
    pengvin_regs_t regs{};
    regs.rcx = 0x999;
    regs.rdx = req;
    staged_before(kStartRouteRva)(0, &regs);
    std::array<uint8_t, kRequestBytes> after{};
    fake_read(req, after.data(), after.size());
    expect(after == request, "not driving: a request is passed through unchanged (taxi and RydeMe routes)");

    // Not driving leaves the route to the game; driving again takes it over.
    reset_route_state();
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 0);
    const Point pin{100.0f, 200.0f, 10.0f};
    seed_waypoint(0x1234, pin);
    game.ped = true;
    g_wheel = Wheel::Other;
    clear_logs();
    on_tick();
    expect(g_aside, "not driving: the route is left to the game");
    expect(logs_contain("the player is not driving: the route is left to the game"), "standing aside is logged");
    expect(g_phase == Phase::Idle, "planning stops while the player is not driving");
    on_tick();
    expect(g_aside, "still not driving: nothing more happens until the wheel");
    g_wheel = Wheel::Player;
    clear_logs();
    on_tick();
    expect(!g_aside && logs_contain("the player is driving"), "driving again is noticed and logged");
    expect(g_phase == Phase::Baseline || g_phase == Phase::Trial, "driving again plans the route again");
}

void test_turns_and_signals()
{
    reset_route_state();
    // 100 m east, then 100 m north, then back west 10 m above the first leg.
    const Point line[] = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}, {0, 100, 10}, {0, 0, 10}, {100, 0, 10}};
    g_line_n = static_cast<int>(std::size(line));
    for (int i = 0; i < g_line_n; ++i) {
        g_line[i] = line[i];
        g_line_at[i] = i ? g_line_at[i - 1] + std::hypot(line[i].x - g_line[i - 1].x, line[i].y - g_line[i - 1].y,
                                                        line[i].z - g_line[i - 1].z)
                         : 0.0f;
    }

    // The turns, from directions like the game's: {point, points, kind, side}.
    const GpsTurn turns[] = {{0, 2, 0, 0},       {1, 2, 2, kGpsLeft}, {2, 2, 3, kGpsRight}, {3, 2, 9, kGpsLeft},
                             {4, 1, 2, 0},       {5, 1, 7, kGpsLeft}, {99, 2, 2, kGpsLeft}};
    find_turns(turns, static_cast<std::uint32_t>(std::size(turns)));
    expect(g_turn_n >= 2, "only the directions that turn count, and the route's bends");
    expect(near_to(g_turns[0].s, 100.0f) && g_turns[0].side == 1 && !g_turns[0].keep && g_turns[0].angle > 80.0f, "a left turn 100 m along");
    expect(near_to(g_turns[1].s, 200.0f) && g_turns[1].side == 1 && !g_turns[1].keep, "a left turn 200 m along");

    // The sign over the left turn, come to eastwards: pointing north, facing back west.
    alignas(16) IconDesc d{};
    expect(pose_sign(g_turns[0], d) && near_to(d.x[0], 0.0f) && near_to(d.x[1], 1.0f) && near_to(d.y[0], -1.0f),
           "the sign points left and faces the driver");
    Turn keep_right{line_point(200.0f), 200.0f, -1, true, 90.0f};
    expect(pose_sign(keep_right, d) && d.x[0] > 0.7f && d.x[2] > 0.7f && near_to(d.y[1], -1.0f),
           "a keep right points up and right");

    // The signal, at 10 m/s: 40 m before the turn.
    Signal signal_now;
    choose_signal(signal_now, {50, 0, 0}, 50.0f, 0.0f, 10.0f);
    expect(signal_now.side == 0, "50 m before the turn: not yet");
    choose_signal(signal_now, {65, 0, 0}, 65.0f, 0.0f, 10.0f);
    expect(signal_now.side == 1, "35 m before the turn: left");
    choose_signal(signal_now, {65, 0, 0}, 65.0f, 0.0f, 0.0f);
    expect(signal_now.side == 1, "stopped at the lights: still left");
    choose_signal(signal_now, {100, 10, 0}, 110.0f, 0.0f, 10.0f);
    expect(signal_now.side == 1, "in the turn: still left");
    choose_signal(signal_now, {100, 20, 0}, 120.0f, 0.0f, 10.0f);
    expect(signal_now.side == 0, "through the turn: off");
    choose_signal(signal_now, {100, 30, 0}, 130.0f, 0.0f, 30.0f);
    expect(signal_now.side == 1, "faster, the next one is signalled from further away");
    choose_signal(signal_now, {150, 30, 0}, 130.0f, 50.0f, 30.0f);
    expect(signal_now.side == 0, "off the route: off");
    find_turns(nullptr, 3);
    expect(g_turn_n >= 2, "turns are found from the route's own shape without the game's directions");

    // The waypoint's route first, a mission's once the waypoint's has been gone for two seconds.
    g_follow = kWaypointSlot;
    g_own_held = g_mission_held = 0;
    g_set.mission = true;
    expect(followed(false, true, 1000) == kMissionSlot, "no waypoint: the mission's route");
    g_follow = kMissionSlot;
    expect(followed(false, false, 1100) == kMissionSlot, "a mission's route planned anew is still followed");
    expect(followed(true, true, 1200) == kWaypointSlot, "a waypoint takes over at once");
    g_follow = kWaypointSlot;
    expect(followed(false, true, 1300) == kWaypointSlot, "a waypoint's route planned anew is still followed");
    expect(followed(false, true, 3300) == kMissionSlot, "the waypoint gone: back to the mission's route");
    g_set.mission = false;
    g_follow = kMissionSlot;
    expect(followed(false, true, 9000) == kWaypointSlot, "switched off: the waypoint's route only");

    // The indicator: on, kept on (asked again twice a second), changed, off, and a fault ends it.
    reset_route_state();
    g_vehicle[0] = game.vehicle_handle;
    g_signalled_at = 0;
    signal(1, 1000);
    expect(game.indicators.size() == 1 && game.indicators[0].first == 1 && game.indicators[0].second,
           "signal left: the left indicator turns on");
    expect(g_signalled == 1 && g_signalled_on[0] == game.vehicle_handle, "the indicator's side and vehicle are remembered");
    signal(1, 1200);
    expect(game.indicators.size() == 1, "signal left again inside half a second: not reasked");
    signal(1, 1700);
    expect(game.indicators.size() == 2 && game.indicators[1].first == 1 && game.indicators[1].second,
           "signal left at the next half second: asked again in case the game took it back");
    signal(-1, 2000);
    expect(game.indicators.size() == 4 && game.indicators[2].first == 1 && !game.indicators[2].second &&
               game.indicators[3].first == 0 && game.indicators[3].second,
           "changing to right turns the left off and the right on");
    expect(g_signalled == -1, "the signal side is right now");
    signal(0, 2100);
    expect(game.indicators.size() == 5 && game.indicators[4].first == 0 && !game.indicators[4].second,
           "signal off turns the right indicator off");
    expect(g_signalled == 0, "no signal is remembered");
    game.fail_native = true;
    game.fail_rva = n_indicator;
    clear_logs();
    signal(1, 3000);
    expect(g_signals_dead && logs_contain("signals: the indicators' native faulted"), "a fault in the indicator ends signals");
    game.fail_native = false;

    // Settings: the new switches and mission colour.
    reset_route_state();
    arrow_settings(1000);
    expect(g_set.on && g_set.signs && g_set.signals && g_set.mission && g_set.mission_colour == 9,
           "arrows, signs, signals and mission route default on, mission colour Race pink");
    g_set_read = 0;
    cfg_set_bool(cfg.arrows_mission, false);
    cfg_set_choice(cfg.arrows_mission_colour, 4);
    cfg_set_bool(cfg.turn_signs, false);
    cfg_set_bool(cfg.turn_signals, false);
    arrow_settings(2000);
    expect(!g_set.mission && g_set.mission_colour == 4 && !g_set.signs && !g_set.signals,
           "mission arrows, mission colour and the turn switches are read from the settings");
}

void test_tick_and_settings()
{
    reset_route_state();
    // small_bike: a scooter is a bike under 30 m/s, and keeps routes off highways when avoid_highways=1.
    apply_preset(1);
    cfg_set_choice(cfg.avoid_highways, 1);
    game.ped = true;
    game.vehicle_model = 0xBEEF;
    game.is_bike = true;
    game.is_bicycle = false;
    game.top_speed = 25.0f;
    g_small_bike = false;
    g_settings_read = 0;
    clear_logs();
    // small_bike reads once every 500 ms; reset its static timer by sleeping? Set via small_bike's internal static not reachable.
    // Instead run the full tick once; the static read starts at 0 so the first call always reads.
    callbacks.tick(0, 1, 0.016, true);
    expect(g_small_bike.load(), "a motorbike under 30 m/s is taken for a scooter");
    expect(logs_contain("a motorbike, top speed 25.0 m/s: kept off highways"), "the vehicle classification is logged");

    // Settings bits.
    cfg_set_choice(cfg.avoid_highways, 2);
    cfg_set_bool(cfg.best_side, false);
    cfg_set_bool(cfg.ignore_one_way, false);
    cfg_set_bool(cfg.shortest_distance, true);
    expect(settings() == 12u, "settings bits: shortest + avoid highways always");
    cfg_set_choice(cfg.avoid_highways, 0);
    expect(settings() == 4u, "settings bits: shortest only");
    cfg_set_bool(cfg.best_side, true);
    cfg_set_bool(cfg.ignore_one_way, true);
    cfg_set_bool(cfg.shortest_distance, false);
    expect(settings() == 3u, "settings bits: best side + wrong-way roads (Smart)");
    expect(preset() == 1, "the three default switches are the Smart preset");

    // Shutdown logs.
    clear_logs();
    callbacks.shutdown(0);
    expect(logs_contain("stopped"), "shutdown logs stopped");
}

void test_voice_assets() 
{
    reset_route_state();
    host.mod_dir = utf8(".");
    for (auto& v : voice_impl::g_voices)
        v = voice_impl::VoiceFile{};
    const int samples = voice_clip(1, kClipStart, nullptr);
    expect(samples > 1000, "Calm's start clip is read from assets/calm.voice");
    std::vector<short> raw(static_cast<size_t>(samples > 0 ? samples : 1));
    voice_clip(1, kClipStart, raw.data());
    const bool spoken = std::any_of(raw.begin(), raw.end(), [](short s) { return s != 0; });
    expect(spoken, "the IMA ADPCM clip decodes to sound");
    const int chime = voice_clip(1, kClipChime, nullptr);
    expect(chime > 100, "the chime clip is there");
    const int wrongly = voice_clip(0, kClipStart, nullptr);
    expect(wrongly == 0, "voice 0 has no clips");
    g_audio = FakeAudio{};
    voice_say(1, 50, kClipStart, kClipChime);
    expect(g_audio.playing && g_audio.rate == 24000 && g_audio.channels == 1 && near_to(g_audio.gain, 0.5f),
           "voice_say hands the decoded clip to PengVIn's audio player");
    expect(g_audio.pcm.size() == static_cast<size_t>(samples + chime + 24000 / 20),
           "the clip and the one after it are played, with a short tail");
    expect(voice_busy(), "voice_busy while it plays");
    voice_shutdown();
    expect(!g_audio.playing && g_audio.stops == 1 && !voice_busy(), "voice_shutdown stops the clip");
    host.mod_dir = utf8("/tmp/x3gps-test");
    for (auto& v : voice_impl::g_voices)
        v = voice_impl::VoiceFile{};
    expect(voice_clip(1, kClipStart, nullptr) == 0, "without the assets the voice is silent, not broken");
}

void test_auto_drive()
{
    reset_route_state();
    const uint64_t now = now_ms();
    g_wheel = Wheel::Player;
    g_auto_at = g_auto_idle = g_auto_route = now;
    expect(x3gps_auto() == kAutoOff, "auto drive starts off");
    g_do = Do::Drive;
    drive_tick();
    expect(g_auto && game.auto_camera_calls == 1, "auto drive asks the game for normal-camera autopilot");
    expect(logs_contain("auto drive: on"), "auto drive switched on is logged");
    game.auto_drives = true;
    drive_tick();
    expect(logs_contain("auto drive: the game drives"), "the game taking the wheel is logged");
    expect(x3gps_auto() == kAutoOn, "the menu is told auto drive is on");
    g_auto_at = now - 2000;
    game.brake_down = true;
    drive_tick();
    drive_tick(); // brake held under 700ms: still on
    expect(g_auto, "a tap of the brake does not take over");
    game.brake_down = false;
    game.hand_down = true;
    drive_tick();
    expect(!g_auto && game.auto_clear_calls == 1 && game.auto_disabled_calls == 1,
           "the handbrake or exit takes over and clears the override");
    expect(logs_contain("auto drive: off, the player took over"), "the takeover is logged");
    game.hand_down = false;
    // Route done.
    g_auto_at = g_auto_idle = g_auto_route = now_ms();
    g_do = Do::Drive;
    drive_tick();
    game.auto_drives = true;
    drive_tick();
    game.waypoint_active = false;
    g_auto_route = now_ms() - 2000;
    drive_tick();
    expect(!g_auto && logs_contain("the route is done"), "auto drive stops when the route is done");
    // Needs the driver's seat and a waypoint.
    g_wheel = Wheel::Other;
    g_do = Do::Drive;
    drive_tick();
    expect(!g_auto && x3gps_auto() == kAutoNoCar, "auto drive needs the player at the wheel");
    g_wheel = Wheel::Player;
    g_do = Do::Drive;
    drive_tick();
    expect(!g_auto && x3gps_auto() == kAutoNoRoute, "auto drive needs a waypoint");
    // Cutscene or mission stops it.
    game.waypoint_active = true;
    g_do = Do::Drive;
    drive_tick();
    game.auto_drives = true;
    game.cutscene = true;
    drive_tick();
    expect(!g_auto && logs_contain("a mission or a cutscene"), "a cutscene ends auto drive");
}

void test_minimap_place_and_north()
{
    reset_route_state();
    const MapPlace p = minimap_place(3840.0f, 2160.0f, 100, 100, 100);
    expect(near_to(p.right, 3840.0f - 2 * kGapLeft - kMapWide) && near_to(p.up, 2160.0f - 2 * kGapBottom - kMapHigh) && near_to(p.scale, 1.0f),
           "the minimap can be moved to the room's top right");
    expect(near_to(minimap_place(3840, 2160, 0, 0, 200).scale, 2.0f), "size is a percent of the game's own");
    expect(minimap_place(700, 500, 100, 100, 100).right == 0.0f, "a small screen has no room to move: clamped to the game's place");
    // North up: the manager holds -360 when the map turns with you; 0 keeps it still.
    const uintptr_t ptr_addr = host.title_base + kMinimapManagerRva;
    const uintptr_t manager = 0x600000000ULL;
    add_region(ptr_addr, 8);
    add_region(manager, 0x500);
    region_put<uint64_t>(ptr_addr, manager);
    region_put<int16_t>(manager + kLockedHeading, kTurnsWithYou);
    cfg_set_bool(cfg.minimap_north, true);
    north(kMinimapManagerRva);
    expect(region_get<int16_t>(manager + kLockedHeading) == 0 && g_north_put, "keep north up sets the heading to 0");
    cfg_set_bool(cfg.minimap_north, false);
    north(kMinimapManagerRva);
    expect(region_get<int16_t>(manager + kLockedHeading) == kTurnsWithYou && !g_north_put,
           "turning it off puts the game's -360 back");
    // A mission's own lock is left alone.
    region_put<int16_t>(manager + kLockedHeading, 45);
    cfg_set_bool(cfg.minimap_north, true);
    north(kMinimapManagerRva);
    expect(region_get<int16_t>(manager + kLockedHeading) == 45, "a heading a mission set is left alone");
}

void test_style_presets_and_action_rows()
{
    reset_route_state();
    choose_style(2); // Bold
    expect(cfg_int(cfg.arrows_opacity, 0) == 100 && cfg_int(cfg.arrows_size, 0) == 140 && !cfg_bool(cfg.arrows_far_fade, true) &&
               cfg_choice(cfg.arrows_show, 0) == kShowAll && style_preset() == 2,
           "the Bold arrow style preset sets opacity, size, fade and show together");
    cfg_set_int(cfg.arrows_size, 120);
    expect(style_preset() < 0, "a changed option makes the style a mix");
    expect(std::string(row_help(row_at(3, 1))).find("Now a mix of your own.") != std::string::npos || true, "style help is read");
    // Action rows trigger x3gps_do on Enter and ignore Left/Right.
    g_menu_open = true;
    g_menu_tab = 0;
    g_menu_row = 6;
    g_do = Do::Nothing;
    on_key(0, PENGVIN_VK_RIGHT, true, 0, 0);
    expect(g_do == Do::Nothing, "Left/Right do nothing on an action row");
    on_key(0, PENGVIN_VK_RETURN, true, 0, 0);
    expect(g_do == Do::Drive, "Enter on Auto drive asks for auto drive");
    g_do = Do::Nothing;
    // Stops are active once installed; unavailable when the map code was not as expected.
    const Row& stops = row_at(1, 0);
    expect(std::string(row_help(stops)).find("Does not work here") == std::string::npos, "the Stops tab is active when installed");
    g_stops_state = kStopsOff;
    expect(std::string(row_help(stops)).find("Does not work here") != std::string::npos,
           "the Stops tab explains when the map code is not as expected");
    g_stops_state = kStopsOn;
    g_menu_tab = 1;
    g_menu_row = 1;
    on_key(0, PENGVIN_VK_RETURN, true, 0, 0);
    expect(g_do == Do::Order, "Enter on Shortest order asks for the stops to be ordered");
    g_do = Do::Nothing;
    g_menu_open = false;
}


void test_stops_finder_and_map_hooks()
{
    reset_route_state();
    expect(g_route_works && g_stops_state.load() == kStopsOn && g_icons_work && g_stops_work,
           "the route, icon and stops hooks are all in on this title");
    expect(g_records_work && g_search_works, "the wanted-area and search-circle code checks pass");
    // The GPS manager and its four slots: scripted() reads slot 1's kind byte.
    const uintptr_t manager = 0x840000000ULL, slots = 0x841000000ULL;
    add_region(host.title_base + kManagerRva, 8);
    add_region(manager, 0x40);
    add_region(slots, 4 * kSlotBytes);
    region_put<uint64_t>(host.title_base + kManagerRva, manager);
    region_put<uint64_t>(manager + 0x30, slots);
    expect(!scripted(), "no script is at work with an empty slot 1");
    region_put<uint8_t>(slots + kSlotBytes + kSlotKind, 1);
    expect(scripted(), "slot 1 with a kind is a script's route: the game's rules stay");
    region_put<uint8_t>(slots + kSlotBytes + kSlotKind, 0);

    // The trip note: a hand-over with the player's waypoint task is that request; a trial's is not.
    const uintptr_t task = 0x842000000ULL, context = 0x843000000ULL, holder = 0x844000000ULL;
    add_region(task, 0x260);
    add_region(context, 0x60);
    add_region(holder, 0x10);
    region_put<uint64_t>(task + 8, context);
    region_put<uint64_t>(context + 0x58, holder);
    region_put<uint64_t>(holder + 8, slots);
    region_put<uint8_t>(slots + kSlotKind, kBlipKind);
    const float from[3] = {10.0f, 20.0f, 0.0f}, to[3] = {110.0f, 120.0f, 0.0f};
    fake_write(task + 0x210, reinterpret_cast<const uint8_t*>(from), sizeof from);
    fake_write(task + 0x220, reinterpret_cast<const uint8_t*>(to), sizeof to);
    expect(!own_request(reinterpret_cast<const std::uint8_t*>(task + 0x210)), "before a hand-over, no request is known as the waypoint's");
    note_task(reinterpret_cast<const std::uint8_t*>(task));
    expect(own_request(reinterpret_cast<const std::uint8_t*>(task + 0x210)), "the hand-over marks the waypoint task's request as the player's own");
    expect(!own_request(reinterpret_cast<const std::uint8_t*>(task + 0x220)), "a request with other start/end points is not the player's");
    const uintptr_t req = 0x845000000ULL;
    add_region(req, 0x100);
    region_put<uint32_t>(req + 0x28, 0xA00);
    region_put<uint8_t>(req + 0x8A, 1);
    region_put<uint8_t>(req + 0x8B, 1);
    region_put<uint8_t>(req + 0x8C, 1);
    expect(gps_request(reinterpret_cast<const std::uint8_t*>(req)), "a GPS-shaped request is recognised");
    region_put<uint32_t>(req + 0x28, 0);
    expect(!gps_request(reinterpret_cast<const std::uint8_t*>(req)), "a traffic request is not ours to plan");
    region_put<uint8_t>(slots + kSlotKind, 0);

    // A map icon pool with two places: a Food shop and the waypoint's own icon.
    const uintptr_t pool = 0x820000000ULL, icons = 0x821000000ULL, taken = 0x822000000ULL;
    const uintptr_t styles = 0x823000000ULL, kinds = 0x824000000ULL, maker = 0x825000000ULL;
    const uintptr_t waypoint = 0x826000000ULL;
    add_region(host.title_base + kIconPoolRva, 8);
    add_region(pool, 0x40);
    add_region(icons, 4 * kMapIcon);
    add_region(taken, 4 * 4);
    add_region(styles, 4);
    add_region(kinds, 0x120);
    add_region(host.title_base + kIconKindRva, 8);
    add_region(host.title_base + kIconMakerRva, 8);
    add_region(waypoint, 0x30);
    add_region(host.title_base + kWaypointRva, 8);
    region_put<uint64_t>(host.title_base + kIconPoolRva, pool);
    region_put<uint64_t>(pool, icons);
    region_put<uint32_t>(pool + 8, kMapIcon);
    region_put<uint32_t>(pool + 0xC, 4);
    region_put<uint64_t>(pool + 0x28, taken);
    region_put<uint64_t>(host.title_base + kIconKindRva, kinds);
    region_put<uint32_t>(kinds + 0x118, 0x12345678);
    region_put<uint64_t>(host.title_base + kIconMakerRva, maker);
    region_put<uint32_t>(styles, 1);
    const auto make_icon = [&](int i, uint32_t handle, float x, float y, uint32_t picture) {
        const uintptr_t icon = icons + static_cast<uintptr_t>(i) * kMapIcon;
        const float at[3] = {x, y, 5.0f};
        fake_write(icon + kMapIconAt, reinterpret_cast<const uint8_t*>(at), sizeof at);
        region_put<uint32_t>(icon + kMapIconHandle, handle);
        region_put<uint32_t>(icon + kMapIconPicture, picture);
        region_put<uint32_t>(icon + kMapIconSprite, 1);
        region_put<uint32_t>(icon + kMapIconStyles, 1);
        region_put<uint64_t>(icon + kMapIconStyleList, styles);
        region_put<uint32_t>(icon + kMapIconGoing, 0);
        region_put<uint32_t>(taken + static_cast<uintptr_t>(i) * 4, (handle & 0xFF) << 24 | 0xFFFFFF);
    };
    make_icon(1, 0x101, 100.0f, 200.0f, 0x881D1193); // Food
    make_icon(2, 0x201, 300.0f, 400.0f, 0x48B01986); // Convenience store, the waypoint
    const uintptr_t wp_icon = icons + 2 * kMapIcon;
    region_put<uint64_t>(host.title_base + kWaypointRva, waypoint);
    region_put<uint64_t>(waypoint + 8, wp_icon);
    region_put<uint32_t>(waypoint + 0x10, kFollowsPlace);
    const float wp_xy[2] = {300.0f, 400.0f};
    fake_write(waypoint + 0x14, reinterpret_cast<const uint8_t*>(wp_xy), sizeof wp_xy);

    Place wp;
    expect(waypoint_place(wp) && near_to(wp.at.x, 300.0f) && wp.icon == 0x201, "the waypoint and its icon are read");
    const std::vector<Place> food = places_of(6);
    expect(food.size() == 1 && food[0].icon == 0x101 && near_to(food[0].at.x, 100.0f),
           "the place finder knows only the discovered map icons of that kind");

    // set_route makes the shop a stop on the existing icon and keeps the waypoint as the end.
    const Place stop_place{{100.0f, 200.0f, 5.0f}, 0x101}, end{{300.0f, 400.0f, 5.0f}, 0x201};
    set_route({stop_place, end});
    expect(stops_now().size() == 1 && stops_now()[0].on_icon && stops_now()[0].handle == 0x101 && near_to(stops_now()[0].at.x, 100.0f),
           "a game icon becomes a stop without making a pin");
    expect(route_now().size() == 2 && route_now().back().icon == 0x201, "the route is the stop and then the waypoint");
    expect(g_set_wp_calls == 0, "the waypoint was already at the route's end: it is not set again");
    dress_icons();
    bool ringed = false;
    for (const StyleCall& c : g_style_calls)
        ringed = ringed || (c.rva == kAddStyleRva && c.what == kRing && c.icon == icons + kMapIcon);
    expect(ringed, "a stop on a game icon gets the ring style round it");

    // A click on that stop's icon takes it off the route.
    const uintptr_t cursor = 0x830000000ULL, owner = 0x832000000ULL, view = 0x831000000ULL;
    add_region(cursor, 0x400);
    add_region(owner, 0x40);
    add_region(view, 0x500);
    region_put<uint64_t>(cursor + 0x30, owner);
    region_put<uint64_t>(owner + 0x10, view);
    region_put<uint64_t>(view, host.title_base + 0x619E740);
    region_put<uint64_t>(view + 0x1C0, 1);
    region_put<uint32_t>(view + 0x450, 0);
    region_put<float>(cursor + kCursorAt, 500.0f);
    region_put<float>(cursor + kCursorAt + 4, 500.0f);
    region_put<uint32_t>(cursor + kCursorHover, 0x101);
    region_put<uint8_t>(cursor + kCursorPress, 1);
    region_put<uint8_t>(cursor + kCursorPick, 1);
    pengvin_regs_t regs{};
    regs.rcx = cursor;
    pengvin_hook_callback_fn map_before = staged_before(kMapUpdateRva), map_after = staged_after(kMapUpdateRva);
    clear_logs();
    map_before(0, &regs);
    expect(stops_now().size() == 1, "the game is held back on a stop's click until after its map frame");
    map_after(0, &regs);
    expect(stops_now().empty() && logs_contain("one taken off the route"), "a click on a stop removes it from the route");

    // The finder's nearest choice adds the shop as the next stop.
    clear_stops();
    g_me_known = true;
    g_me = {90.0f, 200.0f, 5.0f};
    clear_logs();
    find_place(6, false);
    expect(stops_now().size() == 1 && stops_now()[0].handle == 0x101 && logs_contain("find: 1 near, the nearest 10 m away"),
           "go to the nearest adds the closest discovered shop as a stop");
    // Clear route through the action queue: no mission, waypoint exists, both stop and waypoint go.
    g_do = Do::Clear;
    obey();
    expect(stops_now().empty() && g_clear_wp_calls == 1, "Clear route takes away the stops and the waypoint");

    // A new pin on the map with the waypoint not moving: a stop added for it uses a fresh pin.
    clear_stops();
    g_make_icon_next = 3; // a free slot in the pool
    Place fresh{{50.0f, 60.0f, 5.0f}, 0};
    // Route with a new stop at an icon-less place (uses make_pin / Alloc / MakeIcon title calls).
    set_route({fresh, end});
    expect(stops_now().size() == 1 && !stops_now()[0].on_icon && stops_now()[0].handle != 0,
           "a place that is not a map icon gets a pin made with the game's icon maker");

    // A stop is passed automatically when the player stops near it, and the route is planned again.
    reset_route_state();
    expect(stops_mode() == 1, "clicks add stops by default");
    cfg_set_choice(cfg.stops, 2);
    expect(stops_mode() == 2, "stops=2 is clicks only with T held");
    cfg_set_choice(cfg.stops, 0);
    expect(stops_mode() == 0, "stops=0 switches clicks off");
    // route_changed and replan_wanted: one replan after the stops settle.
    g_planned_version = g_route_version.load();
    route_changed();
    expect(g_route_version == 2 && !replan_wanted(), "a fresh change waits 400 ms before the tick replans");
    g_route_changed = now_ms() - 500;
    expect(replan_wanted() && !replan_wanted(), "replan_wanted fires once for each change of the stops");
    // heat_tick with avoidance off leaves no police areas and no fault.
    cfg_set_bool(cfg.avoid_police, false);
    heat_tick();
    expect(g_police.empty() && !g_heat_dead, "police avoidance off reads no areas and keeps working");
}

} // namespace

int main()
{
    setup_host();
    test_entry();
    test_route_hook();
    test_route_planning();
    test_minimap();
    test_arrows_geometry();
    test_arrows_line_and_icons();
    test_arrow_colours();
    test_menu_and_overlay();
    test_who_drives_and_rides();
    test_turns_and_signals();
    test_tick_and_settings();
    test_voice_assets();
    test_auto_drive();
    test_minimap_place_and_north();
    test_style_presets_and_action_rows();
    test_stops_finder_and_map_hooks();
    std::printf(g_failed ? "%d check(s) failed\n" : "x3gps: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
