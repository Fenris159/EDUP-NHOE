## EDUP-NHOE 0.15.1

- **Faster docking-state tracking in the haptics engine:** Replaced the per-event actor-table scan with an O(1) maintained docked-actor counter updated across registration, attachment, docking-status, and unregistration transitions, reducing per-event overhead during busy combat and station sessions.
- **Wwise hook and runtime lifecycle hardening:**
  - Reset runtime queue and policy state cleanly if initial hook setup fails, allowing safe re-initialization without getting stuck in a configured-but-inactive state.
  - Synchronize live event-consumer re-attachment against hook shutdown after a diagnostic capture stops, re-verifying hook signatures and clearing stale spatial cache entries before re-enabling hooks.
  - Clear transient SRV and mining-rig state cleanly on on-foot death transitions.

Use the Windows EXE, Linux AppImage, or Debian `.deb` package. Arch Linux users can build the included `edup-nhoe-bin` AUR recipe. Manual ZIPs are available for Windows, Linux/Proton, and Mac/CrossOver. Existing Windows and Linux installer users can click **Check GitHub for updates**. Physical VR headset, Force Feedback hardware, and macOS four-motor playback still need real-hardware confirmation.
