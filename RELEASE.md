## EDUP-NHOE 0.21.0

**Using an installer older than 0.19.6? Download the new installer manually once.** Earlier clients can update the mod while leaving the installer itself behind. Close Elite and the Frontier launcher, open the new installer and choose **Installation → Update mod**. With 0.19.6 or later, use **Update available**. Update both parts before saving new device profiles.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-Installer-0.21.0-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-Installer-0.21.0-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/edup-nhoe-installer_0.21.0_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-Installer-0.21.0-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-Installer-0.21.0-aur.tar.gz)

Manual installs for [Windows](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-0.21.0-windows-x64.zip), [Linux/Proton](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-0.21.0-linux-proton-x64.zip) and [macOS/CrossOver](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.0/EDUP-NHOE-0.21.0-macos-crossover-x64.zip) include platform instructions. Mac support covers gamepads.

### One rig, different jobs

Keep engine rumble in the throttle, feel weapon recoil in the stick and use the gamepad on foot. Under **Controller → Multiple devices**, select each device and open its gear. Pick a motor and expand **Ship**, **SRV** or **On foot**. Adjust the activity, an effect group or a single effect. **ALL** edits the current activity across motors. Other activities keep their own settings.

- Start with **Game effects** for shared settings. Use **+** to override an individual effect and **x** to return to the inherited value. Save changes during play. Close Elite to change devices or routing.
- Tune each VR hand and its trigger level with the gear beside **Enable VR haptics**. The switch mutes both hands immediately without changing the rest of your rig. Trigger separation depends on the runtime and controller.
- The installer remembers device names so you can identify saved controllers while they are offline.
- Older motor levels carry over when you save a device mix. Applying a routing preset resets motor activity strengths and keeps individual effect settings.
- Short shots and impacts can still reach filtered motors and seats during sustained engine rumble. Linux seat profiles retain effect overrides when the companion starts.

### More flight controls

- Added experimental WINCTRL URSA MINOR Combat Throttle Metal and Metal.EX profiles, plus Orion2 MFSSB ViperAce EX, StrikeAce E, CarrierAce grip and throttle options. Expanded Linux/Proton support for WINWING sticks and throttles.
- Added MOZA MTP, PXN NAVOS FX20 S and T, and Speedlink Phantom Hawk profiles. Linux also supports more Turtle Beach and PXN devices, plus selected driver-based rumble outputs.
- Added Windows force feedback profiles for WINCTRL Cyber Taurus, Brunner and FFBeast. The combined strength limit starts at 10% for recognized bases.

### Starting levels

- Stick grips emphasize recoil. Throttles favor engine rumble. URSA MINOR sticks retain a lighter cue from the opposite trigger.
- New multi-zone seats and shakers emphasize movement in the pan and recoil in the backrest. New audio outputs start with **Flight tones**. Existing profiles can apply **Seat defaults** or **Flight tones** manually.
- Incoming cargo manifest scans are silent by default. A saved `[Space]` → `ManifestScanner` value still applies. Set it to `0` to silence scans on an existing profile. Your own exploration scanners keep their settings.

See the [hardware and setup guide](https://github.com/Fenris159/EDUP-NHOE/blob/v0.21.0/README.md#flight-controls) for platform requirements. The Flightdeck throttle requires driver-provided rumble on Linux. Independent detent control remains unavailable. New profiles were checked in simulation. [Hardware feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) on motor placement, strength and timing is welcome.
