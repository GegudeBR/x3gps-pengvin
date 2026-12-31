// Auto drive with the normal camera (port of upstream drive.inc).
constexpr uint32_t kMissionRva = 0x9E40E38;
constexpr uint32_t n_auto_camera = 0x04507C30, n_auto_clear = 0x044FD5B0, n_auto_disabled = 0x04507BD0,
                   n_auto_drives = 0x04503260, n_pressed = 0x04BCF600, n_cutscene = 0x04BF56C0;
constexpr uint32_t kBrakes[] = {joaat("input_veh_brake"), joaat("input_veh_car_brake")};
constexpr uint32_t kHands[] = {joaat("input_veh_handbrake"), joaat("input_veh_car_handbrake"), joaat("input_veh_exit"),
                               joaat("input_veh_move_left_only"), joaat("input_veh_move_right_only")};
constexpr uint64_t kDriveStartMs = 6000, kDriveLostMs = 4000, kDriveHandsMs = 1000, kDriveBrakeMs = 700, kDriveRouteMs = 1500;

std::atomic<bool> g_auto{false};
bool g_auto_dead = false, g_auto_began = false;
uint64_t g_auto_at = 0, g_auto_idle = 0, g_auto_brake = 0, g_auto_route = 0;

bool auto_native(uint32_t native, Call& c)
{
    Frame frame{c.args, c.returns, c.count, 0};
    if (g_auto_dead)
        return false;
    if (native_call(base() + native, &frame))
        return true;
    g_auto_dead = true;
    g_auto = false;
    logf("auto drive: the native at %x faulted: none until the game restarts", native);
    return false;
}
bool auto_flag(uint32_t native)
{
    Call c;
    return auto_native(native, c) && (c.returns[0] & 0xFF);
}
template <size_t N> bool any_down(const uint32_t (&controls)[N])
{
    return std::any_of(std::begin(controls), std::end(controls), [](uint32_t control) {
        Call c;
        c.push_i32(0);
        c.push_u32(control);
        return auto_native(n_pressed, c) && (c.returns[0] & 0xFF);
    });
}

void drive_stop(int said, const char* why)
{
    if (!g_auto.exchange(false))
        return;
    Call camera, off;
    auto_native(n_auto_clear, camera);
    off.push_u64(0);
    off.push_u64(1);
    auto_native(n_auto_disabled, off);
    g_auto_said = said;
    logf("auto drive: off, %s", why);
}

void drive_switch()
{
    if (g_auto) {
        drive_stop(kAutoOff, "switched off");
        return;
    }
    if (g_auto_dead || g_wheel != Wheel::Player || !waypoint_active()) {
        g_auto_said = g_wheel != Wheel::Player ? kAutoNoCar : kAutoNoRoute;
        logf("auto drive: needs the player at the wheel and a waypoint");
        return;
    }
    Call camera;
    if (!auto_native(n_auto_camera, camera))
        return;
    g_auto_at = g_auto_idle = g_auto_route = now_ms();
    g_auto_brake = 0;
    g_auto_began = false;
    g_auto = true;
    g_auto_said = kAutoOff;
    logf("auto drive: on, waiting for the game to take the wheel");
}

void drive_tick()
{
    static uint64_t last = 0;
    const uint64_t now = now_ms(), gone = now - last;
    last = now;
    if (Do wanted = Do::Drive; g_do.compare_exchange_strong(wanted, Do::Nothing))
        drive_switch();
    if (!g_auto)
        return;
    if (gone > 250) {
        g_auto_at += gone, g_auto_idle += gone, g_auto_route += gone;
        g_auto_brake = 0;
    }
    if (g_wheel == Wheel::Other)
        return drive_stop(kAutoOff, "the player left the wheel");
    uint8_t mission = 0;
    if ((rd(base() + kMissionRva, mission) && mission) || auto_flag(n_cutscene))
        return drive_stop(kAutoOff, "a mission or a cutscene");
    if (waypoint_active())
        g_auto_route = now;
    else if (now - g_auto_route > kDriveRouteMs)
        return drive_stop(kAutoOff, "the route is done");
    if (now - g_auto_at > kDriveHandsMs) {
        if (!any_down(kBrakes))
            g_auto_brake = 0;
        else if (!g_auto_brake)
            g_auto_brake = now;
        if ((g_auto_brake && now - g_auto_brake > kDriveBrakeMs) || any_down(kHands))
            return drive_stop(kAutoOff, "the player took over");
    }
    if (auto_flag(n_auto_drives)) {
        g_auto_idle = now;
        if (!g_auto_began)
            logf("auto drive: the game drives");
        g_auto_began = true;
    } else if (now - g_auto_idle > (g_auto_began ? kDriveLostMs : kDriveStartMs)) {
        drive_stop(g_auto_began ? kAutoOff : kAutoNotHere,
                   g_auto_began ? "the game stopped driving" : "the game does not drive this vehicle, or not here");
    }
}

int x3gps_auto() { return g_auto ? kAutoOn : g_auto_said.load(); }
