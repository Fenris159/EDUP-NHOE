## EDUP-NHOE 0.13.0-preview.3

- Add a **Controller** tab in the desktop installer to list, vibrate-test, and save a specific physical gamepad (`[Controller] DeviceId`) on Windows and Linux/Proton, plus an in-app Linux setup guide for Xbox Elite Series 2 Bluetooth HID permissions and Steam Input paddles.
- Explain the Linux **SteamVR companion** and per-user **OpenXR haptics** options directly in the desktop installer UI.
- Guard SteamVR auto-launch and the SteamVR companion against OpenComposite and other non-SteamVR OpenVR runtimes on Windows and Linux without probing `VR_IsHmdPresent`.
- Fix runtime haptics edge cases: silence Wwise slot 1 on focus loss, keep an unavailable saved controller quiet, handle low 0–100 RTPC percentages accurately, and isolate NPC or failed stop events.
- Fix startup/shutdown races and lock-ordering hazards across the core runtime, Linux controller relay, macOS companion, OpenXR layer, and Meta VR adapter.
- Harden the desktop installer and Linux packaging: drain background jobs on exit, cache per-frame filesystem checks, run Linux file pickers asynchronously, fix Windows DPI rescaling and VDF quoted keys, pin the AppImage runtime to an immutable release, and fix AUR version sorting and license metadata.
- Rewrite the repository README and tighten all installation, testing, and technical guides.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset and macOS four-motor playback still need hardware confirmation.
