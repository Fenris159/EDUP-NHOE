# Thrustmaster flight stick vibration on Windows

> **The T.Flight HOTAS NEO and NEO X require an experimental Windows build of NHOE.** The standard 0.17.1 release does not include this option. Physical vibration on both variants still needs confirmation.

The two NEO versions share one profile for a single grip motor. NHOE sends live vibration effects from Elite Dangerous through the installed Thrustmaster software. You can keep your existing flight bindings. No journal reader is required.

For a Top Gun Fox 2 Pro Shock or an older force feedback stick, skip to [DirectInput sticks](#directinput-sticks).

## Put the HOTAS NEO in PC mode

Close Elite Dangerous. Install the **TFHT** Windows driver from the support page for your model, then connect one NEO by USB. The experimental build targets package `2026_TFHT_3`. The two versions have different mode controls.

- **[NEO for PlayStation and PC](https://support.thrustmaster.com/en/product/t-flight-hotas-neo-p-en/)** — Hold **MODE** for three seconds until the light above the PlayStation button flashes. Press **MODE** until that light turns green. Wait five seconds for it to stop flashing.
- **[NEO X for Xbox and PC](https://support.thrustmaster.com/en/product/t-flight-hotas-neo-x-en/)** — Hold **View** (the two overlapping rectangles) for five seconds. When the light above the Xbox button flashes, move the point-of-view hat left or right until the light turns green. The light beside the USB-C port should be off. Press **View** again to confirm.

Check for a **steady green light**. Legacy mode disables vibration. Press **Win + R**, enter `joy.cpl`, select the stick and open **Properties**. Run Thrustmaster's **Test Vibration**. If the grip stays quiet, check the driver and mode before continuing. Close the properties window and control panel when done.

## Test and save in NHOE

1. Under **Installation**, choose the folder containing `EliteDangerous64.exe`.
2. Open **Controller**, click **Refresh** and choose **Thrustmaster T.Flight HOTAS NEO / NEO X - experimental SDK**. Automatic targets a gamepad.
3. Click **Test vibration**. Allow a few seconds for detection. Check that you feel one short pulse in the grip and that it stops. The software cannot confirm motor movement. If vibration continues, unplug the stick.
4. Click **Save selection**. For a first installation, complete the install under **Installation**. On an existing installation, saving updates `nhoe.ini` beside the game executable.
5. Launch Elite and give it focus. Restart Elite after changing the selected controller. To return to your gamepad, save **Automatic**.

## Tune the NEO grip

Edit the following section of `nhoe.ini`. The installer adds missing sections when it updates. After a manual ZIP update that kept an older file, add the section once. NHOE reloads these values during play. The installer uses a fixed pulse, so check adjustments in Elite.

```ini
[ThrustmasterHotasNeo]
Enabled=1
GripGain=100
LowToGrip=80
HighToGrip=100
LeftTriggerToGrip=70
RightTriggerToGrip=70
GripMinimum=0
GripMaximum=100
GripSmoothingMs=10
```

- For gentler effects, try `GripGain=60`. Gain ranges from 0 to 200 percent. Set `Enabled=0` to mute the profile.
- The four `ToGrip` settings weight each input from 0 to 100 percent. The strongest weighted input drives the motor. Lower `LowToGrip` to soften sustained rumble while keeping sharp effects.
- `GripMinimum` sets a floor for nonzero effects and `GripMaximum` caps the output. Both use percentages from 0 to 100. Keep the minimum below the maximum.
- Raise `GripSmoothingMs` for a gentler change in strength. Use 0 for immediate response or up to 500 milliseconds.

## If the NEO stays quiet

- **Missing from the list** — Check the green light and driver, disconnect any second NEO or NEO X, then click **Refresh**. Both versions share a device ID, so NHOE requires a single matching stick.
- **Only Thrustmaster's test works** — Close the control panel, reconnect the stick and repeat the installer test. If it still fails, report the exact model, driver version and installer message.
- **Only the game is quiet** — Check that `[Controller]` contains `DeviceId=thrustmaster-hotas-neo` and the grip profile has `Enabled=1`. While Elite has focus, look for `thrustmaster-sdk` in the latest session's `controller-routing.log` under `%TEMP%\EDRumbleRestoration`. This indicates an open session. Include the [diagnostic files](TESTING.md) when reporting a problem.

## DirectInput sticks

For the [Top Gun Fox 2 Pro Shock](https://support.thrustmaster.com/en/product/topgunfox2proshock-en/), install the driver for your Windows version. Older [Top Gun Afterburner Force Feedback](https://support.thrustmaster.com/en/product/topgunafterburnerffb-en/) and [Force Feedback Joystick](https://support.thrustmaster.com/en/product/ffbjoystick-en/) models depend on a compatible Windows driver that exposes force feedback.

Secure the stick and allow room for it to move. In **Controller**, select the entry ending in **(DirectInput FFB)**, click **Test vibration** and save the selection if it responds. Keep Elite's desktop window focused. Use `Strength` under `[ForceFeedback]` to tune intensity. The default is 30 percent.

The NEO profile only targets the NEO and NEO X. A shared driver download does not establish vibration support for other sticks such as the T.16000M or T.Flight HOTAS X.
