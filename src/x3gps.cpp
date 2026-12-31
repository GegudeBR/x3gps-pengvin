// x3GPS for PengVIn (Linux native mod, ABI v1.6): makes the map's GPS take the
// shortest way to a waypoint, lays arrows on the road along the route, and lets
// you set the minimap's zoom.
//
// Native Linux port of the Windows mod x3GPS 0.3.2 by Alexr03 (MIT). The title's
// code is the same Xbox build 1.0.2.1 image executed by PengVIn, so the same RVAs,
// byte checks and native handlers are used; calls go through
// host->memory.call_win64 (fault-guarded) and the two title functions x3GPS hooks
// are staged at boot with host->hooks.stage_entry.
#include "pengvin_mod.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <type_traits>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

// GPS-Tools by Broekmans (MIT, LICENSES/GPS-Tools-MIT.txt): the road search past stops and round
// police areas, and the route-line helper the place finder uses.
#include "vendor/gps-tools/router.h"
using fc::Dir;
#include "vendor/gps-tools/along.h"

#include "voice.hpp"

#define GAMEAPI __attribute__((ms_abi))

#ifndef X3GPS_VERSION
#define X3GPS_VERSION "0.5.0"
#endif

namespace {

using std::uint8_t;
using std::uint16_t;
using std::uint32_t;
using std::uint64_t;
using std::int32_t;
using std::int64_t;
using std::uintptr_t;

// --- the title (build 1.0.2.1) ---
//
// The title's "start a route" (GPS manager, request): every route of every slot
// begins here. It frees the request's destination when done; kStartInnerRva is
// the part of it that does not.
constexpr uint32_t kImageSize = 0xB06D000; // SizeOfImage of the 1.0.2.1 title
constexpr uint32_t kStartRouteRva = 0x2A780B0;
constexpr uint8_t kStartRouteBytes[8] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xD6}; // push rsi; sub rsp,20h; mov rsi,rdx
constexpr uint32_t kStartInnerRva = 0x2A780E0;

// A route request, as far as this needs it.
constexpr std::size_t kRequestBytes = 0x58;
constexpr std::size_t kSlot = 0x00;        // i8: which route slot
constexpr std::size_t kShow = 0x01;        // two bytes, 1 and 1 for the waypoint: 0 here for trial routes
constexpr std::size_t kDestination = 0x48; // pointer to the destination object
// The search's rules, a word of flags read from the title's code: with kOneWay
// set a link is only taken in its own direction, and with kByDistance set the
// cost is metres, not seconds.
constexpr std::size_t kRules = 0x18;
constexpr std::size_t kKinds = 0x24;
constexpr uint32_t kOneWay = 1u << 1, kByDistance = 1u << 2;
constexpr uint32_t kHighway = 1u << 0;
// A destination that is a blip: class pointer, kind (4) at +8, the blip's handle at +0x10.
constexpr std::size_t kDestinationBytes = 0x18;
constexpr uint8_t kBlipKind = 4;
constexpr uint32_t kNativeLockRva = 0xAAD44E0;
constexpr uint32_t kLockEnterRva = 0x4B40;
constexpr uint32_t kLockLeaveRva = 0x4D9DAB0;

// Slot 1 is the scripts' (missions), slot 2 RydeMe's: its fare and its driver's route.
// Trials in slot 2 left a ride stuck on "Confirm Destination" (found by GTAVIMap,
// github.com/sizzlins/gtavimap-native, #40). Trials now use slot 3.
constexpr int kWaypointSlot = 0, kTrialSlot = 3;
constexpr uint32_t kHelperStyle = 0x1857A152; // "blip_style_objective", a style the game ships
constexpr float kRings[] = {14.0f, 28.0f};     // metres from the pin
constexpr int kDirections = 8;
constexpr int kTrials = kDirections * static_cast<int>(std::size(kRings));
constexpr float kEndSlack = 30.0f; // a trial route may end this much farther from the pin than the game's
constexpr float kMinGain = 60.0f;
constexpr float kMinGainShare = 0.10f;
constexpr float kTooShort = 150.0f;
constexpr float kClearGain = 0.25f;
constexpr uint64_t kTrialMs = 2500;

