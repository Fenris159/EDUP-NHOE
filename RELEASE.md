## EDUP-NHOE 0.18.0

### Fly with a stick, walk with a gamepad

The Windows installer can now send haptics to several devices at once. Keep vibration on your stick and throttle in the cockpit, then switch to a gamepad when you disembark. Landing alone keeps the ship controls active. You can also keep all selected devices active throughout the game.

1. Close Elite, select the game folder and open **Controller**.
2. Choose **Multiple devices**, select your outputs and use **Test** on each row. Confirm that each pulse reaches the expected device and stops.
3. In **By activity**, choose **Flight / walking** for flight controls in the ship and a gamepad in the SRV and on foot. Choose **All activities** for simultaneous output, or set each level yourself. Zero mutes that activity.
4. Use **By effect** to adjust movement, weapons, impacts and other added effects per device. **Native** adjusts Frontier’s combined vibration. The existing global native category controls still apply.
5. Choose **Save selection**, complete installation or update if prompted, then launch Elite.

Activity switching is experimental. It uses Elite’s game events without reading the Journal, buttons or axes. Until Elite reports the current activity, each device uses its lowest activity level. If a split setup stays quiet, try **All activities** first.

### Windows flight controls with experimental profiles

We expect the following models to work with 0.18.0. Choose your model in **Controller**. **Automatic** selects a gamepad.

- **Turtle Beach** adds USB vibration profiles for the VelocityOne Flightstick, Flightstick II, Flightstick II Xbox and Flightdeck Stick. The original stick and Flightdeck Stick have separate base and grip levels. [PC mode and setup](https://github.com/Fenris159/EDUP-NHOE/blob/main/docs/TURTLE-BEACH.md)
- **Thrustmaster** adds grip vibration for the T.Flight HOTAS NEO and NEO X through the installed Windows TFHT driver. [Driver and mode instructions](https://github.com/Fenris159/EDUP-NHOE/blob/main/docs/THRUSTMASTER.md)
- **WINWING** adds selected URSA MINOR 32, Fighter and Space grips, 32 metal throttles, the Orion 2 F-16 grip and F-15EX throttle. Test them individually or select the WINWING group. Disable SimAppPro vibration first.
- **PXN** adds profiles for the 2113, 2113 Pro, 2119 Pro and F16. Turn on the physical vibration switch if fitted.
- **MOZA AB6, AB9 and VPforce Rhino** get dedicated force feedback profiles with a default 10% combined strength limit and optional frequency overrides. These bases use the existing force feedback paths.

Adjust individual motor gains, channel weights, minimums, maximums and smoothing in the model’s section of `nhoe.ini`. Available controls depend on the hardware. Vibration and force feedback are separate capabilities.

### Installer and upgrades

- Windows and Linux installers now show the selected game, package, controller and OpenXR settings together. Smaller windows stack the controls. Launch setup explains when OpenXR registration is needed, and Guides groups platform help, device setup and troubleshooting.
- Existing single-device selections and Automatic remain available. New flight stick and multi-device choices can be queued until the matching update is installed. Saved devices stay in the list while offline.
- Multi-device mode supports up to 16 selections, including one GameInput and one DirectInput force feedback device. It replaces the separate force feedback mirror. DirectInput requires desktop focus. Identical sticks that cannot be distinguished are skipped.
- The new flight control and multi-device picker is Windows-only. Linux/Proton and macOS/CrossOver retain their existing output paths.

**Help fine-tune the profiles.** [Share feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) about motor strength, timing or switching between ship, SRV and on-foot play. Include your model, connection, driver version, Steam Input setting and which motors you felt. A specific example, such as a grip that feels too strong during takeoff, helps us tune the right effect.
