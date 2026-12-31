// Moving, resizing and north-locking the HUD minimap (port of upstream minimap.inc, guarded memory).
constexpr uint32_t kMinimapUpdateRva2 = 0xB83EC0;
constexpr uint8_t kMinimapUpdateCode2[] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCE};
constexpr uint32_t kRegionLaidOutRva2 = 0x76C1B0;
constexpr uint8_t kRegionLaidOutCode2[] = {0x56, 0x48, 0x83, 0xEC, 0x50};
constexpr uint32_t kUiRegionRva = 0x6312440;
constexpr size_t kUiMoved = 0xA8 / 8;
constexpr size_t kUiLeft = 0x30, kUiBottom = 0x3C, kUiAcross = 0x60, kUiDown = 0x64, kUiParent = 0x70, kUiSlot = 0xA0,
                kUiSize = 0xB0, kUiScale = 0x108, kUiChildren = 0x16C;
constexpr float kGapLeft = 64, kGapBottom = 56, kMapWide = 604, kMapHigh = 336 + 153;

struct MapPlace {
    float right, up, scale;
};
MapPlace minimap_place(float screen_wide, float screen_high, int across, int up, int size)
{
    const float scale = static_cast<float>(size) / 100.0f;
    const float right = std::max(0.0f, screen_wide - 2 * kGapLeft - kMapWide * scale);
    const float top = std::max(0.0f, screen_high - 2 * kGapBottom - kMapHigh * scale);
    return {right * static_cast<float>(across) / 100.0f, top * static_cast<float>(up) / 100.0f, scale};
}

std::atomic<int> g_place_across{0}, g_place_up{0}, g_place_size{100};
std::atomic<bool> g_place_failed{false};
struct {
    uintptr_t region = 0, content = 0, stack = 0;
    float wide = 0, high = 0;
    float was[4]{}, put[4]{};
} g_place;

bool find_place(uintptr_t element)
{
    uintptr_t stack = 0, content = 0, region = element;
    for (int i = 0; region; ++i) {
        uintptr_t vtable = 0;
        if (!rd(region, vtable) || vtable != base() + kUiRegionRva)
            break;
        if (i == 12)
            return false;
        stack = content;
        content = region;
        if (!rd(region + kUiParent, region) || !region)
            return false;
    }
    uint32_t region_children = 0, content_children = 0;
    if (!region || !stack || stack == element || !rd(region + kUiChildren, region_children) || region_children != 1
        || !rd(content + kUiChildren, content_children) || content_children != 1)
        return false;
    for (uintptr_t object : {content, stack}) {
        int32_t across = 0, down = 0;
        if (!rd(object + kUiAcross, across) || !rd(object + kUiDown, down) || across != 0 || down != 2)
            return false;
    }
    uintptr_t top = region;
    for (int i = 0; i < 12; ++i) {
        uintptr_t parent = 0;
        if (!rd(top + kUiParent, parent) || !parent)
            break;
        top = parent;
    }
    float wide = 0, high = 0;
    if (!rd(top + kUiSize, wide) || !rd(top + kUiSize + 4, high) || !(wide >= 640 && wide <= 20000 && high >= 640 && high <= 20000))
        return false;
    g_place.wide = wide, g_place.high = high;
    if (g_place.stack != stack || g_place.content != content) {
        float now[4] = {};
        if (!rd(stack + kUiLeft, now[0]) || !rd(stack + kUiBottom, now[1]) || !rd(content + kUiScale, now[2])
            || !rd(content + kUiScale + 4, now[3]))
            return false;
        std::copy(now, now + 4, g_place.was);
        std::copy(now, now + 4, g_place.put);
        logf("minimap: found in the HUD, margins %.1f and %.1f, scale %.2f, on a screen of %.0f x %.0f", now[0], now[1], now[2],
             wide, high);
    }
    g_place.region = region, g_place.content = content, g_place.stack = stack;
    return true;
}

bool put_place()
{
    uintptr_t stack = g_place.stack, content = g_place.content;
    if (!stack || !content)
        return false;
    float field[4] = {};
    if (!rd(stack + kUiLeft, field[0]) || !rd(stack + kUiBottom, field[1]) || !rd(content + kUiScale, field[2])
        || !rd(content + kUiScale + 4, field[3]))
        return false;
    for (int i = 0; i < 4; ++i)
        if (field[i] != g_place.put[i])
            g_place.was[i] = field[i];
    float want[4] = {g_place.was[0], g_place.was[1], g_place.was[2], g_place.was[3]};
    const int across = g_place_across, up = g_place_up, size = g_place_size;
    float slot = 0, left = 0;
    if (!rd(stack + kUiSlot + 4, slot) || !rd(content + kUiLeft, left))
        return false;
    if ((across || up || size != 100) && slot > 0 && g_place.was[2] > 0.01f && g_place.was[3] > 0.01f) {
        const MapPlace place = minimap_place(g_place.wide, g_place.high, across, up, size);
        want[2] = g_place.was[2] * place.scale, want[3] = g_place.was[3] * place.scale;
        want[0] = ((left + g_place.was[0]) * g_place.was[2] + place.right) / want[2] - left;
        want[1] = slot - ((slot - g_place.was[1]) * g_place.was[3] - place.up) / want[3];
    }
    bool wrote = false;
    for (int i = 0; i < 4; ++i) {
        wrote |= field[i] != want[i];
        g_place.put[i] = want[i];
    }
    if (wrote) {
        if (!wr(stack + kUiLeft, want[0]) || !wr(stack + kUiBottom, want[1]) || !wr(content + kUiScale, want[2])
            || !wr(content + kUiScale + 4, want[3]))
            return false;
        uintptr_t vtable = 0;
        if (rd(content, vtable) && vtable) {
            uintptr_t moved = 0;
            if (rd(vtable + kUiMoved * 8, moved) && moved)
                win_call(moved, {content});
        }
    }
    return wrote;
}

