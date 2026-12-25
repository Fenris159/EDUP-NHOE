# EDUP - NHOE desktop installer

The desktop installer deploys the same Windows and Linux/Proton archives provided for manual copying. The Windows EXE embeds its archive; Linux packages store theirs under `share/edup-nhoe`. Mac/CrossOver uses the manual ZIP.

## Game detection

The installer searches for Live Elite Dangerous (Odyssey and Live Horizons); Legacy 3.8 is unsupported. Pick a detected install or click **Browse** to select the folder holding `EliteDangerous64.exe`, a `Products` parent folder, or the launcher folder. If multiple Live products exist, choose one explicitly. The installer hashes `EliteDangerous64.exe` against the reference SHA-256 and notes when another Live build will rely on the runtime's dynamic compatibility check.

| Platform | Detected launcher metadata |
| --- | --- |
| Windows | Steam registry and library manifests, Epic launcher manifests, Frontier install paths, and uninstall entries |
| Linux | Native, Flatpak, and Snap Steam roots and library manifests; Heroic metadata; Lutris database and game files; Bottles Wine prefixes |

Steam library manifests cover secondary drives and Steam Deck SD cards and retain the Steam root and Proton prefix when available. The manual folder picker remains usable even when launcher metadata is stale or missing.

## Controller selection

Open the **Controller** tab to pick a specific gamepad for haptics:

- **Windows:** Lists vibration devices exposed by Microsoft GameInput.
- **Linux:** Lists gamepads via SDL2 and detects Xbox Bluetooth controllers with verified xpadneo descriptors and writable HID nodes.

Click **Test vibration** to confirm physical output (works directly in **Automatic** mode for a single/primary pad as well as on a selected pad), then **Save selection** to write `[Controller] DeviceId` into `nhoe.ini` (or queue it for first install). `DeviceId=auto` follows XInput slot 0 and is recommended for single-controller Windows setups and Steam Input; a saved device stays quiet when unavailable, except on Windows when Steam Input hides the saved physical pad and exposes only Valve's virtual gamepad (`28de:11ff`) on XInput slot 0.

On Linux, xpadneo blocks the raw HID node that Xbox Bluetooth trigger motors need. [`74-edup-nhoe-xbox.rules`](../packaging/linux/74-edup-nhoe-xbox.rules) grants the active desktop user write-only access when the controller connects, so Steam and SDL cannot read input through the node and keep using xpadneo's mapping. Switching to another desktop user while the controller stays connected can widen that access to read and write; reconnecting the controller restores it. The `.deb` and Arch packages install the rule. The AppImage and portable tarball request permission through `pkexec` during **Install** when a supported controller is connected and blocked, and offer **Enable trigger motors** otherwise. Declining keeps the mod installed with grip vibration. An in-app guide covers the manual rule and Steam Input paddle bindings.

## Install, update, and repair

The installer opens its bundled archive offline. Click **Check GitHub for updates** to look for newer compatible releases (including previews by default). Downloads run over HTTPS, verify the archive against its companion SHA-256, check every file against `manifest.json`, and cache verified archives locally. Click **Select ZIP** to verify and deploy a local archive instead.

Every write requires Elite Dangerous and the Frontier launcher to be closed:

- Files stage beside the game, journal the transaction, and record owned paths.
- **Recover interrupted install** rolls back a partial deployment.
- **Verify files** detects missing or altered mod files, and **Repair** restores them from the matching revision.
- The top of each packaged `nhoe.ini` names its release. When the package is newer than your file, install, update and repair write the new file with your settings in it:
  - Your values, controller, seat and device sections carry over. New options and guidance come with the new file. Comments you added stay in the backup.
  - Effects that were off stay off, including sections your older file never mentioned. The new file lists them so you can turn them on.
  - Values you never changed follow new defaults from the second update onward. The first update from 0.21.1 or earlier, or after an uninstall, keeps every value because the installer has no record of the older defaults.
