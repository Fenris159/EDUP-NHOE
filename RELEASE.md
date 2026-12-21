## EDUP-NHOE 0.20.0

**Feel weapon recoil over engine rumble, follow the FSD from charge to arrival, and tune each shaker while you play.** This release improves how gamepads, flight controls, seats and shakers share short and overlapping effects.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-Installer-0.20.0-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-Installer-0.20.0-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/edup-nhoe-installer_0.20.0_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-Installer-0.20.0-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-Installer-0.20.0-aur.tar.gz)

### Updating

Close Elite and the Frontier launcher. In installer **0.19.6**, select **Update available** and confirm. If you have an older installer, download **0.20.0** above and choose **Installation → Update mod**. Update both the installer and the mod to use live meters, effect previews and the VR switch. Your saved tuning carries over.

Manual installs for [Windows](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-0.20.0-windows-x64.zip), [Linux/Proton](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-0.20.0-linux-proton-x64.zip) and [macOS/CrossOver](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.20.0/EDUP-NHOE-0.20.0-macos-crossover-x64.zip) include platform instructions. Mac support covers gamepads.

### In flight and on the ground

- Short shots and impacts can survive between device polls. Recoil comes through more clearly during sustained engine vibration, and simultaneous outputs share the same start and stop decisions.
- Added FSD charging and countdown feedback. Improved continuity through supercruise engagement, hyperspace entry, arrival and cancelled jumps.
- Improved boost, hull and shield impacts, SRV touchdown, suspension, turret fire and collision timing. Fixed cases where a native hit could produce a second pulse.
- Muting feedback now clears queued pulses so they cannot replay when you return. Two-motor XInput pads keep the intended recoil strength when a shot also drives a trigger.
- Seats and shakers now receive more fuel scooping, refuelling, neutron supercharging, SRV shield, cargo scoop and Scorpion boarding effects. On foot, optional landing thumps and brief damage pings stay separate from walking, weapons and tools.
- Improved weak effects on HF8 and JetPad, single-zone boost levels, Steam Controller refresh timing, Linux URSA MINOR output and delivery to VR and CrossOver controllers. Reduced audio buffering on Windows and Linux.

### Tune your rig on Windows and Linux/Proton

- Open **Frequencies** in shaker tuning to set strength and tone for 11 effects. Use **Play** to hear and feel each effect through its assigned channels. Save the output first when Elite is running.
- Check assigned effects and live output meters to see which seat or shaker is receiving a command. Look for **EDUP-NHOE shakers** in your audio mixer.
- Save tuning during play and watch for confirmation that Elite loaded it. Close Elite to change devices or channel routing.
- Under **Controller → VR levels**, turn off **Enable VR controller haptics** to mute NHOE on SteamVR, OpenXR and Meta while keeping your saved activity levels and other outputs.

### Compatibility and diagnostics

If the installer test worked but Elite stayed quiet with **EDUP Next** or another compatible XInput proxy, try your existing controller selection again. NHOE can now send its own rumble and stops directly to system XInput without requiring a particular proxy version or publisher. This change adds no new DirectInput gamepad profiles.

For missed or lingering effects, enable **Detailed device logging (24 hours)**, reproduce one action and share the relevant part of `feedback-timing.log` in a [hardware report](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose). Include `controller-routing.log` for detection issues.

**Testing** — 1,800 simulated scenarios covered 30 events, 20 timing offsets and three output configurations. The checks compared software commands against expected timing, including the shorter on-foot seat ping. Physical response varies by hardware. Feedback on VelocityOne, 8BitDo and multi-soundcard setups is especially welcome.
