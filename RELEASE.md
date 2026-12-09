## EDUP-NHOE 0.16.1

- **Binding-aware left/right impulse-trigger routing (`[Comfort] TriggerHandedness=auto|right|left`):**
  - Automatically routes asymmetric On-Foot (weapons, tools, hit confirms, ADS/lock-on, grenades, melee, reloads, data transfer), SRV turret/missile (Scarab & Scorpion), and DSS/Composition Scanner trigger motors to match Elite Dangerous's active `.binds` files (`StartPreset.4.start`, versioned user `.binds`, `<GameDir>\ControlSchemes\` fallback, and split Ship/SRV/On-Foot presets).
  - Strictly read-only `.binds` config inspection on disk (never reads live controller buttons/axes/trigger pressure or modifies Elite's bindings), refreshed automatically at startup, immediately when leaving Options/Settings (`MainGameflow` → `Game`), on `.binds` file/directory changes, and via live `nhoe.ini` hot-reload (`auto`, `right`, or `left`).
  - Ship hardpoint weapons and grip motors stay symmetric and untouched so fire-group assignments are never mismatched; active mode and swap bitmask are reported in `restoration-status.json`.
- **Sprint-only, dual-motor on-foot footsteps (from 0.16.0):**
  - Restricted on-foot footsteps strictly to active sprinting (`humanoid_locomotion == 6.0`) and removed the `Humanoid_speed` fallback so walking and normal jogging on concourses and planets stay completely silent.
  - Balanced sprint footsteps across both grip motors (left motor carries the grounded footfall thud with a 20 ms plateau; right motor adds surface texture) and cleared stale sprint gait across death, `NotOnFoot`, and focus transitions.
  - Improved macOS Core Haptics companion motor refresh ordering and immediate shared-memory polling (`mac/main.mm`, `src/restoration_runtime.cpp`).
- **Ergonomic `[Comfort]` peak limiter, sustain fatigue taper, and intensity rebalance (from 0.16.0):**
  - Added a live hot-reloaded `[Comfort]` mixer stage (`Enabled=1`, `PeakCeiling=85`, `ApplyToNative=1`, `SustainTaper=1`, `SustainGripCeiling=32`, `SustainTriggerCeiling=18`) that preserves full punch on short discrete impacts across a 1.5 s grace window while tapering prolonged continuous or high-duty-cycle rumble smoothly over 1.5–3.5 s.
  - Rebalanced added haptic tiers across on-foot, ship weapons, SCO, space, and SRV cues so peak amplitudes are reserved for rare catastrophic impacts.
  - **Upgrade note:** `[Comfort]` defaults apply to both fresh installs and existing `nhoe.ini` files that omit `[Comfort]`. Set `ApplyToNative=0` (or `Enabled=0`) and `MuteMenuCameras=0` live in `nhoe.ini` at any time to restore 100% unmodified native Frontier output.
- **Preview-menu & external vanity-camera mute (`[Comfort] MuteMenuCameras=1`, from 0.16.0):**
  - Muted unintended camera-proximity vibration bleed in full-screen preview menus and external vanity cameras (`ShipYard`, `OutFitting`, `GameStore`, `FleetCarrier_Livery`, `EngineersWorkshop`, Carrier Management 3D view, Holo-Me `AvatarEditor`, and `External_Vanity*`) while keeping Station Services, Damaged Services, Carrier Management static view, and active gameplay cameras (`Internal_Seat`, `External_Turret`, `External_Gunner`) active.
  - Backed by a lock-free pull bitmask with session/loading/death failsafes (`MainGameflow`, `InLoadingScreen`, `OnFootDeath`, `PlayerVesselShutdown`, `outside_station`), live hot-reload support, and diagnostic visibility in `restoration-status.json`.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
