# EDUP-NHOE installer

EDUP-NHOE uses the same Windows and Linux/Proton ZIPs for manual copying, offline installation and updates. The Windows EXE embeds its ZIP. The Linux packages ship their ZIP beside the app under share/edup-nhoe. Mac/CrossOver uses the manual ZIP.

## Find the game

The installer looks for Live Elite Dangerous, including Odyssey and Live Horizons. Select a detected installation or open the game folder manually. The picker accepts the directory containing EliteDangerous64.exe, a Products parent, or the game launcher folder. Multiple Live products require a selection. The installer identifies the reference executable by SHA-256 and reports when a different Live build will need the mod’s runtime compatibility check. Legacy 3.8 is unsupported.

| Platform | Launcher metadata |
| --- | --- |
| Windows | Steam registry and library manifests, Epic launcher manifests, Frontier install locations and uninstall entries |
| Linux | Native, Flatpak and Snap Steam roots and library manifests, Heroic metadata, Lutris database and game files, Bottles Wine prefixes |

Steam library manifests cover games on other disks and Steam Deck SD cards. Detection also keeps the Steam root and Proton prefix when available. The game folder picker remains available when launcher metadata is missing or stale.

## Install and update

The installer opens the bundled package without a network request. **Check GitHub for updates** looks up compatible packages newer than the selected, installed or bundled version. Preview releases are included by default. Downloads use HTTPS, check the release ZIP against its companion SHA-256, then check every member against the manifest. A verified download is cached for reuse. **Select ZIP** opens an explicit local release package and checks its contents before deployment.

Every write checks that Elite and its launcher are closed. The installer stages verified files beside the game, journals the deployment and records the files it owns. **Recover interrupted install** can roll back a partial deployment. **Verify files** reports missing or changed installed files. **Repair** uses the package for the installed revision.

Existing nhoe.ini and ed-vr-haptics.ini are preserved unless you choose to reset the main configuration. A reset keeps a backup. If the old settings file is present and nhoe.ini is absent, the installer copies the old settings into nhoe.ini. A DirectInput chain upgrade preserves its two bootstrap DLLs. A manual installation with changed support files requires moving those files aside before upgrading. A foreign dinput8.dll requires the explicit backup-and-replace option. The installer runs as the current user. Protected Windows game folders need write access before deployment.

## Linux launch setup

Proton needs the native dinput8 override. Enable the SteamVR companion when using native Linux SteamVR. The installer can copy an options line for manual setup, or edit a Steam account with a before-and-after preview. Heroic, Lutris and Bottles users can set WINEDLLOVERRIDES=dinput8=n,b in the launcher environment and keep their other DLL overrides.

The Steam editor locates the exact LaunchOptions value under app ID 359320. It preserves every byte outside that value or inserts a single line when the existing Elite entry lacks one. Other games, Steam Input settings and account data keep their original bytes.

- Exit Steam before previewing or applying. Multi-account systems require selection of a specific account. One game folder manages Elite Launch Options per Steam account.
- Supported options retain existing arguments, command wrappers and other DLL overrides.
- If a different dinput8 override, duplicate keys or a shell expression make the edit ambiguous, use the launcher’s manual setup.
- A successful write keeps a sibling recovery copy. Uninstall edits the current file to remove the approved additions. It preserves edits added elsewhere after installation.
- Linux uninstall keeps a small launch script that starts Elite directly when a manually configured SteamVR command still references it. Clear any manual launch options before choosing to remove the script.

On Linux the installer can report whether a detected Xbox Elite Series 2 needs HID access for optional four-motor output. System device permissions are managed outside the installer.

## OpenXR setup

On Windows, register the Windows implicit layer in the current user’s registry. On Linux, use the native implicit layer in the user’s XDG data directory. Existing registrations for other game folders are protected. The installer tracks its own registration and restores a replaced value when the installed value still matches. For Windows-loader OpenXR under Proton, follow the manual layer instructions. [OpenXR instructions](OPENXR.txt)

## Release formats

| Format | Distribution |
| --- | --- |
| Windows EXE | Standalone x64 download with the Windows ZIP embedded |
| AppImage | Portable x86-64 installer with the Linux/Proton ZIP and runtime libraries |
| Debian package | Installer, desktop entry and ZIP under /usr. Deployment to the game runs from the app |
| AUR recipe | edup-nhoe-bin PKGBUILD and .SRCINFO pin the release’s Linux binary tarball |
| Manual ZIP | Windows, Linux/Proton and Mac/CrossOver |

The AppImage uses an Ubuntu 22.04 build baseline. A Flatpak build is deferred because portal-granted paths and process isolation complicate Steam and OpenXR setup.

## Source and verification

The C++17 desktop app uses Dear ImGui with DirectX 11 on Windows and SDL2 on Linux. The CLI shares the detection, deployment, ZIP verification, update and integration code. Windows uses WinHTTP and BCrypt. Linux uses libcurl, OpenSSL and SQLite. The Linux picker uses the desktop portal or a native chooser helper, with an editable game path available on every build.

The CI fixture suite exercises standalone and chain installs, foreign proxy backup, update, verification, repair, uninstall and Steam edits against synthetic data. The packaging job checks asset checksums and tests the bundled payloads through the installer. [Build and release commands](../BUILDING.md)