void place_minimap(uintptr_t element)
{
    if (g_place_failed)
        return;
    bool ok = true;
    if (element)
        ok = find_place(element);
    if (ok)
        ok = put_place();
    if (!ok) {
        g_place_failed = true;
        logf("minimap: the HUD's objects were not there to change: no moving or resizing until the next start");
    }
}

// Thread-local stack of elements captured before the minimap update, used after the original.
thread_local uintptr_t t_minimap_elements[16];
thread_local int t_minimap_depth = 0;
void minimap_update_before(uintptr_t, pengvin_regs_t* regs)
{
    if (t_minimap_depth < 16)
        t_minimap_elements[t_minimap_depth++] = regs->rcx;
}
void minimap_update_after(uintptr_t, pengvin_regs_t*)
{
    if (t_minimap_depth <= 0)
        return;
    const uintptr_t element = t_minimap_elements[--t_minimap_depth];
    if (!element || g_place_failed)
        return;
    const bool wrote = [&] {
        if (!find_place(element))
            return false;
        return put_place();
    }();
    if (g_place_failed)
        return;
    if (wrote && g_place.region && H->hooks.trampoline_for) {
        const uintptr_t original = H->hooks.trampoline_for(base() + kRegionLaidOutRva2);
        if (original)
            win_call(original, {g_place.region});
    }
}
void region_laid_out_before(uintptr_t, pengvin_regs_t* regs)
{
    if (!g_place_failed && regs->rcx && regs->rcx == g_place.region)
        place_minimap(0); // the original layout follows and takes the scale
}

// Five times a second: the settings, for the UI's thread.
void minimap_settings()
{
    auto setting = [](pengvin_config_id_t id, int otherwise, int least, int most) {
        const int value = cfg_int(id, otherwise);
        return value < least || value > most ? otherwise : value;
    };
    const int across = setting(cfg.minimap_across, 0, 0, 100), up = setting(cfg.minimap_up, 0, 0, 100),
              size = setting(cfg.minimap_size, 100, 50, 200);
    static int said_across = -1, said_up = -1, said_size = -1;
    if (across != said_across || up != said_up || size != said_size) {
        logf("minimap: %d %% right, %d %% up, size %d %%", across, up, size);
        said_across = across, said_up = up, said_size = size;
    }
    g_place_across = across, g_place_up = up, g_place_size = size;
}

// --- north up ---
constexpr size_t kLockedHeading = 0x450;
constexpr int16_t kTurnsWithYou = -360;
bool g_north_put = false;
void keep_north(int16_t& heading, bool on)
{
    if (on && heading == kTurnsWithYou)
        heading = 0, g_north_put = true;
    else if (!on && g_north_put) {
        if (heading == 0)
            heading = kTurnsWithYou;
        g_north_put = false;
    }
}
void north(uint32_t manager_rva)
{
    const bool on = cfg_bool(cfg.minimap_north, false);
    uintptr_t manager = 0;
    int16_t heading = 0;
    if (!rd(base() + manager_rva, manager) || !manager || !rd(manager + kLockedHeading, heading))
        return;
    const int16_t before = heading;
    keep_north(heading, on);
    if (heading != before)
        wr(manager + kLockedHeading, heading);
}

bool stage_entry_after(uint32_t rva, const uint8_t* expected, size_t len, pengvin_hook_callback_fn before,
                       pengvin_hook_callback_fn after);
void install_minimap()
{
    // Check the code bytes first.
    uint8_t a[sizeof kMinimapUpdateCode2] = {}, b[sizeof kRegionLaidOutCode2] = {};
    if (!mem_read(base() + kMinimapUpdateRva2, a, sizeof a) || std::memcmp(a, kMinimapUpdateCode2, sizeof a)
        || !mem_read(base() + kRegionLaidOutRva2, b, sizeof b) || std::memcmp(b, kRegionLaidOutCode2, sizeof b)) {
        logf("minimap: the HUD's code is not as expected: no moving or resizing");
        return;
    }
    if (!stage_entry_after(kRegionLaidOutRva2, kRegionLaidOutCode2, sizeof kRegionLaidOutCode2, &region_laid_out_before, nullptr)) {
        logf("minimap: could not hook %x: no moving or resizing", kRegionLaidOutRva2);
        return;
    }
    if (!stage_entry_after(kMinimapUpdateRva2, kMinimapUpdateCode2, sizeof kMinimapUpdateCode2, &minimap_update_before,
                           &minimap_update_after))
        logf("minimap: could not hook %x: no moving or resizing", kMinimapUpdateRva2);
}
