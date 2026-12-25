## EDUP-NHOE 0.21.2

**Using an installer older than 0.19.6? Download the new installer manually once.** Earlier clients can update the mod while leaving the installer itself behind. Close Elite and the Frontier launcher, open the new installer and choose **Installation → Update mod**. With 0.19.6 or later, use **Update available**. Update both parts before saving new device profiles.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-Installer-0.21.2-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-Installer-0.21.2-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/edup-nhoe-installer_0.21.2_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-Installer-0.21.2-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-Installer-0.21.2-aur.tar.gz)

Manual installs for [Windows](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-0.21.2-windows-x64.zip), [Linux/Proton](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-0.21.2-linux-proton-x64.zip) and [macOS/CrossOver](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.2/EDUP-NHOE-0.21.2-macos-crossover-x64.zip) include platform instructions. Mac support covers gamepads.

### After you update

- **Your settings move with you.** The installer now carries your settings into the latest `nhoe.ini` and saves the old file in `nhoe-backups`. If **Update settings file** appears after this update, choose it once.
- **Xbox controller over Bluetooth on Linux?** Connect it and choose **Enable trigger motors** if the installer offers it. The Debian and Arch packages set this up for you. You can delete `/etc/udev/rules.d/71-ed-gameinput-hidraw.rules` if you added it from the earlier guide.

### Outputs stay together

- **Sustained weapon fire** no longer drops out on sticks, seats and force feedback while the controller keeps vibrating.
- **HF8, JetPad and Freyja seats** respond as soon as an effect arrives.
- **Audio shakers on Linux** no longer go silent with PipeWire or drop out for a few milliseconds at a time.

### Devices and mixes

- **Xbox trigger motors on Linux** return after a reconnect or a failed write. Series X|S and One S controllers are recognized as well as Elite Series 2.
- **WINWING throttles** keep running next to other WINWING devices and after a missed reply. PXN sticks are identified by name.
- **Device mixes** start with the levels you already saved for a controller. Unsaved edits stay in place while you change other settings.
- **Steam Input on Windows** no longer silences a saved controller in a mix when Steam replaces it with its virtual pad.

See the [changelog](https://github.com/Fenris159/EDUP-NHOE/blob/v0.21.2/CHANGELOG.md) for every change.

We checked these changes in simulation, not yet on physical devices. Reports on Xbox controllers, WINWING and PXN controls, seats and shakers are especially useful. [Tell us how yours behaves](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose).
