## EDUP-NHOE 0.19.1

**Interactive per-device and game-effect tuning, Linux multi-device parity, and synchronized haptic timing across controllers, HOTAS, and seats.**

### Highlights

- **Synchronized controller, HOTAS, and seat timing** — Restores native engine, FSD, boost, collision, and shield timing across all six haptic seat profiles so seats start and stop alongside your controller. Eliminates duplicate hyperspace exit pulses, trailing post-arrival seat rumble, and tick-0 fallback spikes while preserving stronger back-kick asymmetry during boost.
- **Fixes stuck SRV thruster vibration** — Gives vertical, pitch, and roll SRV thrusters independent expiration timers so repeated pitch/roll updates during surface driving or mining cannot hold an old vertical thrust loop alive. Also adds dedicated MEV Rhino mining rig feedback to seats.
- **Interactive tuning windows in the installer** — Adjust global game effects from the new searchable **Game effects** window without editing `nhoe.ini` manually, or click the gear icon beside any gamepad, flight stick, throttle, or seat to tune hardware profiles and individual physical motors per activity (**Ship**, **SRV**, **On foot**) with interactive motor diagrams, numeric entry, test pulses, and an **ALL** checkbox.
- **Color-coded seat zones** — **Yellow** marks the seat pan and **cyan** marks the back. Single-shaker pan-only setups (ButtKicker / Dayton) default incoming on-foot hits to **0%**, and raising the slider routes them to the pan.
- **Linux multi-device parity** — Linux/Proton now shares the Windows **Controller → Multiple devices (experimental)** configuration UI, simultaneous controller output alongside a haptic seat, per-motor tuning, and runtime log links.
- **Flight dynamics & diagnostics** — Adds adjustable `[Space] FlightDynamics` feedback for acceleration, gravity transitions, and engine shake, plus dedicated `feedback-timing.log` timing and expiration diagnostics under detailed device logging.
- **Reliability fixes across Windows, Linux, VR, and macOS** — Fixes Pause/unpause transitions, loop stop-fade clipping, SCO and Manifest Scanner watchdog edge cases, disconnected slot-1 audio guards, 2-motor `MainMotors=0` mute handling, Linux HF8 serial writes and relay stall stops, GameInput FFB live parameter retries, OpenXR/SteamVR/Meta VR lifecycle edge cases, and macOS Core Haptics recovery backoff.

### Upgrading from 0.19.0

1. Close Elite Dangerous and the Frontier launcher.
2. In the 0.19.0 portable installer, choose **Check GitHub for updates**, or download the [Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.1/EDUP-NHOE-Installer-0.19.1-win64.exe) or [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.1/EDUP-NHOE-Installer-0.19.1-x86_64.AppImage).
3. In **Installation**, click **Update mod** and confirm that both the installer and game files report **0.19.1**. Existing `nhoe.ini` settings and proxy chains are preserved.
4. Open **Game effects** or click the gear icon beside your controller or seat to customize global or per-motor strengths.

### Validation notes

All synthetic Windows, Linux, VR, installer, packaging, mutation, and multi-device timing-parity checks passed in automated testing. Physical motor feel across haptic seats, flight sticks, `FlightDynamics`, and the macOS companion still welcomes live in-game hardware feedback.
