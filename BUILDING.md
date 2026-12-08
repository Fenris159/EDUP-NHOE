# Building EDUP - NHOE

## Prerequisites

- **Build tools:** CMake 3.20+, Ninja, and Python 3.10+.
- **Native Linux VR & tests:** A C++17 compiler.
- **Windows runtime & VR:** A 64-bit MinGW-w64 C++17 toolchain (`cmake/mingw64.cmake`).
- **macOS companion:** macOS with Xcode command-line tools.

Required SDK files live pinned under `third_party/`. You do not need an Elite Dangerous installation to build or run the synthetic test suites.

## Native policy and OpenXR tests

```sh
cmake -S . -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/native --parallel 2
ctest --test-dir build/native --output-on-failure
```

This suite uses synthetic events, clocks, API stubs, and runtime data. It sends no vibration and requires no headset, controller, or game process.

## Windows gamepad runtime

On Linux, install the MinGW-w64 x64 GCC/G++ toolchain, then run:

```sh
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=cmake/mingw64.cmake
cmake --build build/windows --parallel 2
python3 tools/verify_windows.py --build build/windows
```

`verify_windows.py` runs under Wine in an isolated prefix inside the build directory. Its controller and SDK boundaries are synthetic; it never loads the GameInput redistributable and writes only its own test outputs and fixture directories.

This build produces three proxy DLLs:

- **Standalone:** `build/windows/restoration-dinput8/dinput8.dll` — forwards to system `dinput8.dll` by default, or to a custom game-relative `dinput8_<mod>.dll` / `inputchain/dinput8_<mod>.dll` when `[Proxy] ChainDll` is set in `nhoe.ini`.
- **Chain:** `build/windows/restoration-dinput8-chain/dinput8.dll` — statically imports `DirectInput8Create` by name from `dinput8_previous.dll` in the game folder so another 64-bit DirectInput 8 mod initializes at process load (`DllMain`) before forwarding optional COM exports or falling back to system `dinput8.dll`.
- **CrossOver (Mac):** `build/windows/crossover-dinput8/dinput8.dll` — uses guarded game-side output slots, a token-authenticated loopback relay to the native macOS companion, and GameInput/XInput fallback, omitting VR and Linux HID hooks. Fixtures test channel separation, readiness and stop handoffs, expiry, launch paths, input preservation, and unmodified system XInput code, but do not prove physical Mac output.

## Windows VR build

```sh
cmake -S vr -B build/vr-windows -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/mingw64.cmake"
cmake --build build/vr-windows --parallel 2 --target \
  ed_vr_haptics dinput_vr_proxy dinput_vr_chain_proxy ed_vr_openxr \
  vr_mirror_verification vr_publisher_verification vr_broker_verification \
  vr_runtime_client_fixture vr_auto_launch_verification mock_openvr_api_fixture
python3 tools/verify_windows.py --build build/windows --vr-build build/vr-windows
```

This builds the game-side VR proxies, SteamVR companion, and Windows OpenXR layer. Every adapter stays haptic-only and leaves the game's input bindings and profiles untouched.

## Native Linux VR build

```sh
cmake -S vr -B build/vr-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/vr-linux --parallel 2
ctest --test-dir build/vr-linux --output-on-failure
```

Release CI builds the native Linux companion and OpenXR layer against Debian 11 (`cmake/steam-runtime.Dockerfile`) for Steam Linux Runtime 3.0. Local builds on newer distributions may link against a newer glibc.

## Native macOS companion

On macOS with Xcode command-line tools:

```sh
cmake -S mac -B build/mac -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=11.3
cmake --build build/mac --parallel 2
ctest --test-dir build/mac --output-on-failure
codesign --force --sign - --timestamp=none build/mac/ed-macos-haptics.app
codesign --verify --deep --strict build/mac/ed-macos-haptics.app
cmake -DSOURCE_DIR="$PWD" \
  -DBINARY_FILE="$PWD/build/mac/ed-macos-haptics.app/Contents/MacOS/ed-macos-haptics" \
  -DOUTPUT_FILE="$PWD/build/mac/ed-macos-haptics.provenance.json" \
  -P cmake/write_provenance.cmake
```

