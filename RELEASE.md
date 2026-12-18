## EDUP-NHOE 0.18.3

### Troubleshoot missing controllers and vibration on Windows

Open **Controller** in the Windows installer and check **Detailed device logging (24 hours)**. The installer immediately scans again. You can do this even if your stick is missing from the list, without installing the mod or launching Elite.

The log shows which HID check failed, the report sizes and IDs exposed by each detected controller collection, and what the selected hardware profile expects. It also records GameInput motor support, XInput slots, ambiguous outputs and DirectInput force feedback device counts.

### What to send

- **Missing device** — Choose **Open device logs** and send `installer-devices.log` with your controller model, firmware version and connection type. If you reconnect the controller, choose **Refresh** before sending the log.
- **Missing vibration in Elite** — Close Elite, update the mod to 0.18.3, enable detailed logging and relaunch the game. Reproduce the issue, then send `controller-routing.log` and `restoration-status.json` from the newest session folder.

Detailed logging is off by default. Uncheck it to stop new captures or let it expire after 24 hours. The extra scan reads device capabilities without recording button presses or axis positions. Device logs still rotate at 256 KiB with one previous copy.

This release improves diagnosis. It leaves vibration profiles and motor output unchanged.
