# Changelog

## 0.21.3

- Fix Bluetooth rumble falling behind the game on Linux. During long strafes, atmospheric flight and sustained gunfire, vibration updates queued up faster than the controller could take them and kept playing after the action stopped. NHOE now sends the newest level at a pace the connection can sustain.
- Send starts, stops and hits ahead of smaller level changes. Keep a hit that ends before the connection is free.
- Pace Xbox controllers, other Bluetooth gamepads and the 2026 Steam Controller to suit each connection. Switch controllers get more time between updates. USB output is unchanged.
- Fix faint trackpad cues on the 2026 Steam Controller, on Windows and Linux. Its firmware plays the pulses NHOE sent below about 17% strength as silence. Levels under 3% stay silent.
- Share the 2026 Steam Controller's Bluetooth connection between grips and trackpads, so sustained trigger cues no longer delay grip rumble.

## 0.21.2

- Enable all four motors on Xbox Bluetooth controllers automatically on Linux. The Debian and Arch packages include the required udev rule. The AppImage and portable installers request permission to add it when a blocked controller is connected.
- Fix trigger motors disappearing after a reconnect with the udev rule from the earlier Linux guide. The new rule grants vibration output without read access, so Steam keeps xpadneo's input mapping.
- Detect blocked trigger motors on Xbox Series X|S and One S controllers as well as Elite Series 2. Recognize controllers that xpadneo reports as an Xbox 360 pad.
- Keep sticks, seats and force feedback in step with the Xbox controller. Sustained ship weapon fire no longer drops out on them between audio buffers.
- Send HF8, JetPad and Freyja updates as they arrive instead of on a separate timer. Detect an unplugged HF8 while it is idle.
- Fix Linux audio shakers going silent with PipeWire. Refill audio between game frames to stop short dropouts with a small buffer.
- Bring Xbox Bluetooth trigger motors back on Linux after a failed write, or once access to a blocked controller is granted.
- Stop motors when the Linux companion is terminated.
- Run a modular WINWING throttle next to other WINWING devices on Linux.
- Refresh steady Xbox trigger and grip levels less often over Bluetooth on Linux. Starts, stops and level changes still go out immediately.
- Keep a saved Windows controller working in a device mix when Steam Input replaces it with its virtual pad.
- Keep a WINWING throttle connected when it misses one identification reply. Match PXN sticks by name before counting them as duplicates.
- Reset the per-motor limiter between activities, so one activity no longer lowers the next.
- Carry a controller's saved strength and activity levels into a new device mix. Keep unsaved device edits after OpenXR registration, a chain change or recovery.
- Accept trailing comments on percentage settings in `nhoe.ini`.
- Move your settings into the new `nhoe.ini` when the installer updates or repairs the mod, so new options and guidance arrive without a reset. Effects that were off stay off. Later updates also apply new defaults to values you never changed.
- Name the release at the top of `nhoe.ini`. Offer **Update settings file** when the mod is newer than its settings.
- Back up `nhoe.ini` automatically to `nhoe-backups` before an update or reset. Resetting no longer stops when an earlier backup exists.

## 0.21.1

- Tune base tones, effect frequencies and two-second FSD sweeps independently per audio channel on Windows and Linux.
- Add Linear, Balanced, Enhanced and Custom response curves, minimum active strength and per-effect amplification. Keep the existing peak limit and respect muted channels and activities.
- Preview full, typical and weak signals on one channel or through normal routing. Log active channel frequencies for troubleshooting.
- Keep matching channel settings in the shared profile. Apply edits across assigned channels with ALL. Turning a channel off clears its frequency and response overrides.
- Add an offline shaker setup, tuning and troubleshooting guide to the installer.

## 0.21.0

- Keep short weapon and impact cues during sustained native vibration. Apply the lowest unfiltered motor level until Elite reports an activity.
- Carry older motor levels into the device mixer without applying them twice. Keep Linux seat overrides intact when launching the companion.
- Filter Windows throttle interfaces, identify modular WINCTRL grips on Linux and check the required mod version before saving new profiles.
- Tune each motor, VR hand, seat zone or shaker channel by activity, group and individual effect. Apply edits across the current activity with ALL. Remember saved device names when offline.
- Add per-hand VR levels, trigger trims and effect overrides for SteamVR, OpenXR and Meta. Move the VR master switch to the Controller tab.
- Add URSA MINOR Combat Metal and Metal.EX throttles, more Orion2 grips and throttles, MOZA MTP, PXN NAVOS FX20 S/T and Speedlink Phantom Hawk profiles.
- Expand Linux flight output through USB HID, MOZA serial identification and driver-provided rumble. Add Windows force feedback profiles for WINCTRL Cyber Taurus, Brunner and FFBeast.
- Adjust grip, base and throttle mixes. Start new multi-zone seats with separate pan and backrest levels and new shaker outputs with Flight tones.
- Default incoming manifest scan feedback to off. Preserve explicit scanner settings and other scanner effects.

## 0.20.0

