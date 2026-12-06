## EDUP-NHOE 0.13.0-preview.4

- **Fix Windows saved-controller silence under Steam Input:** If you saved a physical controller in the installer and Steam Input hides it from Elite Dangerous—leaving only Valve's Steam Virtual Gamepad (`28de:11ff`) on XInput slot 0—the runtime now routes vibration to that virtual gamepad automatically (logged as `reason=saved-controller-steam-virtual` in `controller-routing.log`). Multi-controller setups and exact saved hardware matches keep strict device isolation.
- **Test vibration in Automatic mode:** You can now click **Test vibration** in the installer's **Controller** tab without switching away from **Automatic (primary gamepad)**, alongside a clearer note explaining when to stay on Automatic versus saving a specific controller.
- **Upgrade support:** The installer recognizes unchanged VR support files from manual `0.13.0-preview.3` installs.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset and macOS four-motor playback still need hardware confirmation.