- Updates that rewrite the file and **Reset nhoe.ini to default settings** (`--reset-config`) save the previous file in `nhoe-backups`, named after its release. Existing backups are never overwritten, and uninstall leaves them in place.
- `nhoe.ini` otherwise changes only when you save settings. `ed-vr-haptics.ini` stays intact. When upgrading an older `nhoe.ini` that lacks `[Proxy]`, a single unambiguous `dinput8_*.dll` candidate (in the game folder or `inputchain/`) is wired automatically unless you opt out (`ChainDll=none`). If a legacy settings file exists without `nhoe.ini`, the installer migrates it automatically.
- Existing 64-bit DirectInput 8 proxies (`dinput8.dll`) can be chained automatically (`--chain-foreign`, renaming the existing mod to `dinput8_previous.dll` and restoring it on uninstall if unchanged) or backed up and replaced (`--replace-foreign`). Legacy early-chain installs using `ed_rumble_dinput8_previous.dll` migrate atomically to `dinput8_previous.dll` on upgrade, and upgrading over modified manual support files still requires moving them aside first.
- The installer runs without elevation; protected Windows game folders must be writable by your user account.

## Linux launch setup

Proton requires the native `dinput8` override (`WINEDLLOVERRIDES="dinput8=n,b"`), and native Linux SteamVR also uses the VR companion launcher script. You can copy the generated options line manually, or preview and apply a Steam account edit directly. Heroic, Lutris, and Bottles users should add `WINEDLLOVERRIDES=dinput8=n,b` in launcher environment settings while keeping other overrides.

The Steam editor updates only the `LaunchOptions` value for app ID `359320` (or inserts one line if absent), leaving every other byte in `localconfig.vdf` untouched:

- Close Steam before previewing or applying. Select the target account on multi-account systems.
- Existing arguments, wrappers, and other DLL overrides stay intact.
- Ambiguous overrides, duplicate keys, or complex shell expressions fall back to manual copy-and-paste.
- Each write saves a sibling recovery backup. Uninstall removes only the installer's approved additions while keeping later manual edits.
- If a manual SteamVR launch line still points to the wrapper script, uninstall replaces it with a minimal pass-through launcher until you clear the manual option.

## OpenXR registration

- **Windows:** Registers the per-user implicit layer in `HKCU`.
- **Linux:** Writes the native per-user manifest under XDG data (`openxr/1/api_layers/implicit.d/`).

Registrations pointing to other game folders stay protected. The installer tracks its own entry and restores any prior value on uninstall when its own value still matches. For the Windows OpenXR loader inside Proton, follow [docs/OPENXR.txt](OPENXR.txt).

## Release formats

| Format | Contents |
| --- | --- |
| Windows EXE | Portable x64 installer with embedded Windows ZIP |
| AppImage | Portable x86-64 installer with Linux/Proton ZIP and runtime libraries (Ubuntu 22.04 baseline) |
| Debian package | Installer binary, desktop entry, and payload ZIP under `/usr` (deploys to the game from the app) |
| AUR recipe | `edup-nhoe-bin` `PKGBUILD` and `.SRCINFO` pinned to the release Linux binary tarball |
| Manual ZIP | Standalone drag-and-drop archives for Windows, Linux/Proton, and Mac/CrossOver |

Flatpak packaging remains deferred because portal sandboxing and process isolation complicate Steam config and OpenXR setup.

## Architecture and verification

The C++17 app uses Dear ImGui with DirectX 11 on Windows and SDL2 on Linux, sharing its detection, deployment, ZIP verification, update, and Steam/OpenXR core with the CLI. Windows uses WinHTTP and BCrypt; Linux uses libcurl, OpenSSL, and SQLite. Linux folder picking uses the XDG portal or a native chooser helper, with an editable path field always available.

CI tests standalone and early/dynamic chain installs, foreign-proxy chaining and backup, legacy chain migration, updates, verification, repair, uninstall, and Steam VDF edits against synthetic fixtures, and validates packaged payloads end to end through the installer. See [BUILDING.md](../BUILDING.md).
