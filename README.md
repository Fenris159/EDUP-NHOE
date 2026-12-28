# EDUP - NHOE

**Native Haptics Odyssey Expanded** restores the original controller vibration in Elite Dangerous on PC and adds haptics for Odyssey. Feel the kick of a railgun, the rumble of Supercruise Overdrive and the difference between sprinting on metal and landing on a rocky surface.

**[Download the latest release](https://github.com/Fenris159/EDUP-NHOE/releases/latest)** · [Supported devices](#supported-devices) · [Installation](#installation) · [Seat and shaker setup](#set-up-seats-and-bass-shakers) · [Release notes](RELEASE.md) · [Changelog](CHANGELOG.md) · [Report a problem](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) · [Discord](https://discord.gg/YaqbMTE7z)

**New in [0.21.3](RELEASE.md)** — Bluetooth rumble on Linux stops when the action does. Long strafes, atmospheric flight and sustained gunfire no longer leave the controller vibrating late. Faint trackpad cues on the 2026 Steam Controller are fixed on Windows and Linux.

**Upgrading from an installer older than 0.19.6?** [Download the new installer](https://github.com/Fenris159/EDUP-NHOE/releases/latest) manually once, then use **Installation → Update mod**. Older clients can leave the installer itself behind.

## Supported devices

On **Windows and Linux/Proton**, combine gamepads, flight controls, VR controllers, haptic seats and bass shakers. Choose what you feel in your ship, in an SRV and on foot. NHOE follows Elite’s Wwise events and leaves your bindings alone. **macOS/CrossOver** supports gamepads.

[Gamepads and VR](#gamepads-and-vr-controllers) · [Flight controls](#flight-controls) · [Seats and bass shakers](#seats-and-bass-shakers) · [Mix devices by activity](#fly-with-a-stick-and-walk-with-a-gamepad)

### Gamepads and VR controllers

| Device | Platform | Feedback |
| --- | --- | --- |
| **Xbox Elite Series 2** | Windows and Linux/Proton | [Four separate motors](docs/FOUR-MOTOR-RESTORATION.md) for grips and triggers. All four motors responded separately in a diagnostic test. |
| **Xbox Series X\|S and Xbox One S controllers** | Windows and Linux/Proton | Grip rumble and independent triggers where available. Bluetooth support is expected on Proton with a matching xpadneo profile. |
| **Steam Controller (2026)** | Windows and Linux/Proton | Experimental native grip rumble and optional trackpad pulses for trigger cues when connected directly to the PC. |
| **[GameSir Nova Lite 2](https://gamesir.com/support/manuals/gamesir-nova-lite-2-controller)** | PC | A player reported working vibration with NHOE. |
| **Other GameInput and XInput gamepads** | Windows and Linux/Proton | XInput provides two-motor rumble. GameInput can also drive exposed trigger motors. |
| **Xbox-compatible gamepads** | [macOS/CrossOver](docs/INSTALL-MAC.txt) | Two-motor XInput fallback. Four-motor feedback is expected when the Core Haptics companion detects all four actuators. |
| **Valve Index, Vive and Oculus Touch controllers** | SteamVR on Windows and Linux/Proton | Expect per-hand vibration. Oculus Touch can also use the native Meta runtime on Windows. |
| **OpenXR controllers, including Touch Pro** | [OpenXR on Windows and Linux](docs/OPENXR.txt) | Expect per-hand vibration, with separate triggers when Elite exposes the Touch Pro profile and trigger outputs. |

### Flight controls

Select your model under **Controller**. **Automatic** selects a gamepad. Test each device separately before combining them. These profiles are experimental and we welcome [feedback on motor strength and timing](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose).

| Hardware | Windows and Linux/Proton profiles | Before testing |
| --- | --- | --- |
| **WINCTRL / WINWING URSA MINOR** | 32, Fighter and Space sticks, 32 Throttle Metal L/R, Combat Throttle Metal and Metal.EX | Disable SimAppPro vibration. Test the stick and throttle separately. |
| **WINCTRL / WINWING Orion2** | ViperAce EX with Shaker Kit, including MFSSB, CarrierAce R.Metal 2.0 joystick grip, CarrierAce and ViperAce 2.0 throttle grips, F-15EX and StrikeAce E (F-15E right throttle) | Modular grips require a recognizable grip identity. Disable SimAppPro vibration. |
| **Turtle Beach** | VelocityOne Flightstick, Flightstick II, Flightstick II Xbox and Flightdeck **Stick** | [PC mode and Flight Hangar guide](docs/TURTLE-BEACH.md). The original Flightstick and Flightdeck Stick have separate base and grip levels. |
| **MOZA** | MTP throttle | Close software holding the throttle's USB serial port. NHOE checks the device reply before enabling output. |
| **PXN** | NAVOS FX20 S stick and FX20 T throttle, 2113, 2113 Pro, 2119 Pro and F16 | Turn on the physical vibration switch if fitted. |
| **Speedlink** | Phantom Hawk | Connect by USB and test the motor. |
| **Thrustmaster** | T.Flight HOTAS NEO and NEO X | On Windows, [install the TFHT driver and select PC mode](docs/THRUSTMASTER.md). On Linux the driver must expose rumble. |

**Linux/Proton** needs access to the relevant USB HID, serial or input device. Speedlink Black Widow and Dark Tornado, HORI Ace Combat 7 (PS4) and the VelocityOne Flightdeck **Throttle** can use Linux driver rumble only if the device exposes `FF_RUMBLE`. The throttle's programmable detents do not provide independent motor control here.

**Windows force feedback** has profiles for MOZA AB6 and AB9, VPforce Rhino, WINCTRL Cyber Taurus, Brunner and FFBeast Joystick. Secure the base and leave room for movement. These profiles start at a 10% combined strength limit.

Other sticks and wheels can use force feedback if their Windows driver exposes compatible GameInput or [DirectInput effects](docs/THRUSTMASTER.md#directinput-sticks). DirectInput requires Elite's desktop window to have focus. If identical sticks are missing, connect one at a time and click **Refresh**. NHOE skips devices it cannot distinguish.

### Seats and bass shakers

Add up to **eight outputs** across **Haptic seats** and **Audio shakers**. One multichannel sound card counts as one output. Your controllers have a separate device list.

| Hardware | Platform | What to select |
| --- | --- | --- |
| Next Level Racing HF8 / HF8 Pro | Windows and Linux/Proton | **Haptic seats** · Use wired USB in PC mode. Close HFS and SimHub before testing the eight motors. |
| Gametrix / SimShaker JetPad | Windows and Linux/Proton | **Haptic seats → Gametrix JetPad (SimShaker)** · Experimental USB support for eight motors in six zones. [Setup and zone mapping](#gametrix-jetpad) |
| Razer Freyja | Windows | **Haptic seats** · Six motors. Requires Razer Synapse and the supported SimHub 9.13.13 Sensa provider. |
| SRS ShakeKit | Windows and Linux/Proton | **Haptic seats** or **Audio shakers** · Select the USB sound card in surround mode. The standard four-shaker preset uses the front pair and rear or side pair. |
| SRS U-Shake6 | Windows and Linux/Proton | **Haptic seats** or **Audio shakers** · The six-shaker preset adds center and subwoofer for the upper and lower center positions. |
| ButtKicker Gamer PLUS / PRO | Windows and Linux/Proton | **Audio shakers** · Choose the USB amplifier or the sound card feeding its analog input. |
| Dayton Audio BST-1, BST-300EX, AuraSound and custom rigs | Windows and Linux/Proton | **Audio shakers → Custom audio / Dayton / Aura** · Choose the playback device feeding your amplifier. Passive shakers have no separate device entry. |

The installer suggests profiles from recognizable audio device names. Generic USB sound cards may need manual selection. Support depends on the channels exposed by the driver and the wiring after the sound card. [Tell us how your rig feels](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) so we can refine the presets.

## Installation

Use **Elite Dangerous Live** (Odyssey or Live Horizons). Legacy 3.8 is unsupported. Close Elite and the Frontier launcher before installing or updating.

| Platform | Choose from the [release downloads](https://github.com/Fenris159/EDUP-NHOE/releases/latest) | Setup |
| --- | --- | --- |
| Windows x64 | Installer `.exe` | [Desktop installer](#desktop-installer) |
| Linux x86-64 with Proton | `.AppImage`, `.deb`, portable tarball or Arch build recipe | [Desktop installer](#desktop-installer) · [Proton guide](docs/INSTALL-LINUX.txt) |
| macOS 11.3+ with CrossOver | `macos-crossover-x64.zip` with the native companion | [Gamepads on Mac](docs/INSTALL-MAC.txt) |

### Desktop installer

1. Open **Installation** and select the Live game folder containing `EliteDangerous64.exe`. Use **Browse** if it isn't listed.
2. Open **Controller**. Leave **Automatic** selected for your primary gamepad, or choose a specific device. Use **Test vibration** to check that you feel a short pulse and it stops. Click **Save selection**.
3. Optionally [add seats or shakers](#set-up-seats-and-bass-shakers). Return to **Installation** and click **Install mod** or **Update mod** to apply any queued selections.
4. On Linux, open **Launch setup** and copy the options into Steam, or exit Steam and preview the installer's changes. Enable **SteamVR companion** only for SteamVR. On either platform, [register OpenXR](docs/OPENXR.txt) only if you use it for VR.
5. Launch Elite. Restart the game whenever you change your saved devices.

Reopen the [installer](docs/INSTALLER-STRATEGY.md) to check for updates, select a local ZIP, verify or repair files, or uninstall. The **Guides** tab links to platform and device setup instructions.

<details>
<summary>Manual ZIP installation for Windows, Linux and macOS</summary>

Each release also provides manual ZIP archives with a platform-specific `INSTALL.txt`.

1. Close Elite Dangerous and its launcher, then back up any matching files in your game folder.
2. Copy the contents of `Copy-to-game` beside `EliteDangerous64.exe` (keep any `ed-vr-haptics` subfolder or macOS app bundle intact).
3. Finish setup with the guide for your platform.
   - [Windows instructions](docs/INSTALL-WINDOWS.txt)
   - [Linux / Proton instructions](docs/INSTALL-LINUX.txt)
   - [Mac / CrossOver instructions](docs/INSTALL-MAC.txt) — set `dinput8` to **Native then Builtin** in Wine Configuration and open the ad hoc signed `ed-macos-haptics.app` once for its capability check.
   - [Optional OpenXR registration](docs/OPENXR.txt)

</details>

## Fly with a stick and walk with a gamepad

On Windows and Linux/Proton, open **Controller → Multiple devices (experimental)**. Select each output, click **Test** to confirm which device responds and choose a starting preset. Use **Overall strength** to adjust one device across activities.

| Preset | In the ship, including after landing | In an SRV | On foot |
| --- | --- | --- | --- |
| **Flight / walking** | Flight controls | Gamepad | Gamepad |
| **All activities** | All selected devices | All selected devices | All selected devices |

Click **Save selection** and complete any pending install or update. NHOE uses Elite's Wwise events to infer your activity. Landing keeps feedback on the flight controls until you disembark or enter an SRV. Switching never reads buttons, axes or the Journal.

**Quiet at startup?** Until Elite reports your activity, NHOE uses the lowest activity levels. Motors with activity-specific effect filters wait for a known activity. **Flight / walking** also waits. To test with **All activities**, remember that both presets reset individual motor activity strengths. They keep your effect overrides.

**Tune one motor or the whole device.** Open the gear beside a selected device. Pick a motor in the diagram and expand **Ship**, **SRV** or **On foot**. Set **Activity strength**, then adjust a group or expand it for individual effects. **ALL** applies edits to every available motor in that activity. Each other activity keeps its own values.

For example, to keep recoil out of a throttle, choose **ALL motors → Ship** and set **Weapons** to 0%. Leave **Propulsion** at 100%. The stick keeps its own recoil. For finer control, use **+** to override an inherited effect or **x** to return to the shared level. If you used the older **By effect** sliders, the mixer offers **Reset legacy effect levels to 100%** to remove those limits. **Game effects** sets shared levels. **Hardware profiles** adjusts the model's motor mapping and limits.

You can save up to 16 controller outputs. The installer remembers names for saved devices while disconnected. On Windows, select up to one GameInput and one DirectInput force feedback device directly in the list. This replaces the separate force feedback mirror.

**VR controllers** — Open **Controller** and use the gear beside **Enable VR haptics** to adjust the left hand, right hand or both. Each activity has a trigger level. SteamVR and Meta blend trigger cues into hand vibration. OpenXR can send separate triggers when supported. Clear **Enable VR haptics** to mute both hands immediately while keeping other outputs and saved levels.

## Set up seats and bass shakers

1. Choose **Haptic seats → + Add output** for a seat or **Audio shakers → + Add output** for a shaker amplifier. Add an SRS seat once. Both tabs show the same output and share its settings.
2. Open **Motor tuning**, **Zone tuning** or the shaker gear. Pick a numbered motor or channel and expand an activity. Amber marks the seat pan and cyan marks the back. **ALL** applies edits across the selected activity. For multi-zone layouts, **Seat defaults** puts more movement in the pan and more recoil in the backrest while preserving individual effect overrides.
3. Select the connected device. Start with the hardware dial or amplifier low. Use **Test** for one output channel or **Test pulse** inside the diagram. On audio outputs, **Identify channels** skips muted channels and caps the test at 5%. Click **Stop** to end it.
4. Adjust **Overall strength** and the activity sliders. Choose **Save outputs** to save both tabs together. Complete any pending mod update and restart Elite.

### Gametrix JetPad

Use the [SimShaker JetPad](https://andres-shop.simshaker.com/jetpad-jetseat/52-vibrating-pad-simshaker-jetpad.html) in **USB mode**. Close SimShaker, SimHub and other programs driving the pad. Connect the power supply and USB cable, switch the pad on and click **Refresh outputs**. On Linux, your account needs write access to the pad’s `hidraw` device.

The diagram shows eight motors with six independent controls. The two left seat motors share zone 1, and the two right seat motors share zone 2. Select either circle in a linked pair to adjust both. Zones 3–6 control the four back motors individually.

The USB profile is experimental. We checked the [report format](https://github.com/STG-44/jetseat-massage/blob/main/PROTOCOL.md) and simulated output. [Tell us](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) which zone you tested and where you felt it so we can fine-tune placement and strength.

### Route audio to the right channels

Windows uses WASAPI shared mode with float or 16-, 24- or 32-bit integer PCM. Linux uses PulseAudio or PipeWire with `pipewire-pulse` and `libpulse.so.0`. The installer supports one to eight channels per playback device. For a surround rig that only shows two channels, select 5.1 or 7.1 in system sound settings, then **Refresh outputs** and reselect the device.

- **SRS seats** — Select **ShakeKit** or **U-Shake6** and choose the surround output. Click a motor to see its playback channel, which can differ from its motor number. If your routing differs from the seat layout, the preview shows numbered playback channels instead. For shared playback, apply the matching preset to enable the intended channels.
- **Dedicated amplifier** — Choose a single shaker, stereo pair, seat pan and back, four corners, full surround or an SRS preset. Assign each location to match your wiring. Amber marks the seat pan and blue marks the back. Use the channel’s **Effects** menu to choose which events it receives.
- **Shared subwoofer** — Enable **Allow shared playback** to include the default device. All channels start off. Choose **Subwoofer / LFE only** if your sound card exposes LFE and that line feeds the shakers. Devices sharing one analog line receive the same signal. Test at low strength before saving.

### Tune and preview shaker effects

Open **Audio shakers → Audio shaker guide** for offline setup and troubleshooting. In the tuning window, select a numbered channel or check **ALL** to apply edits across assigned channels. The three tabs work together. Turning a channel **Off** clears its individual frequency and response overrides. Use **Mute** to silence the whole output while keeping its tuning.

1. **Activities** sets the strength for Ship, SRV and On foot. Expand an activity to adjust individual groups and effects.
2. **Frequencies** sets the tone for each effect from **25–80 Hz**. Drag fully left to follow the base tone. New outputs start with **Flight tones**, including a two-second FSD sweep.
3. **Advanced tuning** adjusts how faint signals feel. Try **Balanced** for several weak effects or raise **Amplification** for one. The output's overall strength still limits peaks.

Choose **Typical gameplay** and click **Play** to preview the selected channel. With **ALL** checked, the preview follows the effect's normal routing. The percentage on **Play** is the simulated input before tuning. While Elite is running, save the output first.

Tune engines, boost, FSD travel, weapons, mining and equipment, hull collisions, shield hits, SRV motion, turret recoil, foot landings and incoming hits separately. For example, send engines and boost to a seat pan shaker and impacts to a backrest shaker.

**Using multiple sound cards?** Check the output name and assigned effects on each row. While Elite is running, the meter shows connection status and the peak strength NHOE requested. The audio mixer can show the stream as **EDUP-NHOE shakers**. If the meter moves but you feel nothing, check the mixer, playback channel, amplifier and wiring.

**Example — fly with shakers and walk with a gamepad.** Set the shaker’s Ship and SRV levels to taste and On foot to 0%. Under **Controller → Multiple devices**, set the gamepad’s Ship and SRV levels to 0% and On foot to 100%. A seat can still use its own levels for landings and incoming hits. Normal game bass continues through any shared audio line.

## What you can feel

Elite still sends its original Wwise Motion effects, but the PC game mutes them. NHOE restores the vibration while preserving Frontier's fades, pauses and stops. Supported controllers can play [four independent motor channels](docs/FOUR-MOTOR-RESTORATION.md) across the grips and triggers. XInput provides two-motor fallback.

- **In the cockpit** — Feel weapon recoil over engine rumble, shield hits, collisions, boost, FSD charging and countdown, jumps, supercruise transitions and fuel scooping. NHOE reconnects 22 Cannon, Railgun and Guardian weapon variants to their original effects.
- **In an SRV** — Feel jump jets, touchdown, suspension movement, collisions, shield changes, the cargo scoop, Scarab and Scorpion weapons and the MEV Rhino mining rig.
- **On foot** — Sprinting and landing vary across 17 surfaces. Walking and normal jogging stay quiet. Effects also cover mag-boots, jetpacks, 12 weapons, five tools, grenades, suit vitals, airlocks and turbolifts.

Seats and shakers follow vehicle events. On foot, you can opt into landing thumps and short damage pings. Footsteps, handheld weapons and tools stay off the seat.

NHOE handles haptics only. Elite keeps control of buttons, sticks, poses, bindings and event timing.

## Configuration

Edit `nhoe.ini` beside `EliteDangerous64.exe`, or use the installer’s **Game effects** window and per-device gear buttons to adjust global and per-motor settings without editing the file manually. The [default configuration](config/nhoe.ini) lists the available settings. The top of the file names its release. Installer updates move your settings into the new release’s file and save the previous one in `nhoe-backups`. After a manual ZIP update, copy in any missing section you need.

**Tune during play** — Save a change and look for **Elite loaded the saved tuning** in the installer. If the installer reports no live confirmation, the file was saved but the game has not acknowledged it. Check that you selected the running game folder and updated both the installer and mod. Close Elite before changing devices or channel routing.

- **Overall levels** — Adjust `[Native]` for Frontier's vibration and the gameplay sections for added effects.
- **Flight controls** — Use your model's section to adjust individual motor gains, channel weights, limits and smoothing where available. If short pulses are too faint, raise **Minimum** gradually for the affected motor. A zero signal still stops the motor.
- **Force feedback** — Use `[ForceFeedback]` for overall strength and frequencies. Model sections add limits and frequency overrides.
- **Incoming cargo scans** — `[Space]` defaults to `ManifestScanner=0`. Set this to a positive percentage to feel incoming scans and related alerts. Upgrades retain an existing value. Your own exploration scanners remain separate.

<details>
<summary>Gameplay settings and how to isolate native vibration</summary>

| Section | Controls |
| --- | --- |
| `[Native]`, `[Native.Categories]` | Output-stage multipliers (`Strength`, `MainMotors`, `TriggerMotors`, `0..200`, default `100`) and per-voice native Wwise category sliders (`ShipWeapons`, `ShipImpacts`, `ShipEnginesAndModules`, `FsdAndSupercruise`, `DockingAndStations`, `Srv`, `Explosions`, `ThargoidAndEnvironment`, `TransitionsAndUI`, `Other`). |
| `[Comfort]` | Ergonomic mixer-stage limiter, preview-camera mute, and binding-aware trigger routing (`Enabled=1`, `PeakCeiling=85`, `ApplyToNative=1`, `SustainTaper=1`, `SustainGripCeiling=32`, `SustainTriggerCeiling=18`, `MuteMenuCameras=1`, `TriggerHandedness=auto`). Actively caps and tapers both added and restored native haptics by default (preserving full peak punch across a 1.5 s grace window), silences preview menus/external vanity cameras (`ShipYard`, `OutFitting`, `Livery`, `Engineers`, `Carrier 3D`, `Holo-Me`, `External_Vanity*`), and routes asymmetric On-Foot, SRV turret/missile, and DSS/Composition Scanner triggers to match Elite's active `.binds` file (`auto`, refreshed at startup, on exiting Options/Settings, and on `.binds` changes; or force `right` / `left`; ship hardpoint weapons stay symmetric). Set `ApplyToNative=0` (or `Enabled=0`) and `MuteMenuCameras=0` live to restore 100% unmodified native output. |
| `[OnFoot]`, `[OnFoot.*]` | Master `Enabled` / `Strength` (`0..100`, default `60`) plus `0..200` multipliers for movement, combat, tools, vitals, and world cues. |
| `[ShipCombat]`, `[ShipCombat.*]` | Master `Enabled` / `Strength`, `TriggerStrength`, `HullSizeScaling` (`1`/`0`), per-weapon-family sliders, incoming player `ShieldImpacts`, and countermeasure/utility sliders. |
| `[SCO]` | Master `Enabled` / `Strength` plus `EngageJolt`, `Turbulence`, and `DisengageJolt`. |
| `[Space]`, `[SRV]` | Master `Enabled` / `Strength` plus sliders for fuel scooping, FSD supercharge, flight dynamics (`FlightDynamics`), scanners, limpets, hostile hatch-breaker alarm, interdiction, caustic/Thargoid cues, escape pod, and Scarab/Scorpion/MEV Rhino cues. |
| `[Seat]` | The installer saves seats, audio outputs, channel assignments and effect settings together in `Profile`. Use **Save outputs** to apply tuning during play. Restart Elite after changing routing. |
| `[VR]` | Set `EnableHaptics=0` to mute NHOE across VR runtimes. `Ship`, `Srv` and `OnFoot` scale the active VR output from 0 to 100%. |
| `[Controller]` | `Output=auto` (four-motor GameInput or macOS companion with XInput fallback), `Output=macos` (macOS Core Haptics with XInput fallback, skipping GameInput), or `Output=xinput` (two-motor XInput), plus `DeviceId=auto` or an installer-saved device or mix. |

Gameplay strength and category edits hot-reload every ~0.5 seconds while Elite Dangerous runs. Missing files or older four-section configs fall back safely to built-in defaults. Restart Elite after changing `[Controller]` or enabling a previously disabled top-level section.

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

</details>

## Compatibility and testing

The reference verified executable is build `2026.12.08.337337` (`EliteDangerous64.exe`), SHA-256:

```text
acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd
```

At startup, NHOE resolves hooks, vtables, Wwise exports, and the `XInputSetState` slot dynamically through PE table lookup and masked signature scanning rather than hard-locking to one hash. If any core signature or converter layout changes, core restoration fails closed and records `resolution_stage` in `restoration-status.json`. Optional subsystems (supplemental hooks, per-category native scaling, and tracing) degrade independently.

Four-motor delivery depends on what the controller, connection, and runtime expose. Steam Input can present a virtual gamepad with fewer motors, and Linux needs write access to Xbox Bluetooth controllers. The Linux packages include a [udev rule](docs/INSTALL-LINUX.txt) for this; portable installers ask for permission to add it.

**Installer test works but Elite stays silent?** Version 0.20.0 supports compatible XInput proxies, including EDUP Next, without a fixed version requirement. Try the existing controller selection first. For startup failures, include `controller-routing.log` and `restoration-status.json` in your report.

**Missing or lingering vibration?** Enable **Controller → Detailed device logging (24 hours)**, reproduce one action and note the time. In `feedback-timing.log`, look for the Wwise event ID, effect phase, duration, stop reason, requested stick levels and active shaker tones. These show what NHOE requested. Describe what you physically felt on each output.

For missing audio outputs, enable **Controller → Detailed device logging (24 hours)**, return to **Audio shakers** and click **Refresh outputs**. Under **Controller → Open device logs**, find `installer-devices.log`. It includes device names, channel layouts, sample rates, formats and reasons for skipped outputs. Review the log before sharing it.

When reporting feedback, test one action at a time and include the package version, OS/runtime version, device model, driver, connection, Steam Input state and which motors or hands you actually felt. For switching issues, include the activity you left and the one you entered. See the [Testing guide](docs/TESTING.md).

## Community

Join the [EDUP Discord](https://discord.gg/YaqbMTE7z) to get setup help, share hardware feedback, or hang out with the community and follow EDUP updates.

## Roadmap

- [ ] Phase 5 · Evaluate an optional standalone SimHub adapter for the event bridge.

Native restoration and added effects have separate origins. Turning off added effects preserves native output.

<details>
<summary>Implemented effects and hardware testing milestones</summary>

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
| Windows and Proton gamepads | GameInput drives each exposed trigger independently, falling back to the idle grip when unavailable. Proton supports verified xpadneo Bluetooth profiles for Xbox Series X\|S, Elite Series 2, and One S. [GameInput](src/gameinput_output.cpp) · [Bluetooth HID](src/gameinput_compat_hid.cpp) | Refine Bluetooth profiles and multi-controller routing. |
| Windows and Linux/Proton flight controls | Model-specific vibration and per-motor tuning, plus force feedback on Windows. [Setup](#flight-controls) | Fine-tune motor balance and the timing of activity changes using player feedback. |
| CrossOver gamepads | Gamepad-only build with a native macOS Core Haptics companion and GameInput/XInput fallback. A tester felt XInput rumble in an Intel bottle; ARM64EC/FEX remains experimental. [Mac guide](docs/INSTALL-MAC.txt) | Compare motor balance on Intel and Apple silicon across output modes. |
| SteamVR and legacy Meta | Auto-detected adapters that blend trigger cues into each hand. [Windows guide](docs/INSTALL-WINDOWS.txt) | Tune per-hand balance and handoff when focus changes. |
| OpenXR | Uses the game's negotiated Touch Pro profile and bound triggers when exposed; other profiles use per-hand output. [OpenXR setup](docs/OPENXR.txt) | Tune trigger separation on Touch Pro and per-hand fallback elsewhere. |

</details>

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
