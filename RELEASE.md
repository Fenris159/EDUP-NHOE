## EDUP-NHOE 0.21.1

**Using an installer older than 0.19.6? Download the new installer manually once.** Earlier clients can update the mod while leaving the installer itself behind. Close Elite and the Frontier launcher, open the new installer and choose **Installation → Update mod**. With 0.19.6 or later, use **Update available**. Update both parts before saving new device profiles.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-Installer-0.21.1-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-Installer-0.21.1-x86_64.AppImage) · [Debian / Ubuntu](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/edup-nhoe-installer_0.21.1_amd64.deb) · [Portable Linux](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-Installer-0.21.1-linux-x86_64.tar.gz) · [Arch recipe](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-Installer-0.21.1-aur.tar.gz)

Manual installs for [Windows](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-0.21.1-windows-x64.zip), [Linux/Proton](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-0.21.1-linux-proton-x64.zip) and [macOS/CrossOver](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.21.1/EDUP-NHOE-0.21.1-macos-crossover-x64.zip) include platform instructions. Mac support covers gamepads.

### Tune each shaker independently

On **Windows and Linux/Proton**, shakers on the same sound card can now use different frequencies, response curves and amplification. Each shaker needs its own playback channel for independent control. Shakers connected to the same signal still share a mix.

- **Bring out quieter effects.** Try Balanced for faint signals or boost one effect, such as engines or FSD travel. Minimum active strength helps weak signals start a shaker. Silence stays silent and the 60% overall strength limit remains in place.
- **Keep your mix.** Activities, Frequencies and Advanced tuning work together. Pick a numbered channel or check **ALL** to change one setting across assigned channels. Existing profiles keep their shared settings until edited.
- **Preview before you fly.** Compare Full strength, Typical gameplay and Weak signal on one channel or through the usual routing. The percentage on Play is simulated input before tuning. Save first when Elite is running.
- **Get help offline.** Open **Audio shakers → Audio shaker guide** for wiring, shared subwoofer setup and troubleshooting. The guide is also available from the tuning window and Guides tab.

Update both the installer and the mod before saving per-channel profiles. See the [shaker setup instructions](https://github.com/Fenris159/EDUP-NHOE/blob/v0.21.1/README.md#tune-and-preview-shaker-effects).

We checked channel isolation, frequency sweeps and preview levels in simulation, including a virtual 7.1 output. [Feedback from physical rigs](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) is welcome.