- Preserve short recoil and impact pulses between polls, keep overlapping effects distinct and synchronize stop decisions across simultaneous outputs. Move Windows flight-stick HID writes off the control thread.
- Add FSD charging and countdown feedback. Improve boost, supercruise, hyperspace, cancellation and arrival timing.
- Discard queued pulses on mute, preserve paired grip strength on two-motor XInput pads and clear stale installer meter readings.
- Improve SRV suspension, touchdown and collision feedback. Extend seat and shaker coverage to SRV shields, cargo scoops, Scorpion boarding, fuel scooping, refuelling and neutron supercharging.
- Improve weak HF8 and JetPad output, pan-only boost, force feedback and trigger translation. Refresh Steam Controller and Linux URSA MINOR output more consistently and preserve short pulses on VR and CrossOver routes.
- Bring 11 shaker frequency and strength controls into the tuning window with per-effect playback. Show effect assignments, live seat and shaker meters and confirmation when Elite loads saved tuning.
- Add a VR haptics master switch that preserves activity levels. Identify the shaker session in audio mixers and reduce Windows and Linux audio buffering.
- Expand detailed feedback logs with Wwise event timing, effect levels, stick commands, shaker frequencies and stop reasons.
- Allow compatible XInput proxies in Elite’s game folder without requiring an EDUP Next marker or a specific publisher. Keep signature checks for diagnostics.
- Send NHOE’s XInput rumble, motor previews and stop commands directly to system XInput when a proxy is present. Preserve the game’s original path for unrelated calls.
- Record the proxy type, signature result and EDUP marker in the routing log for compatible proxies. Report which compatibility check rejected an incompatible binding.

## 0.19.6

- Reload saved game effects, per-motor strengths, device mix levels and seat tuning during play. Keep installation, device and channel routing changes locked while Elite is running.
- Preview an individual motor for 1.5 seconds when you release its slider. In game, the mod sends the sample through the active output.
- Check GitHub at installer startup. Show updates beside the status message, compare the installed mod and installer separately, and restart the installer after a confirmed upgrade.
- Add package-managed upgrades for Debian and Ubuntu via APT and for Arch via makepkg and pacman, alongside Windows, AppImage and portable Linux updates.
- Validate Steam Controller grip and trackpad report layouts individually. Pad Windows writes to the advertised collection size and log report details and rejection reasons.
- Show Steam Input virtual slots detected in the running game separately from physical outputs. Keep Automatic and simultaneous SteamVR feedback available.

## 0.19.5

- Restore ShakeKit and U-Shake6 in **Haptic seats**. Both installer tabs edit the same SRS output.
- Restore seat previews and individual motor levels before device selection. Map SRS tuning to the connected device’s speaker order and show playback channels alongside motor numbers.
- Keep channel levels, locations and filters when reselecting an output with the same named speakers in a different order. Disable test pulses for missing or mismatched outputs.
- Show playback channels for custom SRS routing. Preserve matching SRS motor levels across shared playback changes and reset unrelated levels. Save the speaker layout when applying a suggested profile.
- Add experimental Gametrix JetPad USB output for Windows and Linux/Proton. Show all eight motors in six selectable zones, with paired seat controls and independent back controls.

## 0.19.4

- Add **Audio shakers** alongside **Haptic seats** on Windows and Linux/Proton. Combine up to eight outputs across both tabs, each with independent mute, gain and Ship, SRV and On foot levels. Keep controllers and VR active alongside them.
- Add opt-in shared playback, named speaker positions, LFE-only and multi-channel presets, channel filters and activity levels. Shared channels start off. Saved audio layouts are checked when reconnecting.
- Add eleven adjustable 25–80 Hz effects, a two-second FSD sweep and a mixer that shares output headroom across simultaneous tones. Separate boost and travel from engines and shield hits from collisions.
- Map ShakeKit and U-Shake6 by speaker position. Suggest profiles for recognizable SRS and ButtKicker names, warn about incomplete layouts and add a stoppable **Identify channels** sequence capped at 5% strength.
- Support Windows integer PCM at 16, 24 and 32 bits in addition to float. Declare the PulseAudio client library in Debian and Arch packages. Report unavailable audio services and log device layouts, rates, formats and rejection reasons.
- Add **Controller → VR levels** with live activity scaling and lowest-level fallback while the activity is unknown.
- Correct Freyja left/right placement, avoid false unsaved-change warnings, queue output settings that require a newer mod and isolate Linux output retries and cleanup.

## 0.19.2

