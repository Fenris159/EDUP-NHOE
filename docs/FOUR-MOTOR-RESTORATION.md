# Four-motor vibration: Frontier's authoring and EDUP's restoration

Scope: the supported Elite Dangerous PC build and the current EDUP - NHOE runtime. This note separates recorded findings, implementation changes, and conclusions that still need gameplay confirmation.

> Frontier's shipped Motion content includes independently authored trigger vibration, and its authoring format supports four motor channels. The inspected PC output path negotiates only two channels and finishes through XInput's two-motor interface. EDUP preserves four channels before that reduction and supplies a compatible output bridge. The original trigger curves come from the game; the bridge is our implementation. EDUP also contains separately identified new effects, so four-motor feedback from the complete mod is not automatically evidence of an original Frontier effect.

## What Frontier's design tells us

The evidence supports a four-motor-capable authoring pipeline whose PC output backend did not carry all four channels. It goes beyond an unused API or an empty pair of reserved channels: two original Motion sources contain nonzero trigger curves with their own timing.

A shared console/PC authoring pipeline is a plausible explanation. The matching legacy Wwise authoring format includes both default and Xbox One motor-curve variants. That is consistent with content prepared for different controller backends while the PC implementation retained a two-motor sink.

**We have not inspected the Xbox executable or Frontier's original authoring project.** We therefore cannot establish that the same implementation shipped on Xbox, that Xbox played these particular effects, or why Frontier retained the PC limitation. “Four-motor authoring survived in the PC content, but the PC output path did not expose it” is the supported conclusion. “Frontier never used four motors anywhere” is not established.

## The four channels have specific meanings

The legacy Motion Generator's serialized curve order was established from its corresponding authoring format and corroborated against the game's first two output channels:

| Zero-based channel | Authored role | Four-motor output field |
| --- | --- | --- |
| 0 | Large/left grip motor; low-frequency rumble | `lowFrequency` |
| 1 | Small/right grip motor; high-frequency rumble | `highFrequency` |
| 2 | Left trigger vibration | `leftTrigger` |
| 3 | Right trigger vibration | `rightTrigger` |

Trigger vibration means a vibration actuator inside the trigger. It does not mean trigger pressure, resistance, or an adaptive-trigger force effect. Microsoft's [GameInputRumbleParams documentation](https://learn.microsoft.com/en-us/gaming/gdk/docs/reference/input/gameinput/structs/gameinputrumbleparams?view=gdk-2610) defines the four output fields independently.

## What was actually authored

The inspected catalog contains **253 legacy Motion sources**. Two contain nonzero curves in all four motor channels; the others contain main-motor curves or silence. Four-channel capability does not make every effect a four-motor effect.

Those two sources provide concrete evidence of original trigger design:

| Original source | Source-relative design | Remaining uncertainty |
| --- | --- | --- |
| A | A nominal nine-second source, with broader main-motor curves and narrower trigger pulses around five seconds | Exact human-readable gameplay trigger remains unconfirmed |
| B | A nominal six-second source, with broader main-motor curves and narrower trigger pulses around 2.2 seconds; its parent also specifies a 28-second initial delay | Exact human-readable gameplay trigger remains unconfirmed |

These times describe source curves, not a promise of physical vibration for that duration. Original state selection, delays, gain, fades, interruption and stops affect playback. Both effects have identified numeric play/stop routes and selecting states. The default state can select no sound at all.

The trigger curves existed in the original content before EDUP. We do not obtain these original trigger signals by copying the left and right grip values, measuring ordinary audio loudness, or designing replacement pulses. Independently shaped trigger curves are stronger evidence of authoring than a four-channel buffer alone: a buffer can have four channels while both trigger values remain zero.

## Why the PC path lost the trigger channels

There were two distinct output limits:

