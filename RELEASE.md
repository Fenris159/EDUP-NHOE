## EDUP-NHOE 0.17.1

- **Odyssey Grenade Detonations & Inverse-Square Explosion Falloff:**
  - Wired live-verified **Frag Grenade** (`4286220660`) and **Shield Disruptor EMP** (`3509321062`) detonations, reclassified `388898315` as in-hand grenade prime/arm with a 180 ms dedupe window, and kept **Shield Projector** dome deployments (`4209724718`/`4209724713`) and their fuse (`2683323764`) silent.
  - Upgraded all spatial explosions (Frag Grenade, Shield Disruptor EMP, Frag Debris, Small/Medium/Large audio-only blasts, and Thargoid Titan/Interceptor shockwaves) to a unified inverse-square overpressure curve (`1 / (1 + (d / d_half)^2)` smoothly zeroed at `R_max`) with quadratic trigger rolloff (`gain^2`) and 30% L/R stereo panning so close-range blasts hit hard while distant detonations taper naturally (`Frag`: `d_half=6 m`, `R_max=25 m`; `EMP`: `d_half=4.5 m`, `R_max=18 m`).
- **Profile Analyser No-Target Silence (`CompactAnalyser`):**
  - Forwarded `CompactAnalyserAnalysisInProgress` (`982828133`) and `CompactAnalyserStealInProgress` (`3246487476`) RTPCs and gated `Fire_b_Humanoid_CompAnalyser_lod0` (`2662475787`) so pulling or holding the trigger in Scan or Clone mode without a valid target produces zero phantom rumble, begins immediately once a valid target is acquired, and stops immediately when the target leaves range or scanning completes.
- **Silent Passive Oxygen Recharge & HUD Popups:**
  - Removed the continuous 15-second hum on passive suit oxygen restoration (`Oxygen_Recharging_b`/`_e`) and cleared the low-oxygen heartbeat immediately when recharge starts.
  - Silenced pure HUD popup notifications (`Alert_ObjectiveComplete`, `ui_firstFootFallIdent`, and `bounty_incured`) while leaving physical pickups, tool completions, and terminal interactions untouched.
- **Diagnostic Trace Enrichment:**
  - Logged resolved `distance_m` and `azimuth` on every `onfoot_queue_post` JSONL entry in diagnostic traces.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
