# Four-motor vibration: Frontier's authoring and EDUP's restoration

**Scope:** The supported Elite Dangerous PC build and the current EDUP - NHOE runtime. This note separates verified findings, EDUP's implementation, and open questions that still need live gameplay testing.

> Frontier's shipped Motion assets include independently authored impulse trigger curves, and the authoring format supports four motor channels. The PC runtime negotiates only two channels and ends at XInput's two-motor API. EDUP preserves all four channels before that reduction and adds a four-motor output bridge. The original trigger curves belong to the game; the bridge belongs to EDUP. Because EDUP also layers separate new patterns, feeling trigger rumble with the full mod enabled does not by itself prove an original Frontier cue played.

## What Frontier's assets show

Frontier used a four-motor-capable authoring pipeline whose PC backend carried only two channels. This goes beyond reserved empty slots: two original Motion sources contain nonzero trigger curves with independent timing.

A shared console/PC authoring pipeline explains this cleanly. The matching legacy Wwise format stores both default and Xbox One motor-curve variants, matching content authored for four-motor console controllers while the PC client kept a two-motor sink.

**We have not inspected the Xbox binary or Frontier's authoring project.** We cannot confirm whether the Xbox build shipped the same runtime path, played these two effects, or why the PC limit remained. The evidence supports one narrow conclusion: **four-motor authoring survived in PC assets, while the PC output path did not expose it.**

## Channel layout

The legacy Motion Generator's serialized curve order matches the authoring format and lines up with the game's first two output channels:

| Channel index | Authored role | Four-motor output field |
| --- | --- | --- |
| 0 | Large/left grip motor (low-frequency rumble) | `lowFrequency` |
| 1 | Small/right grip motor (high-frequency rumble) | `highFrequency` |
| 2 | Left trigger motor | `leftTrigger` |
| 3 | Right trigger motor | `rightTrigger` |

Trigger vibration drives an impulse vibration motor inside each trigger—not trigger pressure, resistance, or adaptive-trigger force feedback. Microsoft's [GameInputRumbleParams documentation](https://learn.microsoft.com/en-us/gaming/gdk/docs/reference/input/gameinput/structs/gameinputrumbleparams?view=gdk-2610) defines these four fields independently.

## What Frontier authored

The inspected catalog holds **253 legacy Motion sources**. Two carry nonzero curves across all four channels; the rest contain grip curves or silence. Four-channel support does not make every native effect a four-motor effect.

Those two sources provide direct evidence of original trigger design:

| Original source | Source-relative curves | Remaining uncertainty |
| --- | --- | --- |
| A | Nominal 9-second source: broad grip curves with narrow trigger pulses near 5 seconds | Gameplay trigger label unconfirmed |
| B | Nominal 6-second source: broad grip curves with narrow trigger pulses near 2.2 seconds; parent adds a 28-second initial delay | Gameplay trigger label unconfirmed |

Curve length does not guarantee vibration for that full duration; state selectors, delays, gain, fades, and stops all govern live playback. Both sources have identified numeric play/stop routes and state selectors, and the default state can select silence.

These trigger curves existed in the game files before EDUP. EDUP does not copy grip signals into triggers, derive trigger rumble from audio loudness, or replace these curves with synthetic pulses. Independently shaped curves prove authoring far better than a four-channel buffer alone, which could hold zeros on both trigger lanes.

## Why the PC client drops trigger channels

Two limits cut four channels down to two:

1. **The PC Motion sink negotiates two channels.** Although the generator evaluates four curves, the sink configures a two-channel accumulator. Captures confirm four-channel source buffers feeding two-channel sink buffers.
2. **XInput accepts only two motors.** The frame sender copies the first two accumulator floats into `XINPUT_VIBRATION` (`wLeftMotorSpeed` and `wRightMotorSpeed`), which has no trigger fields. See Microsoft's [XINPUT_VIBRATION specification](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_vibration).