1. **The native PC Motion sink negotiated two channels.** The source generator could evaluate four curves, but the output graph was configured for a two-channel sink. Its accumulator allocation and consumption followed that negotiated count. The original capture showed four-channel source buffers and two-channel sink-consumption buffers.
2. **The final XInput command had only two motor fields.** The native frame sender used the first two accumulated values to construct `XINPUT_VIBRATION`. That structure contains `wLeftMotorSpeed` and `wRightMotorSpeed`, with no trigger fields. This is the documented [XInput vibration contract](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_vibration).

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

A later wrapper around `XInputSetState` cannot reconstruct the missing trigger curves from those two values. Replacing the output API alone would still leave the earlier two-channel reduction in place.

“Historically two-motor output” describes the capacity of this PC route. It does not mean the stock PC game always delivered working grip rumble: the separate gain and routing issues below could prevent that too.

## How EDUP preserves the original signals

The restoration changes the verified PC sink's **initial format negotiation** from two channels to four, before its native allocator runs. The original initializer then allocates four accumulator floats instead of two. An existing two-float allocation is never expanded in place; a fresh sink initialization is required.

The game's original generator and mixer continue evaluating the curves, applying their native gain ramps and accumulating the channels. During the verified native frame update, EDUP reads accumulator channels 2 and 3 after that mixing and gain processing, alongside the original main-motor submission. Their values are valid only for that frame. Termination supplies zero trigger values, and stale frames are not reused. See the [initialization and frame handling implementation](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/src/authored_triggers.cpp#L87).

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

This preserves original trigger authoring while extending the PC delivery implementation. We wrote the negotiation hooks and transport bridge; we did not find a complete four-motor PC endpoint that only needed a menu option enabled.

### The separate gain and output corrections

The inspected Motion root contributes an initial **−96 dB**. The restoration applies a **+96 dB runtime correction** to that common contribution, leaving the authored source curves and additional conditional gates in place. The earlier controlled comparison produced vibration with the correction and returned to silence when the original gain was restored. That confirms the tested authored route became audible to the controller; it does not identify every native trigger effect.

There is no separate trigger-specific dB adjustment required by the four-channel format fix. In particular, this is not a rule that turns every `−96 dB` property into `−102 dB`. The original location/state mutes and additional locally muted branches remain meaningful. See the [native gain controller](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/include/edtrace/natural_gain_control.hpp).

EDUP also corrects the verified controller route, coordinates competing engine-zero writes, caps overloaded main-motor amplitudes, and preserves Frontier's native `<= 0.05` PC converter noise floor so faint sub-cutoff distant exterior traffic stays quiet while docked. These are delivery corrections. They mean preservation of authored selection and envelope timing should not be described as a guarantee of bit-for-bit console amplitude or identical physical feel on every controller.

## Getting four values to four physical motors

GameInput v4 exposes the four output fields needed to carry the preserved frame. EDUP submits the grip pair and each available trigger independently. If a trigger is unavailable, a trigger-only cue goes to its corresponding idle grip at half strength. XInput uses this fallback for both triggers. [GameInput submission code](../src/gameinput_output.cpp)

The inspected Microsoft GameInput runtime selected a two-motor Basic backend under Wine. Merely supplying the redistributable, hiding the Wine detection flag, or advertising more motors did not establish a working four-motor transport. Our compatibility extension retains the working controller identity path and supplies verified four-value output for the supported physical device profile. The official redistributable files remain unchanged on disk; guarded compatibility hooks are part of EDUP's proxy. See the [compatibility capability and output handling](https://github.com/Fenris159/EDUP-NHOE/blob/b17f59f0a321840e3a94ced5624dc900be173220/src/gameinput_compat.cpp#L286).

A capability mask of **3** means the two main-motor bits; **15** means all four motor bits. It is a bitmask, not a motor count. Capability is exposed only with the verified transport available. Steam Input can add another identity layer, so device matching matters. The DirectInput bootstrap name `dinput8.dll` does not mean DirectInput itself is supplying four-motor force feedback: its input interfaces continue forwarding, while the haptic bridge handles output.