- Add native Steam Controller (2026) grip rumble and optional trigger cues on the trackpads for Windows and Linux/Proton, with per-activity tuning, receiver slot detection and multi-device routing.
- Forward single-device Steam Controller pulses as they arrive on Windows. Check wireless slots during discovery and sustained idle, and retry transient Linux motor writes, including stops.
- Add Linux/Proton support for all six left and right WINWING URSA MINOR 32, Fighter and Space sticks. Improve Windows HID output validation for WINWING and PXN devices ([#9](https://github.com/Fenris159/EDUP-NHOE/issues/9)).
- Allow controller and seat tests with the launcher open. Keep file changes locked while it runs and queue new device selections when the installed mod needs updating.
- Allow local development builds to trust a specifically configured EDUP Next DLL by its SHA-256 digest. Release packaging rejects binaries built with this development setting. Public builds retain publisher verification.

## 0.19.1

- **Haptic seat & multi-device timing parity:**
  - Synchronize engine, boost, supercruise, hyperspace, collision, and shield feedback across gamepads, flight controls, and all six haptic seat profiles. Follow Frontier's native Wwise Motion timing whenever present, use a 40 ms grace window so synthetic fallbacks never cause tick-0 spikes when native Motion arrives, and hold running HF8 motors at 1% through fractional fade tails until the effect stops.
  - Eliminate duplicate hyperspace exit pulses and trailing post-arrival seat rumble, preserve boost pan/back asymmetry during native boosts, and extend the untagged jump lease to 45 s.
  - Fix stuck SRV surface-mining thruster vibration by separating vertical, pitch, and roll expiration timers so repeated zero pitch/roll updates cannot keep an old vertical thrust alive, and add dedicated MEV Rhino mining rig feedback to haptic seats.
  - Add tunable `[Space] FlightDynamics=100` cues (acceleration, gravity changes, and engine shake) scaled independently for controllers and seats, with strict `[Space] Enabled=0` provenance separation.
- **Interactive installer tuning windows & Linux multi-device parity:**
  - Add a searchable **Game effects** tuning window for global `nhoe.ini` settings and per-device gear buttons with interactive motor maps for gamepads, flight sticks, throttles, and haptic seats, including per-activity (**Ship**, **SRV**, **On foot**) individual motor strength popups, an **ALL** checkbox, numeric entry, test pulses, and auto-sized dropdowns.
  - Color-code seat pan (**yellow**) and back (**cyan**) zones consistently; default incoming on-foot hits to 0% on pan-only ButtKicker/Dayton setups while allowing users to raise the slider to feel hits on the pan.
  - Bring simultaneous **Multiple devices (experimental)** controller configuration, routing, per-motor tuning, and runtime log links to Linux/Proton in parity with Windows (requiring 0.19.1 mod files).
- **Runtime, VR, macOS, and installer hardening:**
  - Fix mid-batch Pause/unpause transitions, `StopLoop` fade clipping near watchdog deadlines, `ManifestScan` and `SCO` zero-value watchdog renewals, Thargoid vessel-shutdown ship-weapon cancellation, unphased `ChargedModuleActivation_e` neutraliser stops, and `ExtractXmlAttribute` malformed-XML loops.
  - Harden output backends and protocols: block disconnected +96 dB Wwise slot-1 leaks, fix 2-motor `MainMotors=0` trigger-fallback leaks, clamp Linux relay poll deadlines to the 120 ms stop timeout, add HF8 serial `POLLOUT`/partial-write retries, full PulseAudio symbol validation, GameInput FFB stop-update-restart recovery, Sensa zero-stop ordering, and separate `feedback-timing.log` diagnostics.
  - Improve VR and macOS stability: use `steady_clock` and handle `XR_FAILED`/lock contention in the OpenXR layer, deduplicate SteamVR idle stops, enforce loopback UDP peer leases and replay rejection on the Windows VR relay, synchronize Meta runtime polling, and back off unhealthy macOS Core Haptics motors cleanly.
  - Expand automated verification with `seat_and_routing`, multi-device controller/HOTAS/6-seat timing parity simulation, and 61 on-foot policy mutation checks.

## 0.19.0

- Add an opt-in Haptic seats tab on Windows and Linux/Proton with channel tests, seat pan and back assignments, eight effect sliders and adjustable shaker tone.
- Add experimental HF8 / HF8 Pro, ShakeKit, U-Shake6, ButtKicker, Dayton and Aura profiles, plus Razer Freyja on Windows through the matching SimHub 9.13.13 provider.
- Run seat output alongside controllers. Route ship boost, recoil, mining, impacts, SRV motion and turret fire from Wwise events. Offer optional on-foot landing thumps and individual incoming-hit pulses.
- Keep seat and controller output independent on Linux, stop stale output and retry lost connections. Exclude the default audio device from shaker selection.

## 0.18.5

- Add verified self-updates for portable Windows installers, Linux AppImages and extracted Linux tarballs. Check writability, preserve AppImage extraction mode and restore the previous files if launching the replacement fails.
- Show the installer version in the window and log installer, mod and package versions separately. Add rotating Linux device logs and more detailed Windows HID diagnostics for Turtle Beach motor reports.
- Synchronize multi-device force feedback with gamepads and flight sticks. Reconnect GameInput devices by vendor and product when a changed USB path has a unique match, and avoid duplicate output to devices claimed by force feedback.
- Keep Wwise activity switching available when supplemental effects are disabled without feeding unrelated events to the on-foot engine.
- Use GLib for Linux Xbox Bluetooth descriptor checks and send short-pulse stop reports immediately. End Windows VR polling promptly when the local endpoint refuses the connection.
- Add regression coverage for installer selection and rollback, version logging, Turtle Beach HID reports and multi-device reconnection.

## 0.18.4

- Fix false `output-id-failed` rejections on the Turtle Beach VelocityOne Flightstick in the Windows installer and in Elite. Validate the advertised motor report for the Flightstick II, Flightstick II Xbox and Flightdeck Stick as well.
- Distinguish initialized HID report IDs from advertised output IDs and counts in detailed device logs. Report the motor output ID selected for each connected Turtle Beach stick.

## 0.18.3

- Add opt-in detailed device logging for Windows installer scans and game startup. Automatically rescan when enabled and expire the setting after 24 hours.
- Report the specific flight stick validation failure, expected and detected HID report sizes and IDs, GameInput motor support, XInput slots, ambiguous outputs and DirectInput force feedback device counts.

## 0.18.2

- Add Windows compatibility with EDUP Next’s XInput proxy. Verify the signed publisher, loader identity and vibration function at startup without pinning individual releases.
- Route vibration through Elite’s own XInput and Wwise bindings when EDUP Next is recognized. Restore those bindings on shutdown and keep unknown wrappers blocked.
- Report EDUP Next detection in the controller routing log and session status. Recognize the 0.18.1 Linux VR helper during manual-install upgrades.

## 0.18.1

- Add an experimental Windows profile for the WINCTRL Orion2 ViperAce Throttle Grip Metal 2.0. Route vibration to grip motor 17 on component `0xb965` with independent gain, channel weights, limits and smoothing. Keep the existing F-16 stick selection and tuning under the ViperAce EX name.
- Check the attached component before falling back to an explicit grip name. Run discovery off the haptics worker, skip duplicate outputs and require 0.18.1 for group selections that include the new throttle.
- Add **Open device logs** to the Windows installer. Record detection, tests, routing changes and separate force feedback errors. Rotate both device logs at 256 KiB with one previous file and expire inactive installer logs after 30 days.

## 0.18.0

- Add experimental Windows routing for up to 16 selected outputs. Mix simultaneous gamepads, sticks, throttles and force feedback with per-device Ship, SRV and On foot levels, Flight / walking and All activities presets, offline selections and reconnection.
- Separate per-device native vibration from added movement, weapons, impacts and other effects. Use Elite’s activity and boarding events without polling controller inputs or the Journal. Include the activity parameter in diagnostic captures and the routing mode and context in the controller log.
- Add model-specific USB profiles for Turtle Beach VelocityOne, WINWING and PXN devices, plus Thrustmaster T.Flight HOTAS NEO / NEO X support through the installed TFHT driver. Add motor mapping, smoothing and limits, individual test pulses, grouped WINWING output and linked Turtle Beach and Thrustmaster setup guides.
- Add MOZA AB6, AB9 and VPforce Rhino force feedback profiles with 10% default strength limits, combined effect limiting and frequency overrides. Use a conservative limit when hardware identification is unavailable.
- Refresh the Windows and Linux installer layout, installation summary, launch settings and guides. Add Windows activity and effect tables, per-row testing and an upgrade guard for older packages.
- Keep the new flight control paths and activity switching experimental pending physical validation.

## 0.17.1

- Fix Odyssey grenade detonations and retune all spatial explosions to an inverse-square distance curve:
  - Route live-verified **Frag Grenade** (`4286220660`) and **Shield Disruptor EMP** (`3509321062`) detonation events, reclassify `388898315` as in-hand grenade prime/arm with a 180 ms dedupe window, and keep **Shield Projector** dome activations (`4209724718`/`4209724713`) and their fuse loop (`2683323764`) silent.
  - Replace linear distance falloff across all spatial explosions (Frag Grenade, Shield Disruptor EMP, Frag Debris, Small/Medium/Large audio-only explosions, and Thargoid Titan/Interceptor shockwaves) with a unified inverse-square overpressure curve (`1 / (1 + (d / d_half)^2)`, smoothly zeroed at `R_max`) paired with quadratic impulse-trigger attenuation (`gain^2`) and 30% L/R stereo panning so close blasts feel heavy while distant detonations taper smoothly to a light thump (`Frag`: `d_half=6 m`, `R_max=25 m`; `EMP`: `d_half=4.5 m`, `R_max=18 m`).
- Fix **Profile Analyser** (`CompactAnalyser`) phantom trigger vibration when no valid target is in range:
  - Forward `CompactAnalyserAnalysisInProgress` (`982828133`) and `CompactAnalyserStealInProgress` (`3246487476`) RTPCs from Wwise and gate `Fire_b_Humanoid_CompAnalyser_lod0` (`2662475787`) so pulling or holding the trigger in Scan or Clone mode without a valid target stays completely silent, starts haptics immediately when a valid target enters range, and stops immediately on target loss or completion.
- Silence passive suit oxygen restoration and pure HUD popup banners:
  - Remove the continuous 15-second `OxygenRecharge` hum on `Oxygen_Recharging_b`/`_e` (`527122721`/`527122726`) and immediately clear the low-oxygen heartbeat as soon as passive oxygen recharge starts.
  - Silence pure HUD banner notifications (`Alert_ObjectiveComplete` `2683903036`, `ui_firstFootFallIdent` `1146059115`, and `bounty_incured` `2845667`) while preserving physical pickups, tool completions, and terminal interactions.
- Enrich diagnostic on-foot traces (`src/onfoot_event_trace.cpp`) with resolved `distance_m` and `azimuth` on `onfoot_queue_post` JSONL entries.

## 0.17.0

- Add Elite Dangerous **Law & Disorder (`4.5.0.0`, build `2026.12.08.337337`)** coverage for the **Faulcon DeLacy Copperhead** and new ship modules:
  - **Faulcon DeLacy Copperhead:** Full native Motion195 ship-haptics compatibility alongside coverage for its exclusive **Manifest Scan Neutraliser** and **Emissions Sink Stabiliser** modules.
  - **Incoming Cargo Manifest Scan & Jam-Success HUD (`[Space] ManifestScanner=100`, live hot-reloaded `0..200`):** Added progress-scaled incoming scan tension sweep (`Manifest_ScanLoop`, `scan_progress`), out-of-range standby pulse with zero-progress watchdog renewal (`Manifest_ScanOutOfRange_Start/Stop`), EM spoof double-tap (`Manifest_JamSuccess`), evaded relief pulse (`Manifest_ScanEvaded`), exposure double-tap (`Manifest_ScanComplete`), local-player/undocked gating, and Event Bridge semantic IDs `0x030D–0x0310`.
  - **Dynamic `AK::SoundEngine::GetIDFromString` discovery (`src/runtime_targets.cpp`, `src/onfoot_event_trace.cpp`, `src/ship_weapon_haptics.cpp`):** Resolved the standard Wwise PE export to register data-driven cues without touching encrypted packages, supporting:
    - **Manifest Scan Neutraliser** (`ChargedModuleActivation`): three-phase press-and-hold **Charging → Active → Cooldown** EM counter-field profile inspired by the Shutdown Field Neutraliser under `[ShipCombat] EcmAndNeutraliser` with hull-size scaling, phase-isolated stops, phase-scoped charge telemetry, and 450 ms cooldown fallback decay.
    - **FSD Destabiliser Mine Launcher (S/M/L) & Large Mine Launcher:** Replicates the Mine Launcher recoil feel scaled by hardpoint class and hull size (`spaceship_size_self`) under `[ShipCombat] MissilesTorpedoesMines` with strict local-player attachment gating.
  - **Passive module & removal audit:** Verified **Scanner Scrambler** (`ScanModifier`) and Copperhead-exclusive **Emissions Sink Stabiliser** (`SilentRunningModule`) are passive modifiers with no separate firing Wwise cues (covered naturally by existing scan-progress, shield, and silent-running haptics) and confirmed zero orphaned **Kill Warrant Scanner** routes.
- Harden dynamic cue discovery and hook lifecycle management:
  - Partition the lock-free dynamic cue registry into dedicated Mine and Manifest Neutraliser Start/Stop tables (`64/64`, `32/32`, `16` RTPCs) so firing variants cannot crowd out neutraliser cues and start saturation never drops matching stop cues; surface counts and overflow counters (`ship_dynamic_cues`, `ship_dynamic_rtpcs`, `ship_dynamic_cue_overflows`, `ship_dynamic_rtpc_overflows`) in `restoration-status.json`.
  - Include the `GetIDFromString` hook in signature verification, re-enable, and rollback across `AttachOnFootEventConsumer` and `StartOnFootEventRecording`, with Windows fixture verification coverage.

## 0.16.2

- Refresh the reference verified Elite Dangerous Live baseline to build `2026.12.08.337337` (`4.5.0.0`, SHA-256 `acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd`) across runtime fallback profiles, desktop installer build identification (`Verified Live build`), package metadata, documentation, and real-executable target-resolution checks after full decompilation and live-launch verification confirmed zero ABI, struct-layout, Wwise SoundBank v135, or Motion-bus regressions.
- Harden diagnostic trigger-trace verification (`src/authored_trigger_trace.cpp`, `src/runtime_targets.cpp`): add a shared `VerifyStateMgrApply` verifier and route resolved-target `CAkStateMgr::SetStateInternal`, `CAkMotionSource::Init`, and `CAkMotionSource::Execute` checks through the shared runtime verifiers instead of duplicate exact-byte prologue tables.

## 0.16.1

- Add binding-aware left/right impulse-trigger routing (`[Comfort] TriggerHandedness=auto|right|left`, live hot-reloaded) for asymmetric On-Foot (weapons, tools, ADS/lock-on, grenades, melee, reloads, data transfer), SRV turret/missile (Scarab & Scorpion), and DSS/Composition Scanner cues while keeping ship hardpoint weapons and grip motors intentionally symmetric and untouched:
  - Strictly read-only `.binds` XML config inspection on disk (`StartPreset.4.start`, versioned user presets in `%LOCALAPPDATA%\Frontier Developments\Elite Dangerous\Options\Bindings\`, `<GameDir>\ControlSchemes\` fallback, split 4-line Ship/SRV/On-Foot presets, and `<Root PresetName>` renamed-file fallback); never reads controller inputs or modifies Elite's bindings.
  - Refreshes automatically at startup, immediately on exiting the Options/Pause menu (`MainGameflow` → `Game`), on `.binds` directory/file updates (with sharing-violation and atomic-replace retry hardening), and on live `nhoe.ini` hot-reloads; exposes `trigger_handedness`, `trigger_swap_mask`, and `bindings_loaded` in `restoration-status.json`.

## 0.16.0

- Restrict on-foot footsteps strictly to active sprinting (`humanoid_locomotion == 6.0`, removing the `Humanoid_speed` fallback so concourse walking and normal jogging stay completely silent), invalidate stale sprint gait on on-foot death and `NotOnFoot` transitions, count suppressed non-sprint steps in telemetry, and stop forwarding unused `Humanoid_speed` RTPC traffic into the gameplay queue.
- Balance sprint footsteps across both grip motors (left motor carries the footfall weight/thud with a 20 ms plateau; right motor carries surface texture) and improve macOS Core Haptics motor refresh ordering and immediate shared-memory polling (`mac/main.mm`, `src/restoration_runtime.cpp`).
- Add a live hot-reloaded `[Comfort]` mixer-stage ergonomic limiter and rebalance added haptic intensity tiers so peak amplitudes (`PeakCeiling=85`) are reserved for rare catastrophic impacts while prolonged sustained or high-duty-cycle rumble tapers smoothly after 1.5–3.5 s (`SustainGripCeiling=32`, `SustainTriggerCeiling=18`):
  - **Note on restored native output:** `[Comfort]` defaults to `Enabled=1`, `ApplyToNative=1`, and `MuteMenuCameras=1` on both fresh installs and existing `nhoe.ini` files that omit `[Comfort]`; set `ApplyToNative=0` (or `Enabled=0`) **and** `MuteMenuCameras=0` in `nhoe.ini` at any time to restore 100% unmodified native Frontier output.
- Mute unintended camera-proximity vibration bleed during full-screen preview menus and external vanity cameras (`GUI_StationMenu` ShipYard/OutFitting/GameStore/FleetCarrier_Livery/EngineersWorkshop, `GUI_CarrierManagement` 3D View, `AvatarEditor` Holo-Me, and `CameraMode` `External_Vanity*`) while keeping Station Services, Damaged Services, Carrier Management static view, and active gameplay cameras (`Internal_Seat`, `External_Turret`, `External_Gunner`) active:
  - Controlled via live hot-reloaded `[Comfort] MuteMenuCameras=1` (set `0` to disable), backed by a lock-free pull bitmask with session/loading/death failsafes (`MainGameflow`, `InLoadingScreen`, `OnFootDeath`, `PlayerVesselShutdown`, `outside_station`) and exposed in `restoration-status.json`.

## 0.15.1

- Optimize docking-state checks in the haptics engine from a full actor-table scan to an O(1) maintained counter across actor registration, attachment, docking switch, and unregistration transitions.
- Harden Wwise event-hook and runtime lifecycle management:
  - Reset runtime queue and policy engine state cleanly after a failed source startup so subsequent initialization attempts recover cleanly.
  - Synchronize live event-consumer re-attachment against hook shutdown after diagnostic trace captures stop, verifying hook signatures and resetting stale spatial cache entries before re-enabling hooks.
  - Reset transient SRV and mining-rig state cleanly on on-foot death transitions.

## 0.15.0

- Generalize DirectInput 8 proxy chaining across the runtime (`dinput8.dll`) and cross-platform installer so EDUP - NHOE composes cleanly with arbitrary 64-bit `dinput8.dll` mods without ordinal-only imports or hardcoded companion names:
  - **Early static chain (`Existing-chain/dinput8.dll`):** Import `DirectInput8Create` by name from `dinput8_previous.dll` in the game folder (preserving the chained mod's `DllMain` `PROCESS_ATTACH` and `THREAD_ATTACH` timing regardless of export ordinals) while forwarding optional COM exports (`DllGetClassObject`, `DllCanUnloadNow`, `DllRegisterServer`, `DllUnregisterServer`) with safe fallback to system `dinput8.dll`.
  - **Dynamic `[Proxy] ChainDll` in `nhoe.ini` (standalone `dinput8.dll`):** Support game-relative `dinput8_<mod>.dll` and `inputchain/dinput8_<mod>.dll` targets with strict path validation (rejecting traversal, non-ASCII/INI-comment characters, `dinput8.dll` basenames at any depth, and self-chaining to another EDUP - NHOE proxy) and safe fallback to system `dinput8.dll` on missing/invalid targets or omitted optional exports.
  - **Desktop installer & CLI chaining support:** Add `--chain-foreign` and GUI radio/checkbox controls to rename an existing 64-bit DirectInput 8 `dinput8.dll` to `dinput8_previous.dll` inside the journaled atomic transaction (restoring unchanged targets on uninstall while preserving in-place third-party updates), atomically migrate legacy `ed_rumble_dinput8_previous.dll` chains to `dinput8_previous.dll`, detect and auto-heal standalone installs alongside orphaned early-chain targets, auto-wire unambiguous `dinput8_*.dll` / `inputchain/` candidates into `[Proxy] ChainDll` (with `--chain-dll PATH|none` and GUI dropdown/save controls), and validate active chains in `verify`.
  - **Manual upgrade compatibility:** Recognize unchanged Linux VR support binaries from `0.14.0` during installer upgrades, and document both chaining modes across Windows, Linux/Proton, and Mac/CrossOver install guides.

## 0.14.0

- Strengthen on-foot jump landings and fix hard-landing cue-group suppression:
  - Raise surface-weighted landing peaks with a 28 ms plateau, fuller 165–195 ms tails, and a `0.82x..1.45x` velocity/low-G floor so low-gravity hops remain distinct without changing footsteps.
  - Move `HardLandings` to its own cue group (52) and raise its impact peak so hard landings always fire cleanly over normal foot-contact landings on every surface.
- Tune SRV jump-jets and suppress grounded attitude wheel thrusters:
  - Harmonize `SrvThrusters` with native SRV boost Motion cues: deliver a brief 85 ms ignition pop with light trigger accent followed by calm grip-only sustain and zero continuous trigger buzz.
  - Forward `wheelsOnGround_selfVehicle` (`4196473400`) to silence grounded driving-bump roll/pitch attitude thrusters while preserving pre-held attitude input across lift-off and camera view switches, fading smoothly over 110 ms on touchdown, and keeping the 1.2 s thruster watchdog bounded.
- Add Scorpion SRV boarding, wheels-folding, and bay deploy haptics (`[SRV] ScorpionBoarding`):
  - Synthesize hydraulic wheel fold/unfold, bay auto-rotate with double lock-in settle, and bay winch lift/lowering touchdown settle strictly on `_scorpion_internal` events (leaving native Scarab and MEV Rhino Motion cues untouched).
  - Support Scorpion boarding and deploy on planetary surfaces, planetary port pads, and landed ships while suppressing it inside orbital station/outpost docking bays.
- Fix silent gamepad rumble in VR when Elite Dangerous's desktop mirror window is unfocused: keep GameInput, Xbox HID compatibility, Linux relay, and XInput fallback rumble active while an active VR session (`OpenXR`, `SteamVR`, or legacy `Meta`) is focused, and stop immediately when both desktop and VR focus are lost.
- Fix saved Windows controllers going silent after reconnecting on a different USB port or switching between USB cable and Xbox Wireless Adapter: add a unique same-`VID:PID` fallback (`reason=saved-controller-vid-pid-fallback` / `saved-ffb-vid-pid-fallback`) while keeping multi-pad setups with identical hardware strictly isolated.
- Add broadened Windows controller and Force Feedback support for flight sticks, racing wheels, arcade sticks, and generic controllers:
  - Expand GameInput output routing beyond gamepads (ignoring non-output button boxes, MFDs, pedals, and vJoy devices so sim pits with >16 HID devices never overflow the controller table).
  - Add GameInput Force Feedback (`giffb:`) and DirectInput 8 Force Feedback (`diffb:`) backends using periodic sine modulation with a conservative 30% default torque cap, 2-axis Euclidean normalization, centering-spring preservation (never calling `DISFFC_RESET` or `DIES_SOLO`), motor power/kill-switch checks, 150 ms source-lease cutoff, finite 500 ms hardware-enforced effect durations, and automatic single-effect fallback.
  - Add a live hot-reloaded `[ForceFeedback]` section (`Strength`, `LowFrequencyHz`, `HighFrequencyHz`, and parallel `MirrorDeviceId`) to `nhoe.ini`, and list/test rumble non-gamepad devices and GameInput/DirectInput Force Feedback controllers in the Windows desktop installer.
- Switch diagnostic log session folder names under `%TEMP%\EDRumbleRestoration` to human-readable local timestamps (`YYYY-MM-DD_HH-MM-SS_pid<PID>`) while preserving mixed legacy/timestamped retention pruning.

## 0.13.0-preview.4

- Fix silent haptics on Windows when a user saves a physical controller in the installer and launches Elite Dangerous with Steam Input enabled: if Steam Input hides the saved physical controller and exposes only Valve's virtual gamepad (`28de:11ff`) on XInput slot 0, the runtime routes vibration to that virtual pad automatically and logs `reason=saved-controller-steam-virtual` in `controller-routing.log`. Multi-controller setups and invalid/Linux IDs still stay strictly isolated.
- Allow clicking **Test vibration** directly in **Automatic (primary gamepad)** mode in the desktop installer on Windows and single-pad Linux setups, and explain Automatic vs saved-controller behavior under Steam Input.
- Recognize unchanged VR support files from manual `0.13.0-preview.3` installs during installer upgrades.
- Add a dedicated GitHub Actions **Release** workflow populated from `RELEASE.md` and add the EDUP Discord community link to `README.md`.

## 0.13.0-preview.3

- Add a **Controller** tab in the desktop installer to list, vibrate-test, and save a physical gamepad (`[Controller] DeviceId`) on Windows and Linux/Proton, plus an in-app Linux guide for Xbox Elite Series 2 Bluetooth and Steam Input paddles.
- Guard SteamVR auto-launch and the SteamVR companion against OpenComposite and other non-SteamVR OpenVR runtimes on Windows and Linux without probing `VR_IsHmdPresent`.
- Fix runtime haptics edge cases: silence Wwise slot 1 on focus loss, keep an unavailable saved controller quiet, handle low 0–100 RTPC percentages accurately, and isolate NPC or failed stop events.
- Fix startup/shutdown races and lock-ordering hazards across the core runtime, Linux controller relay, macOS companion, OpenXR layer, and Meta VR adapter.
- Harden the desktop installer and Linux packaging: drain background jobs on exit, cache per-frame filesystem checks, run Linux file pickers asynchronously, fix Windows DPI rescaling and VDF quoted keys, pin the AppImage runtime to an immutable release, and fix AUR version sorting and license metadata.

## 0.13.0-preview.2

- Add adjustable trigger kick to synthesized ship weapons on supported controllers. New configurations enable it under `[ShipCombat.Weapons]`. Existing configurations can opt in with `TriggerStrength=100`.
- Keep the native Mac haptics companion running when Core Haptics reports a stopped engine during controller disconnect. Restart a previously responsive companion that goes silent.
- Include the runtime build ID in `restoration-status.json` and add a report that matches recorded weapon events with the current haptics mappings.
- Let the installer recognize unchanged VR support files from a manual `0.13.0-preview.1` installation when upgrading.

## 0.13.0-preview.1

- Add a desktop installer for Windows and Linux with offline packages, GitHub release downloads and an editable game folder picker.
- Preserve existing mod settings and support install, update, verification, repair and uninstall.
- Preview optional Proton Launch Options changes before applying them to the selected Steam account. Remove the installer's additions from the current configuration on uninstall.
- Offer per-user OpenXR registration and retain the manual ZIPs for Windows, Linux and Mac.

## 0.12.1-preview.8

- Reconnect captured small fixed railgun and medium fixed cannon firing variants to their existing authored Motion cues on verified player-attached hardpoints.
- Suppress duplicate cues and cancel delayed output when ownership, focus or emitter lifetime changes. Report successful and rejected Motion posts in the session status.
- Include the CrossOver ARM/FEX hook allocation fallback with checked page protections, retryable cleanup and instruction relocation bounds.
- Retain the current diagnostic session and the four newest inactive sessions across all packages.

## 0.12.1-preview.7 (unreleased)

- Keep the amplitude cap for the two authored main-motor channels through a verified audio callback when CrossOver cannot allocate the regular motor-sender hook.
- Include the original MinHook status and the selected headroom fallback in the startup status.
- Place MinHook trampolines in the game image's section padding when CrossOver ARM (Wine/FEX) rejects every nearby allocation, so the motor, trigger, on-foot and ship hooks install there. Report the number of such slots.

## 0.12.1-preview.6 (unreleased)

- Let the Mac audio output slot use either verified XInput entry point from the loader import or export lookup. Restore the exact binding on shutdown.
- Add a Mac output mode that tries Core Haptics with XInput fallback. It skips GameInput and preserves the game's controller input.
- Report the startup stage, motor headroom hook error, and GameInput attempt status in the existing diagnostics.

## 0.12.1-preview.5

- Give SCO engagement a 2.5-second uneven shake that settles as the ship stabilizes. Disengagement uses a smooth 2.5-second slowdown.
- Release supplemental beam rumble when a matching native stop targets the active playing instance, including stops that give the audio a fade.

## 0.12.1-preview.4 (unreleased)

- Add main-motor feedback for additional ship weapons, including beam and pulse lasers, multicannons, plasma weapons and launchers.
- Require a registered player-attached hardpoint for supplemental ship feedback. Use actual shot cues for multicannons and silence overlapping callbacks when their firing order is ambiguous.
- Enable ship feedback at 60% in new preview installs. Existing configurations can add the separate ShipCombat section.
- Wait for the Mac capability checker to finish launching before enumerating controllers. Show the detected device and allow a retry.

## 0.12.1-preview.3 (unreleased)

- Add a 300 ms main-motor surge when Supercruise Overcharge engages and a 150 ms jolt when it disengages within supercruise. The proxy reads the game's exported SCO state.
- Enable SCO feedback at 60% by default. The INI has separate SCO enable and strength settings.

## 0.12.1-preview.2 (unreleased)

- Connect 24 named native impact, collision and friction event mappings plus three unresolved Corvette-specific routes to 17 existing authored Motion sources in optional diagnostic recordings.
- Record selected self shield/hull strength and collision/friction parameters for support analysis, preserving the manual ten-minute observation limit.
- Consume each recording request before opening a trace so an exit or failed cleanup cannot restart it on relaunch.
- Deliver quiet authored main-motor frames that the original PC converter rounded to silence. Extend the response to zero below the native cutoff and keep the original response above it.
- Verify recorder forwarding and metadata using owned fixtures, including global parameter IDs and observation expiry.

## 0.12.0-preview.1

- Add a universal arm64/x86_64 macOS GameController/Core Haptics companion with automatic launch and independent handle/trigger output.
- Select native output conservatively for one native Xbox controller, one XInput gamepad and four usable actuator engines; preserve fallback for unavailable or ambiguous devices.
- Add authenticated loopback transport, bounded pulses, source/peer expiry, controller-generation fencing and quiet provider handoffs.
- Add a no-vibration capability check, native status reporting and a playback-failure backoff. Keep controller input and graphics configuration unchanged.
- Require macOS CI, a signed universal native app and all three platform bundles before publication. New native four-motor delivery still needs physical testing.

## 0.11.0-preview.1

- Add a minimal Mac/CrossOver gamepad package with five copyable files and one installation guide. Physical Mac output remains untested; ARM64EC/FEX is experimental.
- Route the Mac profile through verified game-side XInput bindings, preserving system XInput code and controller input APIs. Wait for audio initialization and stop restoration on foreign slot ownership.
- Preserve native GameInput capabilities on Mac, with XInput fallback and an optional startup-only `Output=xinput` setting for compatibility troubleshooting on all platforms.
- Retain the same authored Motion correction and Odyssey/Scorpion patterns, including disabled walking contacts and enabled running/sprinting.
- Always assemble Windows, Linux/Proton and Mac/CrossOver bundles together and validate their checksums before publication.

## 0.10.1-preview.1

- Disable walking contacts while retaining running/sprinting through a native speed gate; gameplay confirmation remains pending.
- Keep four-channel GameInput output, XInput fallback and capability-aware VR output routing.
- Fix fallback focus/shutdown stops, stale-frame submission ordering and bounded queue draining.
- Reject queued inactive effects across readiness changes and preserve authored Motion when additions are disabled.
- Preserve native API behavior for unrelated controller indices and the application's OpenXR instance negotiation.
- Provide separate Windows and Linux/Proton manual-copy previews with checksums and installation instructions.
