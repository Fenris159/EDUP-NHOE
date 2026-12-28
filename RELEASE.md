## EDUP-NHOE 0.21.3

**Using an installer older than 0.19.6? Download the new installer manually once.** Earlier clients can update the mod while leaving the installer itself behind. Close Elite and the Frontier launcher, open the new installer and choose **Installation → Update mod**. With 0.19.6 or later, use **Update available**. Update both parts before saving new device profiles.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-Installer-0.21.3-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-Installer-0.21.3-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/edup-nhoe-installer_0.21.3_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-Installer-0.21.3-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-Installer-0.21.3-aur.tar.gz)

Manual installs for [Windows](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-0.21.3-windows-x64.zip), [Linux/Proton](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-0.21.3-linux-proton-x64.zip) and [macOS/CrossOver](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.3/EDUP-NHOE-0.21.3-macos-crossover-x64.zip) include platform instructions. Mac support covers gamepads.

### Bluetooth rumble keeps up on Linux

Long strafes, atmospheric flight and sustained gunfire could leave a Bluetooth controller vibrating well after you let go. NHOE sent updates faster than the controller could take them, and the leftovers kept playing. In one 24-second strafe, an Xbox Elite Series 2 fell more than three seconds behind.

- **Rumble follows the game.** NHOE sends the newest level at a pace the connection can sustain. Starts, stops and hits go first.
- **All Bluetooth gamepads are covered**, including Xbox, PlayStation and Switch controllers and the 2026 Steam Controller. USB output, and Xbox and other gamepads on Windows, work as before.

### 2026 Steam Controller

- **Faint trackpad cues** should now be felt on Windows and Linux. The controller's firmware played pulses below about 17% strength as silence. Levels under 3% stay silent.
- **Grips and trackpads over Bluetooth on Linux** share the connection, so holding both triggers no longer delays grip rumble.

### After you update

**Coming from 0.21.1 or earlier?** Your settings move into the latest `nhoe.ini`, and Xbox Bluetooth controllers on Linux may need **Enable trigger motors** once. See the [0.21.2 notes](https://github.com/Fenris159/EDUP-NHOE/releases/tag/v0.21.2) for both.

See the [changelog](https://github.com/Fenris159/EDUP-NHOE/blob/v0.21.3/CHANGELOG.md) for every change.

We measured the delay on an Elite Series 2 during play and checked the fix in simulation. The new Linux build has also run in live play on that controller. We have not tried other Bluetooth gamepads or a physical 2026 Steam Controller. [Tell us how yours behaves](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose), including the controller model and connection.
