## EDUP-NHOE 0.19.4

**Run bass shakers, a haptic seat and your controls together.** On Windows and Linux/Proton you can feel a jump through your seat, keep recoil in your flight stick and switch to a gamepad when you disembark. Elite’s Wwise events drive the switch. Your bindings stay the same.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.4/EDUP-NHOE-Installer-0.19.4-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.4/EDUP-NHOE-Installer-0.19.4-x86_64.AppImage) · [Device coverage and setup](https://github.com/Fenris159/EDUP-NHOE/blob/v0.19.4/README.md#supported-devices)

### What’s new since 0.19.2

- **Audio shakers** has its own installer tab. Add up to eight outputs across **Haptic seats** and **Audio shakers**, alongside your controllers. Each output has its own mute, overall strength and Ship, SRV and On foot levels.
- **Channel routing** supports mono through 7.1, with presets for single shakers, stereo pairs, seat and back, four corners, surround and LFE only. Choose the effects and strength for each channel. **Identify channels** pulses assigned channels in order at up to 5% strength. Click **Stop** to end the sequence.
- **Eleven effects** have independent strength and frequency controls from 25 to 80 Hz. Separate engine rumble, boost and FSD travel, or give shield hits a different tone from hull collisions. Try **Flight tones** for a two-second FSD pitch sweep.
- **Hardware setup** suggests profiles for recognizable ButtKicker and SRS device names. ShakeKit uses the front and rear or side pairs. U-Shake6 adds center and subwoofer. The installer warns when the selected layout lacks the channels a profile needs.
- Use **Controller → VR levels** to tune the active SteamVR, Meta or OpenXR output by activity. Until Elite reports your activity, VR uses the lowest of the three levels.

### Using the same sound card for game audio and shakers

Start with the amplifier low. In **Audio shakers**, select **+ Add output**, enable **Allow shared playback**, then choose your sound card. Shared channels start off. If your shakers share a subwoofer line, apply **Subwoofer / LFE only** and test before saving. Set **On foot** to 0% to stop added shaker effects while walking. Normal game bass still reaches everything wired to that line.

### Compatibility and fixes

- Windows accepts shared-mode float audio and 16-, 24- and 32-bit integer PCM. Linux uses PulseAudio or PipeWire with `pipewire-pulse`. Missing audio libraries and unavailable services now have separate setup messages.
- The Freyja diagram shows the correct left and right motors. Opening older profiles no longer flags changes by itself. Each Linux output tracks its connection and retries separately.
- **Controller → Detailed device logging (24 hours)** records audio device names, channel layouts, rates, formats and rejection reasons after **Refresh outputs**. Use **Open device logs** to find `installer-devices.log`.

### Updating

Close Elite and its launcher. Update the installer, then select **Installation → Update mod**. Existing profiles are preserved. If you tried an earlier ShakeKit or U-Shake6 layout, apply the matching preset and choose **Save outputs** to adopt the updated mapping.

The new seat and audio features cover Windows and Linux/Proton. macOS/CrossOver retains gamepad support. We verified routing with virtual audio devices on Linux and with the Windows build under Wine. [Hardware feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) is welcome, especially for channel placement and timing.
