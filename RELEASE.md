## EDUP-NHOE 0.18.5

### Upgrading from 0.18.4 or earlier

**Download the 0.18.5 installer once, even if your old installer says the mod is current.** Earlier installers could update the game files while keeping an older controller detector and vibration test.

1. Close Elite and open the new [Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.18.5/EDUP-NHOE-Installer-0.18.5-win64.exe) or [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.18.5/EDUP-NHOE-Installer-0.18.5-x86_64.AppImage). On Linux, you can also use the portable tarball or update through your package manager.
2. Check that the installer shows **0.18.5**. Under **Installation**, confirm your game folder and choose **Update mod** if the game files are older. No uninstall is needed.

For future releases, choose **Check GitHub for updates**. Writable portable Windows installers, Linux AppImages and extracted Linux tarballs can now verify the download, replace themselves and restart. Save pending changes first. After restart, use **Update mod** to update the game files.

### Better controller diagnostics

Windows and Linux device logs now show the running installer version, installed mod version and selected package version separately. Linux adds **Open device logs** and rotating scan and vibration test logs. Both platforms keep one previous 256 KiB log and clear inactive installer logs after 30 days.

If your [Turtle Beach VelocityOne](https://github.com/Fenris159/EDUP-NHOE/blob/main/docs/TURTLE-BEACH.md) is missing or silent, enable **Detailed device logging (24 hours)** on Windows, refresh and try **Test vibration**. Choose **Open device logs** and share `installer-devices.log` with your model and firmware version. The log now includes the USB report fields used to recognize the motors.

### Haptics fixes

- **Windows multi-device mode** sends gamepad, flight stick and force feedback effects from the same mix. A saved GameInput device can reconnect after a USB port change when there is one clear match. Ambiguous matches stay quiet.
- **Activity switching** continues to follow Elite’s Wwise events when supplemental effects are disabled, without processing unrelated on-foot effects.
- **Linux Xbox Bluetooth** sends stop commands promptly after short pulses and uses GLib to validate supported controllers.
- **Windows VR** stops waiting for a reply when the local connection is refused before Elite starts.
