## EDUP-NHOE 0.19.6

**Tune vibration while you play.** Save a change, switch back to Elite and feel the result without restarting the game. This release also updates the installer alongside the mod and improves Steam Controller detection.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.6/EDUP-NHOE-Installer-0.19.6-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.6/EDUP-NHOE-Installer-0.19.6-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.6/edup-nhoe-installer_0.19.6_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.6/EDUP-NHOE-Installer-0.19.6-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.6/EDUP-NHOE-Installer-0.19.6-aur.tar.gz)

### Updating from an older installer

Close Elite and its launcher. **Download and run or install the 0.19.6 installer once**, then choose **Installation → Update mod** if offered. Older installers could update the game files while leaving their own version behind. Check the version at the top of the installer.

From 0.19.6 onward, the installer checks GitHub on launch. Click **Update available** at the bottom right to review both versions. Confirm once to update whichever components are behind. The installer reopens automatically when it updates itself. Saved tuning is preserved.

Windows, AppImage and portable Linux copies need a writable location. Debian and Ubuntu use APT. Arch builds the release recipe with makepkg and installs it with pacman. System packages require a desktop authorization prompt.

### Live tuning on Windows and Linux/Proton

- Use **Game effects → Apply** for global changes. Open the gear beside a device to adjust its motor levels.
- Drag an individual motor slider and release it to sample the new strength for **1.5 seconds** before saving. During play, only active outputs can respond. Seat samples respect overall strength.
- Use **Save selection** for the multi-device mix. For seats and audio shakers, choose **Apply** in the tuning window, then **Save outputs**.
- Close Elite and its launcher before changing devices, rewiring channels or installing files.

### Steam Controller and Steam Frame

- Windows now checks the individual grip and trackpad reports even when the device advertises a larger output buffer. Windows and Linux logs include more detail about which reports were found and why an interface was skipped.
- If rumble works in Elite but the installer shows no controller, open **Controller → Refresh** while playing. Steam Input slots visible inside Elite appear separately, with the selected slot marked. These entries are informational. Leave **Automatic** selected to follow slot 0 alongside SteamVR.
- We replayed 120 recorded feedback levels in simulation. Gamepad and VR output matched across all samples, including 10 stops. Native hardware feedback is welcome. If detection still fails, share **installer-devices.log** and **controller-routing.log** with your connection type in a [hardware report](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose).
