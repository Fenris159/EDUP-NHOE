# Contributing to EDUP - NHOE

Thank you for helping improve EDUP - NHOE. Follow these guidelines when proposing changes or reporting test results.

## Keep provenance clear

EDUP - NHOE restores Frontier's original Motion output and adds separate haptic patterns for Odyssey and post-Horizons cues. Keep those two origins distinct in code, documentation, and issue reports. Turning off added effects must preserve valid restored native output.

## Respect the haptic-only boundary

- Never read controller buttons, axes, poses, or trigger pressure.
- Never grab controllers, request input focus, switch active VR runtimes, or alter the game's input bindings.
- Preserve per-hand or idle-grip fallback whenever an individual trigger actuator is unavailable.

## Preserve safety invariants

- Keep executable signature guards, finite pulse bounds, focus-loss and disconnect cancellation, authored stop ordering, and bounded queue draining.
- Fail closed on unsupported game builds and stay conservative on unknown devices or unverified emitters.

## Build and test your changes

Run the relevant builds and synthetic suites from [BUILDING.md](BUILDING.md). Write tests that assert observable outputs against independent expected values and boundary conditions. Each regression test should fail if the behavior it guards breaks.

## Report feedback clearly

Open an issue with concise reproduction steps, package version, OS/runtime version, controller model and connection, and Steam Input state. In hardware reports, distinguish accepted API submissions from vibration you physically felt.
