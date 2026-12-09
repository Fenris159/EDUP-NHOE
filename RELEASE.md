## EDUP-NHOE 0.16.0

- **Sprint-only, dual-motor on-foot footsteps:**
  - Restricted on-foot footsteps strictly to active sprinting (`humanoid_locomotion == 6.0`) and removed the `Humanoid_speed` fallback so walking and normal jogging on concourses and planets stay completely silent.
  - Balanced sprint footsteps across both grip motors (left motor carries the grounded footfall thud with a 20 ms plateau; right motor adds surface texture) and cleared stale sprint gait across death, `NotOnFoot`, and focus transitions.
  - Improved macOS Core Haptics companion motor refresh ordering and immediate shared-memory polling (`mac/main.mm`, `src/restoration_runtime.cpp`).
- **Ergonomic `[Comfort]` peak limiter, sustain fatigue taper, and intensity rebalance:**
  - Added a live hot-reloaded `[Comfort]` mixer stage (`Enabled=1`, `PeakCeiling=85`, `ApplyToNative=1`, `SustainTaper=1`, `SustainGripCeiling=32`, `SustainTriggerCeiling=18`) that preserves full punch on short discrete impacts across a 1.5 s grace window while tapering prolonged continuous or high-duty-cycle rumble smoothly over 1.5–3.5 s.
  - Rebalanced added haptic tiers across on-foot, ship weapons, SCO, space, and SRV cues so peak amplitudes are reserved for rare catastrophic impacts.
  - **Upgrade note:** `[Comfort]` defaults apply to both fresh installs and existing `nhoe.ini` files that omit `[Comfort]`. Set `ApplyToNative=0` (or `Enabled=0`) and `MuteMenuCameras=0` live in `nhoe.ini` at any time to restore 100% unmodified native Frontier output.
- **Preview-menu & external vanity-camera mute (`[Comfort] MuteMenuCameras=1`):**
  - Muted unintended camera-proximity vibration bleed in full-screen preview menus and external vanity cameras (`ShipYard`, `OutFitting`, `GameStore`, `FleetCarrier_Livery`, `EngineersWorkshop`, Carrier Management 3D view, Holo-Me `AvatarEditor`, and `External_Vanity*`) while keeping Station Services, Damaged Services, Carrier Management static view, and active gameplay cameras (`Internal_Seat`, `External_Turret`, `External_Gunner`) active.
  - Backed by a lock-free pull bitmask with session/loading/death failsafes (`MainGameflow`, `InLoadingScreen`, `OnFootDeath`, `PlayerVesselShutdown`, `outside_station`), live hot-reload support, and diagnostic visibility in `restoration-status.json`.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