For the tested Elite Series 2 route, four diagnostic pulses were physically confirmed separately: left grip, right grip, left trigger and right trigger. **Those diagnostic pulses were our test signals.** They prove transport and actuator separation, not that either original trigger source played during that test. Microsoft also documents that [SetRumbleState is a void submission API](https://learn.microsoft.com/en-us/gaming/gdk/docs/reference/input/gameinput/interfaces/igameinputdevice/methods/igameinputdevice_setrumblestate?view=gdk-2610); a submitted request alone is not physical confirmation.

Other backends need their own capability checks. The Mac native bridge and VR adapters use their platform's exposed actuators; a controller with four physical motors does not guarantee that every selected software route exposes all four independently.

The Proton Bluetooth compatibility path also recognizes published xpadneo descriptors for Xbox Series X|S, Elite Series 2 and One S profiles. The descriptor must match the physical device ID, and a Steam Input alias needs an unambiguous physical endpoint. The Elite Series 2 route has been tested on hardware. The additional profiles match published reports and still need physical playback testing. [xpadneo descriptor captures](https://github.com/atar-axis/xpadneo/tree/75158dd141051af1fc7c74795a2f1b6dbcc07a59/docs/descriptors) · [SDL Xbox rumble transport](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_xboxone.c)

## Original restoration and added effects are separate claims

| Feature | Provenance |
| --- | --- |
| The two identified legacy trigger-curve sources | Original game-authored curves; four-channel preservation and transport are EDUP's implementation |
| Original docking, collision and other authored main-motor Motion | Original effects, enabled through the restored shared output path |
| On-foot & post-Horizons patterns | EDUP additions keyed to mapped Wwise cues (68/68 terrain surfaces, 12 weapons, 5 tools, grenades, combat hits/shields, vitals, Turbolifts, Caustic/Titan/Escape Pod) with independent trigger assignments, 3D proximity attenuation, and `attachedToPlayer`/docked-pad guards ([map](ODYSSEY-HAPTICS-MAP.md)) |
| Scorpion turret and missile trigger patterns | EDUP additions; their gameplay cues do not make the new waveforms Frontier-authored |
| SCO engagement, turbulence and disengagement profiles | EDUP additions driven directly by native Wwise `SCOBoost` switch and `Supercruise_SCOInterference` RTPC hooks (no `Status.json` polling), with proportional trigger turbulence when interference builds |
| Supplemental ship-weapon patterns | EDUP additions, distinct from original Motion |
| Small fixed railgun and medium fixed cannon relinks | Existing authored Motion cues reconnected to captured variants; this does not establish native trigger authoring for every weapon |

The runtime mixes added feedback with authored output by per-channel maximum across all four actuators (`low`, `high`, `left`, `right`). With additions enabled, a felt trigger pulse may therefore be our expanded design. The [roadmap's native and added-effect sections](../README.md#developer-roadmap) distinguish those origins.

To isolate the baseline restoration, set `Enabled=0` in `[OnFoot]`, `[SCO]`, `[ShipCombat]`, `[Space]`, and `[SRV]` in `nhoe.ini`, then restart. This also disables the optional weapon relinks. Leaving ordinary authored Motion enabled does not force the unresolved original trigger selectors to become active.

## What a test can establish

Keep these observations separate:

- `trigger_negotiated` and `trigger_consume_four` establish four-channel setup/consumption, not nonzero trigger authoring in a particular frame.
- A supported four-motor route and successful writes establish available delivery, not which original source produced the values.
- Diagnostic pulses establish physical motor separation on that setup.
- An attributed original source, its native nonzero trigger samples, and correlated controller output are needed to identify a particular restored gameplay trigger confidently.

For example, one supplied game status showed `trigger_negotiated=1` and `trigger_consume_four=1536`, while output remained `xinput` and GameInput reported no selected motor capabilities. That is direct evidence that four-channel game-side processing and four-motor physical delivery are separate requirements.

The defensible description is **“preserving original four-channel authoring and restoring its delivery on supported PC routes, alongside separately designed expansions.”** Exact gameplay labels for the two legacy trigger sources, their historical Xbox execution, and universal four-motor behavior across platforms remain unconfirmed.