constexpr uint32_t joaat(const char* text)
{
    uint32_t h = 0;
    for (; *text; ++text) {
        h += static_cast<uint8_t>(*text);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    return h + (h << 15);
}
constexpr uint32_t kHiddenModifier = joaat("blip_modifier_hidden");
static_assert(kHiddenModifier == 0xB946AEF0);

struct Point {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

constexpr uint32_t n_has = 0x03C0D490,          // PATH::_HAS_ROUTE_IN_GPS_SLOT
    n_pending = 0x03C0EE30,                    // PATH::_IS_PENDING_ROUTE_IN_GPS_SLOT
    n_length = 0x03C0C4B0,                     // PATH::_GET_ROUTE_LENGTH_IN_GPS_SLOT
    n_count = 0x03C0C0F0,                      // PATH::_GET_POINTS_COUNT_OF_ROUTE_IN_GPS_SLOT
    n_point = 0x03C0C090,                      // PATH::_GET_POINT_OF_ROUTE_IN_GPS_SLOT
    n_stop = 0x03C17590,                       // PATH::_STOP_ROUTE_IN_GPS_SLOT
    n_blip_coords = 0x044BE560,                // MAP::GET_BLIP_COORDS
    n_set_blip_coords = 0x044C28C0,            // MAP::SET_BLIP_COORDS
    n_add_blip = 0x044BBFE0,                   // MAP::BLIP_ADD_FOR_COORDS
    n_remove_blip = 0x044C2080,                // MAP::REMOVE_BLIP
    n_blip_scale = 0x044BCE30,                 // HUD::SET_BLIP_SCALE
    n_blip_modifier = 0x044BC2F0,              // MAP::BLIP_ADD_MODIFIER
    n_waypoint_active = 0x044C0DE0,            // MAP::IS_WAYPOINT_ACTIVE
    n_last_vehicle = 0x04501530,               // PLAYER::GET_PLAYERS_LAST_VEHICLE
    n_model = 0x03C0A460,                      // ENTITY::GET_ENTITY_MODEL
    n_is_bicycle = 0x04A89720,                 // VEHICLE::IS_THIS_MODEL_A_BICYCLE
    n_is_bike = 0x04A89780,                    // VEHICLE::IS_THIS_MODEL_A_BIKE
    n_top_speed = 0x04A866B0,                  // VEHICLE::GET_VEHICLE_ESTIMATED_MAX_SPEED
    n_player_ped = 0x04504480,                 // PLAYER::PLAYER_PED_ID
    n_vehicle_in = 0x04BF5050,                 // PED::GET_VEHICLE_PED_IS_USING (GET_VEHICLE_PED_IS_IN)
    n_seat = 0x04A85110,                       // VEHICLE::GET_PED_IN_VEHICLE_SEAT
    n_in_vehicle = 0x04BF5E90;                 // PED::IS_PED_IN_ANY_VEHICLE

// --- host, logging and small helpers ---

const pengvin_host_api_t* H = nullptr;
bool g_disabled = true;

pengvin_utf8_t utf8(const char* text) { return {reinterpret_cast<const uint8_t*>(text), std::strlen(text)}; }

void logf(const char* format, ...)
{
    if (!H)
        return;
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    H->log(H->ctx, PENGVIN_LOG_INFO, pengvin_utf8_t{reinterpret_cast<const uint8_t*>(text), std::strlen(text)});
}

uintptr_t base() { return H ? H->title_base : 0; }

uint64_t now_ms()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
#include "voice.inc"
int64_t clock_now()
{
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
constexpr double kClockUs = 1e-3; // one clock tick, in microseconds

bool mem_read(uintptr_t addr, void* out, std::size_t len)
{
    return H && addr && H->memory.read(addr, static_cast<uint8_t*>(out), len);
}
bool mem_write(uintptr_t addr, const void* data, std::size_t len)
{
    return H && addr && H->memory.write(addr, static_cast<const uint8_t*>(data), len);
}
template <typename T> bool rd(uintptr_t addr, T& value) { return mem_read(addr, &value, sizeof value); }
template <typename T> bool wr(uintptr_t addr, const T& value) { return mem_write(addr, &value, sizeof value); }

// --- settings (host-managed, live in Pause -> Settings -> PengVIn -> Mods) ---

struct ConfigIds {
    pengvin_config_id_t ignore_one_way = 0, best_side = 0, shortest_distance = 0;
    pengvin_config_id_t avoid_highways = 0;
    pengvin_config_id_t minimap_zoom = 0, minimap_zoom_driving = 0;
    pengvin_config_id_t arrows = 0, arrows_colour = 0, arrows_spacing = 0, arrows_distance = 0, arrows_pulse = 0;
    pengvin_config_id_t arrows_mission = 0, arrows_mission_colour = 0;
    pengvin_config_id_t turn_signs = 0, turn_signals = 0;
    pengvin_config_id_t avoid_police = 0, stops = 0, find_kind = 0;
    pengvin_config_id_t arrows_look = 0, arrows_opacity = 0, arrows_size = 0, arrows_far_fade = 0, arrows_show = 0;
    pengvin_config_id_t voice = 0, voice_volume = 0, voice_chime = 0;
    pengvin_config_id_t minimap_across = 0, minimap_up = 0, minimap_size = 0, minimap_north = 0;
} cfg;

pengvin_config_id_t g_open_action = 0;

bool cfg_bool(pengvin_config_id_t id, bool otherwise)
{
    return (H && id) ? H->config.get_bool(H->config.ctx, id) : otherwise;
}
int cfg_int(pengvin_config_id_t id, int otherwise)
{
    return (H && id) ? static_cast<int>(H->config.get_int(H->config.ctx, id)) : otherwise;
}
int cfg_choice(pengvin_config_id_t id, int otherwise)
{
    return (H && id) ? static_cast<int>(H->config.get_choice(H->config.ctx, id)) : otherwise;
}
void cfg_set_bool(pengvin_config_id_t id, bool value)
{
    if (H && id)
        H->config.set_bool(H->config.ctx, id, value);
}
void cfg_set_int(pengvin_config_id_t id, int value)
{
    if (H && id)
        H->config.set_int(H->config.ctx, id, value);
}
void cfg_set_choice(pengvin_config_id_t id, int index)
{
    if (H && id)
        H->config.set_choice(H->config.ctx, id, static_cast<uint32_t>(index));
}

std::atomic<bool> g_with_highways{false};
std::atomic<bool> g_small_bike{false};
// Who drives, as the tick last saw: a taxi or a RydeMe car goes by slot 0's route as well,
// so x3GPS changes it only while the player is at the wheel. Unknown (no tick yet, or a tick
// that cannot tell) counts as driving, as before.
enum class Wheel { Unknown, Other, Player }; // Other: on foot, or a passenger
std::atomic<Wheel> g_wheel{Wheel::Unknown};
std::atomic<uint64_t> g_vehicle[2]{}; // the vehicle the player drives, on the tick only: 0 when not at the wheel
uint64_t g_who_read = 0;

// avoid_highways: 0 never, 1 on a bicycle or a scooter, 2 in every vehicle.
int avoid_highways()
{
    const int value = cfg_choice(cfg.avoid_highways, 1);
    return value < 0 || value > 2 ? 1 : value;
}

// The settings as bits: 1 best side, 2 wrong-way roads allowed, 4 shortest
// distance, 8 no highways (now, for the vehicle the player is in).
uint32_t settings()
{
    const int highways = avoid_highways();
    const bool avoid = highways == 2 || (highways == 1 && g_small_bike);
    return (cfg_bool(cfg.best_side, true) ? 1u : 0u) | (cfg_bool(cfg.ignore_one_way, true) ? 2u : 0u)
        | (cfg_bool(cfg.shortest_distance, false) ? 4u : 0u) | (avoid ? 8u : 0u);
}

// --- Win64 calls into the title ---

// Calls a Win64 function with up to 8 integer/pointer arguments (no XMM
// arguments; use a thunk below for the two icon functions that take a float).
bool win_call(uintptr_t func, std::initializer_list<uint64_t> args, uint64_t* out_rax = nullptr, uint32_t* out_sig = nullptr)
{
    uint64_t buf[8] = {};
    std::size_t n = 0;
    for (const uint64_t a : args) {
        if (n >= std::size(buf))
            break;
        buf[n++] = a;
    }
    uint64_t rax = 0;
    uint32_t sig = 0;
    const bool ok = H && H->memory.call_win64(func, buf, n, &rax, &sig);
    if (out_rax)
        *out_rax = rax;
    if (out_sig)
        *out_sig = sig;
    return ok;
}

// The native handlers' call context at rcx: argument cells, result cells, count.
struct Frame {
    uint64_t* args;
    uint64_t* returns;
    int32_t count;
    int32_t reserved;
};

// Calls a title native handler with a Frame in rcx. call_win64 catches a fault
// and PengVIn restores the title's script lock afterwards; the extra lock
// cleanup here mirrors the Windows mod for a host that does not.
bool native_call(uintptr_t handler, Frame* frame)
{
    if (!H || !handler)
        return false;
    const uint32_t tid = H->memory.win32_tid();
    uint32_t owner = 0, depth = 0;
    rd(base() + kNativeLockRva + 4, owner);
    const bool held = owner == tid;
    if (held)
        rd(base() + kNativeLockRva + 16, depth);
    uint64_t arg = reinterpret_cast<uint64_t>(frame);
    uint64_t rax = 0;
    uint32_t sig = 0;
    const bool ok = H->memory.call_win64(handler, &arg, 1, &rax, &sig);
    if (!ok && held) {
        for (int i = 0; i < 16; ++i) {
            uint32_t now_owner = 0, now_depth = 0;
            if (!rd(base() + kNativeLockRva + 4, now_owner) || now_owner != tid
                || !rd(base() + kNativeLockRva + 16, now_depth) || now_depth <= depth)
                break;
            const uint64_t lock = base() + kNativeLockRva;
            if (!win_call(base() + kLockLeaveRva, {lock}))
                break;
        }
    }
    return ok;
}

std::atomic<bool> g_dead{false}; // a native faulted: nothing more is called

// Handlers store vectors with aligned AVX moves, hence the alignment.
struct Call {
    alignas(32) uint64_t args[16] = {};
    alignas(32) uint64_t returns[16] = {};
    int count = 0;
    void push_u64(uint64_t v) { args[count++] = v; }
    void push_i32(int32_t v) { push_u64(static_cast<uint32_t>(v)); }
    void push_u32(uint32_t v) { push_u64(v); }
    void push_f32(float v) { push_u64(std::bit_cast<uint32_t>(v)); }
    void push_point(Point p)
    {
        push_u64(std::bit_cast<uint32_t>(p.x) | static_cast<uint64_t>(std::bit_cast<uint32_t>(p.y)) << 32);
        push_u64(std::bit_cast<uint32_t>(p.z));
    }
    bool run(uint32_t native)
    {
        if (g_dead)
            return false;
        Frame frame{args, returns, count, 0};
        if (native_call(base() + native, &frame))
            return true;
        g_dead = true;
        logf("the native at %x faulted: x3GPS is off until the game restarts", native);
        return false;
    }
};

bool slot_flag(uint32_t native, int slot)
{
    Call c;
    c.push_i32(slot);
    return c.run(native) && (c.returns[0] & 0xFF) != 0;
}

bool route_ready(int slot) { return slot_flag(n_has, slot) && !slot_flag(n_pending, slot); }

float route_length(int slot)
{
    Call c;
    c.push_i32(slot);
    return c.run(n_length) ? std::bit_cast<float>(static_cast<uint32_t>(c.returns[0])) : 0.0f;
}

bool route_end(int slot, Point& out)
{
    Call count;
    count.push_i32(slot);
    if (!count.run(n_count) || static_cast<int32_t>(count.returns[0]) < 1)
        return false;
    int last = static_cast<int32_t>(count.returns[0]) - 1;
    alignas(16) float at[4] = {};
    Call point;
    point.push_i32(slot);
    point.push_u64(reinterpret_cast<uint64_t>(&last));
    point.push_u64(reinterpret_cast<uint64_t>(at));
    if (!point.run(n_point) || !(point.returns[0] & 0xFF))
        return false;
    out = {at[0], at[1], at[2]};
    return true;
}

void stop_route(int slot)
{
    Call c;
    c.push_i32(slot);
    c.run(n_stop);
}

bool blip_coords(int32_t blip, Point& out)
{
    Call c;
    c.push_i32(blip);
    if (!c.run(n_blip_coords))
        return false;
    out = {std::bit_cast<float>(static_cast<uint32_t>(c.returns[0])),
           std::bit_cast<float>(static_cast<uint32_t>(c.returns[0] >> 32)),
           std::bit_cast<float>(static_cast<uint32_t>(c.returns[1]))};
    return true;
}

void move_blip(int32_t blip, Point to)
{
    Call c;
    c.push_i32(blip);
    c.push_point(to);
    c.run(n_set_blip_coords);
}

// --- route hooks and their shared state ---

std::mutex g_seen_lock;
struct Seen {
    uint8_t request[kRequestBytes];
    uint8_t destination[kDestinationBytes];
    uintptr_t manager;
    int32_t waypoint;
    bool fresh;
};
Seen g_seen{};
int32_t g_answer_for = 0, g_helper = 0;
int32_t g_rules_for = 0;
uint32_t g_game_rules = 0, g_game_kinds = 0;

void apply_rules(uint8_t* request)
{
    if (g_wheel == Wheel::Other)
        return; // the game's own rules: a driver of the game's may go by this route
    const uint32_t now = settings();
    uint32_t rules = 0;
    std::memcpy(&rules, request + kRules, 4);
    if (now & 2)
        rules &= ~kOneWay;
    if (now & 4)
        rules |= kByDistance;
    std::memcpy(request + kRules, &rules, 4);
    if ((now & 8) && !g_with_highways) {
        uint32_t kinds = 0;
        std::memcpy(&kinds, request + kKinds, 4);
        kinds &= ~kHighway;
        std::memcpy(request + kKinds, &kinds, 4);
    }
}

// Runs before the title's start_route(manager, request): the same work as the
// Windows mod's detour. rcx is the manager, rdx the request.
void start_route_before(uintptr_t, pengvin_regs_t* regs)
{
    if (!H || g_disabled || !regs)
        return;
    const uintptr_t request_ptr = static_cast<uintptr_t>(regs->rdx);
    const uintptr_t manager = static_cast<uintptr_t>(regs->rcx);
    if (!request_ptr)
        return;
    uint8_t request[kRequestBytes];
    if (!mem_read(request_ptr, request, sizeof request))
        return;
    const uint8_t slot = request[kSlot];
    if (slot == kWaypointSlot) {
        uint64_t destination_ptr = 0;
        std::memcpy(&destination_ptr, request + kDestination, 8);
        if (destination_ptr) {
            uint8_t destination[kDestinationBytes];
            if (mem_read(destination_ptr, destination, sizeof destination) && destination[8] == kBlipKind) {
                int32_t blip = 0;
                std::memcpy(&blip, destination + 0x10, 4);
                bool write_destination = false;
                {
                    std::lock_guard<std::mutex> lock(g_seen_lock);
                    if (blip != g_rules_for && blip != g_helper) {
                        g_rules_for = blip;
                        std::memcpy(&g_game_rules, request + kRules, 4);
                        std::memcpy(&g_game_kinds, request + kKinds, 4);
                    } else {
                        std::memcpy(request + kRules, &g_game_rules, 4);
                        uint32_t kinds = 0;
                        std::memcpy(&kinds, request + kKinds, 4);
                        kinds = (kinds & ~kHighway) | (g_game_kinds & kHighway);
                        std::memcpy(request + kKinds, &kinds, 4);
                    }
                    if (blip == g_answer_for && g_helper) {
                        // The game asks again for a pin already answered.
                        const int32_t helper = g_helper;
                        std::memcpy(destination + 0x10, &helper, 4);
                        write_destination = true;
                    } else if (blip != g_helper) {
                        std::memcpy(g_seen.request, request, kRequestBytes);
                        std::memcpy(g_seen.destination, destination, kDestinationBytes);
                        g_seen.manager = manager;
                        g_seen.waypoint = blip;
                        g_seen.fresh = true;
                    }
                }
                if (write_destination)
                    mem_write(destination_ptr + 0x10, destination + 0x10, 4);
            }
        }
        apply_rules(request);
        mem_write(request_ptr + kRules, request + kRules, 4);
        mem_write(request_ptr + kKinds, request + kKinds, 4);
    }
}

void drop_helper()
{
    int32_t blip = 0;
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        blip = g_helper;
        g_helper = g_answer_for = 0;
    }
    if (!blip)
        return;
    Call c;
    c.push_u64(reinterpret_cast<uint64_t>(&blip)); // REMOVE_BLIP takes the variable and zeroes it
    c.run(n_remove_blip);
}

// Starts a route in `slot` to blip `to`, with the rules of the waypoint's own request.
void ask(const Seen& from, int slot, int32_t to)
{
    uint8_t request[kRequestBytes], destination[kDestinationBytes];
    std::memcpy(request, from.request, kRequestBytes);
    std::memcpy(destination, from.destination, kDestinationBytes);
    std::memcpy(destination + 0x10, &to, 4);
    request[kSlot] = static_cast<uint8_t>(slot);
    apply_rules(request);
    if (slot != kWaypointSlot)
        request[kShow] = request[kShow + 1] = 0;
    const uint8_t* at = destination;
    std::memcpy(request + kDestination, &at, 8);
    // As a native that starts a route does it: holding the natives' lock.
    const uint64_t lock = base() + kNativeLockRva;
    if (!win_call(base() + kLockEnterRva, {lock})) {
        logf("the route start's lock could not be taken");
        return;
    }
    uint32_t sig = 0;
    const bool ok = win_call(base() + kStartInnerRva,
                             {static_cast<uint64_t>(from.manager), reinterpret_cast<uint64_t>(request)}, nullptr, &sig);
    win_call(base() + kLockLeaveRva, {lock});
    if (!ok)
        logf("the route start's inner call faulted (signal %u)", sig);
}

enum class Phase { Idle, Baseline, Trial };
Phase g_phase = Phase::Idle;
Seen g_job{};
Point g_pin, g_best;
float g_game_length = 0.0f, g_game_end = 0.0f, g_best_length = 0.0f;
int g_trial = 0;
uint64_t g_trial_began = 0, g_trials_began = 0, g_settings_read = 0, g_asked = 0;
bool g_clear = false;
bool g_have_job = false;
uint32_t g_settings = ~0u;
uint32_t g_paused_plan = ~0u;

Point trial_point(int trial)
{
    const float ring = kRings[trial / kDirections];
    static constexpr int kOrder[kDirections] = {0, 4, 2, 6, 1, 5, 3, 7}; // opposite sides first
    const float angle = 6.2831853f * static_cast<float>(kOrder[trial % kDirections]) / kDirections;
    return {g_pin.x + ring * std::cos(angle), g_pin.y + ring * std::sin(angle), g_pin.z};
}

void begin_trial()
{
    stop_route(kTrialSlot);
    move_blip(g_helper, trial_point(g_trial));
    ask(g_job, kTrialSlot, g_helper);
    g_trial_began = now_ms();
}

void finish()
{
    stop_route(kTrialSlot);
    g_phase = Phase::Idle;
    const float gain = g_game_length - g_best_length;
    if (g_best_length <= 0.0f || gain < kMinGain || gain < g_game_length * kMinGainShare) {
        logf("kept the game's route, %.0f m (best other %.0f m, %.1f s)", g_game_length, g_best_length,
             (now_ms() - g_trials_began) / 1000.0);
        drop_helper();
        return;
    }
    move_blip(g_helper, g_best);
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        g_answer_for = g_job.waypoint;
    }
    ask(g_job, kWaypointSlot, g_helper);
    logf("route %.0f m instead of %.0f m, aimed %.0f m from the pin (%.1f s)", g_best_length, g_game_length,
         std::hypot(g_best.x - g_pin.x, g_best.y - g_pin.y), (now_ms() - g_trials_began) / 1000.0);
}

bool g_aside = false;     // the waypoint's route has been left to the game: the player is not driving
bool g_take_over = false; // the player drives again: plan the route again

bool waypoint_active()
{
    Call active;
    return active.run(n_waypoint_active) && (active.returns[0] & 0xFF);
}

// The tick while the player is not driving. The first one ends the better-side search, takes the
// helper blip away and gives the pin the route the game would have planned; the later ones only
// Defined with the stops and planning code below; the tick above it uses them.
extern std::atomic<bool> g_route_ours;
bool past_stops_now();
bool to_go_round();
bool replan_wanted();

// keep the newest request, for when the player drives again.
void stand_aside(bool fresh)
{
    if (fresh)
        g_have_job = true;
    if (g_aside)
        return;
    g_aside = true;
    g_take_over = false;
    const bool planned = settings() != 0 || g_helper || g_route_ours; // else the route is the game's own already
    if (g_phase == Phase::Trial)
        stop_route(kTrialSlot);
    drop_helper();
    g_phase = Phase::Idle;
    if (g_have_job && !waypoint_active())
        g_have_job = false;
    if (g_have_job && planned)
        ask(g_job, kWaypointSlot, g_job.waypoint);
    logf("the player is not driving: the route is left to the game");
}

void on_tick()
{
    const bool paused_plan = g_paused_plan != ~0u; // that plan was the route alone: do it over, with the better side
    g_paused_plan = ~0u;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        fresh = g_seen.fresh;
        if (fresh) {
            g_job = g_seen;
            g_seen.fresh = false;
        }
    }
    if (g_wheel == Wheel::Other) {
        stand_aside(fresh);
        return;
    }
    if (g_aside) {
        g_aside = false;
        g_take_over = settings() != 0 || to_go_round(); // kept over a fresh request, which was let through unchanged
        logf("the player is driving");
    }
    if (fresh) { // a new pin: whatever was going on is for the old one
        if (g_phase == Phase::Trial)
            stop_route(kTrialSlot);
        drop_helper();
        g_phase = Phase::Baseline;
        g_have_job = true;
        g_with_highways = false;
        g_asked = now_ms();
        logf("waypoint %x", g_job.waypoint);
        return;
    }

    bool changed = false;
    if (const uint64_t at = now_ms(); at - g_settings_read >= 500) { // twice a second
        g_settings_read = at;
        const uint32_t now = settings();
        changed = now != g_settings && g_settings != ~0u;
        if (now != g_settings)
            logf("settings: best side %s, wrong-way roads %s, %s, highways %s", now & 1 ? "on" : "off", now & 2 ? "on" : "off",
                 now & 4 ? "shortest" : "quickest", now & 8 ? "avoided" : "allowed");
        g_settings = now;
    }
    changed = replan_wanted() || changed || paused_plan || g_take_over;
    g_take_over = false;
    if (g_phase == Phase::Idle && !g_helper && !(changed && g_have_job))
        return;

    if (!waypoint_active()) { // the pin is gone
        if (g_phase == Phase::Trial)
            stop_route(kTrialSlot);
        drop_helper();
        g_phase = Phase::Idle;
        g_have_job = false;
        return;
    }
    if (changed) { // plan the pin's route again under the new settings
        if (g_phase == Phase::Trial)
            stop_route(kTrialSlot);
        drop_helper();
        g_with_highways = false;
        g_asked = now_ms();
        ask(g_job, kWaypointSlot, g_job.waypoint);
        g_phase = Phase::Baseline;
        logf("planning again");
        return;
    }

    if (g_phase == Phase::Baseline) { // no route is planned on foot: this waits for as long as it takes
        if (!route_ready(kWaypointSlot)) {
            // On foot the slot stays pending. Not pending and no route: there is none off the highways.
            if ((g_settings & 8) && !g_with_highways && now_ms() - g_asked > 1500 && !slot_flag(n_has, kWaypointSlot)
                && !slot_flag(n_pending, kWaypointSlot)) {
                g_with_highways = true;
                g_asked = now_ms();
                ask(g_job, kWaypointSlot, g_job.waypoint);
                logf("no route off the highways: planning with them");
            }
            return;
        }
        g_game_length = route_length(kWaypointSlot);
        g_phase = Phase::Idle;
        logf("route %.0f m", g_game_length);
        if (!(settings() & 1) || g_route_ours || past_stops_now()) // a side of its own would undo what was planned
            return;
        Point game_end;
        if (g_game_length < kTooShort || !blip_coords(g_job.waypoint, g_pin) || !route_end(kWaypointSlot, game_end))
            return;
        g_game_end = std::hypot(game_end.x - g_pin.x, game_end.y - g_pin.y);
        Call add;
        add.push_u32(kHelperStyle);
        add.push_point(g_pin);
        const int32_t helper = add.run(n_add_blip) ? static_cast<int32_t>(add.returns[0]) : 0;
        if (!helper) {
            logf("no helper blip");
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_seen_lock);
            g_helper = helper;
        }
        Call hide; // the helper is ours, not the player's: hidden, and no size in case it is not
        hide.push_i32(helper);
        hide.push_u32(kHiddenModifier);
        if (!hide.run(n_blip_modifier) || !(hide.returns[0] & 0xFF))
            logf("the helper blip did not take the hidden modifier");
        Call shrink;
        shrink.push_i32(helper);
        shrink.push_f32(0.0f);
        shrink.run(n_blip_scale);
        g_best_length = 0.0f;
        g_trial = 0;
        g_clear = false;
        g_trials_began = now_ms();
        g_phase = Phase::Trial;
        begin_trial();
    } else if (g_phase == Phase::Trial) {
        const bool ready = route_ready(kTrialSlot);
        if (!ready && now_ms() - g_trial_began < kTrialMs)
            return;
        Point end;
        if (ready && route_end(kTrialSlot, end) && std::hypot(end.x - g_pin.x, end.y - g_pin.y) <= g_game_end + kEndSlack) {
            const float length = route_length(kTrialSlot);
            if (length > 0.0f && (g_best_length <= 0.0f || length < g_best_length)) {
                g_best_length = length;
                g_best = trial_point(g_trial);
                g_clear = length < g_game_length * (1.0f - kClearGain);
            }
        }
        // Done early when a trial was clearly the better side, or the near ring found a gain at all.
        const bool gain = g_best_length > 0.0f && g_game_length - g_best_length >= kMinGain
            && g_game_length - g_best_length >= g_game_length * kMinGainShare;
        if (++g_trial < kTrials && !g_clear && !(gain && g_trial % kDirections == 0))
            begin_trial();
        else
            finish();
    }
}

// While the game is paused no script runs, so no script tick comes. This runs
// from the game's frame function: twice a second, when the settings are not the
// ones the route was last planned for, plan the pin's route again.
void paused_tick()
{
    static uint64_t read = 0;
    const uint64_t at = now_ms();
    if (g_wheel == Wheel::Other) // not driving: no setting changes the route
        return;
    const bool stops = g_settings != ~0u && replan_wanted();
    if (!stops && at - read < 500)
        return;
    read = at;
    const uint32_t now = settings();
    if (g_settings == ~0u) { // no script tick yet: these are the settings the game planned with
        g_settings = now;
        return;
    }
    if (!stops && now == (g_paused_plan != ~0u ? g_paused_plan : g_settings))
        return;
    Seen pin{};
    {
        std::lock_guard<std::mutex> lock(g_seen_lock);
        pin = g_seen; // the pin may have been set on this very map
    }
    Call active;
    if (!pin.manager || !active.run(n_waypoint_active) || !(active.returns[0] & 0xFF))
        return;
    g_paused_plan = now;
    ask(pin, kWaypointSlot, pin.waypoint);
    logf("%s changed with no script tick (the game paused, or no tick yet): planning again", stops ? "the stops" : "settings");
}

// Ten times a second: whether the player is at the wheel. A fault here ends the test, not the
// routing: x3GPS then treats every route as the player's, as it did before it had the test.
void who_drives()
{
    static bool broken = false;
    const uint64_t at = now_ms();
    if (broken || at - g_who_read < 100)
        return;
    g_who_read = at;
    auto call = [](uint32_t native, Call& c) {
        Frame frame{c.args, c.returns, c.count, 0};
        if (native_call(base() + native, &frame))
            return true;
        broken = true;
        g_wheel = Wheel::Unknown;
        logf("the native at %x faulted: x3GPS cannot tell who drives, taxi rides included", native);
        return false;
    };
    Call me, in, seat;
    if (!call(n_player_ped, me) || !(me.returns[0] | me.returns[1]))
        return; // no player now: as it was
    in.push_u64(me.returns[0]); // an entity handle is two cells
    in.push_u64(me.returns[1]);
    in.push_u64(0); // the vehicle the player is in now, not the last one
    if (!call(n_vehicle_in, in))
        return;
    g_vehicle[0] = g_vehicle[1] = 0;
    if (!(in.returns[0] | in.returns[1])) {
        g_wheel = Wheel::Other;
        return;
    }
    seat.push_u64(in.returns[0]);
    seat.push_u64(in.returns[1]);
    seat.push_i32(-1); // the driver's
    if (!call(n_seat, seat))
        return;
    const bool player = seat.returns[0] == me.returns[0] && seat.returns[1] == me.returns[1];
    g_wheel = player ? Wheel::Player : Wheel::Other;
    if (player)
        g_vehicle[0] = in.returns[0], g_vehicle[1] = in.returns[1];
}

// Twice a second: whether the player's vehicle is a bicycle or a scooter.
constexpr float kScooterSpeed = 30.0f;
void small_bike()
{
    static uint64_t read = 0, model_was = 0;
    const uint64_t at = now_ms();
    if (at - read < 500 || avoid_highways() != 1)
        return;
    read = at;
    Call vehicle, model;
    if (!vehicle.run(n_last_vehicle) || !(vehicle.returns[0] | vehicle.returns[1]))
        return;
    model.push_u64(vehicle.returns[0]); // an entity handle is two cells
    model.push_u64(vehicle.returns[1]);
    if (!model.run(n_model) || model.returns[0] == model_was)
        return;
    model_was = model.returns[0];
    Call bicycle, bike, speed;
    bicycle.push_u64(model_was);
    bike.push_u64(model_was);
    speed.push_u64(vehicle.returns[0]);
    speed.push_u64(vehicle.returns[1]);
    const bool is_bicycle = bicycle.run(n_is_bicycle) && (bicycle.returns[0] & 0xFF);
    const bool is_bike = bike.run(n_is_bike) && (bike.returns[0] & 0xFF);
    const float top = speed.run(n_top_speed) ? std::bit_cast<float>(static_cast<uint32_t>(speed.returns[0])) : 0.0f;
    g_small_bike = is_bicycle || (is_bike && top > 0.0f && top < kScooterSpeed);
    logf("vehicle %llx: %s, top speed %.1f m/s: %s", static_cast<unsigned long long>(model_was),
         is_bicycle ? "a bicycle" : is_bike ? "a motorbike" : "not a bike", top, g_small_bike ? "kept off highways" : "highways allowed");
}

