# EDUP - NHOE

**Native Haptics Odyssey Expanded** restores Elite Dangerous's muted native controller vibration and adds mapped haptic feedback for Odyssey, ship combat, Supercruise Overdrive, SRVs, and exploration.

[Releases and checksums](https://github.com/Fenris159/EDUP-NHOE/releases) · [Changelog](CHANGELOG.md) · [Testing guide](docs/TESTING.md) · [Report feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) · [Discord](https://discord.gg/YaqbMTE7z)

## About

Elite Dangerous still dispatches its original Wwise Motion effects, but the PC build mutes the shared Motion bus and reduces output to two XInput grip motors. EDUP - NHOE restores native gain, preserves Frontier's four-channel impulse trigger authoring before that reduction, and layers separate haptic patterns for Odyssey and post-Horizons gameplay.

The runtime is strictly haptic-only. Elite Dangerous keeps full control of buttons, sticks, poses, bindings, and event timing.

## Features

- **Restored native vibration:** Restores Frontier's original Motion cues while preserving the `<= 0.05` noise floor, authored envelopes, conditional mutes, and stops.
- **Four-channel preservation:** Carries grip and impulse trigger channels independently on supported controllers and runtimes, falling back cleanly when triggers are unavailable. See [Four-motor restoration](docs/FOUR-MOTOR-RESTORATION.md).
- **Reconnected ship weapons and hull scaling:** Relinks 22 audio-only Cannon, Railgun, and Guardian weapon variants to their authored Motion cues and scales native and added weapons by hull size (`spaceship_size_self`).
- **Odyssey on-foot haptics:** Covers all 17 terrain surfaces for sprinting footsteps and landings (walking and normal jogging stay silent), micro-G mag-boot clicks, jetpack thrust and low-fuel sputter, 12 weapons, 5 tools, grenades, combat hits, suit vitals, airlocks, and turbolifts.
- **Ship combat, SCO, space, and SRVs:** Adds synthesized ship hardpoints, incoming player shield impacts, countermeasures, native-Wwise SCO turbulence, fuel scooping, FSD supercharge, DSS/FSS/Composition scanners, limpets, interdictions, and Scarab/Scorpion/MEV Rhino cues.
- **Multi-platform delivery:** Supports GameInput on Windows and Linux/Proton, xpadneo Bluetooth HID on Linux, a native macOS Core Haptics companion for CrossOver, XInput fallback, and SteamVR, legacy Meta, and OpenXR VR frontends.

## Installation

### Requirements

- **Game:** Elite Dangerous Live (Odyssey or Live Horizons). Legacy 3.8 is unsupported.
- **Platform:** Windows x64, Linux x86-64 (Proton), or macOS 11.3+ (CrossOver).
- **Hardware:** Any XInput or four-motor GameInput gamepad, or a compatible SteamVR, Meta, or OpenXR headset.

### Desktop installer (Windows and Linux)

Download the **Windows `.exe`**, **Linux `.AppImage`**, or **Linux `.deb`** from the [release page](https://github.com/Fenris159/EDUP-NHOE/releases). Arch Linux users can build the included `edup-nhoe-bin` AUR recipe.

1. Close Elite Dangerous and the Frontier launcher, then open the installer. Pick a detected Live installation or click **Browse** to choose your game folder.
2. *(Optional)* Open the **Controller** tab, choose a connected gamepad, click **Test vibration**, and click **Save selection**. The installer writes `[Controller] DeviceId` into `nhoe.ini` on install or update.
3. Click **Install mod** to deploy the bundled package. Use **Check GitHub for updates** for a newer release, or **Select ZIP** for a local archive.
4. *(Linux only)* Choose gamepad or SteamVR launch setup. Copy the launch options into Steam, or exit Steam and preview the installer's edit while keeping your existing options.
5. *(OpenXR only)* Register the per-user OpenXR haptics layer from the installer.

Reopen the installer at any time to change your saved controller, verify or repair files, or uninstall cleanly. See the [Installer guide](docs/INSTALLER-STRATEGY.md).

### Manual ZIP (Windows, Linux/Proton, and Mac/CrossOver)

Each release also provides manual ZIP archives with a platform-specific `INSTALL.txt`.

1. Close Elite Dangerous and its launcher, then back up any matching files in your game folder.
2. Copy the contents of `Copy-to-game` beside `EliteDangerous64.exe` (keep any `ed-vr-haptics` subfolder or macOS app bundle intact).
3. Follow your platform guide for launch setup:
   - [Windows instructions](docs/INSTALL-WINDOWS.txt)
   - [Linux / Proton instructions](docs/INSTALL-LINUX.txt)
   - [Mac / CrossOver instructions](docs/INSTALL-MAC.txt) — set `dinput8` to **Native then Builtin** in Wine Configuration and open the ad hoc signed `ed-macos-haptics.app` once for its capability check.
   - [Optional OpenXR registration](docs/OPENXR.txt)

## Configuration

The shipped [`config/nhoe.ini`](config/nhoe.ini) separates **native restored vibrations** from **added haptics**:

| Section | Controls |
| --- | --- |
| `[Native]`, `[Native.Categories]` | Output-stage multipliers (`Strength`, `MainMotors`, `TriggerMotors`, `0..200`, default `100`) and per-voice native Wwise category sliders (`ShipWeapons`, `ShipImpacts`, `ShipEnginesAndModules`, `FsdAndSupercruise`, `DockingAndStations`, `Srv`, `Explosions`, `ThargoidAndEnvironment`, `TransitionsAndUI`, `Other`). |
| `[Comfort]` | Ergonomic mixer-stage limiter, preview-camera mute, and binding-aware trigger routing (`Enabled=1`, `PeakCeiling=85`, `ApplyToNative=1`, `SustainTaper=1`, `SustainGripCeiling=32`, `SustainTriggerCeiling=18`, `MuteMenuCameras=1`, `TriggerHandedness=auto`). Actively caps and tapers both added and restored native haptics by default (preserving full peak punch across a 1.5 s grace window), silences preview menus/external vanity cameras (`ShipYard`, `OutFitting`, `Livery`, `Engineers`, `Carrier 3D`, `Holo-Me`, `External_Vanity*`), and routes asymmetric On-Foot, SRV turret/missile, and DSS/Composition Scanner triggers to match Elite's active `.binds` file (`auto`, refreshed at startup, on exiting Options/Settings, and on `.binds` changes; or force `right` / `left`; ship hardpoint weapons stay symmetric). Set `ApplyToNative=0` (or `Enabled=0`) and `MuteMenuCameras=0` live to restore 100% unmodified native output. |
| `[OnFoot]`, `[OnFoot.*]` | Master `Enabled` / `Strength` (`0..100`, default `60`) plus `0..200` multipliers for movement, combat, tools, vitals, and world cues. |
| `[ShipCombat]`, `[ShipCombat.*]` | Master `Enabled` / `Strength`, `TriggerStrength`, `HullSizeScaling` (`1`/`0`), per-weapon-family sliders, incoming player `ShieldImpacts`, and countermeasure/utility sliders. |
| `[SCO]` | Master `Enabled` / `Strength` plus `EngageJolt`, `Turbulence`, and `DisengageJolt`. |
| `[Space]`, `[SRV]` | Master `Enabled` / `Strength` plus sliders for fuel scooping, FSD supercharge, scanners, limpets, hostile hatch-breaker alarm, interdiction, caustic/Thargoid cues, escape pod, and Scarab/Scorpion/MEV Rhino cues. |
| `[Controller]` | `Output=auto` (four-motor GameInput or macOS companion with XInput fallback), `Output=macos` (macOS Core Haptics with XInput fallback, skipping GameInput), or `Output=xinput` (two-motor XInput), plus `DeviceId=auto` or an installer-saved controller ID. |

Strength and category edits hot-reload every ~0.5 seconds while Elite Dangerous runs. Missing files or older four-section configs fall back safely to built-in defaults. Restart Elite after changing `[Controller]` or enabling a previously disabled top-level section.

To test Frontier's restored native vibrations alone, disable all added sections in `nhoe.ini` and restart Elite:

```ini
[OnFoot]
Enabled=0
[ShipCombat]
Enabled=0
[SCO]
Enabled=0
[Space]
Enabled=0
[SRV]
Enabled=0
```

## Compatibility and testing

The reference verified executable is build `2026.12.08.337337` (`EliteDangerous64.exe`), SHA-256:

```text
acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd
```

At startup, NHOE resolves hooks, vtables, Wwise exports, and the `XInputSetState` slot dynamically through PE table lookup and masked signature scanning rather than hard-locking to one hash. If any core signature or converter layout changes, core restoration fails closed and records `resolution_stage` in `restoration-status.json`. Optional subsystems (supplemental hooks, per-category native scaling, and tracing) degrade independently.

Four-motor delivery depends on what the controller, connection, and runtime expose. Steam Input can present a virtual gamepad with fewer motors, and Linux HID access uses existing system permissions. Physical VR output and macOS four-motor playback still need hardware confirmation.

When reporting feedback, test one action at a time and include the package version, OS/runtime version, controller and connection, Steam Input state, and which motors or hands you actually felt. See the [Testing guide](docs/TESTING.md).

## Community

Join the [EDUP Discord](https://discord.gg/YaqbMTE7z) to get setup help, share hardware feedback, or hang out with the community and follow EDUP updates.

## Roadmap

Native restoration and added effects have separate origins. Turning off added effects preserves native output.

### Native restoration

| Area | Implemented | Next milestone |
| --- | --- | --- |
| Authored output | Restores the shared Motion bus while preserving native silence, envelopes, and stops. [Runtime](src/restoration_runtime.cpp) | Confirm faint cues, fades, and stops on hardware with added effects disabled. |
| Ship weapon relinks | Reconnects 22 verified audio-only Cannon, Railgun, and Guardian variants to authored Motion195 cues and scales all 6 native weapon sources across LOD0/LOD1 by hull size. [Linked cues](include/edtrace/ship_weapon_routes.hpp) | Confirm discharge timing and hull-size scaling across LOD0/LOD1 hardpoints on hardware. |
| Ship impacts | Restores native hull, cockpit, and physics collision/friction Motion195 routes; synthesizes self-scoped incoming player shield impacts by hull size, shield strength, and direction. [Ship & on-foot cues](src/onfoot_haptics.cpp) · [Native metadata](include/edtrace/native_motion_routes.hpp) | Confirm live shield-impact and beam feel with zero NPC bleed on hardware. |
| Game compatibility | Resolves hooks and exports dynamically at startup and fails closed on core signature changes. [Testing guide](docs/TESTING.md) | Re-verify each new Elite build against the reference SHA-256 and baseline cues. |

### Odyssey and added effects

| Area | Implemented | Next milestone |
| --- | --- | --- |
| On-foot movement | Maps all 68 footstep and landing events across 17 surfaces with gravity/velocity scaling, strict sprint-only footstep gating (`humanoid_locomotion == 6.0`), micro-G mag-boot clicks, jumps, hard landings, and jetpack thrust/sputter/cutoff. [On-foot effects](src/onfoot_haptics.cpp) · [Master map](docs/ODYSSEY-HAPTICS-MAP.md) | Verify surface feel, micro-G clicks, and sprint-only gating on concourses and planets in live play. |
| On-foot combat and tools | Maps 12 handheld weapons, reloads, melee, all 5 tools, grenades, combat hits, shields, vitals heartbeat, death cleanup, visor/airlock cues, and CZ objectives with 3D proximity and docked-pad guards. [Odyssey catalog](include/edtrace/odyssey_haptics_catalog.hpp) | Verify tool sustain feel, explosion radii, and silence for nearby NPCs on hardware. |
| Elevators | Live-trace verified turbolift travel stopped on arrival chime or exit door, gated by location and 4.5 m proximity. [On-foot effects](src/onfoot_haptics.cpp) | Confirm cabin hum and deceleration on station and carrier concourses. |
| SRVs | Maps Scarab turret, Scorpion turret and missiles, all-SRV jump jets, pitch/roll thrusters, cargo scoop, local shields, Composition Scanner, and MEV Rhino Mining Rig deploy/retract. [Vehicle effects](src/onfoot_haptics.cpp) | Confirm weapon, thruster, scoop, shield, and Mining Rig feel on hardware. |
| Ship hardpoints and utilities | Hull-size-scaled feedback for synthesized weapons (including held beams, multicannons, and AX/Guardian/SLF variants) plus Heat/Caustic Sinks, Chaff, ECM, Neutraliser, and Point Defence. [Ship weapon effects](src/ship_weapon_haptics.cpp) | Verify hull-size scaling, beam release timing, and simultaneous hardpoints on hardware. |
| Supercruise, exploration, and space | Native-Wwise SCO turbulence, DSS, FSS, Fuel Scooping, Neutron/White Dwarf supercharge, Composition Scanner, hull-scaled limpets and hostile Hatch Breaker alarm, interdiction, caustic burn, and Titan shockwaves. [SCO](src/sco_haptics.cpp) · [Space cues](src/onfoot_haptics.cpp) | Confirm exploration, scooping, limpet, and interdiction feel on hardware. |

### Output and compatibility

| Route | Implemented | Next milestone |
| --- | --- | --- |
| Windows and Proton gamepads | GameInput drives each exposed trigger independently, falling back to the idle grip when unavailable. Proton supports verified xpadneo Bluetooth profiles for Xbox Series X\|S, Elite Series 2, and One S. [GameInput](src/gameinput_output.cpp) · [Bluetooth HID](src/gameinput_compat_hid.cpp) | Verify extra Bluetooth profiles and multi-controller routing on hardware. |
| CrossOver gamepads | Gamepad-only build with a native macOS Core Haptics companion and GameInput/XInput fallback. A tester felt XInput rumble in an Intel bottle; ARM64EC/FEX remains experimental. [Mac guide](docs/INSTALL-MAC.txt) | Compare GameInput and XInput in the same bottle and verify native four-motor output on Intel and Apple silicon. |
| SteamVR and legacy Meta | Auto-detected adapters that blend trigger cues into each hand. [Windows guide](docs/INSTALL-WINDOWS.txt) | Verify per-hand playback, focus-loss quieting, and handoff on headsets. |
| OpenXR | Uses the game's negotiated Touch Pro profile and bound triggers when exposed; other profiles use per-hand output. [OpenXR setup](docs/OPENXR.txt) | Verify trigger separation on Touch Pro hardware and per-hand fallback elsewhere. |

## Documentation

| Document | Purpose |
| --- | --- |
| [Four-motor restoration](docs/FOUR-MOTOR-RESTORATION.md) | Evidence for Frontier's four-channel authoring and how EDUP restores delivery. |
| [Odyssey haptics map](docs/ODYSSEY-HAPTICS-MAP.md) | Verified Wwise Event, RTPC, and State IDs for post-Horizons and Odyssey cues. |
| [Installer guide](docs/INSTALLER-STRATEGY.md) | Detection, verified deployment, Steam Launch Options, Controller tab, and OpenXR setup. |
| [Testing guide](docs/TESTING.md) | Step-by-step hardware checklist, logs, and weapon capture analysis. |
| Manual install guides | Step-by-step ZIP setup for [Windows](docs/INSTALL-WINDOWS.txt), [Linux/Proton](docs/INSTALL-LINUX.txt), [Mac/CrossOver](docs/INSTALL-MAC.txt), and [OpenXR](docs/OPENXR.txt). |
| [Building](BUILDING.md) | Toolchains, cross-compilation, packaging, and the GitHub Actions release workflow (`RELEASE.md`). |
| [Contributing](CONTRIBUTING.md) | Haptic-only boundaries, testing standards, and feedback expectations. |

## Build and contribute

Run the native synthetic test suite with CMake 3.20+, Ninja, and a C++17 compiler:

```sh
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/native --parallel 2
ctest --test-dir build/native --output-on-failure
```

For full cross-platform builds and packaging, see [BUILDING.md](BUILDING.md).

Contributions are welcome; read [CONTRIBUTING.md](CONTRIBUTING.md) first. Start roadmap work with one repeatable gameplay case, document emitter ownership and stop behavior, and add automated test coverage. Keep synthetic API checks separate from physically felt hardware results, and preserve Elite's existing input and runtime ownership.

## Third-party notices

Third-party libraries and redistributables keep their original licenses and terms. See [THIRD-PARTY.md](THIRD-PARTY.md).
