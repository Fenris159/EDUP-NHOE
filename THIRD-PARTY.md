# Third-party components

These dependencies retain their original licenses and terms. Exact source locations and versions are recorded alongside the vendored files.

## Vendored runtime dependencies

| Component | Version / revision | Notice |
| --- | --- | --- |
| MinHook | v1.3.4 / `c3fcafdc10146beb5919319d0683e44e3c30d537` (with local ARM/FEX trampoline fallback patches; see [provenance](third_party/minhook/provenance.json)) | [License](third_party/minhook/LICENSE.txt) |
| Microsoft GameInput | 4.0.306 | [Runtime terms](third_party/gameinput/4.0.306/LICENSE.txt); SDK headers keep their original notices |
| Valve OpenVR | `0924064316de3effbcd1acf1e309182a2deb1c05` | [License](third_party/openvr/0924064316de3effbcd1acf1e309182a2deb1c05/LICENSE) |
| Khronos OpenXR SDK | `24a1f2b92d212501a2b1b8d30ffd53abf55fcfa8` | [MIT](third_party/openxr/24a1f2b92d212501a2b1b8d30ffd53abf55fcfa8/LICENSES/MIT.txt), [Apache 2.0](third_party/openxr/24a1f2b92d212501a2b1b8d30ffd53abf55fcfa8/LICENSES/Apache-2.0.txt) |

## Desktop installer dependencies

The installer CMake build fetches SHA-256-pinned source archives for:

- [miniz 3.1.0](https://github.com/richgel999/miniz/tree/3.1.0)
- [nlohmann/json 3.12.0](https://github.com/nlohmann/json/tree/v3.12.0)
- [Dear ImGui 1.91.9b](https://github.com/ocornut/imgui/tree/v1.91.9b)

The installer also embeds [Lato](https://github.com/google/fonts/tree/15e8fc68b03a0214ace8b52ca0153e1b597345ec/ofl/lato) regular and bold under the SIL Open Font License 1.1.

## Packaged notice locations

- **Linux packages:** `/usr/share/edup-nhoe/notices`
- **Windows installer:** embedded in Win32 resource `102`