// --- the minimap's zoom ---
//
// The minimap manager (a global pointer) points at the radar config in use at
// +0x498: a row of floats behind a name hash, of which the first is the zoom,
// larger being closer. The zoom is that float times the setting, put back when
// the setting goes or the game changes config.
constexpr uint32_t kMinimapManagerRva = 0x74FC260;
constexpr std::size_t kRadarConfig = 0x498;
uintptr_t g_zoom_at = 0; // the float that is changed now
float g_zoom_was = 0.0f, g_zoom_put = 0.0f;
int g_zoom_percent = 100;
uint64_t g_zoom_read = 0;

bool zoom(int percent)
{
    uintptr_t manager = 0;
    if (!rd(base() + kMinimapManagerRva, manager)) {
        g_zoom_at = 0;
        return false;
    }
    uintptr_t now = 0;
    if (manager && !rd(manager + kRadarConfig, now))
        now = 0;
    if (g_zoom_at && (g_zoom_at != now || percent != g_zoom_percent)) {
        float held = 0.0f;
        if (rd(g_zoom_at, held) && held == g_zoom_put) // else the game wrote it since: leave its value
            wr(g_zoom_at, g_zoom_was);
        g_zoom_at = 0;
    }
    if (now && !g_zoom_at && percent != 100) {
        float held = 0.0f;
        if (rd(now, held) && held > 0.01f && held < 1000.0f) {
            g_zoom_was = held;
            g_zoom_put = held * static_cast<float>(percent) / 100.0f;
            if (wr(now, g_zoom_put))
                g_zoom_at = now;
        }
    }
    g_zoom_percent = percent;
    return true;
}

#include "minimap.inc"

// Five times a second: the zoom for on foot or for driving, in percent of the game's own.
void minimap()
{
    const uint64_t at = now_ms();
    if (at - g_zoom_read < 200)
        return;
    g_zoom_read = at;
    minimap_settings();
    north(kMinimapManagerRva);
    auto setting = [](pengvin_config_id_t id) {
        const int percent = cfg_int(id, 100);
        return percent < 20 || percent > 500 ? 100 : percent;
    };
    const int foot = setting(cfg.minimap_zoom), driving = setting(cfg.minimap_zoom_driving);
    int want = foot;
    if (foot != driving) {
        Call me;
        if (!me.run(n_player_ped) || !(me.returns[0] | me.returns[1]))
            return; // no player yet
        Call in;
        in.push_u64(me.returns[0]); // an entity handle is two cells
        in.push_u64(me.returns[1]);
        in.push_u64(0);
        in.push_u64(0);
        in.push_u64(0);
        if (in.run(n_in_vehicle) && (in.returns[0] & 0xFF))
            want = driving;
    }
    if (want != g_zoom_percent)
        logf("minimap zoom %d %%", want);
    if (!zoom(want))
        logf("the minimap's config was not there to change");
}

// --- route arrows: the game's own race chevrons along the waypoint's route ---
//
// How the game's icons work is from Route Arrows by SpysyWeeb (MIT); the code
// is x3GPS's own. This is a direct port of src/arrows.inc.

// The GPS manager's route slots, one after another: slot 0 is the waypoint's, slot 1 a
// mission's, slot 2 RydeMe's, slot 3 x3GPS's trials. A slot's point count, its points and
// how its route is planned: through a list of points is a race's course.
constexpr uint32_t kGpsPtrRva = 0x7BC7E88, kGpsManagerRva = 0x7457D40;
constexpr std::size_t kGpsSlots = 0x30, kGpsCount = 0x10, kGpsPoints = 0xA0;
constexpr std::size_t kGpsSlotSize = 0x2FB90, kGpsKind = 0x2F990;
constexpr uint8_t kGpsThroughPoints = 3;
constexpr int32_t kGpsMost = 2559;
constexpr int kMissionSlot = 1;

// The game's own directions for a slot's route: count and pointer, 16 bytes each
// ({point, points, kind, side}; from GPS HUD by garuspl). Kind 0 straight, 3 keep,
// 7 arrive, 2/4/5 turns, 6 U-turn; side 1 right, 2 left.
constexpr std::size_t kGpsTurnCount = 0x84, kGpsTurnList = 0x88;
struct GpsTurn {
    uint32_t point, points, kind, side;
};
static_assert(sizeof(GpsTurn) == 16);
constexpr uint32_t kGpsStraight = 0, kGpsKeep = 3, kGpsArrive = 7;
constexpr uint32_t kGpsRight = 1, kGpsLeft = 2;
constexpr uint32_t kGpsTurnsMost = 64;

constexpr uint32_t kIconSlotsRva = 0x914B7E0, kIconFreeRva = 0x914B3D0, kIconsInUseRva = 0x914B5D8;
constexpr int kIconSlots = 128, kIconSpare = 32;
constexpr std::size_t kIconSlot = 0x150, kIconPlace = 0x120;
constexpr uint32_t kIconCreateRva = 0x39F9760, // int (const IconDesc*): the slot, or -1
    kIconNumberRva = 0x39F9E60,                // void (int slot, float size, int part)
    kIconStateRva = 0x39F4780,                 // void (int slot, const IconStates*)
    kIconRemoveRva = 0x39F4620,                // void (int slot, bool later, u32 exit state, bool free the slot)
    kIconFadeRva = 0x39FA040;                  // void (int slot, float strength)
struct IconSig {
    uint32_t rva;
    uint8_t bytes[7];
};
constexpr IconSig kIconSigs[] = {
    {0x39F9786, {0x48, 0x8D, 0x0D, 0x63, 0x70, 0x76, 0x05}}, {0x39F9E78, {0x48, 0x8D, 0x0D, 0x71, 0x69, 0x76, 0x05}},
    {0x39F4792, {0x48, 0x8D, 0x0D, 0x57, 0xC0, 0x76, 0x05}}, {0x39F4630, {0x48, 0x8D, 0x0D, 0xB9, 0xC1, 0x76, 0x05}},
    {0x39FA04D, {0x48, 0x8D, 0x0D, 0x9C, 0x67, 0x76, 0x05}},
};
constexpr uint32_t kRaceChevron = 0xC7928B7E;
constexpr uint32_t kOurChevron = 0x6538C6CC;
constexpr uint32_t kStateShown = 0xB68B7FF0, kStatePulse = 0x622421C8;
struct IconDesc { // what create reads: the model's x (the way it points), y (up from the road), z (its width), its place
    uint32_t kind, pad[3];
    float x[4], y[4], z[4], at[4];
};
static_assert(sizeof(IconDesc) == 0x50);
struct IconStates {
    uint32_t room, count;
    const uint32_t* names;
    uint8_t flag;
};

constexpr uint32_t kIconKindsRva = 0x914B398, kIconKindCountRva = 0x914B3A0;
constexpr int kNameSpots = 12, kKickSpots = 2;
constexpr uint32_t kKickGame = 0x3E800000, kKickNone = 0;
constexpr uint32_t kArrowColours[][3] = {
    {0x2799C363, 0xEC43F4EE, 0x9F9CF4D7}, // Route: the minimap line's
    {0x067FA8F3, 0x067FA8F3, 0x067FA8F3}, // White
    {0x95D04BEA, 0xD41CAB1D, 0xD41CAB1D}, // Yellow
    {0x598C0DF7, 0x18343FD7, 0x18343FD7}, // Orange
    {0x780B9EBB, 0xD85DC4C1, 0xD85DC4C1}, // Red
    {0xD19F3DF6, 0x06F77286, 0x06F77286}, // Pink
    {0x50EEBE42, 0x0CDCE4D3, 0x0CDCE4D3}, // Purple
    {0x2601BEE4, 0x618870FF, 0x618870FF}, // Blue
    {0xFD7C0139, 0x1D1F793F, 0x1D1F793F}, // Green
    {0x291B1928, 0x561646E4, 0x7B587834}, // Race pink: the game's own
};
constexpr int kArrowColourCount = static_cast<int>(std::size(kArrowColours));
constexpr uint8_t kNamePlaces[kNameSpots] = {1, 0, 1, 0, 0, 2, 1, 0, 0, 0, 1, 0};

constexpr uint32_t n_coords = 0x03C09D00, // ENTITY::GET_ENTITY_COORDS
    n_ground = 0x03E85910,                // MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD
    n_speed = 0x03C0A900,                 // ENTITY::GET_ENTITY_SPEED
    n_indicator = 0x04A938A0;             // VEHICLE::SET_VEHICLE_INDICATOR_LIGHTS (vehicle, left, on)

// --- route planning and stops (upstream 0.5.0 route.inc / stops.inc / heat.inc), in PengVIn form ---
constexpr int kStopsOn = 0, kStopsNoClicks = 1, kStopsOff = 2;
constexpr int kFindUnknown = -1, kFindNone = -2;
enum { kAutoOff = 0, kAutoOn = 1, kAutoNoCar = 2, kAutoNoRoute = 3, kAutoNotHere = 4 };
enum class Do { Nothing, Clear, Order, Nearest, Along, Drive };
constexpr int kPlaceKindCount = 19;
int x3gps_auto();

// Compatibility for the Windows-shaped code in the three upstream includes.
struct SRWLOCK {
    std::mutex m;
};
#define SRWLOCK_INIT {}
inline void AcquireSRWLockExclusive(SRWLOCK* lock) { lock->m.lock(); }
inline void ReleaseSRWLockExclusive(SRWLOCK* lock) { lock->m.unlock(); }
#define GetTickCount64() now_ms()
#define g_base (base())

#include "route.inc"
#include "stops.inc"
#include "heat.inc"

#undef g_base
#undef GetTickCount64

void x3gps_do(Do what) { g_do = what; }
int x3gps_stops() { return g_stops_state.load(); }
int x3gps_find_metres()
{
    g_menu_open_at = now_ms(); // measured only for as long as someone looks
    return g_find_metres;
}

bool past_stops_now() // the route goes past stops
{
    const Locked hold(g_route_lock);
    return !g_stops.empty();
}
bool to_go_round() // there is something to plan the route for that the game does not know
{
    const Locked hold(g_route_lock);
    return g_route_works && (!g_stops.empty() || !g_police.empty());
}

constexpr int kArrowMost = 67;
constexpr int kLineMost = 384;
constexpr int kLayPerTick = 4;
constexpr float kArrowSize = 2.0f;
constexpr float kHalfThick = 0.043f;
constexpr float kFirst = 8.0f;
constexpr float kGone = 3.0f;
constexpr float kFadeOver = 8.0f;
constexpr float kOffLine = 0.75f;
constexpr float kSmooth = 5.0f;
constexpr float kProbeAbove = 2.0f, kGroundWithin = 3.0f;
constexpr float kNoGroundLift = 0.2f;
constexpr int kFull = 8;             // strength steps
constexpr int kFarSteps = 12;        // far-arrow fade steps
constexpr float kFarFrom = 0.25f, kFarLeast = 0.2f;
constexpr int kShowAll = 0, kShowFewer = 1, kShowTurns = 2;
constexpr float kNearBefore = 60.0f, kNearAfter = 15.0f, kFewer = 4.0f;
constexpr uint64_t kStoppedMs = 10000;
// The game empties a slot for a moment when it plans that route anew: the arrows wait this
// long before leaving the waypoint's route for a mission's, and before a mission's counts as gone.
constexpr uint64_t kOwnHeldMs = 2000, kMissionHeldMs = 750;
constexpr float kMissionNear = 50.0f; // a mission's route further than this from the car is not one to follow yet

constexpr int kSignMost = 3;         // chevrons over turns at one time
constexpr float kSignReach = 150.0f; // metres ahead of the car
constexpr float kSignSize = 5.0f;    // about 3.5 m wide
constexpr float kSignHeight = 5.0f;  // above the road
constexpr float kTurnReach = 230.0f; // turns looked for this far along
constexpr float kBendOver = 15.0f;
constexpr float kBendTold = 25.0f;
constexpr float kBendAlone = 50.0f;
constexpr float kToldBefore = 45.0f;
constexpr float kForkBefore = 30.0f, kForkAfter = 40.0f, kBendFork = 10.0f;
constexpr float kSameTurn = 6.0f;
constexpr float kSignKept = 30.0f;
constexpr float kSignalSeconds = 4.0f, kSignalLeast = 30.0f, kSignalMost = 150.0f; // when to signal, in seconds and metres before a turn
constexpr float kTurnDone = 15.0f;   // the signal stays on until the car is this far from where the turn began
constexpr float kOffRoute = 25.0f;   // no signals this far from the route

struct ArrowSet {
    bool on = true, line = false, pulse = true, mission = true, signs = true, signals = true, chime = true;
    int colour = 7, mission_colour = 9, spacing = 5, reach = 200, voice = 1, volume = 20;
    int opacity = 100, size = 100, show = kShowAll; // opacity/size in percent
    bool far_fade = false;
};
struct Arrow {
    int slot = -1;
    float at[3]{};
    Point anchor;
    Point pos;
    float dx = 0.0f, dy = 0.0f;
    float ahead = 0.0f;
    bool grounded = false;
    uint8_t phase = 0, shown = 0; // shown: the strength the game was told, in percent
    int side = 0; // a sign's: which way its turn goes
};
struct Turn {
    Point at;          // the middle of its bend; for a keep, where the fork begins
    float s = 0.0f;    // that, in metres along the line
    int side = 0;      // 1 left, -1 right
    bool keep = false; // keep to that side (a fork, an exit), not a turn
    float angle = 0.0f; // how much it turns, in degrees
};
struct Signal {
    int side = 0; // what to signal: 1 left, -1 right, 0 nothing
    Point at;     // the turn it is for
};
struct Want {
    Point anchor, pos;
    float dx, dy, ahead;
};

ArrowSet g_set;
Arrow g_arrows[kArrowMost], g_signs[kSignMost];
Turn g_turns[kGpsTurnsMost]; // the turns on the part of the route read, nearest first
int g_turn_n = 0;
float g_turn_reach = kTurnReach;
bool g_line_whole = false;
Signal g_signal;
int g_signalled = 0;                // the side whose indicator is on now
uint64_t g_signalled_on[2] = {};    // and the vehicle it is on
uint64_t g_signalled_at = 0;
bool g_signals_dead = false;
Want g_wants[kArrowMost];
int g_want_n = 0, g_want_next = 0;
Point g_line[kLineMost];
float g_line_at[kLineMost];
int g_line_n = 0;
bool g_arrows_dead = false, g_arrows_live = false, g_driving = false, g_route = false, g_pending = false;
int g_colour = -2;
uintptr_t g_names[kNameSpots] = {};
uintptr_t g_kicks[kKickSpots] = {};
uint32_t g_names_was[kNameSpots] = {};
uintptr_t g_thunk_number = 0, g_thunk_fade = 0;
int g_strength = 0, g_target = 0, g_serial = 0, g_reground = 0, g_arrows_out = 0;
uint64_t g_set_read = 0, g_looked = 0, g_state_read = 0, g_layout_at = 0, g_still_since = 0, g_pulse_step = 0,
         g_reground_at = 0;
Point g_layout_car, g_still_at;
int g_follow = kWaypointSlot; // the slot whose route the arrows lie along
uint64_t g_own_held = 0, g_mission_held = 0; // when each was last seen to hold a route

