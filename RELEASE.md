## EDUP-NHOE 0.18.1

### WINCTRL Orion2 ViperAce on Windows

- **ViperAce Throttle Grip Metal 2.0** gets its own experimental vibration profile. The mod checks the component attached to the base and uses the grip name only when the base provides no component information. A generic Orion2 name alone won’t select this profile.
- **ViperAce EX stick** is the new name in the installer for the existing WINWING Orion2 F-16 profile. Your selection and tuning carry over. Stick vibration requires the **Shaker Kit**.

Disable vibration in SimAppPro, then open **Controller → Refresh** in the installer. Select the throttle, choose **Test vibration**, then **Save selection**. To use both devices, select the WINWING / WINCTRL group or add each one under **Multiple devices**.

The throttle has one grip motor. It receives the strongest weighted signal from low frequency (80%), high frequency (100%) and the two triggers (70% each). Adjust `GripGain`, channel weights, limits and smoothing under `[WinwingViperAceThrottle2]` in `nhoe.ini` without changing the stick.

### Easier troubleshooting

- In **Controller**, choose **Refresh** and then **Open device logs**. For detection or test issues, share `installer-devices.log`. For in-game problems, include `controller-routing.log` from the newest session folder. Include each log’s `.1` file if present.
- The logs show USB vendor and product IDs, how the grip was identified, connection changes, duplicate outputs and separate GameInput and DirectInput force feedback errors. They don’t record button or axis values.
- Each device log keeps one previous file, up to 256 KiB per file. A refresh removes installer logs untouched for 30 days. The game retains four previous inactive sessions.

[Feedback is welcome](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) to fine-tune the profiles. Include your base, grip, firmware, connection type and which motor you felt during the test.
