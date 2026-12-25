# Turtle Beach VelocityOne vibration on Windows

> **Use the Windows installer and mod version 0.18.4 or later** for improved VelocityOne detection. Experimental USB profiles first shipped in 0.18.0.

Use the **Controller** tab to send Elite Dangerous vibration directly to your stick over USB. Choose the **experimental USB** entry for your model. **Automatic** tests the primary gamepad. Your flight controls and axis bindings stay unchanged.

The pulse order below is what NHOE sends. Physical motor locations and strength still need confirmation on each model.

## Connect your stick

Close Elite Dangerous. Connect one stick of the model you want to test. If two identical sticks are connected, NHOE leaves that model unavailable because it cannot tell which one you want.

- **Original VelocityOne Flightstick** — Turn the configurator wheel until the display shows **Input Mode**. Press the right side of the wheel to select it. Turn to **PC**, press the right side again and check that the home screen shows **PC**. [Turtle Beach PC setup](https://support.turtlebeach.com/articles/en_US/Knowledge/VelocityOne-Flightstick-PC-Setup)
- **Flightstick II, Flightstick II Xbox or VelocityOne HOTAS** — For the HOTAS bundle, use the included Flightstick II. Hold the centre of **H1** for one second. Move HAT 1 up or down to **Input Mode** and right to select it. Choose **PC** and press right again. Move left to go back. [Flightstick II display controls](https://support.turtlebeach.com/articles/en_US/Knowledge/velocityone-flightstick-ii-flight-management-display)
- **Flightdeck Stick** — Connect the stick and throttle to separate USB ports. In Flight Hangar, select the **stick** and open **Hardware Settings → Haptics**. Check **Deflection Haptics**, set intensity above zero and sync the configuration to the stick. [Flightdeck settings and sync instructions](https://support.turtlebeach.com/articles/en_US/Knowledge/VelocityOne-Flightdeck-Customize-Controls-With-VelocityOne-Hangar-App)

NHOE drives the stick only. It leaves the Flightdeck throttle and Dual Throttle settings alone.

## Keep Flight Hangar from sending competing effects

For the first test, exit Flight Hangar after saving any device settings. NHOE uses the game's live haptic signals and does not need Flight Hangar, the Elite journal or `Status.json` for vibration.

If you keep Flight Hangar open, turn off **Auto Activate on Game Start** and decline the prompt to activate Elite Dangerous. Disconnect any already active Elite integration. Flight Hangar's own Elite connector reads the journal and `Status.json`. You can leave file permissions unchanged so other companion apps keep working.

## Test and save

1. In **Installation**, select the game folder containing `EliteDangerous64.exe`.
2. Open **Controller**, click **Refresh** and select **Turtle Beach VelocityOne** followed by your model and **experimental USB**.
3. Click **Test vibration**. Rest one hand on the base and the other on the grip. Check which pulses you feel and whether they stop.
4. Click **Save selection**. On a first install, return to **Installation** and install the mod to write the selection. On an existing install, saving updates the game folder's `nhoe.ini` immediately.
5. Launch Elite. Restart the game after changing the selected device. To switch back to your gamepad, select **Automatic** and save again.

| Installer model | Expected test | Tuning section in `nhoe.ini` |
| --- | --- | --- |
| Flightstick | Base, pause, grip | `[VelocityOneFlightstick]` |
| Flightstick II | One grip pulse | `[VelocityOneFlightstickII]` |
| Flightstick II Xbox in PC mode | One grip pulse | `[VelocityOneFlightstickIIXbox]` |
| Flightdeck Stick | Base, pause, grip | `[VelocityOneFlightdeckStick]` |

## Tune in-game vibration

Edit the matching section of `nhoe.ini` beside `EliteDangerous64.exe` and save. NHOE reloads these settings while Elite runs. The installer adds missing sections when it updates. After a manual ZIP update that kept an older file, add the section for your model using the defaults below. Leave the rest of your file intact. The installer uses fixed test pulses, so check tuning changes in the game.

| Setting | What to change |
| --- | --- |
| `Enabled` | Set to `0` to mute this profile or `1` to enable it. |
| `GripGain`, `BaseGain` | Overall intensity for each motor, from 0 to 200 percent. Start at 100. |
| `LowToGrip`, `HighToGrip`, `LeftTriggerToGrip`, `RightTriggerToGrip` | Set each channel's contribution from 0 to 100 percent. On two-motor models, use the matching `ToBase` settings for the base. The strongest weighted channel drives each motor. |
| `GripMinimum`, `GripMaximum` | Set the floor for nonzero effects and the upper limit, from 0 to 100 percent. Keep the minimum below the maximum. Two-motor profiles also have `BaseMinimum` and `BaseMaximum`. |
| `GripSmoothingMs`, `BaseSmoothingMs` | Use 0 for immediate response or up to 500 milliseconds for a gentler change in strength. |

For example, if the engine buzz masks weapon impacts on a Flightstick II, lower `LowToGrip` from `80` to `40` and leave `HighToGrip` at `100`.

<details>
<summary>VelocityOne Flightstick defaults</summary>

```ini
[VelocityOneFlightstick]
Enabled=1
BaseGain=100
GripGain=100
LowToBase=100
LowToGrip=10
HighToBase=10
HighToGrip=100
LeftTriggerToBase=30
LeftTriggerToGrip=70
RightTriggerToBase=30
RightTriggerToGrip=70
BaseMinimum=0
GripMinimum=0
BaseMaximum=100
GripMaximum=100
BaseSmoothingMs=20
GripSmoothingMs=5
```

</details>

<details>
<summary>VelocityOne Flightstick II defaults</summary>

```ini
[VelocityOneFlightstickII]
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

</details>

<details>
<summary>VelocityOne Flightstick II Xbox defaults</summary>

```ini
[VelocityOneFlightstickIIXbox]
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

</details>

<details>
<summary>VelocityOne Flightdeck Stick defaults</summary>

```ini
[VelocityOneFlightdeckStick]
Enabled=1
BaseGain=100
GripGain=100
LowToBase=100
LowToGrip=10
HighToBase=10
HighToGrip=100
LeftTriggerToBase=30
LeftTriggerToGrip=70
RightTriggerToBase=30
RightTriggerToGrip=70
BaseMinimum=0
GripMinimum=0
BaseMaximum=100
GripMaximum=100
BaseSmoothingMs=20
GripSmoothingMs=5
```

</details>

## Troubleshooting

- **The stick is missing or unavailable.** Check the USB connection and input mode, disconnect any second stick of the same model, exit Flight Hangar and click **Refresh**. A saved stick that is unavailable stays quiet.
- **The installer says it sent a pulse but you felt nothing.** Check the device's haptics setting and strength. A successful USB write cannot confirm physical vibration. If a motor keeps running after the test, unplug the stick.
- **The test works but Elite is quiet.** Confirm the selected game folder, save the selection, restart Elite and give the game focus. Check that the profile has `Enabled=1`. In the latest session under `%TEMP%\EDRumbleRestoration`, look for `"output":"velocityone-hid"` in `restoration-status.json` while the stick is active.
- **Only one motor responds or the order is reversed.** Report the exact model, firmware version, input mode and which part moved on each pulse. Include the installer's status message and the [diagnostic files](TESTING.md).
