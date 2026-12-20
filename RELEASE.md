## EDUP-NHOE 0.19.2

**The 2026 Steam Controller gets native haptics on Windows and Linux/Proton. WINWING URSA MINOR sticks gain Linux support and improved Windows detection.**

### Steam Controller (2026)

1. Connect the controller to the PC running Elite via USB, Bluetooth, the wireless puck or a built-in receiver. In **Controller**, click **Refresh**.
2. Choose **Native HID** for grip rumble. Where available, **HID + trackpads** sends trigger cues to the left and right trackpads. Pick one profile per controller.
3. Click **Test vibration**. Use the gear button to tune each output for **Ship**, **SRV** and **On foot**. You can also include the controller in **Multiple devices (experimental)**.
4. Click **Save selection** before launching Elite.

On Windows, the single-device profile forwards short pulses as they arrive. Wireless receiver checks run during discovery and sustained idle so they stay out of active rumble.

If the controller is paired to Steam Frame and the PC only sees a virtual gamepad, try **Automatic**. The native profiles require direct access to the controller. Linux users need permission to access the corresponding hidraw device.

### Flight sticks and installer

- **WINWING / WINCTRL** — Linux/Proton now supports left and right URSA MINOR 32, Fighter and Space sticks, including vibration tests, grip tuning and simultaneous output with gamepads.
- **Windows detection** — Fixes a [reported URSA MINOR detection problem](https://github.com/Fenris159/EDUP-NHOE/issues/9). Compatible WINWING and PXN devices can now use the output report advertised by Windows even when its report initializer disagrees. Device and report checks still apply.
- **Test with the launcher open** — You can test controller and seat vibration while EDLaunch or MinEdLauncher is running. Close Elite and the VR helper first. Close the launcher too before changing game files.
- **Version checks** — The installer queues new hardware selections until the installed mod supports them, including in mixed setups.

### Updating from 0.19.1

Close Elite and the launcher. Choose **Check GitHub for updates** or download the [Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.2/EDUP-NHOE-Installer-0.19.2-win64.exe) or [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.2/EDUP-NHOE-Installer-0.19.2-x86_64.AppImage). Choose **Installation → Update mod** and confirm both versions read **0.19.2**. Existing settings and proxy chains are preserved.

The new profiles are experimental. We simulated device output and welcome feedback on physical motor strength and timing. For troubleshooting, enable **Controller → Detailed device logging (24 hours)**, reproduce the issue and share `installer-devices.log` for detection or `controller-routing.log` for in-game output. Include your connection type and selected profile.
