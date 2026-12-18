## EDUP-NHOE 0.18.4

### Turtle Beach VelocityOne detection on Windows

If your VelocityOne Flightstick was missing from the installer and the log showed `output-id-failed`, try 0.18.4. Windows could list the correct vibration report but reject it during a separate initialization check. The installer and the mod now identify the motor report directly from the stick’s advertised USB capabilities.

The same fix covers the **Flightstick II**, **Flightstick II Xbox** in PC mode and **Flightdeck Stick**. Vibration strength, motor mapping and saved settings are unchanged.

### Try your stick

1. Close Elite and open the 0.18.4 Windows installer. Follow the [Turtle Beach setup guide](https://github.com/Fenris159/EDUP-NHOE/blob/main/docs/TURTLE-BEACH.md) for your model. On Flightdeck, enable **Deflection Haptics**, set intensity above zero and sync the stick in Flight Hangar.
2. Under **Controller**, click **Refresh**, choose your model’s **experimental USB** profile and click **Test vibration**. Update the mod in your game folder before relaunching Elite.
3. If the stick is missing or silent, enable **Detailed device logging (24 hours)** and retry. Choose **Open device logs** and share `installer-devices.log` with your model, firmware version and which pulses you felt. The log now distinguishes the IDs Windows can initialize from the output reports the stick advertises.

Thanks to the pilot who traced the original Flightstick detection failure. Feedback on these experimental profiles helps us fine-tune vibration across devices.
