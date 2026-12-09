## EDUP-NHOE 0.16.2

- **Verified baseline update for Elite Dangerous Live `2026.12.08.337337` (`4.5.0.0`):**
  - Confirmed full compatibility on build `2026.12.08.337337` (`SHA-256: acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd`) via static decompilation and live launch verification: all four dynamic target groups resolve (`target_mask: 15`), Motion sink four-channel negotiation (`2 → 4`), Wwise SoundBank v135 Motion root bus restoration (`-96 dB → +96 dB`), all nine Wwise event/spatial/state hooks, and `[Comfort]` / `TriggerHandedness` bindings loading work cleanly.
  - Refreshed the reference verified SHA-256, fallback RVAs, desktop installer build badge (`Verified Live build`), packaging metadata, and real-executable target-resolution checks to build `2026.12.08.337337`.
- **Diagnostic trace guard hardening:**
  - Added a shared `VerifyStateMgrApply` verifier in `runtime_targets` and routed resolved-target `CAkStateMgr::SetStateInternal`, `CAkMotionSource::Init`, and `CAkMotionSource::Execute` checks in `authored_trigger_trace` through the shared verifiers so diagnostic captures stay aligned with dynamic target resolution across future game updates.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
