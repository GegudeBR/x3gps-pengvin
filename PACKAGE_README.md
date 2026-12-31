# x3GPS — PengVIn (Linux) version

Makes the map's GPS take a sensible way to your waypoint, lays route arrows on the
road, and lets you set the minimap's zoom, for the Xbox build **1.0.2.1** of
GTA VI. Native Linux (PengVIn) port of the [Windows mod by Alexr03](https://github.com/Alexr03/x3GPS).
No game file is modified: the changes are applied in memory.

## Install

1. Close the game.
2. Copy this `x3gps` folder into PengVIn's mods folder (`title.mods`, or the
   **Mods** tab in `pengvin gui`).
3. Enable **x3GPS** in the Launcher's **Mods** tab and start the game.
4. The menu opens with **Home** (rebind it under **Pause → Settings → PengVIn →
   Mods → Hotkeys**); settings live under the same **PengVIn → Mods** page and
   are saved in `<mods>/.pengvin/config/x3gps.toml`.

## What it does

- **Allow wrong-way roads**, **route to the better side of the pin**, **shortest
  distance** and **avoid highways** (never / bikes and scooters / always).
- **Presets**: Default, Smart (a fresh install), Shortest, Legal.
- **Stops**: click the map to add a stop (up to eight), click a stop to remove it, hold
  the mouse button to put it where it fits best; Stops tab: sort into the shortest order,
  clear the route, and find the nearest shop of a kind or add one on the way.
- **Avoid the police**: routes go round red wanted areas and the police search circle.
- **Route arrows on the road**: on/off, colour, spacing, distance, pulse; also along
  a mission's route when you have no waypoint. **Look** chooses separate arrows or one
  solid line; **Style** sets opacity, size, far fade and show (all / fewer / near turns).
- **Floating arrows over the turns ahead** and **automatic turn signals** before each
  turn of the route.
- **Spoken directions**: Off / Calm / Dry / Vice, volume and corner chime.
- **Auto drive**: the game drives your waypoint route with the normal camera; steer or
  brake/handbrake/exit to take over.
- **Minimap zoom** on foot and while driving (30–300%), plus **move right/up**, **size**
  (50–200%) and **keep north up**.

Change a setting and the route to the current pin is planned again within half a
second, on the pause map too.

## Controls

| Key | Does |
| --- | --- |
| Home | Opens and closes the menu (rebindable) |
| Q, E | Switch tabs (Routes, Stops, Arrows, Style, Turns, Minimap) |
| Up, Down | Move between rows |
| Left, Right | Change the row |
| Enter | Change a row, or do an action row (Auto drive, Clear route) |
| Backspace, Escape | Close |

A recording of the game alone does not show the menu panel.

## Limits

- Needs **PengVIn 0.3.1 or newer** (mod ABI 1.6) and game build **1.0.2.1**
  (Xbox). On another build x3GPS logs that it does nothing.
- The game plans no route while you are on foot; x3GPS changes routes once you
  are in a vehicle, and leaves the route to the game while you are a passenger (taxi,
  RydeMe).
- Another GPS/route mod may conflict; the log names refused hooks.
- x3Console commands (`gps clear`, `gps order`, `gps nearest food`, `gps along gas`,
  `gps drive`, `gps style`) are not available: x3Console is a separate Windows console
  DLL that PengVIn does not have. Use the Stops tab and the menu's action rows instead.
- Spoken directions need the bundled `assets/*.voice` files and PengVIn's audio API.
- Log: `<mods>/.pengvin/logs/x3gps.log`.

Credits: original x3GPS by Alexr03 (MIT); Linux/PengVIn port by Gegude
(GPL-3.0-or-later, see LICENSE in the repository). Source and issues:
https://github.com/GegudeBR/x3gps-pengvin. The route-arrows knowledge is from
Route Arrows by SpysyWeeb (MIT); turn directions from GPS HUD by garuspl; auto drive
from GPS-Tools by Broekmans (MIT). Free
fan-made mod, not affiliated with Rockstar Games or Take-Two.
