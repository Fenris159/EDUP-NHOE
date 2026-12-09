## EDUP-NHOE 0.17.0

- **Elite Dangerous "Law & Disorder" (`4.5.0.0`, build `2026.12.08.337337`) — Faulcon DeLacy Copperhead & New Ship Module Coverage:**
  - **Faulcon DeLacy Copperhead:** Preserves restored native Motion195 ship haptics (engines, thrusters, boost, FSD, hull, and landing cues) while adding dedicated support for the Copperhead's exclusive modules (**Manifest Scan Neutraliser** and **Emissions Sink Stabiliser**).
  - **Manifest Scan Neutraliser (Copperhead-exclusive utility):**
    - Adds dynamic `AK::SoundEngine::GetIDFromString` cue and charge-RTPC discovery driving a three-phase press-and-hold **Charging → Active → Cooldown** EM counter-field profile inspired by the Shutdown Field Neutraliser under `[ShipCombat] EcmAndNeutraliser`, with hull-size scaling, phase-isolated stop cancellation, phase-scoped charge telemetry, and automatic cooldown decay fallback.
    - Adds live incoming **Cargo Manifest Scan & Jam-Success HUD** haptics under `[Space] ManifestScanner` (`nhoe.ini`, live hot-reloaded, `0–200`, default `100`): accelerating `scan_progress`-scaled scan sweep, out-of-range standby pulse with zero-progress watchdog renewal, crisp EM spoof double-tap on `Manifest_JamSuccess`, evaded relief pulse, exposure warning double-tap, and Event Bridge semantic IDs `0x030D–0x0310` (`ManifestScanStart`, `ManifestScanComplete`, `ManifestScanEvaded`, `ManifestJamSuccess`).
  - **FSD Destabiliser Mine Launcher (S/M/L) & Large Mine Launcher:**
    - Dynamically routes Small, Medium, and Large FSD Destabiliser Mine Launcher (and Large Mine Launcher) firing cues onto the `Mine` weapon family under `[ShipCombat] MissilesTorpedoesMines`, replicating the Mine Launcher recoil envelope scaled by hardpoint class and hull size (`spaceship_size_self`) with strict local-player attachment gating.
  - **Scanner Scrambler, Emissions Sink Stabiliser & Kill Warrant Scanner Audit:**
    - Confirmed **Scanner Scrambler** (`ScanModifier`) and **Emissions Sink Stabiliser** (`SilentRunningModule`, Copperhead-exclusive) are passive ship modifiers with no separate firing Wwise cues; their gameplay effects are covered naturally through existing scan-progress, shield, and silent-running haptics.
    - Confirmed the removed **Kill Warrant Scanner** leaves no orphaned or stale routes in EDUP-NHOE.
- **Dynamic Discovery Hook & Registry Hardening:**
  - Partitioned the lock-free dynamic cue registry into dedicated Mine and Manifest Neutraliser Start/Stop tables so firing variants cannot crowd out neutraliser cues and start saturation never drops matching stop cues, exposing discovery and overflow counters in `restoration-status.json`.
  - Wired `GetIDFromString` signature verification, re-enable, and rollback across `AttachOnFootEventConsumer` and `StartOnFootEventRecording`, backed by Windows fixture boundary tests.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