float flat(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

// Natives new to x3GPS with the arrows: one that faults ends the arrows, not the routing.
bool arrow_native(uint32_t native, Call& c)
{
    Frame frame{c.args, c.returns, c.count, 0};
    if (native_call(base() + native, &frame))
        return true;
    g_arrows_dead = true;
    logf("arrows: the native at %x faulted: no arrows until the game restarts", native);
    return false;
}

bool icon_call(uintptr_t func, std::initializer_list<uint64_t> args, uint64_t* out_rax = nullptr)
{
    uint32_t sig = 0;
    if (win_call(func, args, out_rax, &sig))
        return true;
    g_arrows_dead = true;
    logf("arrows: the game's icon call at %llx faulted: no arrows until the game restarts",
         static_cast<unsigned long long>(func - base()));
    return false;
}

uintptr_t icon_slot(int slot) { return base() + kIconSlotsRva + static_cast<uintptr_t>(slot) * kIconSlot; }

// --- the route's line ---

// Where route slot `slot` is.
bool route_slot(int slot, uintptr_t& out)
{
    uintptr_t manager = 0;
    if (!rd(base() + kGpsPtrRva, manager) || manager != base() + kGpsManagerRva)
        return false;
    uintptr_t first = 0;
    if (!rd(manager + kGpsSlots, first) || !first)
        return false;
    out = first + static_cast<uintptr_t>(slot) * kGpsSlotSize;
    return true;
}

Point line_point(float s);
float along_line(Point q, float least, float most, float& off);

// The turns of the route just read into g_line. Its shape says where they are: every stretch that bends
// enough is one turn, in the middle of the bend. The game's own directions say where a junction is: near
// one a smaller bend counts.
float bend(float s, float before, float after)
{
    const Point a = line_point(s - before), b = line_point(s), c = line_point(s + after);
    const float ix = b.x - a.x, iy = b.y - a.y, ox = c.x - b.x, oy = c.y - b.y;
    if (std::hypot(ix, iy) < 3.0f || std::hypot(ox, oy) < 3.0f)
        return 0.0f;
    return std::atan2(ix * oy - iy * ox, ix * ox + iy * oy) * 57.29578f;
}

void find_turns(const GpsTurn* list, uint32_t count)
{
    g_turn_n = 0;
    if (g_line_n < 2)
        return;
    Turn told[kGpsTurnsMost];
    int told_n = 0;
    for (uint32_t i = 0; list && count <= kGpsTurnsMost && i < count; ++i) {
        const GpsTurn t = list[i];
        if (t.point < static_cast<uint32_t>(g_line_n) && t.kind != kGpsStraight && t.kind < kGpsArrive
            && (t.side == kGpsLeft || t.side == kGpsRight))
            told[told_n++] = {g_line[t.point], g_line_at[t.point], t.side == kGpsLeft ? 1 : -1, t.kind == kGpsKeep};
    }
    const float last = std::min(g_line_at[g_line_n - 1], g_turn_reach);
    float sum = 0.0f, weight = 0.0f, tail = 0.0f;
    for (float s = kBendOver; s <= last; s += 2.0f) {
        const float angle = bend(s, kBendOver, kBendOver), much = std::fabs(angle);
        if (much < kBendTold)
            continue;
        const Turn* by = std::find_if(told, told + told_n, [&](const Turn& t) { return s > t.s - kBendOver && s < t.s + kToldBefore; });
        const bool is_told = by < told + told_n, same = g_turn_n && s - tail < kSameTurn;
        if (!is_told && !same && much < kBendAlone)
            continue;
        int side = angle > 0.0f ? 1 : -1;
        if (much > 150.0f)
            side = same ? g_turns[g_turn_n - 1].side : is_told ? by->side : side;
        if (!same || side != g_turns[g_turn_n - 1].side) {
            if (g_turn_n == static_cast<int>(kGpsTurnsMost))
                break;
            g_turns[g_turn_n++] = {{}, s, side, false};
            sum = weight = 0.0f;
        }
        Turn& turn = g_turns[g_turn_n - 1];
        sum += s * much, weight += much, tail = s;
        turn.s = sum / weight;
        turn.at = line_point(turn.s);
        turn.angle = std::max(turn.angle, much);
    }
    const int bends = g_turn_n;
    for (int i = 0; i < told_n && g_turn_n < static_cast<int>(kGpsTurnsMost); ++i) {
        Turn t = told[i];
        t.angle = bend(t.s, kForkBefore, kForkAfter) * static_cast<float>(t.side);
        if (!t.keep || t.s > last || t.angle < kBendFork
            || std::any_of(g_turns, g_turns + bends, [&](const Turn& e) { return e.s > t.s - kBendOver && e.s < t.s + kToldBefore; }))
            continue;
        g_turns[g_turn_n++] = t;
    }
    std::sort(g_turns, g_turns + g_turn_n, [](const Turn& a, const Turn& b) { return a.s < b.s; });
}

bool same_turn(const Turn& t, int side, Point at) { return t.side == side && flat(t.at, at) < 15.0f; }

#include "talk.inc"
Talk g_talk;

void say(Words words, float speed)
{
    if (words.clip < 0 || !g_set.volume || (words.clip == kClipChime && !g_set.chime))
        return;
    voice_say(g_set.voice, g_set.volume, words.clip, words.then);
    logf("voice: clip %d%s, at %.0f m/s", words.clip, words.then < 0 ? "" : " and what follows it", speed);
}

// What to signal, the car being `here` metres along the line and `off` from it. Kept through
// the turn, and kept when the car slows down before it.
void choose_signal(Signal& now, Point car, float here, float off, float speed)
{
    const Turn* next = nullptr;
    for (int i = 0; i < g_turn_n && !next; ++i)
        if (g_turns[i].s >= here)
            next = &g_turns[i];
    const bool coming = next && now.side && same_turn(*next, now.side, now.at);
    if (off > kOffRoute) {
        now.side = 0;
    } else if (!coming && !(now.side && flat(car, now.at) < kTurnDone)) {
        const float reach = std::clamp(speed * kSignalSeconds, kSignalLeast, kSignalMost);
        now.side = 0;
        if (next && next->s - here <= reach)
            now = {next->side, next->at};
    }
}

bool read_line(float reach)
{
    g_line_n = g_turn_n = 0;
    g_line_whole = false;
    uintptr_t slot = 0;
    if (!route_slot(g_follow, slot))
        return false;
    int32_t count = 0;
    if (!rd(slot + kGpsCount, count) || count < 2 || count > kGpsMost)
        return false;
    const int total = std::min<int>(count, kLineMost);
    alignas(16) float points[kLineMost * 4];
    if (!mem_read(slot + kGpsPoints, points, static_cast<std::size_t>(total) * 16))
        return false;
    for (int i = 0; i < total; ++i) {
        const Point p{points[i * 4], points[i * 4 + 1], points[i * 4 + 2]};
        if (!(std::fabs(p.x) < 1e5f && std::fabs(p.y) < 1e5f && std::fabs(p.z) < 1e4f))
            return false; // the game is writing it
        g_line[i] = p;
        g_line_at[i] = i ? g_line_at[i - 1] + std::hypot(p.x - g_line[i - 1].x, p.y - g_line[i - 1].y, p.z - g_line[i - 1].z) : 0.0f;
        g_line_n = i + 1;
        if (g_line_at[i] > reach)
            break;
    }
    g_line_whole = g_line_n == count;
    uint32_t turn_count = 0;
    uintptr_t turn_list = 0;
    if (rd(slot + kGpsTurnCount, turn_count) && rd(slot + kGpsTurnList, turn_list) && turn_count > 0
        && turn_count <= kGpsTurnsMost && turn_list) {
        GpsTurn turns[kGpsTurnsMost];
        if (mem_read(turn_list, turns, static_cast<std::size_t>(turn_count) * sizeof(GpsTurn)))
            find_turns(turns, turn_count);
    } else {
        find_turns(nullptr, 0);
    }
    return g_line_n >= 2;
}

Point line_point(float s)
{
    float* end = g_line_at + g_line_n;
    const float* next = std::upper_bound(g_line_at + 1, end - 1, s);
    const int i = static_cast<int>(next - g_line_at) - 1;
    const float length = g_line_at[i + 1] - g_line_at[i];
    float t = length > 0.001f ? (s - g_line_at[i]) / length : 0.0f;
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    const Point a = g_line[i], b = g_line[i + 1];
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

float along_line(Point q, float least, float most, float& off)
{
    float best = 1e18f, at = least;
    float* end = g_line_at + g_line_n;
    int i = static_cast<int>(std::lower_bound(g_line_at + 1, end, least) - g_line_at) - 1;
    for (; i + 1 < g_line_n && g_line_at[i] <= most; ++i) {
        const Point a = g_line[i], b = g_line[i + 1];
        const float ex = b.x - a.x, ey = b.y - a.y, len2 = ex * ex + ey * ey;
        float t = len2 > 1e-6f ? ((q.x - a.x) * ex + (q.y - a.y) * ey) / len2 : 0.0f;
        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
        const float px = a.x + ex * t - q.x, py = a.y + ey * t - q.y, d2 = px * px + py * py;
        if (d2 < best && std::fabs(a.z + (b.z - a.z) * t - q.z) < 4.0f) {
            best = d2;
            at = g_line_at[i] + (g_line_at[i + 1] - g_line_at[i]) * t;
        }
    }
    off = std::sqrt(best);
    return at;
}

// --- the game's icons ---

// The slot still holds the icon we made. The game empties its icons at a new
// session and gives the slots to its own, which must not be touched.
bool ours(const Arrow& a)
{
    if (a.slot < 0 || a.slot >= kIconSlots)
        return false;
    uintptr_t held_ptr = 0;
    if (!rd(icon_slot(a.slot), held_ptr) || !held_ptr)
        return false;
    float held[3] = {};
    if (!mem_read(icon_slot(a.slot) + kIconPlace, held, sizeof held))
        return false;
    return std::fabs(held[0] - a.at[0]) < 0.01f && std::fabs(held[1] - a.at[1]) < 0.01f && std::fabs(held[2] - a.at[2]) < 0.01f;
}

void take(Arrow& a)
{
    if (a.slot < 0)
        return;
    if (ours(a))
        icon_call(base() + kIconRemoveRva, {static_cast<uint64_t>(static_cast<uint32_t>(a.slot)), 0, 0, 1});
    a.slot = -1;
    --g_arrows_out;
}

void drop_line();
void clear_arrows()
{
    for (Arrow& a : g_arrows)
        take(a);
    for (Arrow& a : g_signs)
        take(a);
    g_want_n = g_want_next = 0;
    drop_line();
}

// The road under `p`: its height, and how much it rises per metre along (dx, dy) and to the right of it.
bool ground_under(Point p, float dx, float dy, float& z, float& along, float& across)
{
    alignas(16) float found[4] = {};
    alignas(16) float normal[8] = {};
    Call c;
    c.push_point({p.x, p.y, p.z + kProbeAbove});
    c.push_u64(reinterpret_cast<uint64_t>(found));
    c.push_u64(reinterpret_cast<uint64_t>(normal));
    if (!arrow_native(n_ground, c) || !(c.returns[0] & 0xFF) || !std::isfinite(found[0]) || std::fabs(found[0] - p.z) > kGroundWithin)
        return false;
    z = found[0];
    const float nx = normal[0], ny = normal[1], nz = normal[2], length = std::hypot(nx, ny, nz);
    if (std::isfinite(length) && std::fabs(length - 1.0f) <= 0.05f && nz >= 0.5f) { // else no road's normal: level
        along = -(nx * dx + ny * dy) / nz;
        across = -(nx * dy - ny * dx) / nz;
    }
    return true;
}

bool icon_to_spare()
{
    uint32_t free_slots = 0, in_use = 0;
    if (!rd(base() + kIconFreeRva, free_slots) || !rd(base() + kIconsInUseRva, in_use))
        return false;
    return !(free_slots >= static_cast<uint32_t>(kIconSlots) || in_use >= static_cast<uint32_t>(kIconSlots - kIconSpare));
}

// Has the game make the chevron `d`, for the record `a`: d's x, y and place are set,
// its z follows from them.
bool make(Arrow& a, IconDesc& d, float size)
{
    d.kind = kOurChevron;
    d.z[0] = d.x[1] * d.y[2] - d.x[2] * d.y[1], d.z[1] = d.x[2] * d.y[0] - d.x[0] * d.y[2],
    d.z[2] = d.x[0] * d.y[1] - d.x[1] * d.y[0];
    d.at[3] = d.at[0]; // the game's own requests repeat x in the fourth place
    uint64_t rax = 0;
    if (!icon_call(base() + kIconCreateRva, {reinterpret_cast<uint64_t>(&d)}, &rax))
        return false;
    const int slot = static_cast<int>(static_cast<int32_t>(rax));
    if (slot < 0 || slot >= kIconSlots)
        return false;
    const uint32_t state = kStateShown;
    const IconStates list{1, 1, &state, 0};
    if (!icon_call(base() + kIconStateRva, {static_cast<uint64_t>(static_cast<uint32_t>(slot)), reinterpret_cast<uint64_t>(&list)}))
        return false;
    if (!g_thunk_number || !icon_call(g_thunk_number, {static_cast<uint64_t>(static_cast<uint32_t>(slot)),
                                                       std::bit_cast<uint32_t>(size), 0}))
        return false;
    a.slot = slot;
    a.at[0] = d.at[0], a.at[1] = d.at[1], a.at[2] = d.at[2];
    a.shown = 100;
    ++g_arrows_out;
    return true;
}

// Which way the sign over `t` points (x) and faces (y). It stands upright, facing the way the
// route comes in, and points to the turn's side, or half up to it for a keep left or right.
// False when the line has no direction there.
float arrow_size();
bool pose_sign(const Turn& t, IconDesc& d)
{
    const float in = t.keep ? t.s : std::max(t.s - kBendOver, kBendOver);
    const Point before = line_point(in - kBendOver), on = line_point(in);
    const float dx = on.x - before.x, dy = on.y - before.y, length = std::hypot(dx, dy);
    if (length < 1.0f)
        return false;
    const float side = static_cast<float>(t.side) * (t.keep ? 0.70710678f : 1.0f) / length;
    d.x[0] = -dy * side, d.x[1] = dx * side, d.x[2] = t.keep ? 0.70710678f : 0.0f;
    d.y[0] = -dx / length, d.y[1] = -dy / length, d.y[2] = 0.0f;
    return true;
}

bool lay_sign(Arrow& a, const Turn& t)
{
    alignas(16) IconDesc d{};
    if (!icon_to_spare() || !pose_sign(t, d))
        return false;
    float z = t.at.z, along = 0.0f, across = 0.0f;
    ground_under(t.at, 1.0f, 0.0f, z, along, across); // no road loaded there yet: the route's own height
    if (g_arrows_dead)
        return false;
    d.at[0] = t.at.x, d.at[1] = t.at.y, d.at[2] = z + kSignHeight;
    a.anchor = t.at;
    a.side = t.side;
    return make(a, d, kSignSize);
}

// Makes the chevron of `a` from its pos and direction. False when the game has none to spare.
bool lay(Arrow& a)
{
    if (!icon_to_spare())
        return false;
    float z = a.pos.z + kNoGroundLift, along = 0.0f, across = 0.0f;
    a.grounded = ground_under(a.pos, a.dx, a.dy, z, along, across);
    if (g_arrows_dead)
        return false;
    // No road is steeper than 25 degrees, or rolls more than 12: more is a kerb's or a barrier's face.
    along = along < -0.466f ? -0.466f : along > 0.466f ? 0.466f : along;
    across = across < -0.213f ? -0.213f : across > 0.213f ? 0.213f : across;
    const float c = 1.0f / std::sqrt(1.0f + along * along), l = 1.0f / std::sqrt(1.0f + along * along + across * across);
    alignas(16) IconDesc d{};
    d.x[0] = a.dx * c, d.x[1] = a.dy * c, d.x[2] = along * c; // along the road
    d.y[0] = (-a.dx * along - a.dy * across) * l, d.y[1] = (a.dx * across - a.dy * along) * l, d.y[2] = l; // the road's normal
    d.at[0] = a.pos.x;
    d.at[1] = a.pos.y;
    d.at[2] = z + 0.03f + kHalfThick * arrow_size() / l; // its underside just clear of the road
    return make(a, d, arrow_size());
}

// How big the arrows on the road are, and how strong one is ahead of the car.
float arrow_size() { return kArrowSize * static_cast<float>(g_set.size) / 100.0f; }

int strength_at(float ahead, int near_step, bool on_road)
{
    const int step = std::min(near_step, g_strength);
    if (step <= 0)
        return 0;
    float part = static_cast<float>(step * g_set.opacity) / kFull;
    if (on_road && g_set.far_fade) {
        const float far_off = std::clamp((ahead / static_cast<float>(g_set.reach) - kFarFrom) / (1.0f - kFarFrom), 0.0f, 1.0f);
        part *= 1.0f - (1.0f - kFarLeast) * std::floor(far_off * kFarSteps) / kFarSteps;
    }
    return std::max(1, static_cast<int>(std::lround(part)));
}

bool wanted_at(float s, float spacing, const float* held, int held_n)
{
    const bool near_turn = g_set.show == kShowAll
        || std::any_of(g_turns, g_turns + g_turn_n, [&](const Turn& t) { return s > t.s - kNearBefore && s < t.s + kNearAfter; });
    if (!near_turn && g_set.show == kShowTurns)
        return false;
    const float room = near_turn ? spacing * 0.5f : spacing * (kFewer - 0.1f);
    return std::none_of(held, held + held_n, [&](float at) { return std::fabs(at - s) < room; });
}

// --- the colour ---

bool kind_spots(uint32_t kind, uintptr_t* names, uintptr_t* kicks)
{
    uintptr_t table = 0;
    uint16_t kinds = 0;
    if (!rd(base() + kIconKindsRva, table) || !rd(base() + kIconKindCountRva, kinds))
        return false;
    uintptr_t def = 0;
    for (int i = 0; table && kinds <= 64 && i < kinds && !def; ++i) {
        uint32_t name = 0;
        if (!rd(table + static_cast<uintptr_t>(i) * 0x10, name))
            return false;
        if (name == kind) {
            if (!rd(table + static_cast<uintptr_t>(i) * 0x10 + 8, def))
                return false;
        }
    }
    uint32_t part_count = 0;
    if (!def || !rd(def + 0xC, part_count) || part_count != 1)
        return false;
    uintptr_t parts = 0, part = 0;
    if (!rd(def + 0x10, parts) || !parts || !rd(parts, part) || !part)
        return false;
    uintptr_t states = 0;
    uint16_t state_count = 0;
    if (!rd(part + 0x48, states) || !states || !rd(part + 0x50, state_count) || state_count > 16)
        return false;
    int n = 0, k = 0;
    for (int s = 0; s < state_count; ++s) {
        uintptr_t tracks = 0;
        if (!rd(states + static_cast<uintptr_t>(s) * 0x10 + 8, tracks) || !tracks)
            return false;
        for (const int track : {0, 5, 6}) {
            uint32_t keys = 0;
            uintptr_t key = 0;
            if (!rd(tracks + static_cast<uintptr_t>(track) * 0x10 + 4, keys)
                || !rd(tracks + static_cast<uintptr_t>(track) * 0x10 + 8, key) || keys > 8 || (keys && !key))
                return false;
            for (uint32_t i = 0; i < keys; ++i, key += 0x18) {
                if (track ? n + 2 > kNameSpots : k + 1 > kKickSpots)
                    return false;
                if (track) {
                    names[n++] = key + 0x10;
                    names[n++] = key + 0x14;
                } else {
                    kicks[k++] = key + 0x10;
                }
            }
        }
    }
    return n == kNameSpots && k == kKickSpots;
}

// Our chevron kind in colour `to`, or as the game made it (-1). Memory only: the game looks each
// name up when it uses it.
void colour(int to)
{
    if (g_colour == -2) { // find the kind's data once, and keep what the game had there
        uintptr_t race_names[kNameSpots] = {};
        uintptr_t race_kicks[kKickSpots] = {};
        bool good = kind_spots(kOurChevron, g_names, g_kicks) && kind_spots(kRaceChevron, race_names, race_kicks);
        for (int i = 0; good && i < kNameSpots; ++i)
            good = std::find(std::begin(race_names), std::end(race_names), g_names[i]) == std::end(race_names);
        for (int i = 0; good && i < kKickSpots; ++i) {
            uint32_t kick = 0;
            if (!rd(g_kicks[i], kick) || !(kick == kKickGame || kick == kKickNone) || g_kicks[i] == race_kicks[0]
                || g_kicks[i] == race_kicks[1])
                good = false;
        }
        if (!good) {
            logf("arrows: the chevron's colour data is not as expected: they stay the game's pink");
            g_names[0] = 0;
        } else {
            for (int i = 0; i < kNameSpots; ++i)
                if (!rd(g_names[i], g_names_was[i]))
                    good = false;
            if (!good) {
                logf("arrows: the chevron's colour data could not be read: they stay the game's pink");
                g_names[0] = 0;
            }
        }
    }
    g_colour = to;
    if (!g_names[0])
        return;
    for (int i = 0; i < kNameSpots; ++i) {
        const uint32_t value = to < 0 ? g_names_was[i] : kArrowColours[to][kNamePlaces[i]];
        wr(g_names[i], value);
    }
    for (const uintptr_t kick : g_kicks) {
        const uint32_t value = to < 0 ? kKickGame : kKickNone;
        wr(kick, value);
    }
}

// What the game's colour table holds for each colour now, for the line and the menu, which draw with
// plain colours. Every five seconds, on the tick.
constexpr uint32_t kColourOfRva = 0x47E790, kColourTableRva = 0x9E24DB8;
constexpr uint8_t kColourOfCode[16] = {0x48, 0x89, 0xD0, 0xC7, 0x02, 0xFF, 0xFF, 0xFF, 0xFF,
                                       0x44, 0x89, 0xC2, 0x49, 0x89, 0xC0, 0xE9};
uint32_t g_looks[kArrowColourCount] = {0xCDE822, 0xFFFFFF, 0x00E5FF, 0x008AFF, 0x202AE4,
                                       0xA455FF, 0xD45DAA, 0xFC7E2A, 0x59C734, 0xA674FF};
void read_looks(uint64_t now)
{
    static uint64_t next = 0;
    uintptr_t table = 0;
    if (now < next || !rd(base() + kColourTableRva, table) || !table)
        return;
    next = now + 5000;
    uint8_t code[sizeof kColourOfCode] = {};
    if (!mem_read(base() + kColourOfRva, code, sizeof code) || std::memcmp(code, kColourOfCode, sizeof kColourOfCode)) {
        next = ~0ULL;
        logf("arrows: the game's colour table is not as expected: the line's colours are approximations");
        return;
    }
    for (int i = 0; i < kArrowColourCount; ++i) {
        uint32_t is = 0;
        if (!win_call(base() + kColourOfRva, {table, reinterpret_cast<uint64_t>(&is), kArrowColours[i][0]}, nullptr, nullptr))
            break;
        g_looks[i] = is & 0xFFFFFF;
    }
}

// --- the line ---
#include "line.inc"

bool read_route(std::vector<Point>& out)
{
    uintptr_t slot = 0;
    if (!route_slot(g_follow, slot))
        return false;
    int32_t count = 0;
    if (!rd(slot + kGpsCount, count) || count < 2 || count > kGpsMost)
        return false;
    out.resize(static_cast<size_t>(count));
    alignas(16) float points[kGpsMost * 4];
    // Read in chunks of the fixed buffer.
    int done = 0;
    while (done < count) {
        const int chunk = std::min(count - done, kGpsMost);
        if (!mem_read(slot + kGpsPoints + static_cast<size_t>(done) * 16, points, static_cast<size_t>(chunk) * 16))
            return false;
        for (int i = 0; i < chunk; ++i)
            out[static_cast<size_t>(done + i)] = {points[i * 4], points[i * 4 + 1], points[i * 4 + 2]};
        done += chunk;
    }
    int32_t after = 0;
    return rd(slot + kGpsCount, after) && after == count;
}

void drop_line()
{
    g_road.list.clear();
    g_road.pace = 0.0f;
    g_line_live = false;
}

void place_line(Point car, float speed, uint64_t now)
{
    if (!g_road.list.empty() && now - g_road.at < 190)
        return;
    std::vector<Point> route;
    if (!read_route(route))
        return;
    if (place_road(route, car, speed, now) && !g_road.list.empty())
        g_line_live = true;
    else
        drop_line();
}

// What the tick hands over for the frames until the next one.
struct LineView {
    std::vector<RoadPoint> list;
    float left = 0.0f, speed = 0.0f, pace = 0.0f, offset = 0.0f, strength = 0.0f;
    uint32_t rgb = 0;
    int most = 0;
    uint64_t at = 0, handed = 0;
} g_view;
std::mutex g_view_lock;
std::atomic<int> g_strips_asked{0};

void line_step()
{
    const uint64_t now = now_ms();
    const float reach = line_reach(g_road.pace);
    int asks = 0;
    for (size_t i = g_road.list.size(); g_strength && i-- > 0 && asks < 12 && !g_arrows_dead;) {
        RoadPoint& a = g_road.list[i];
        if (a.ground || g_road.left - a.from < -30.0f || g_road.left - a.from > reach + 25.0f || (a.asked && now - a.asked <= 400))
            continue;
        ++asks;
        a.asked = now;
        float z = 0.0f, along = 0.0f, across = 0.0f;
        if (!ground_under({a.x, a.y, a.road}, a.line[0], a.line[1], z, along, across) || std::hypot(along, across) > 0.8f)
            continue;
        a.ground = true;
        a.z = z;
        a.up[0] = -a.line[0] * along - a.line[1] * across, a.up[1] = a.line[0] * across - a.line[1] * along, a.up[2] = 1.0f;
    }
    const bool mission = g_follow == kMissionSlot;
    LineView view{g_road.list,
                  g_road.left,
                  g_road.speed,
                  g_road.pace,
                  road_offset(),
                  static_cast<float>(g_strength * g_set.opacity) / (kFull * 100),
                  g_looks[mission ? g_set.mission_colour : g_set.colour],
                  mission ? kStripMission : kStripMost,
                  g_road.at,
                  now};
    if (!g_strength || g_arrows_dead)
        view.list.clear();
    {
        std::lock_guard<std::mutex> lock(g_view_lock);
        std::swap(g_view, view);
    }
    static uint64_t said = 0;
    if (g_line_live && now - said > 60000) {
        if (said) {
            uint16_t shown = 0;
            rd(base() + kShownMarkersRva, shown);
            logf("line: %d strips asked for, %d markers in the game's last frame", g_strips_asked.load(), shown);
        }
        said = now;
    }
}

void line_frame()
{
    RoadMarker markers[kStripMost];
    int count = 0;
    const uint64_t now = now_ms();
    {
        std::lock_guard<std::mutex> lock(g_view_lock);
        if (const LineView& v = g_view; v.list.size() > 1 && now - v.handed < 1000) {
            const float gone = static_cast<float>(std::min(now - v.at, uint64_t{500})) / 1000.0f, left = v.left - v.speed * gone;
            StripMaker strips{v.list, left, v.offset, v.most, {}};
            strips.run();
            for (int i = 0; i < strips.n; ++i)
                count += pose_strip(strips.out[i], left, line_reach(v.pace), v.rgb, v.strength, markers[count]);
        }
    }
    for (int i = 0; i < count; ++i)
        if (!win_call(base() + kShowMarkerRva, {reinterpret_cast<uint64_t>(&markers[i])}, nullptr, nullptr)) {
            g_line_live = false;
            logf("line: the marker call faulted: no line until the game restarts");
            return;
        }
    g_strips_asked = count;
}

std::atomic<bool> g_line_dead{false};
void close_markers_before(uintptr_t, pengvin_regs_t*)
{
    if (g_line_live && !g_line_dead)
        line_frame();
}

// --- the turn signals ---

// Has the vehicle signal `side`. Asked again twice a second, in case the game took the light
// back: setting an indicator that is on already does nothing (read in the title's code,
// RVA 0x6C4F0).
void signal(int side, uint64_t now)
{
    if (g_signals_dead || (side == g_signalled && (!side || now - g_signalled_at < 500)))
        return;
    auto indicator = [](const uint64_t* vehicle, int which, bool on) {
        Call c;
        c.push_u64(vehicle[0]); // an entity handle is two cells
        c.push_u64(vehicle[1]);
        c.push_u64(which > 0);
        c.push_u64(on);
        Frame frame{c.args, c.returns, c.count, 0};
        if (native_call(base() + n_indicator, &frame))
            return;
        g_signals_dead = true;
        logf("signals: the indicators' native faulted: no turn signals until the game restarts");
    };
    if (g_signalled && side != g_signalled)
        indicator(g_signalled_on, g_signalled, false);
    if (side && !g_signals_dead) {
        g_signalled_on[0] = g_vehicle[0].load(), g_signalled_on[1] = g_vehicle[1].load();
        indicator(g_signalled_on, side, true);
    }
    if (side != g_signalled)
        logf("signals: %s", side > 0 ? "left" : side < 0 ? "right" : "off");
    g_signalled = side;
    g_signalled_at = now;
}

// --- each tick ---

// Twice a second. True when what lies on the route has to be laid afresh.
bool arrow_settings(uint64_t now)
{
    if (g_set_read && now - g_set_read < 500)
        return false;
    g_set_read = now ? now : 1;
    auto number = [](pengvin_config_id_t id, int otherwise, int least, int most) {
        const int value = cfg_int(id, otherwise);
        return value < least || value > most ? otherwise : value;
    };
    auto choice = [](pengvin_config_id_t id, int otherwise, int most) {
        const int value = cfg_choice(id, otherwise);
        return value < 0 || value > most ? otherwise : value;
    };
    ArrowSet now_set;
    now_set.on = cfg_bool(cfg.arrows, true);
    now_set.line = cfg_choice(cfg.arrows_look, 0) == 1 && g_line_works;
    now_set.signs = cfg_bool(cfg.turn_signs, true);
    now_set.signals = cfg_bool(cfg.turn_signals, true);
    now_set.pulse = cfg_bool(cfg.arrows_pulse, true);
    now_set.mission = cfg_bool(cfg.arrows_mission, true);
    now_set.mission_colour = choice(cfg.arrows_mission_colour, 9, kArrowColourCount - 1);
    now_set.colour = choice(cfg.arrows_colour, 7, kArrowColourCount - 1);
    now_set.spacing = number(cfg.arrows_spacing, 5, 3, 10);
    now_set.reach = number(cfg.arrows_distance, 200, 50, 600);
    now_set.volume = number(cfg.voice_volume, 20, 0, 100);
    now_set.voice = choice(cfg.voice, 1, kVoices);
    now_set.chime = cfg_bool(cfg.voice_chime, true);
    now_set.opacity = number(cfg.arrows_opacity, 100, 10, 100);
    now_set.size = number(cfg.arrows_size, 100, 50, 200);
    now_set.show = choice(cfg.arrows_show, kShowAll, kShowTurns);
    now_set.far_fade = cfg_bool(cfg.arrows_far_fade, false);
    if (now_set.reach > (kArrowMost - 3) * now_set.spacing)
        now_set.reach = (kArrowMost - 3) * now_set.spacing; // as far as the game's icons go
    const bool changed = now_set.spacing != g_set.spacing || now_set.reach != g_set.reach || now_set.on != g_set.on
        || now_set.line != g_set.line || now_set.signs != g_set.signs || now_set.size != g_set.size
        || now_set.show != g_set.show;
    g_set = now_set;
    return changed;
}

// Which slot to follow, `own` and `mission` saying whether each holds a route now. The
// player's own waypoint comes first and takes over at once.
int followed(bool own, bool mission, uint64_t now)
{
    if (own)
        g_own_held = now;
    if (mission)
        g_mission_held = now;
    if (own || !g_set.mission)
        return kWaypointSlot;
    if (g_follow == kMissionSlot)
        return kMissionSlot;
    return mission && (!g_own_held || now - g_own_held >= kOwnHeldMs) ? kMissionSlot : kWaypointSlot;
}

// A sign over each turn within reach.
void layout_signs(float here)
{
    for (Arrow& a : g_signs) {
        if (a.slot < 0)
            continue;
        float off = 0.0f;
        a.ahead = along_line(a.anchor, here + a.ahead - 30.0f, here + a.ahead + 10.0f, off) - here;
        const bool turns = std::any_of(g_turns, g_turns + g_turn_n, [&](const Turn& e) { return same_turn(e, a.side, a.anchor); });
        if (off > kOffLine || a.ahead < kGone || (!turns && a.ahead > kSignKept))
            take(a);
    }
    for (int i = 0; i < g_turn_n && !g_arrows_dead; ++i) {
        const Turn& t = g_turns[i];
        if (t.s - here < kFirst || t.s - here > kSignReach
            || std::any_of(std::begin(g_signs), std::end(g_signs), [&](const Arrow& a) { return a.slot >= 0 && same_turn(t, a.side, a.anchor); }))
            continue;
        Arrow* a = std::find_if(std::begin(g_signs), std::end(g_signs), [](const Arrow& e) { return e.slot < 0; });
        if (a == std::end(g_signs))
            break;
        a->ahead = t.s - here;
        if (lay_sign(*a, t))
            logf("sign: %s%s, %.0f degrees, %.0f m ahead", t.keep ? "keep " : "", t.side > 0 ? "left" : "right", t.angle, a->ahead);
    }
}

// Which arrows are still on the route ahead, and where new ones are wanted. The signs and
// the signal too.
void layout(Point car, float speed)
{
    const float spacing = static_cast<float>(g_set.spacing), reach = static_cast<float>(g_set.reach);
    g_turn_reach = g_set.voice ? kTalkReach : kTurnReach;
    float read = std::max(reach, g_set.voice ? kTalkReach - 80.0f : kSignReach);
    if (g_set.on && !g_set.line && g_set.show != kShowAll) {
        read = std::max(read, reach + kNearBefore);
        g_turn_reach = std::max(g_turn_reach, reach + kNearBefore + 100.0f);
    }
    if (!read_line(read + 120.0f))
        return; // no route to read just now: the arrows stay
    float off = 0.0f, base = -1.0f, nearest = 1e9f;
    const float here = along_line(car, 0.0f, 80.0f, off);
    choose_signal(g_signal, car, here, off, speed);
    if (g_follow == kMissionSlot && off > kMissionNear) {
        clear_arrows();
        return;
    }
    if (g_set.voice)
        say(choose_words(g_talk, {car, here, off, speed, g_follow == kWaypointSlot ? g_job.waypoint : 0, g_line_whole, voice_busy(), now_ms()}), speed);
    if (g_set.signs)
        layout_signs(here);
    if (g_set.on && g_set.line)
        place_line(car, speed, now_ms());
    if (!g_set.on || g_set.line)
        return;
    for (Arrow& a : g_arrows) {
        if (a.slot < 0)
            continue;
        const float s = along_line(a.anchor, here + a.ahead - 30.0f, here + a.ahead + 10.0f, off);
        a.ahead = s - here;
        if (off > kOffLine || a.ahead < kGone || a.ahead > reach + spacing * 0.5f) {
            take(a);
        } else if (a.ahead < nearest) {
            nearest = a.ahead;
            base = s;
        }
    }
    // Places a spacing apart, in step with the arrows that lie: those with no arrow yet are wanted.
    const float first = here + kFirst, last = here + reach < g_line_at[g_line_n - 1] ? here + reach : g_line_at[g_line_n - 1];
    float s = base < 0.0f ? first : base - std::floor((base - first) / spacing) * spacing;
    float held[kArrowMost * 2];
    int held_n = 0;
    for (const Arrow& a : g_arrows)
        if (a.slot >= 0)
            held[held_n++] = here + a.ahead;
    g_want_n = g_want_next = 0;
    for (; s <= last && g_want_n < kArrowMost; s += spacing) {
        if (!wanted_at(s, spacing, held, held_n))
            continue;
        const Point before = line_point(s - kSmooth), on = line_point(s), after = line_point(s + kSmooth);
        const float dx = after.x - before.x, dy = after.y - before.y, length = std::hypot(dx, dy);
        if (length < 0.01f)
            continue;
        held[held_n++] = s;
        g_wants[g_want_n++] = {on,
                               {(before.x + 2.0f * on.x + after.x) / 4.0f, (before.y + 2.0f * on.y + after.y) / 4.0f,
                                (before.z + 2.0f * on.z + after.z) / 4.0f},
                               dx / length, dy / length, s - here};
    }
    // An arrow laid where the road had not loaded yet is laid again once it has: two looked at, four times a second.
    if (const uint64_t now = now_ms(); now - g_reground_at >= 250) {
        g_reground_at = now;
        for (int tried = 0, i = 0; i < kArrowMost && tried < 2 && !g_arrows_dead; ++i) {
            Arrow& a = g_arrows[g_reground = (g_reground + 1) % kArrowMost];
            if (a.slot < 0 || a.grounded)
                continue;
            ++tried;
            float z = 0.0f, along = 0.0f, across = 0.0f;
            if (!ground_under(a.pos, a.dx, a.dy, z, along, across))
                continue;
            take(a);
            lay(a);
        }
    }
}

void look(uint64_t now)
{
    Call me;
    if (!me.run(n_player_ped) || !(me.returns[0] | me.returns[1])) {
        g_target = g_signal.side = 0;
        return;
    }
    if (now - g_state_read >= 250) {
        g_state_read = now;
        Call in;
        in.push_u64(me.returns[0]); // an entity handle is two cells
        in.push_u64(me.returns[1]);
        in.push_u64(0);
        in.push_u64(0);
        in.push_u64(0);
        g_driving = in.run(n_in_vehicle) && (in.returns[0] & 0xFF) && g_wheel != Wheel::Other; // no arrows for a passenger
        const bool own = slot_flag(n_has, kWaypointSlot), own_pending = slot_flag(n_pending, kWaypointSlot);
        bool mission = g_set.mission && slot_flag(n_has, kMissionSlot);
        if (mission) { // a race has chevrons of its own
            uintptr_t slot_addr = 0;
            uint8_t kind = 0;
            mission = route_slot(kMissionSlot, slot_addr) && rd<uint8_t>(slot_addr + kGpsKind, kind) && kind != kGpsThroughPoints;
        }
        if (const int slot = followed(own || own_pending, mission, now); slot != g_follow) {
            clear_arrows(); // they lie along the other route, in its colour
            g_strength = 0;
            g_layout_at = 0;
            g_follow = slot;
            logf("arrows: along %s route", slot == kMissionSlot ? "the mission's" : "the waypoint's");
        }
        if (g_follow == kMissionSlot) {
            g_route = mission || now - g_mission_held < kMissionHeldMs;
            g_pending = slot_flag(n_pending, kMissionSlot);
        } else {
            g_route = own;
            g_pending = own_pending;
        }
    }
    if (g_set.voice && g_driving && !g_route && g_follow == kWaypointSlot && g_talk.route && !g_talk.arrived && now - g_own_held > 500
        && !waypoint_active())
        say(route_gone(g_talk, now, voice_busy()), 0.0f);
    if (!g_driving || !g_route) {
        g_target = g_signal.side = 0;
        return;
    }
    Call where;
    where.push_u64(me.returns[0]);
    where.push_u64(me.returns[1]);
    where.push_u64(0);
    if (!arrow_native(n_coords, where))
        return;
    const Point car{std::bit_cast<float>(static_cast<uint32_t>(where.returns[0])),
                    std::bit_cast<float>(static_cast<uint32_t>(where.returns[0] >> 32)),
                    std::bit_cast<float>(static_cast<uint32_t>(where.returns[1]))};
    if (!(std::fabs(car.x) < 1e5f && std::fabs(car.y) < 1e5f))
        return;
    if (flat(car, g_still_at) > 1.0f) {
        g_still_at = car;
        g_still_since = now;
    }
    g_target = now - g_still_since < kStoppedMs ? kFull : 0; // stood still: they fade out
    if (!g_target || g_pending)
        return; // while the game plans, the arrows stay as they are
    if (flat(car, g_layout_car) < 0.5f && now - g_layout_at < 500)
        return;
    g_layout_car = car;
    g_layout_at = now;
    float speed = 0.0f;
    if (g_set.signals || g_set.voice || g_set.line) {
        Call fast;
        fast.push_u64(me.returns[0]);
        fast.push_u64(me.returns[1]);
        if (!arrow_native(n_speed, fast))
            return;
        speed = std::bit_cast<float>(static_cast<uint32_t>(fast.returns[0]));
    }
    layout(car, speed);
}

void arrows_step()
{
    const uint64_t now = now_ms();
    const bool changed = arrow_settings(now);
    if (!g_set.on && !g_set.signs && !g_set.signals && !g_set.voice) {
        g_signal.side = 0;
        signal(0, now);
        if (g_arrows_live) {
            clear_arrows();
            colour(-1);
            g_arrows_live = false;
            logf("arrows: off");
        }
        return;
    }
    if (!g_arrows_live) {
        for (const IconSig& sig : kIconSigs) {
            uint8_t now_bytes[sizeof sig.bytes] = {};
            if (!mem_read(base() + sig.rva, now_bytes, sizeof now_bytes)
                || std::memcmp(now_bytes, sig.bytes, sizeof sig.bytes)) {
                g_arrows_dead = true;
                logf("arrows: the game's icon code is not the one this was written for: no arrows");
                return;
            }
        }
        if (!g_thunk_number || !g_thunk_fade) {
            g_arrows_dead = true;
            logf("arrows: no Win64 stub for the icon functions: no arrows");
            return;
        }
        g_arrows_live = true;
        logf("arrows: %s%s, %d m apart as far as %d m; over turns: %s; turn signals: %s; voice: %d", g_set.on ? "on" : "off",
             g_set.line ? " as a line" : "", g_set.spacing, g_set.reach, g_set.signs ? "on" : "off", g_set.signals ? "on" : "off",
             g_set.voice);
    }
    read_looks(now);
    if (changed)
        clear_arrows(); // laid afresh with the new spacing and reach
    if (now - g_looked >= 66) {
        g_looked = now;
        look(now);
    }
    signal(g_set.signals && (g_vehicle[0].load() | g_vehicle[1].load()) ? g_signal.side : 0, now);
    if (const int want = g_follow == kMissionSlot ? g_set.mission_colour : g_set.colour; g_colour != want)
        colour(want); // after look, which chooses the route, and before any arrow is laid along it
    if (g_target)
        for (int laid = 0; laid < kLayPerTick && g_want_next < g_want_n && !g_arrows_dead; ++g_want_next, ++laid) {
            Arrow* a = std::find_if(std::begin(g_arrows), std::end(g_arrows), [](const Arrow& r) { return r.slot < 0; });
            const Want& w = g_wants[g_want_next];
            if (a == std::end(g_arrows))
                break;
            a->anchor = w.anchor, a->pos = w.pos, a->dx = w.dx, a->dy = w.dy, a->ahead = w.ahead;
            a->phase = static_cast<uint8_t>(g_serial++ % 10);
            if (!lay(*a)) { // the game has none to spare: asked again at the next layout
                g_want_n = 0;
                break;
            }
        }
    // The race's wave: each arrow pulses once a second, a tenth of a second after the one before it.
    if (const uint64_t step = now / 100; step != g_pulse_step) {
        g_pulse_step = step;
        const uint32_t state = kStatePulse;
        const IconStates list{1, 1, &state, 0};
        for (const Arrow& a : g_arrows)
            if (g_set.pulse && a.slot >= 0 && a.shown && a.phase == step % 10 && ours(a)) {
                icon_call(base() + kIconStateRva, {static_cast<uint64_t>(static_cast<uint32_t>(a.slot)), reinterpret_cast<uint64_t>(&list)});
                icon_call(g_thunk_number, {static_cast<uint64_t>(static_cast<uint32_t>(a.slot)),
                                           std::bit_cast<uint32_t>(arrow_size()), 0});
            }
    }
    // Strength: all of them fade together when they go or come, and each fades as the car reaches it.
    if (g_strength != g_target)
        g_strength += g_target > g_strength ? 1 : -1;
    auto fade = [](Arrow& a, bool on_road) {
        if (a.slot < 0)
            return;
        const float share = (a.ahead - kGone) / kFadeOver;
        const int near_step = share >= 1.0f ? kFull : share <= 0.0f ? 0 : static_cast<int>(std::ceil(share * kFull));
        const int want = strength_at(a.ahead, near_step, on_road);
        if (want == a.shown)
            return;
        if (ours(a) && g_thunk_fade)
            icon_call(g_thunk_fade, {static_cast<uint64_t>(static_cast<uint32_t>(a.slot)),
                                     std::bit_cast<uint32_t>(static_cast<float>(want) / 100.0f)});
        a.shown = static_cast<uint8_t>(want);
    };
    for (Arrow& a : g_arrows)
        fade(a, true);
    for (Arrow& a : g_signs)
        fade(a, false);
    if (g_line_live || !g_view.list.empty())
        line_step();
    if (!g_strength && !g_target && (g_arrows_out || g_line_live))
        clear_arrows();
}

void arrows_step_guarded(uintptr_t) { arrows_step(); }

// The arrows read the game's memory and call its icon code: a fault in either
// ends them, with the arrows already out left where they are.
void arrows_tick()
{
    if (g_arrows_dead) {
        signal(0, now_ms()); // not left blinking
        return;
    }
    uint32_t sig = 0;
    uintptr_t at = 0;
    if (!H->memory_ext.run_guarded(H->memory_ext.ctx, &arrows_step_guarded, 0, &sig, &at)) {
        g_arrows_dead = true;
        logf("arrows: a fault in the game's icons or route: no arrows until the game restarts");
    }
}

// --- settings UI (menu rows, PengVIn settings tab and overlay panel) ---

#if 0 // replaced by menu_defs.inc (0.5.0)
constexpr int kZoomStep = 10, kZoomLeast = 30, kZoomMost = 300;
constexpr int kTabCount = 4;
const char* const kTabs[kTabCount] = {"Routes", "Arrows", "Turns", "Minimap"};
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
const char* const kArrowColourNames[] = {"Route", "White", "Yellow", "Orange", "Red", "Pink", "Purple", "Blue", "Green", "Race pink"};
const char* const kHighways[] = {"Off", "Bicycles, scooters", "Always"};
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

// The menu's options: a new one is a line here. With `choices` the value is one of those names,
// without and `most` 1 it is a switch, else a number. `needs` is the switch without which the row
// does nothing (its control is greyed out and the help line says so).
struct Row {
    int tab;
    const char* label;
    const char* help;
    pengvin_config_id_t ConfigIds::*setting; // null is the preset
    int otherwise, least, most, step;
    const char* const* choices;
    const char* unit;
    pengvin_config_id_t ConfigIds::*needs;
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
    {1, "Route arrows", "Arrows on the road along your route, while you drive.", &ConfigIds::arrows, 1, 0, 1, 1, nullptr, nullptr,
     nullptr},
    {1, "Colour", "The arrows' colour. Route is the colour of the minimap's line.", &ConfigIds::arrows_colour, 7, 0,
     kArrowColourCount - 1, 1, kArrowColourNames, nullptr, nullptr},
    {1, "Spacing", "From one arrow to the next. Wider spacing lets them reach further.", &ConfigIds::arrows_spacing, 5, 3, 10, 1, nullptr,
     " m", &ConfigIds::arrows},
    {1, "Distance", "How far ahead the arrows reach. At 5 m spacing the game has enough for 320 m.", &ConfigIds::arrows_distance, 200, 50,
     600, 50, nullptr, " m", &ConfigIds::arrows},
    {1, "Pulse", "A wave runs along the arrows, away from you. Off keeps them still.", &ConfigIds::arrows_pulse, 1, 0, 1, 1, nullptr,
     nullptr, &ConfigIds::arrows},
    {1, "On mission routes", "Arrows along a mission's route too, when you have no waypoint of your own.", &ConfigIds::arrows_mission, 1,
     0, 1, 1, nullptr, nullptr, nullptr},
    {1, "Mission colour", "The arrows' colour on a mission's route.", &ConfigIds::arrows_mission_colour, 9, 0, kArrowColourCount - 1, 1,
     kArrowColourNames, nullptr, nullptr},
    {2, "Floating arrows", "Arrows in the air over the turns ahead.", &ConfigIds::turn_signs, 1, 0, 1, 1, nullptr, nullptr, nullptr},
    {2, "Automatic turn signals", "Your vehicle signals by itself before a turn on the route.", &ConfigIds::turn_signals, 1, 0, 1, 1,
     nullptr, nullptr, nullptr},
    {3, "Zoom on foot", "100% is the game's own. Higher is closer, lower shows more of the map.", &ConfigIds::minimap_zoom, 100, 30, 300,
     10, nullptr, "%", nullptr},
    {3, "Zoom while driving", "100% is the game's own. Higher is closer, lower shows more of the map.", &ConfigIds::minimap_zoom_driving,
     100, 30, 300, 10, nullptr, "%", nullptr},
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
static_assert(rows_in(0) == 5 && rows_in(1) == 7 && rows_in(2) == 2 && rows_in(3) == 2, "menu rows per tab");
constexpr int kMenuWidth = 500, kHeader = 44, kTabBar = 38, kRowHeight = 40, kHelp = 58, kFooter = 32, kLeft = 20, kRight = 16;
constexpr int kHeight = kHeader + kTabBar + most_rows() * kRowHeight + kHelp + kFooter;

// Stops/police planning needs upstream route.inc and stops.inc; not ported yet.
constexpr int kStopsOn = 0, kStopsNoClicks = 1, kStopsOff = 2;
int g_stops_state = kStopsOff;
enum { kAutoOff = 0, kAutoOn = 1, kAutoNoCar = 2, kAutoNoRoute = 3, kAutoNotHere = 4 };
enum class Do { Nothing, Clear, Order, Nearest, Along, Drive };
std::atomic<Do> g_do{Do::Nothing};
int g_auto_said = kAutoOff;

void x3gps_do(Do what)
{
    if (what == Do::Drive) {
        g_do = Do::Drive;
        return;
    }
    logf("stops: this build does not port multi-stop routes or the place finder yet");
}

constexpr int kPlaceKindCount = 19;
const char* const kPlaceNames[kPlaceKindCount] = {
    "Gun store", "Gas station", "Garage", "Car workshop", "Pay 'n' Spray", "Car wash", "Food", "Convenience store",
    "Liquor store", "Bar", "Clothes and shoes", "Hairdresser", "Tattoo parlor", "Pawn shop", "Jewelry store",
    "Electronics", "Shooting range", "Home", "Hotel or motel"};
int x3gps_find_metres() { return -1; }
int x3gps_auto() { return kAutoOff; }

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

void choose_preset(int p) { for (int i = 0; i < 3; ++i) set_toggle(i, kPresets[p].values[i]); }

// The nth row of a tab.
const Row& row_at(int tab, int n)
{
    for (const Row& row : kRows)
        if (row.tab == tab && n-- == 0)
            return row;
    return kRows[0];
}

bool is_switch(const Row& row) { return !row.choices && row.most == 1; }

// The row's value; the preset's is -1 when the switches match none.
int value_of(const Row& row)
{
    if (!row.setting)
        return preset();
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
    const int now = value_of(row), count = row.most + 1;
    if (!row.setting) {
        choose_preset(now < 0 ? 0 : (now + by + count) % count);
    } else if (row.choices || is_switch(row)) {
        set_row(row, (now + by + count) % count);
    } else { // to the next multiple of the step, from wherever the setting put it
        const int to = (by < 0 ? (now + row.step - 1) / row.step - 1 : now / row.step + 1) * row.step;
        set_row(row, std::clamp(to, row.least, row.most));
    }
}

void apply_preset(int index) { choose_preset(index); }

void on_preset_button(uintptr_t user, pengvin_config_id_t) { apply_preset(static_cast<int>(user)); }
#endif
#include "menu_defs.inc"
#include "drive.inc"

// --- the in-game menu ---

std::atomic<bool> g_menu_open{false};
std::atomic<int> g_menu_tab{0};
std::atomic<int> g_menu_row{0};

void on_open_action(uintptr_t, pengvin_action_id_t) { g_menu_open = !g_menu_open; }

void menu_close() { g_menu_open = false; }

bool on_key(uintptr_t, uint8_t vk, bool down, uint16_t, uint8_t)
{
    if (!down || !g_menu_open.load())
        return false;
    const int tab = g_menu_tab.load();
    int row = g_menu_row.load();
    const int rows = rows_in(tab);
    switch (vk) {
    case PENGVIN_VK_UP: row = (row + rows - 1) % rows; g_menu_row = row; return true;
    case PENGVIN_VK_DOWN: row = (row + 1) % rows; g_menu_row = row; return true;
    case PENGVIN_VK_LEFT: {
        const Row& r = row_at(tab, row);
        if (!is_action(r)) {
            change(r, -1);
            hear(r);
        }
        return true;
    }
    case PENGVIN_VK_RIGHT: {
        const Row& r = row_at(tab, row);
        if (!is_action(r)) {
            change(r, 1);
            hear(r);
        }
        return true;
    }
    case PENGVIN_VK_RETURN: {
        const Row& r = row_at(tab, row);
        if (is_action(r))
            x3gps_do(r.act);
        else {
            change(r, 1);
            hear(r);
        }
        return true;
    }
    case 'Q':
    case 'E': g_menu_tab = (tab + (vk == 'E' ? 1 : kTabCount - 1)) % kTabCount; g_menu_row = 0; return true;
    case PENGVIN_VK_BACK:
    case PENGVIN_VK_ESCAPE: menu_close(); return true;
    default: return false;
    }
}

float fit_text_scale(const pengvin_overlay_t* surface, float px)
{
    const char* sample = "The quick brown fox jumps over the lazy dog";
    const pengvin_utf8_t text = utf8(sample);
    const float want = 20.764f * px;
    float scale = px < 4.0f ? 0.25f : px > 256.0f ? 16.0f : px / 16.0f;
    float best = scale, miss = INFINITY;
    for (int step = 0; step < 4; ++step) {
        float width = 0.0f;
        surface->measure(surface->ctx, text, scale, &width, nullptr);
        if (!(width > 0.0f))
            break;
        const float m = std::fabs(width - want);
        if (m < miss) {
            miss = m;
            best = scale;
        }
        const float next = scale * want / width;
        scale = next < 0.25f ? 0.25f : next > 16.0f ? 16.0f : next;
    }
    return best;
}

float text_height(const pengvin_overlay_t* surface, float scale)
{
    float w = 0.0f, h = 0.0f;
    surface->measure(surface->ctx, utf8("Ag"), scale, &w, &h);
    return h;
}

float text_width(const pengvin_overlay_t* surface, const char* text, float scale)
{
    float w = 0.0f;
    surface->measure(surface->ctx, utf8(text), scale, &w, nullptr);
    return w;
}

void draw_text(const pengvin_overlay_t* surface, float x, float y, const char* text, float scale, float r, float g, float b, float a,
               int32_t align)
{
    surface->text(surface->ctx, x, y, utf8(text), scale, r, g, b, a, align);
}

void overlay_paint(uintptr_t, const pengvin_overlay_t* surface)
{
    if (!surface || !g_menu_open.load())
        return;
    g_menu_open_at = now_ms(); // the place-finder distance is measured while the menu is open
    const float vw = surface->width, vh = surface->height;
    if (!std::isfinite(vw) || !std::isfinite(vh) || vw <= 0.0f || vh <= 0.0f)
        return;
    // Sizes follow the output height, as the Windows panel follows the game window (1080 lines at 1.0).
    const float s = std::max(0.6f, vh / 1080.0f);
    const float x = 48.0f * s, y = 180.0f * s, w = static_cast<float>(kMenuWidth) * s, h = static_cast<float>(kHeight) * s;
    const float alpha = 238.0f / 255.0f;

    auto rect = [&](float rx, float ry, float rw, float rh, float r, float g, float b, float a) {
        surface->rect(surface->ctx, rx, ry, rw, rh, r, g, b, a, 0.0f);
    };
    const float accent_r = 0.0f / 255.0f, accent_g = 140.0f / 255.0f, accent_b = 255.0f / 255.0f;
    const float text_r = 235.0f / 255.0f, text_g = 240.0f / 255.0f, text_b = 248.0f / 255.0f;
    const float dim_r = 130.0f / 255.0f, dim_g = 142.0f / 255.0f, dim_b = 160.0f / 255.0f;
    const float chosen_r = 12.0f / 255.0f, chosen_g = 36.0f / 255.0f, chosen_b = 62.0f / 255.0f;
    const float track_r = 44.0f / 255.0f, track_g = 52.0f / 255.0f, track_b = 66.0f / 255.0f;
    const float idle_r = 92.0f / 255.0f, idle_g = 102.0f / 255.0f, idle_b = 118.0f / 255.0f;

    rect(x, y, w, h, 8.0f / 255.0f, 10.0f / 255.0f, 14.0f / 255.0f, alpha);
    rect(x, y, 4.0f * s, h, accent_r, accent_g, accent_b, alpha);

    const float scale_title = fit_text_scale(surface, 22.0f * s);
    const float scale_body = fit_text_scale(surface, 17.0f * s);
    const float scale_small = fit_text_scale(surface, 15.0f * s);
    const float title_h = text_height(surface, scale_title);
    const float body_h = text_height(surface, scale_body);
    const float small_h = text_height(surface, scale_small);

    const float left = x + static_cast<float>(kLeft) * s, right = x + w - static_cast<float>(kRight) * s;
    const float tabs_top = y + static_cast<float>(kHeader) * s;
    const float rows_top = y + static_cast<float>(kHeader + kTabBar) * s;

    draw_text(surface, left, y + (static_cast<float>(kHeader) * s - title_h) * 0.5f, "x3GPS", scale_title, accent_r, accent_g,
              accent_b, alpha, 0);
    draw_text(surface, right, y + (static_cast<float>(kHeader) * s - small_h) * 0.5f, X3GPS_VERSION, scale_small, dim_r, dim_g,
              dim_b, alpha, 2);

    // The tabs, between the keys that change them.
    const float key = 22.0f * s, key_top = tabs_top + 7.0f * s;
    rect(left, key_top, key, key, track_r, track_g, track_b, alpha);
    draw_text(surface, left + key * 0.5f, key_top + (key - small_h) * 0.5f, "Q", scale_small, text_r, text_g, text_b, alpha, 1);
    rect(right - key, key_top, key, key, track_r, track_g, track_b, alpha);
    draw_text(surface, right - key * 0.5f, key_top + (key - small_h) * 0.5f, "E", scale_small, text_r, text_g, text_b, alpha, 1);
    rect(x + 4.0f * s, rows_top - 1.0f * s, w - 4.0f * s, 1.0f * s, track_r, track_g, track_b, alpha);
    const float first = left + key + 8.0f * s, last = right - key - 8.0f * s;
    const int tab = g_menu_tab.load();
    for (int t = 0; t < kTabCount; ++t) {
        const float from = first + (last - first) * static_cast<float>(t) / kTabCount;
        const float to = first + (last - first) * static_cast<float>(t + 1) / kTabCount;
        const bool active = t == tab;
        draw_text(surface, (from + to) * 0.5f, tabs_top + (static_cast<float>(kTabBar - 3) * s - small_h) * 0.5f, kTabs[t],
                  scale_small, active ? text_r : dim_r, active ? text_g : dim_g, active ? text_b : dim_b, alpha, 1);
        if (active)
            rect(from, rows_top - 3.0f * s, to - from, 3.0f * s, accent_r, accent_g, accent_b, alpha);
    }

    const int rows = rows_in(tab);
    const int chosen_row = g_menu_row.load();
    for (int n = 0; n < rows; ++n) {
        const Row& row = row_at(tab, n);
        const float top = rows_top + static_cast<float>(n * kRowHeight) * s;
        const float bottom = top + static_cast<float>(kRowHeight) * s;
        const float middle = (top + bottom) * 0.5f;
        const bool chosen = n == chosen_row;
        const bool idle = row_idle(row);
        const float lit_r = idle ? idle_r : accent_r, lit_g = idle ? idle_g : accent_g, lit_b = idle ? idle_b : accent_b;
        const int value = value_of(row);
        if (chosen)
            rect(x + 4.0f * s, top, w - 4.0f * s, bottom - top, chosen_r, chosen_g, chosen_b, alpha);
        const float ty = top + (static_cast<float>(kRowHeight) * s - body_h) * 0.5f;
        draw_text(surface, left, ty, row.label, scale_body, idle ? idle_r : text_r, idle ? idle_g : text_g, idle ? idle_b : text_b,
                  alpha, 0);

        if (is_action(row)) {
            const char* pill = row.act == Do::Drive && x3gps_auto() == kAutoOn ? "On" : "Enter";
            const float wide = text_width(surface, pill, scale_small) + 22.0f * s;
            rect(right - wide, middle - 13.0f * s, wide, 26.0f * s, lit_r, lit_g, lit_b, alpha);
            draw_text(surface, right - wide * 0.5f, top + (static_cast<float>(kRowHeight) * s - small_h) * 0.5f, pill, scale_small,
                      0.0f, 0.0f, 0.0f, alpha, 1);
        } else if (is_switch(row)) {
            const float start = right - 46.0f * s, half = 10.0f * s;
            rect(start, middle - half, right - start, half * 2.0f, value ? lit_r : track_r, value ? lit_g : track_g,
                 value ? lit_b : track_b, alpha);
            const float knob = value ? right - 24.0f * s : start + 3.0f * s;
            rect(knob, middle - half + 3.0f * s, 21.0f * s, half * 2.0f - 6.0f * s, value ? text_r : dim_r,
                 value ? text_g : dim_g, value ? text_b : dim_b, alpha);
        } else if (row.choices && row.most < 4) { // few enough to show them all
            float at = right;
            for (int c = row.most; c >= 0; --c) {
                const float wide = text_width(surface, row.choices[c], scale_small) + 22.0f * s;
                if (c == value)
                    rect(at - wide, middle - 13.0f * s, wide, 26.0f * s, lit_r, lit_g, lit_b, alpha);
                draw_text(surface, at - wide * 0.5f, top + (static_cast<float>(kRowHeight) * s - small_h) * 0.5f, row.choices[c],
                          scale_small, c == value ? 0.0f : dim_r, c == value ? 0.0f : dim_g, c == value ? 0.0f : dim_b, alpha, 1);
                at -= wide;
            }
        } else if (row.choices) {
            const float name_y = top + (static_cast<float>(kRowHeight) * s - body_h) * 0.5f;
            draw_text(surface, right, name_y, ">", scale_body, chosen ? text_r : idle_r, chosen ? text_g : idle_g,
                      chosen ? text_b : idle_b, alpha, 2);
            const float name_right = right - 16.0f * s;
            draw_text(surface, name_right, name_y, row.choices[value], scale_body, idle ? idle_r : text_r, idle ? idle_g : text_g,
                      idle ? idle_b : text_b, alpha, 2);
            const float name_left = name_right - text_width(surface, row.choices[value], scale_body);
            const Look& look = kArrowLooks[value];
            rect(name_left - 32.0f * s, middle - 7.0f * s, 24.0f * s, 14.0f * s, look.r, look.g, look.b, alpha);
            draw_text(surface, name_left - 40.0f * s, name_y, "<", scale_body, chosen ? text_r : idle_r, chosen ? text_g : idle_g,
                      chosen ? text_b : idle_b, alpha, 2);
        } else {
            char number[32] = {};
            std::snprintf(number, sizeof number, "%d%s", value, row.unit ? row.unit : "");
            draw_text(surface, right, ty, number, scale_body, idle ? idle_r : text_r, idle ? idle_g : text_g, idle ? idle_b : text_b,
                      alpha, 2);
            const float start = right - 210.0f * s, end = right - 62.0f * s;
            const int clamped = std::clamp(value, row.least, row.most);
            const float share = row.most > row.least ? static_cast<float>(clamped - row.least) / (row.most - row.least) : 0.0f;
            const float at = start + (end - start) * share;
            rect(start, middle - 2.0f * s, end - start, 4.0f * s, track_r, track_g, track_b, alpha);
            rect(start, middle - 2.0f * s, at - start, 4.0f * s, lit_r, lit_g, lit_b, alpha);
            rect(at - 5.0f * s, middle - 8.0f * s, 10.0f * s, 16.0f * s, idle ? idle_r : text_r, idle ? idle_g : text_g,
                 idle ? idle_b : text_b, alpha);
        }
    }

    // What the chosen row does, then the keys.
    const Row& chosen = row_at(tab, chosen_row);
    const float footer_top = y + h - static_cast<float>(kFooter) * s;
    const float help_top = footer_top - static_cast<float>(kHelp) * s;
    rect(x + 4.0f * s, help_top, w - 4.0f * s, 1.0f * s, track_r, track_g, track_b, alpha);
    char about[256] = {};
    std::snprintf(about, sizeof about, "%s", row_help(chosen));
    char lines[2][192] = {};
    {
        const float maxw = w - static_cast<float>(kLeft + kRight) * s;
        int line = 0;
        std::string current;
        const std::string words = about;
        for (std::size_t pos = 0; pos <= words.size();) {
            const std::size_t space = words.find(' ', pos);
            const std::string word = words.substr(pos, space == std::string::npos ? std::string::npos : space - pos);
            if (!word.empty()) {
                const std::string trial = current.empty() ? word : current + " " + word;
                if (!current.empty() && text_width(surface, trial.c_str(), scale_small) > maxw) {
                    if (line < 2)
                        std::snprintf(lines[line++], sizeof lines[0], "%s", current.c_str());
                    current = word;
                } else {
                    current = trial;
                }
            }
            if (space == std::string::npos)
                break;
            pos = space + 1;
        }
        if (line < 2 && !current.empty())
            std::snprintf(lines[line], sizeof lines[0], "%s", current.c_str());
    }
    const float help_y = help_top + 9.0f * s;
    draw_text(surface, left, help_y, lines[0], scale_small, text_r, text_g, text_b, alpha, 0);
    if (lines[1][0])
        draw_text(surface, left, help_y + small_h * 1.15f, lines[1], scale_small, text_r, text_g, text_b, alpha, 0);

    char key_name[64] = "Home";
    if (H && g_open_action && H->actions_ext.format_binding) {
        const std::size_t n = H->actions_ext.format_binding(H->actions_ext.ctx, g_open_action, reinterpret_cast<uint8_t*>(key_name),
                                                            sizeof key_name - 1);
        if (n > 0)
            key_name[n < sizeof key_name ? n : sizeof key_name - 1] = '\0';
        else
            std::snprintf(key_name, sizeof key_name, "Home");
    }
    char hint[160] = {};
    std::snprintf(hint, sizeof hint, "Up/Down move     Left/Right change     Q E tabs     %s close", key_name);
    draw_text(surface, left, (footer_top + (y + h - 4.0f * s) - small_h) * 0.5f, hint, scale_small, dim_r, dim_g, dim_b, alpha, 0);
}

// --- the tick, paused tick and entry ---

std::atomic<uint64_t> g_script_ticked_ms{0};
std::atomic<bool> g_ticking{false};

void tick_cost(double whole, double arrows, uint64_t at)
{
    static double sum = 0.0, worst = 0.0, arrows_sum = 0.0, arrows_worst = 0.0;
    static int ticks = 0;
    static uint64_t said = 0;
    sum += whole, arrows_sum += arrows, ++ticks;
    worst = whole > worst ? whole : worst;
    arrows_worst = arrows > arrows_worst ? arrows : arrows_worst;
    if (at - said < 60000)
        return;
    if (said)
        logf("tick: %.1f us mean, %.0f us worst; of which arrows %.1f us mean, %.0f us worst, %d out (%d ticks)", sum / ticks * kClockUs,
             worst * kClockUs, arrows_sum / ticks * kClockUs, arrows_worst * kClockUs, g_arrows_out, ticks);
    said = at;
    sum = worst = arrows_sum = arrows_worst = 0.0;
    ticks = 0;
}

void tick(uint64_t at)
{
    g_script_ticked_ms = at;
    const int64_t began = clock_now();
    who_drives(); // both before on_tick, which plans again when they change
    small_bike();
    stops_tick();
    heat_tick();
    drive_tick();
    on_tick();
    minimap();
    const int64_t before_arrows = clock_now();
    arrows_tick();
    const int64_t after = clock_now();
    tick_cost(static_cast<double>(after - began), static_cast<double>(after - before_arrows), at);
}

// Frame hook (RVA 0x00B0C990): runs on the game's main thread every frame,
// paused or not. When no script tick has come for half a second it runs
// paused_tick. Staged at its entry, which leaves alone x3Vice-style call
// redirects.
constexpr uint32_t kFrameRva = 0x00B0C990;
constexpr uint8_t kFrameBytes[6] = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28}; // push rsi; push rdi; sub rsp, 28h

void frame_before(uintptr_t, pengvin_regs_t*)
{
    if (g_disabled || g_dead)
        return;
    if (now_ms() - g_script_ticked_ms.load() > 500 && !g_ticking.exchange(true)) {
        paused_tick();
        g_ticking = false;
    }
}

void on_tick_cb(uintptr_t, uint32_t frame, double, bool player_ready)
{
    if (g_disabled)
        return;
    // The host's tick runs on the title's script thread. Before the player is
    // ready the title is still loading and the game natives are not safe to call;
    // still record the script tick so the paused hook keeps quiet.
    (void)frame;
    if (!player_ready) {
        g_script_ticked_ms = now_ms();
        return;
    }
    const uint64_t at = now_ms();
    if (!g_ticking.exchange(true)) {
        tick(at);
        g_ticking = false;
    }
    // The Windows menu follows the game's window and closes when it loses focus.
    if (g_menu_open && H->keyboard.window_state && !(H->keyboard.window_state(H->keyboard.ctx) & PENGVIN_WINDOW_FOCUSED))
        menu_close();
}

void on_shutdown_cb(uintptr_t)
{
    drive_stop(kAutoOff, "x3GPS stopped");
    voice_shutdown();
    logf("x3GPS " X3GPS_VERSION " stopped");
    g_menu_open = false;
}

// The rare crash while driving with the arrows on: the game's frame copy of its icons did not take
// the icons' lock, so an icon removed just then could be copied freed. Hold the lock around it.
constexpr uint32_t kIconCopyRva = 0x0022B040, kIconLockRva = 0x91607F0;
constexpr uint8_t kIconCopyBytes[6] = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54}; // push r15; push r14; push r12
void icon_copy_before(uintptr_t, pengvin_regs_t*) { win_call(base() + kLockEnterRva, {base() + kIconLockRva}); }
void icon_copy_after(uintptr_t, pengvin_regs_t*) { win_call(base() + kLockLeaveRva, {base() + kIconLockRva}); }

// The Win64 stubs for the two icon functions taking a float. On Win64 a float in
// the second argument goes in xmm1 (the integer argument slots are unaffected by it),
// and call_win64 passes only integer registers; so the stub takes the float bits in
// edx and moves them to xmm1 before tail-jumping to the title's function:
//   movd xmm1, edx        ; the float bits (second call argument, edx)
//   jmp [rip+0]; target   ; tail jump to the title function
// Called with {slot, float_bits[, 0]}: rcx = slot, rdx = bits, r8 = 0 (part).
uintptr_t make_float_thunk(uintptr_t target)
{
    if (!H || !target)
        return 0;
    uint8_t code[18] = {0x66, 0x0F, 0x6E, 0xCA, 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(code + 10, &target, 8);
    return H->hooks.alloc_near_stub ? H->hooks.alloc_near_stub(code, sizeof code) : 0;
}

bool stage_entry_after(uint32_t rva, const uint8_t* expected, std::size_t len, pengvin_hook_callback_fn before,
                       pengvin_hook_callback_fn after)
{
    if (!H || !H->hooks.stage_entry)
        return false;
    return H->hooks.stage_entry(H->hooks.ctx, base() + rva, expected, len, before, after, 0, nullptr);
}

bool stage_entry(uint32_t rva, const uint8_t* expected, std::size_t len, pengvin_hook_callback_fn before)
{
    return stage_entry_after(rva, expected, len, before, nullptr);
}

bool register_settings()
{
    if (!H || !H->config.register_bool)
        return false;
    const auto& c = H->config;
    const uintptr_t ctx = c.ctx;
    cfg.ignore_one_way = c.register_bool(ctx, utf8("ignore_one_way"), utf8("Allow wrong-way roads"),
                                         utf8("The route may go against one-way streets."), true, nullptr, 0);
    cfg.best_side = c.register_bool(ctx, utf8("best_side"), utf8("Route to the better side of the pin"),
                                    utf8("If a spot a few metres from your pin can be reached by a much shorter route, route there."), true,
                                    nullptr, 0);
    cfg.shortest_distance = c.register_bool(ctx, utf8("shortest_distance"), utf8("Shortest distance, not quickest"),
                                            utf8("Plans by metres, not by time."), false, nullptr, 0);
    const pengvin_utf8_t highways[] = {utf8("Off"), utf8("Bicycles, scooters"), utf8("Always")};
    cfg.avoid_highways = c.register_choice(ctx, utf8("avoid_highways"), utf8("Avoid highways"),
                                           utf8("Keep routes off highways: never, on a bicycle or a scooter, or in every vehicle."), highways,
                                           std::size(highways), 1, nullptr, 0);
    cfg.minimap_zoom = c.register_int(ctx, utf8("minimap_zoom"), utf8("Minimap zoom on foot"),
                                      utf8("Minimap zoom on foot, in percent of the game's own: 200 is twice as close, 50 shows twice as far."),
                                      100, kZoomLeast, kZoomMost, kZoomStep, nullptr, 0);
    cfg.minimap_zoom_driving = c.register_int(ctx, utf8("minimap_zoom_driving"), utf8("Minimap zoom driving"),
                                              utf8("The same while in a vehicle."), 100, kZoomLeast, kZoomMost, kZoomStep, nullptr, 0);
    cfg.arrows = c.register_bool(ctx, utf8("arrows"), utf8("Route arrows on the road"),
                                 utf8("Lays the game's race chevrons along the route to your waypoint while you drive."), true, nullptr, 0);
    const pengvin_utf8_t colours[] = {utf8("Route"), utf8("White"), utf8("Yellow"), utf8("Orange"), utf8("Red"), utf8("Pink"), utf8("Purple"),
                                      utf8("Blue"), utf8("Green"), utf8("Race pink")};
    cfg.arrows_colour = c.register_choice(ctx, utf8("arrows_colour"), utf8("Arrow colour"),
                                          utf8("The arrows' colour, in the game's own colour names (so colour-blind settings apply)."),
                                          colours, std::size(colours), 7, nullptr, 0);
    cfg.arrows_spacing = c.register_int(ctx, utf8("arrows_spacing"), utf8("Arrow spacing"),
                                        utf8("Metres from one arrow to the next, 3 to 10."), 5, 3, 10, 1, nullptr, 0);
    cfg.arrows_distance = c.register_int(ctx, utf8("arrows_distance"), utf8("Arrow distance"),
                                         utf8("How far ahead the arrows reach, 50 to 600 m. The game has about 67 arrows to give, so 5 m apart they reach 320 m."),
                                         200, 50, 600, 50, nullptr, 0);
    cfg.arrows_pulse = c.register_bool(ctx, utf8("arrows_pulse"), utf8("Arrows pulse"),
                                       utf8("Pulse the arrows in a wave that runs away from you; off leaves them still."), true, nullptr, 0);
    cfg.arrows_mission = c.register_bool(ctx, utf8("arrows_mission"), utf8("On mission routes"),
                                         utf8("Arrows along a mission's route too, when you have no waypoint of your own."), true, nullptr, 0);
    cfg.arrows_mission_colour = c.register_choice(ctx, utf8("arrows_mission_colour"), utf8("Mission arrow colour"),
                                                  utf8("The arrows' colour on a mission's route."), colours, std::size(colours), 9, nullptr, 0);
    cfg.turn_signs = c.register_bool(ctx, utf8("turn_signs"), utf8("Floating arrows over turns"),
                                     utf8("Arrows in the air over the turns ahead."), true, nullptr, 0);
    cfg.turn_signals = c.register_bool(ctx, utf8("turn_signals"), utf8("Automatic turn signals"),
                                       utf8("Your vehicle signals by itself before a turn on the route."), true, nullptr, 0);
    const pengvin_utf8_t kLooksChoice[] = {utf8("Arrows"), utf8("Line")};
    const pengvin_utf8_t kShowsChoice[] = {utf8("All"), utf8("Fewer"), utf8("Near turns")};
    const pengvin_utf8_t kVoiceChoice[] = {utf8("Off"), utf8("Calm"), utf8("Dry"), utf8("Vice")};
    cfg.avoid_police = c.register_bool(ctx, utf8("avoid_police"), utf8("Avoid the police"),
                                        utf8("Routes go round red wanted areas and the circle the police search in."), true, nullptr, 0);
    const pengvin_utf8_t clicks[] = {utf8("Off"), utf8("Every click"), utf8("With T held")};
    cfg.stops = c.register_choice(ctx, utf8("stops"), utf8("Clicks add stops"),
                                  utf8("Clicks on the map add stops: 0 off, 1 every click, 2 only with T held."), clicks,
                                  std::size(clicks), 1, nullptr, 0);
    pengvin_utf8_t places[kPlaceKindCount];
    for (int i = 0; i < kPlaceKindCount; ++i)
        places[i] = utf8(kPlaceNames[i]);
    cfg.find_kind = c.register_choice(ctx, utf8("find_kind"), utf8("Place to find"),
                                      utf8("Kind of place to find, in the menu's order."), places, std::size(places), 0, nullptr, 0);
    cfg.arrows_look = c.register_choice(ctx, utf8("arrows_look"), utf8("Route look"),
                                        utf8("Separate arrows, or one solid line on the road."), kLooksChoice, std::size(kLooksChoice), 0,
                                        nullptr, 0);
    cfg.arrows_opacity = c.register_int(ctx, utf8("arrows_opacity"), utf8("Arrows opacity"),
                                        utf8("How strong the arrows and the line are, 10 to 100%."), 100, 10, 100, 10, nullptr, 0);
    cfg.arrows_size = c.register_int(ctx, utf8("arrows_size"), utf8("Arrow size"),
                                     utf8("How big the arrows on the road are, 50 to 200%."), 100, 50, 200, 10, nullptr, 0);
    cfg.arrows_far_fade = c.register_bool(ctx, utf8("arrows_far_fade"), utf8("Far arrows fade"),
                                          utf8("Makes arrows fainter the further ahead they are."), false, nullptr, 0);
    cfg.arrows_show = c.register_choice(ctx, utf8("arrows_show"), utf8("Arrows show"),
                                        utf8("Arrows all along the route, fewer on straights, or only near turns."), kShowsChoice,
                                        std::size(kShowsChoice), 0, nullptr, 0);
    cfg.voice = c.register_choice(ctx, utf8("voice"), utf8("Spoken directions"),
                                  utf8("The spoken directions: 0 off, 1 Calm, 2 Dry, 3 Vice."), kVoiceChoice, std::size(kVoiceChoice), 1,
                                  nullptr, 0);
    cfg.voice_volume = c.register_int(ctx, utf8("voice_volume"), utf8("Voice volume"),
                                      utf8("How loud the spoken directions and chime are, 0 to 100."), 20, 0, 100, 10, nullptr, 0);
    cfg.voice_chime = c.register_bool(ctx, utf8("voice_chime"), utf8("Corner chime"),
                                      utf8("Sounds a chime as you reach a turn that was called."), true, nullptr, 0);
    cfg.minimap_across = c.register_int(ctx, utf8("minimap_across"), utf8("Move minimap right"),
                                        utf8("0% is the game's own place, 100% the right edge of the screen."), 0, 0, 100, 5, nullptr, 0);
    cfg.minimap_up = c.register_int(ctx, utf8("minimap_up"), utf8("Move minimap up"),
                                    utf8("0% is the game's own place, 100% the top of the screen."), 0, 0, 100, 5, nullptr, 0);
    cfg.minimap_size = c.register_int(ctx, utf8("minimap_size"), utf8("Minimap size"),
                                      utf8("Minimap size in percent of the game's own, 50 to 200."), 100, 50, 200, 5, nullptr, 0);
    cfg.minimap_north = c.register_bool(ctx, utf8("minimap_north"), utf8("Keep minimap north up"),
                                        utf8("The map stays still and your arrow turns."), false, nullptr, 0);
    if (c.register_button) {
        for (int p = 0; p < kPresetCount; ++p) {
            char key[32] = {}, label[64] = {}, description[96] = {};
            std::snprintf(key, sizeof key, "preset_%d", p);
            std::snprintf(label, sizeof label, "Apply preset: %s", kPresets[p].name);
            std::snprintf(description, sizeof description, "Sets the three routing switches to the %s preset.", kPresets[p].name);
            c.register_button(ctx, utf8(key), utf8(label), utf8(description), &on_preset_button, static_cast<uintptr_t>(p));
        }
        for (int p = 0; p < kStyleCount; ++p) {
            char key[32] = {}, label[64] = {}, description[96] = {};
            std::snprintf(key, sizeof key, "style_%d", p);
            std::snprintf(label, sizeof label, "Apply arrow style: %s", kStylePresets[p].name);
            std::snprintf(description, sizeof description, "Sets the arrow Style options to %s.", kStylePresets[p].name);
            c.register_button(ctx, utf8(key), utf8(label), utf8(description), &on_style_button, static_cast<uintptr_t>(p));
        }
    }
    return cfg.ignore_one_way && cfg.best_side && cfg.shortest_distance && cfg.avoid_highways && cfg.minimap_zoom
        && cfg.minimap_zoom_driving && cfg.arrows && cfg.arrows_colour && cfg.arrows_spacing && cfg.arrows_distance && cfg.arrows_pulse
        && cfg.arrows_mission && cfg.arrows_mission_colour && cfg.turn_signs && cfg.turn_signals && cfg.avoid_police && cfg.stops
        && cfg.find_kind && cfg.arrows_look && cfg.arrows_opacity && cfg.arrows_size && cfg.arrows_far_fade && cfg.arrows_show
        && cfg.voice && cfg.voice_volume && cfg.voice_chime && cfg.minimap_across && cfg.minimap_up && cfg.minimap_size
        && cfg.minimap_north;
}

bool register_action()
{
    if (!H || !H->actions.register_action)
        return false;
    pengvin_action_desc_t desc{};
    desc.size = sizeof desc;
    desc.id = utf8("open_menu");
    desc.label = utf8("Open the x3GPS menu");
    desc.description = utf8("Opens or closes the in-game x3GPS menu.");
    desc.default_key.vk = PENGVIN_VK_HOME;
    desc.default_key.modifiers = 0;
    desc.consume = true;
    desc.default_pad.buttons = 0;
    desc.callback = &on_open_action;
    desc.user = 0;
    g_open_action = H->actions.register_action(H->actions.ctx, &desc);
    return g_open_action != 0;
}

} // namespace

extern "C" __attribute__((visibility("default"))) bool pengvin_mod_entry(const pengvin_host_api_t* host, pengvin_mod_callbacks_t* callbacks)
{
    if (!host || !callbacks)
        return false;
    if (host->abi_version != PENGVIN_MOD_ABI_VERSION || host->size < sizeof(pengvin_host_api_t)
        || callbacks->size < sizeof(pengvin_mod_callbacks_t))
        return false;
    H = host;
    g_disabled = true;
    g_dead = false;

    logf("x3GPS " X3GPS_VERSION " loaded: waiting for the game");

    if (!host->title_base || host->title_image_size < kImageSize) {
        logf("no 1.0.2.1 title was mapped (image size %x, expected at least %x): x3GPS does nothing", host->title_image_size,
             kImageSize);
    } else {
        if (host->title_image_size != kImageSize)
            logf("the title is a converted copy, %x bytes in memory: the code at the entry points is checked as usual",
                 host->title_image_size);
        const bool route_hook = stage_entry(kStartRouteRva, kStartRouteBytes, sizeof kStartRouteBytes, &start_route_before);
        if (!route_hook) {
            logf("the route start is not the expected code (another build, or already hooked): x3GPS does nothing");
        } else {
            const bool frame_hook = stage_entry(kFrameRva, kFrameBytes, sizeof kFrameBytes, &frame_before);
            if (!frame_hook)
                logf("the game's frame function is not the expected code: a setting changed on the pause map takes effect when the map is closed");
            g_thunk_number = make_float_thunk(base() + kIconNumberRva);
            g_thunk_fade = make_float_thunk(base() + kIconFadeRva);
            if (!g_thunk_number || !g_thunk_fade)
                logf("no Win64 stub could be placed for the icon functions: route arrows stay off");
            // The icon-copy lock: fixes the rare crash when an arrow is removed as the game copies icons.
            if (!stage_entry_after(kIconCopyRva, kIconCopyBytes, sizeof kIconCopyBytes, &icon_copy_before, &icon_copy_after))
                logf("icons: could not hook the icon copy (%x): the rare arrow-removal crash remains", kIconCopyRva);
            // The solid route line: its marker function and the per-frame close-markers hook.
            uint8_t marker_code[sizeof kShowMarkerCode] = {};
            if (mem_read(base() + kShowMarkerRva, marker_code, sizeof marker_code)
                && std::memcmp(marker_code, kShowMarkerCode, sizeof kShowMarkerCode) == 0) {
                g_line_works = stage_entry(kCloseMarkersRva, kCloseMarkersCode, sizeof kCloseMarkersCode, &close_markers_before);
                if (!g_line_works)
                    logf("line: the game's marker code is not as expected: arrows instead of a line");
            } else {
                logf("line: the game's marker code is not as expected: arrows instead of a line");
            }
            install_minimap();
            g_route_works = install_route();
            if (!g_route_works)
                logf("route: the game's planning code is not as expected (another mod, such as GPS-Tools, in it?): no stops and no way round the police");
            g_icons_work = g_route_works && install_icons();
            g_stops_work = g_icons_work && install_stops();
            g_stops_state = g_stops_work ? kStopsOn : g_icons_work ? kStopsNoClicks : kStopsOff;
            logf(g_stops_work ? "stops: on"
                    : g_icons_work ? "stops: the map's code is not as expected (another mod in it?): clicks on it add none, the menu can"
                                   : "stops: off");
            install_heat();
            g_disabled = false;
            logf("x3GPS " X3GPS_VERSION ": improving waypoint routes");
        }
    }

    const bool settings_ok = register_settings();
    if (!settings_ok)
        logf("some settings could not be registered: defaults are used");
    if (!register_action())
        logf("the Open the x3GPS menu action could not be registered");

    callbacks->tick = &on_tick_cb;
    callbacks->overlay = &overlay_paint;
    callbacks->on_key = &on_key;
    callbacks->shutdown = &on_shutdown_cb;
    return true;
}