```text
Original four-curve Motion content
                 |
        Native generation/mixing
                 |
   PC sink negotiates two channels
                 |
      Two accumulated motor values
                 |
          XInputSetState
                 |
           Two grip motors
```

Wrapping `XInputSetState` alone cannot recover missing trigger curves from two floats—the two-channel sink has already discarded them.

"Two-motor PC capacity" describes the transport ceiling, not a guarantee that the stock PC game vibrated reliably; separate gain and routing defects below also silenced grip rumble.

## How EDUP preserves original signals

EDUP changes the PC sink's **initial format negotiation** from two channels to four before allocation, so the game's own initializer allocates a four-float accumulator. EDUP never resizes a two-float buffer in place; it requires fresh sink initialization.

The game's generator and mixer continue evaluating curves, gain ramps, and accumulation normally. During each frame update, EDUP reads channels 2 and 3 after mixing alongside the native grip submission. Values apply to that single frame; shutdown sends zeros, and stale frames never repeat. See the [initialization and frame handling code](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/src/authored_triggers.cpp#L87).

```text
Original four-curve Motion content
                 |
     Fresh sink negotiates four channels
                 |
      Native mixing/gain/accumulation
                 |
       [grip L, grip R, trigger L, trigger R]
                 |
       EDUP four-channel output bridge
                 |
       Compatible controller transport
```

EDUP preserves original trigger authoring by extending PC delivery—we wrote the negotiation hooks and output bridge rather than flipping a hidden four-motor setting.

### Separate gain and output fixes

The Motion root bus applies **−96 dB**. EDUP applies a **+96 dB runtime correction** to that root contribution while leaving authored source curves and conditional mutes intact. Controlled A/B checks produced vibration with the fix and silence without it, confirming the shared path works without identifying every trigger effect.

The four-channel fix needs no separate trigger-only dB offset, and it does not override locally muted branches or location states. See the [native gain controller](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/include/edtrace/natural_gain_control.hpp).

EDUP also repairs controller routing, coordinates competing zero writes, caps overloaded grip amplitudes, preserves Frontier's `<= 0.05` PC converter noise floor so distant exterior traffic stays silent while docked, and extends Frontier's `GameStore` mute to camera-relocating preview menus and external free camera (`ShipYard`, `OutFitting`, `FleetCarrier_Livery`, `EngineersWorkshop_*`, `GUI_CarrierManagement == On_3dView`, `AvatarEditor` `Body`/`Shoulder`, and `CameraMode == External_Vanity*`, while keeping `Services`, `Services_Damaged`, `FleetCarrier_Management`, `External_Turret`, and `External_Gunner` unmuted). Because these are delivery corrections, EDUP preserves authored selection and timing rather than guaranteeing bit-identical console amplitude across every controller.

## Delivering four channels to physical motors

GameInput v4 exposes all four motor fields. EDUP submits the grips and each available trigger independently. If a trigger channel is missing, a trigger-only cue pulses the matching idle grip at half strength; XInput uses this fallback for both triggers. See [src/gameinput_output.cpp](../src/gameinput_output.cpp).

Under Wine, Microsoft's GameInput runtime fell back to a two-motor Basic backend. Bundling the redistributable, hiding Wine flags, or advertising extra motors did not unlock four-motor transport. EDUP's compatibility layer keeps the working controller identity path and writes verified four-motor reports for supported physical devices while leaving Microsoft's redistributable untouched on disk. See the [compatibility capability and output handler](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/src/gameinput_compat.cpp#L286).

A capability mask is a bitmask, not a motor count: **3** means both grips, and **15** means all four motors. EDUP exposes four-motor capability only when a verified transport is active. Because Steam Input adds a virtual device layer, exact device matching matters. Despite the proxy filename `dinput8.dll`, DirectInput does not drive four-motor rumble—its input calls forward unchanged while the haptic bridge handles output.

