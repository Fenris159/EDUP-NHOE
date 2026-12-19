## EDUP-NHOE 0.19.0

**Haptic seats are now available on Windows and Linux/Proton.** Add a seat alongside your existing gamepad, flight controls or VR controllers. The seat follows Elite’s game events, so music and dialogue stay out of the mix. Seat output is experimental and off by default.

### What you can feel

- **Ship** — Feel boost push into the seat back, weapon recoil, mining equipment, nearby seismic detonations, collisions and shield impacts.
- **SRV** — Feel wheel contact, landings, thrusters, turret fire and missile launches.
- **On foot** — Optionally feel a landing through the seat pan or a brief pulse in one randomly chosen back zone when you take a hit. Both options start off. Footsteps, handheld weapons, tools and trigger effects stay silent.

The new **Haptic seats** tab has eight effect sliders, overall strength, individual channel tests and assignments for seat pan, back, both or off. Audio shakers also have an adjustable tone. A single shaker combines the effects assigned to it.

### Experimental device profiles

| Device | Platform and connection |
| --- | --- |
| Next Level Racing HF8 / HF8 Pro | Windows and Linux. Connect via USB in PC mode with a solid light. Close other apps using the pad. Linux needs serial port access. |
| Razer Freyja | Windows only. Requires Razer Synapse and the matching Sensa provider installed with SimHub 9.13.13 in Program Files. Close SimHub before testing. |
| SRS ShakeKit / U-Shake6 | Windows and Linux. Configure a dedicated four-channel or 5.1 audio output to use all channels. |
| ButtKicker Gamer PLUS / PRO, Dayton BST-1 / TT25 and Aura shakers | Windows and Linux. Select the dedicated audio output connected to your shaker amplifier. |

For audio shakers, keep your normal speakers or headphones as the system default. The installer excludes the default audio output. Linux uses PulseAudio or PipeWire with PulseAudio compatibility.

### Getting started

1. Close Elite. In the 0.18.5 portable installer, choose **Check GitHub for updates**, or download the [Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.0/EDUP-NHOE-Installer-0.19.0-win64.exe) or [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.0/EDUP-NHOE-Installer-0.19.0-x86_64.AppImage).
2. In **Installation**, install or update the mod. Confirm that both the installer and the game files show **0.19.0**.
3. Open **Haptic seats**, choose your profile and output, then test each channel with the amplifier turned down. Assign each channel to the location where you feel the pulse.
4. Adjust **Effect strength**, choose **Save seat settings** and start Elite.

Hardware feedback is welcome for fine-tuning. Please include your seat model, operating system, connection, channel assignments and which effects felt weak, strong or misplaced. The Linux audio path was checked with a virtual six-channel output. Physical motor response and live gameplay feel remain unverified.
