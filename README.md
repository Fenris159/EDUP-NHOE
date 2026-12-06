# EDUP - NHOE

**Native Haptics Odyssey Expanded** restores the vibration Elite Dangerous already authored and adds new feedback for Odyssey actions and other mapped gameplay cues. The runtime handles haptic output through gamepads and compatible VR frontends. Elite retains control of input, bindings and event timing.

## Download and install

Download the **Windows .exe** or **Linux .AppImage or .deb** from the release page. Arch users can build the included edup-nhoe-bin recipe. The same release provides manual ZIPs for Windows, Linux/Proton and Mac/CrossOver. [Releases and checksums](https://github.com/Fenris159/EDUP-NHOE/releases) · [Changelog](CHANGELOG.md)

1. Close Elite Dangerous and its launcher, then open the installer. Choose a detected Live installation or **Browse** to the folder where you installed the game.
2. To choose a vibration device, open **Controller**, select a connected gamepad, and use **Test vibration**. Select **Save selection** to write the choice when you install. You can reopen the installer to change it later.
3. Select **Install mod** for the bundled package. Use **Check GitHub for updates** to select a newer package, or **Select ZIP** to use a local release.
4. On Linux, choose gamepad or SteamVR launch setup. For Steam, copy the options into the game’s properties or exit Steam and preview the installer’s changes. Keep any launch options you already use.

The installer stores the selected device as `[Controller] DeviceId` in `nhoe.ini`. Automatic mode follows the primary gamepad. A saved device that is unavailable stays quiet. It can verify, repair or uninstall a managed installation. OpenXR users can register the haptics layer per user. [Installer guide](docs/INSTALLER-STRATEGY.md)

For manual installation, follow the ZIP’s `INSTALL.txt` and copy the contents of `Copy-to-game` beside `EliteDangerous64.exe`. In CrossOver, set `dinput8` to **Native then Builtin** and open the bundled Mac app once for its capability check. The Mac companion requires macOS 11.3 or later and is ad hoc signed. [Windows instructions](docs/INSTALL-WINDOWS.txt) · [Linux / Proton instructions](docs/INSTALL-LINUX.txt) · [Mac / CrossOver instructions](docs/INSTALL-MAC.txt) · [Optional OpenXR registration](docs/OPENXR.txt)

## Developer roadmap

### Native restoration

The game still dispatches the original Motion effects. EDUP - NHOE restores the gain on the supported build while preserving Frontier's native `<= 0.05` noise floor, authored envelopes, conditional mutes and stops. Familiar ship and vehicle cues, such as docking and collision, are useful checks with added effects disabled.

| Area | Implemented | Next milestone |
| --- | --- | --- |
| Authored output | Restores the shared Motion path and preserves silence for an authored zero. [Runtime](src/restoration_runtime.cpp) | Test faint portions, fades and stops on hardware. Confirm repeatable playback with all added effects disabled. |
| Ship discharge cues | Reconnects all 22 statically verified audio-only Cannon (Small/Medium/Large/Huge Fixed/Gimbal/Turret, including Large Turret lod0/lod1), Railgun (Small/Medium/Imperial Hammer), and Guardian Gauss/Shard Cannon variants to their existing authored Motion195 cues in `shared` with ShipCombat enabled, and scales all 6 native weapon Motion195 sources across both LOD0 and LOD1 by `spaceship_size_self` using the same hull-size curve as synthesized weapons (including Small/SLF per-hardpoint overrides on shared Guardian cues). [Linked cues](include/edtrace/ship_weapon_routes.hpp) | Confirm authored discharge timing and ship-size scaling across LOD0/LOD1 hardpoints on hardware. [Test procedure](docs/TESTING.md) |
| Ship impacts | Restores native Motion195 `ShipMetal_s_Impact`, `ShipCockpit_bs_Collision`, and `PhysicsShip` collision/friction routes while synthesizing live incoming player ship shield impacts (`ShipShield_s_Impact`, `ShipShield_bs_Impact`/`_es_`, and `ShipShield_bs_Impact_multibeam`/`_es_` — strictly self-scoped, excluding `_i`/`_o`/Collision/Friction) modulated by `spaceship_size_self`, `shield_strength_self`, and directional azimuth. [On-foot & ship cues](src/onfoot_haptics.cpp) · [Native motion metadata](include/edtrace/native_motion_routes.hpp) | Confirm live incoming shield-impact and sustained-beam feel and verify zero NPC bleed on hardware. |
| Game compatibility | Resolves hooks, Wwise exports, and the `XInputSetState` slot dynamically at startup via PE table lookup and masked signature scanning, failing closed if core signatures or converter math change. [Testing guide](docs/TESTING.md) | Validate each new Elite build against the reference SHA-256 and retest familiar authored effects. |

### Odyssey and supplemental effects

These features use new haptic patterns keyed to mapped gameplay cues. An existing cue can supply timing for a new pattern even when the game supplied no vibration for that action.

| Area | Implemented | Next milestone |
| --- | --- | --- |
| On-foot movement | Mapped all 68/68 terrain footstep and landing surfaces with gravity and `footplant_velocity` scaling, `humanoid_locomotion`/speed walk gates, micro-G magnetic-boot clicks, tactile jump takeoffs, hard landings, and jetpack ignition, thrust, 10 Hz low-fuel sputter, boost-fail, recharged tick and cutoff. Walking and unknown gait stay quiet. [On-foot effects](src/onfoot_haptics.cpp) · [Master map](docs/ODYSSEY-HAPTICS-MAP.md) | Live gameplay verification of surface feel, micro-G clicks and gait thresholds on hardware. |
| On-foot interactions | Patterns for all 12 handheld weapons, reloads, melee, all 5 tools (Arc Cutter, Energy Link, Profile Analyser, Genetic Sampler, E-Breach), grenades, incoming/outgoing combat hits (shielded vs unshielded), shield/oxygen recharge, low-vitals heartbeat (`Health_Level` Switch + bleedout RTPC), death state, differentiated visor/airlock cues, and CZ objectives, with lock-free 3D proximity attenuation, 1P/HUD/global-RTPC routing, and `attachedToPlayer`/docked-pad guards. [Odyssey catalog](include/edtrace/odyssey_haptics_catalog.hpp) | Verify tool sustain feel, spatial explosion radii, and silence for nearby NPCs on hardware. |
| Elevators | Live-trace verified Turbolift cabin travel (`1615066377`) stopped cleanly on arrival chime/exit door open across emitters, gated by `OnFootLocation` (`SocialSpace`/`Hangar`) and 3D proximity (`<= 4.5 m`). Door speakers stay silent. [On-foot effects](src/onfoot_haptics.cpp) | Confirm cabin hum feel and arrival deceleration on station and fleet carrier concourses. |
| SRVs | Scarab adds crisp dual plasma repeater turret kicks (`Firing_Hpt_Vehicle_Turret_lod0/lod1`, excluding Goliath `682275130`); Scorpion adds its right-trigger turret pulse and heavy left-trigger/body missile ejection; all SRVs (Scarab, Scorpion, MEV Rhino) add vertical jump-jet ignition/sustain + directional pitch/roll attitude wheel thrusters (`TriggerThruster`/`PitchWheelThruster`/`RollWheelThruster_selfVehicle`), 2-stage mechanical Cargo Scoop deploy & retract (`CargoScoop_Deployed_SRV`/`CargoScoop_Retracted_SRV`, excluding faint native `3689381450`/`1822880502`), local `ReformShield_srv`/`TurnOffShield_srv` (excluding native `BreakShield_srv`), and Composition Scanner cues; MEV Rhino adds Mining Rig deploy-bar pressurization, quick eject + heavy ground-plop (`surfaceMiningDrill_Spawned`), leg unpack/anchor, and retract/stow lock cues. [On-foot and mounted effects](src/onfoot_haptics.cpp) | Confirm Scarab turret, all-SRV thrusters & cargo scoop, Scorpion weapons, SRV shields, and MEV Rhino Mining Rig deploy/retract feel on hardware. |
| Ship hardpoints & utilities | Ship-size-aware feedback (driven by native global RTPC `spaceship_size_self`) for all mapped weapons (including held beams, multicannon shots, and Guardian/AX/SLF variants) plus 4-motor utilities & countermeasures (Heat Sink, Caustic Sink, Chaff, ECM, Shutdown Field / Thargoid Pulse Neutraliser, Point Defence). Small hardpoints on large hulls feel lighter and more insulated than on compact hulls, while oversized mounts kick harder. Matching native stops end sustained output. [Ship weapon effects](src/ship_weapon_haptics.cpp) | Test ship-size feel across Small/Medium/Large hulls, release timing, countermeasures and simultaneous hardpoints on hardware. |
| Supercruise, exploration & space utilities | Native Wwise SCO (`SCOBoost` switch + `Supercruise_SCOInterference` asymmetric turbulence), DSS probe launch/ring scan/complete, FSS zoom & tuning notches, `scooping_rate`-modulated Fuel Scooping, Neutron/White Dwarf FSD Supercharge buffet, Composition Scanner, hull-size-scaled Limpet Launch & Collector deliveries (canister/chunk), self-scoped (`_s`) limpet attachments (Repair, Decontamination, Fuel Transfer, Research, Recon & hostile Hatch Breaker alarm) with `Progress_DroneTask`, Prospector asteroid latch & deep-core Motherlode scanning, Interdiction capture/evasion, Caustic hull burn (`Cockpit_Quad` synced), and Titan shockwaves. [SCO effects](src/sco_haptics.cpp) · [On-foot & space effects](src/onfoot_haptics.cpp) | Confirm exploration, fuel scooping, neutron jet-cone, collector/prospector/hatch-breaker limpet and interdiction feel on hardware. |

### Output and compatibility

| Route | Implemented | Next milestone |
| --- | --- | --- |
| Windows and Proton gamepads | GameInput carries every exposed trigger channel independently. Trigger-only cues use the corresponding idle grip when a trigger is unavailable. Proton can also use verified xpadneo Bluetooth report formats for Xbox Series X\|S, Elite Series 2 and One S when the physical endpoint is writable. [GameInput output](src/gameinput_output.cpp) · [Bluetooth compatibility](src/gameinput_compat_hid.cpp) | Confirm the additional Bluetooth profiles on hardware and test routing with multiple physical and virtual controllers. |
| CrossOver gamepads | The gamepad-only build has a native macOS companion and GameInput/XInput fallback. A tester felt XInput rumble in an Intel bottle. ARM64EC/FEX remains experimental. [Mac installation and diagnostics](docs/INSTALL-MAC.txt) | Compare GameInput and XInput in the same bottle. Diagnose companion startup and verify each native actuator plus fallback on Intel/Rosetta and ARM64EC/FEX. |
| SteamVR and legacy Meta | The adapters blend trigger contributions into the corresponding hand. Detection is automatic once the adapter loads. [Windows installation](docs/INSTALL-WINDOWS.txt) | Test per-hand playback, quieting on focus loss and handoff on physical headsets. |
| OpenXR | Uses the application's existing negotiated Touch Pro profile and bound trigger outputs when available. Other profiles use per-hand output. [OpenXR setup](docs/OPENXR.txt) | Verify hand and trigger localization on suitable hardware and confirm per-hand output on profiles with fewer endpoints. |

## Settings

The supplied [`nhoe.ini`](config/nhoe.ini) is organized into clearly labeled, commented sections separating **native restored Elite Dangerous vibrations** from **added Odyssey, ship combat, SCO, space, and SRV haptics**:

- **Part 1 — Native (`[Native]`, `[Native.Categories]`):** Lightweight output-stage (`Strength`, `MainMotors`, `TriggerMotors`, `0..200`, default `100`) and per-voice Wwise category scaling (`ShipWeapons`, `ShipImpacts`, `ShipEnginesAndModules`, `FsdAndSupercruise`, `DockingAndStations`, `Srv`, `Explosions`, `ThargoidAndEnvironment`, `TransitionsAndUI`, `Other`) without modifying native game code.
- **Part 2 — On-Foot (`[OnFoot]`, `[OnFoot.Movement]`, `[OnFoot.Combat]`, `[OnFoot.Tools]`, `[OnFoot.SuitAndWorld]`):** Master `Enabled` / `Strength` (`0..100`, default `60`) plus individual `0..200` multipliers for every movement, combat, tool, vital, and world cue.
- **Part 3 — Ship Combat (`[ShipCombat]`, `[ShipCombat.Weapons]`, `[ShipCombat.DefensesAndUtilities]`):** Master `Enabled` / `Strength`, `HullSizeScaling` toggle (`1` / `0`), per-weapon-family sliders, incoming player ship `ShieldImpacts`, and countermeasure/utility sliders.
- **Part 4 — Supercruise Overdrive (`[SCO]`):** Master `Enabled` / `Strength` plus independent `EngageJolt`, `Turbulence`, and `DisengageJolt` multipliers.
- **Part 5 — Space & SRV (`[Space]`, `[SRV]`):** Master `Enabled` / `Strength` plus sliders for fuel scooping, FSD supercharge, DSS/FSS/Composition scanners, limpets, hostile hatch-breaker alarm, interdiction, caustic/Thargoid cues, escape pod, Scarab turret, Scorpion turret/missiles, all-SRV thrusters, all-SRV cargo scoop, SRV shields, and MEV Rhino Mining Rig deploy/retract.
- **Part 6 — Controller (`[Controller]`):** `Output=auto` (4-motor GameInput / native Mac companion with XInput fallback), `Output=macos` (macOS Core Haptics with XInput fallback, skipping GameInput), or `Output=xinput` (force 2-motor XInput), plus `DeviceId=auto` (or an installer-saved controller ID).

Edits to strength and category values hot-reload live every ~0.5 s while Elite Dangerous is running. Older minimal 4-section INI files and missing files fall back safely to built-in defaults. Set `Enabled=0` in `[OnFoot]`, `[ShipCombat]`, `[SCO]`, `[Space]`, and `[SRV]` and restart Elite to run native restored vibrations only.

## Compatibility and testing

The reference verified executable version is `2026.10.23.334925`, SHA-256:

```text
ed5a8f8cd10f9a80d3bda5badd7ba1d4fcfc15996c8c7e018852cb170e264b63
```

To survive future Elite Dangerous updates, NHOE resolves hooks, vtables, Wwise exports, and the `XInputSetState` import slot dynamically at startup via PE table lookup and masked runtime signature scanning rather than hard-locking to one executable hash. Core restoration still fails closed (leaving restoration disabled and recording `resolution_stage` in `restoration-status.json`) if any core signature is ambiguous or if Wwise's converter math or sink layout changes, while optional subsystems (supplemental Wwise event hooks, native Motion195 per-category scaling, and diagnostic tracing) degrade independently. Four-motor output depends on what the controller, connection and runtime expose. Steam Input can present a virtual device with fewer capabilities. Linux HID access uses existing system permissions.

Test one action at a time. Include the package version, platform and runtime version, controller and connection, Steam Input state, and which motors or hands you felt. Use the testing guide for focused cases and the Mac guide for session status files. [Testing guide](docs/TESTING.md) · [Report feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose)

## Build and contribute

Run the fast native fixtures with CMake 3.20+, Ninja and a C++17 compiler.

```sh
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/native --parallel 2
ctest --test-dir build/native --output-on-failure
```

For a roadmap item, start with one repeatable gameplay case, document the evidence for the local emitter and its stop behavior, and add coverage for the outcome. Record synthetic API checks and felt hardware output separately. Protect existing game input, runtime selection and ownership when changing a haptic route. [Platform build and packaging guide](BUILDING.md) · [Contribution guide](CONTRIBUTING.md)

Third-party components retain their included terms. [Dependency notices](THIRD-PARTY.md)