On a tested Xbox Elite Series 2, we physically verified four separate diagnostic pulses: left grip, right grip, left trigger, and right trigger. **Those were synthetic test signals.** They prove actuator separation on that transport, not that either original Frontier trigger source fired. Microsoft documents that [`SetRumbleState` returns `void`](https://learn.microsoft.com/en-us/gaming/gdk/docs/reference/input/gameinput/interfaces/igameinputdevice/methods/igameinputdevice_setrumblestate?view=gdk-2610); submitting a frame never guarantees physical motion.

Other backends require separate capability checks. The macOS companion and VR adapters use only the actuators their platform exposes; having four physical motors does not ensure every software stack exposes them individually.

On Proton, the Bluetooth HID path also recognizes published xpadneo descriptors for Xbox Series X|S, Elite Series 2, and One S controllers and resolves any Steam Input alias only when it is unambiguous. The descriptor identifies the model because xpadneo can report every pad as an Xbox 360 controller (`028E`). Elite Series 2 has hardware confirmation; the other profiles match published reports and still need physical testing. References: [xpadneo descriptor captures](https://github.com/atar-axis/xpadneo/tree/75158dd141051af1fc7c74795a2f1b6dbcc07a59/docs/descriptors) · [SDL Xbox rumble transport](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_xboxone.c).

## Native restoration versus added effects

| Feature | Provenance |
| --- | --- |
| The two legacy trigger-curve sources | Original game-authored curves; four-channel preservation and delivery are EDUP's code |
| Docking, collision, and other main-motor Motion | Original Frontier effects restored through the shared Motion bus |
| On-foot and post-Horizons cues | EDUP additions keyed to mapped Wwise events (68 terrain cues, 12 weapons, 5 tools, grenades, combat hits, vitals, turbolifts, caustic/Titan/escape pod) with 3D proximity and docked-pad guards ([map](ODYSSEY-HAPTICS-MAP.md)) |
| Scorpion turret and missile trigger patterns | EDUP additions; gameplay event timing does not make the waveforms Frontier-authored |
| SCO engagement, turbulence, and disengagement | EDUP additions driven by native Wwise `SCOBoost` and `Supercruise_SCOInterference` hooks (no `Status.json` polling) |
| Synthesized ship weapon and utility patterns | EDUP additions, separate from native Motion |
| 22 verified Cannon, Railgun, and Guardian weapon relinks | Existing authored Motion cues reconnected to audio-only variants; does not prove native trigger authoring for every weapon |

The runtime mixes added patterns with native output by taking the per-channel maximum across all four motors (`low`, `high`, `left`, `right`). With additions on, any felt trigger pulse may come from EDUP's expanded cues. The [roadmap](../README.md#roadmap) keeps native and added effects separate.

To isolate baseline restoration, set `Enabled=0` in `[OnFoot]`, `[SCO]`, `[ShipCombat]`, `[Space]`, and `[SRV]` in `nhoe.ini` and restart Elite. This also disables the 22 weapon relinks. Enabling native Motion alone does not force the two unresolved trigger selectors to fire.

## What a test can prove

Keep four kinds of evidence distinct:

- `trigger_negotiated` and `trigger_consume_four` prove four-channel sink negotiation and consumption, not nonzero trigger curves in a given frame.
- A four-motor route with successful writes proves delivery capability, not which source generated the frame.
- Diagnostic pulses prove physical actuator separation on that setup.
- Identifying a restored native trigger effect requires an attributed original source, nonzero native trigger samples, and correlated physical output.

For example, one session log recorded `trigger_negotiated=1` and `trigger_consume_four=1536` while output stayed on `xinput` with no GameInput four-motor capability. Game-side four-channel mixing and hardware four-motor delivery are independent requirements.

The accurate summary is: **EDUP preserves original four-channel authoring and restores delivery on supported PC routes, alongside separately designed expansions.** Gameplay labels for the two legacy trigger sources, their historical Xbox playback, and universal four-motor output across all platforms remain unconfirmed.