CI builds both `arm64` and `x86_64` against Apple's SDK, runs the no-hardware self-test, and uploads `mac-native-app` as a tar archive that preserves the app bundle and signature. The Linux packager consumes that unpacked build directory directly. Never substitute a Linux binary or present ad hoc signing as Developer ID notarization. Physical actuators and background playback still need testing on target Mac hardware.

## Assemble manual-copy packages

After building all four targets above:

```sh
python3 tools/package_preview.py \
  --windows-build build/vr-windows --linux-build build/vr-linux \
  --gamepad-build build/windows --mac-build build/mac
python3 tools/verify_release.py --directory dist
```

`package_preview.py` validates all three platforms before writing any archive, then creates Windows, Linux/Proton, and Mac/CrossOver ZIPs under `dist/` with `INSTALL.txt`, file hashes, dependency notices, and companion SHA-256 files. Windows and Linux archives include standalone and chain proxies; the Mac archive contains the gamepad proxy and universal macOS app. The packager reads only build outputs and repo resources—it never touches a game folder.

Run `python3 verification/package_preview.py` for hermetic checks of archive layout and contents. Package verification does not replace hardware testing; test custom builds before distributing them.

## Build and test the installer

On Linux, install development packages for SDL2 (`>= 2.0.18`), libcurl, OpenSSL, SQLite, and GLib. CMake fetches SHA-256-pinned source archives for Dear ImGui, miniz, and nlohmann/json. For local testing without an embedded archive, pass a manual ZIP via `--from-zip` or pick one in the UI.

```sh
cmake -S installer -B build/installer-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/installer-linux --parallel 2
python3 verification/installer.py build/installer-linux/edup-nhoe-installer

cmake -S installer -B build/installer-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/mingw64.cmake"
cmake --build build/installer-windows --parallel 2
xvfb-run -a python3 verification/installer.py build/installer-windows/edup-nhoe-installer.exe --wine
```

Run the Linux fixture suite in an isolated environment or with Steam closed; it checks Steam process detection and edits a synthetic Steam account. The Windows suite runs inside a fresh Wine prefix under the build directory.

## Build and publish a release

Run Linux release packaging on the Ubuntu 22.04 baseline after assembling the three manual ZIPs. This produces the portable Windows EXE, Linux AppImage, Debian `.deb`, Linux binary tarball, and `edup-nhoe-bin` AUR recipe archive:

```sh
python3 tools/package_installer.py --directory dist
python3 tools/verify_release.py --directory dist --with-installers
```

The `release-packages` job in [`.github/workflows/ci.yml`](.github/workflows/ci.yml) tests the bundled installers, signs SLSA build-provenance attestations on `main`, and uploads `release-assets`.

To publish a release from `main`:

1. Update `VERSION` in `tools/package_preview.py`, `CHANGELOG.md`, and the release notes in [`RELEASE.md`](RELEASE.md), then merge to `main`.
2. Wait for **Build and synthetic checks** on `main` to pass (or trigger **Release** immediately—it waits for the matching `main` run automatically).
3. Publish through GitHub Actions in either of two ways:
   - Open **Actions → Release → Run workflow** on `main` (use `dry_run: true` to check attestations and `RELEASE.md` without tagging or publishing).
   - Push the lightweight version tag `v<VERSION>` pointing to `origin/main`.

The **Release** workflow ([`.github/workflows/release.yml`](.github/workflows/release.yml)) downloads `release-assets` from the passing `main` CI run, creates the lightweight tag if needed, verifies commit alignment, CI checks, checksums, and SLSA attestations, and creates the GitHub Release using [`RELEASE.md`](RELEASE.md).

You can also run the same publisher locally against a downloaded `release-assets` folder (defaults to `RELEASE.md`):

```sh
python3 tools/verify_release.py --directory dist --publish
```
