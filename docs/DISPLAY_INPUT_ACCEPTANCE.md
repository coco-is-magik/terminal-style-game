# Native Display/Input Acceptance

## Scope

Display/input automation is a Linux X11 verification activity. It is not part of
native Windows acceptance.

The application provides bounded `--display-acceptance SECONDS` telemetry for the
Linux procedure. It records SDL backend/renderer identity, dimensions, scale,
presentation, resize, keyboard, pointer, transition, duration, and frame count.

## Native Linux X11

Prerequisites are a local X11 session, an EWMH-compliant window manager, X11/XTest
runtime libraries, `xdpyinfo`, and ImageMagick `import`.

Run:

```text
make display-acceptance-linux
```

Evidence is written under `build/display-acceptance/linux-x11/`. XTest input is
synthetic host input and is not represented as physical input.

## Native Linux X11 — text entry

The display run above proves the window and the input *path*; it presses one key. Text entry needs its own
run, because the thing under the keyboard has to be a real text field:

```text
make text-acceptance-linux
```

It starts the application in a real window with a text field open, then drives it with XTest key events —
typing, a caret move, a Shift+selection, Ctrl+V, Backspace — and the application reports what the field held as
one JSON line, which the runner asserts. Evidence goes to `build/display-acceptance/linux-x11-text/`.

Two things worth knowing before changing it:

- **Modifier timing is part of the test.** `input_process` reads `SDL_GetModState()` when it polls, so a
  modifier pressed and released inside a single `XFlush` is never seen held: Shift+Left arrives as Left and
  Ctrl+V as the letter `v`. The driver flushes and pauses around modifiers for that reason. This was found by
  running it, not by reading it.
- **`TEXT_SCRIPT` changes the key script** (`text:abc key:Left key:Left+Shift_L …`), so a failure can be
  narrowed to one key without editing the driver.

What it does not cover is a *foreign* clipboard owner: the run exercises the system reader (and gets EMPTY), but
nothing else on this host owns the X selection. That is the remaining piece, and the driver can own it itself.

**Load, not the product, was causing the failures.** A batch of three runs gave PASS, PASS, FAIL while `cppcheck`
was saturating the CPU; four consecutive runs on an idle machine then all passed with identical output. The
application now reports `text_events` (frames carrying committed text) and `handled` (frames the editor consumed),
and the runner exits `FAIL-TOOL` when no text events arrived — so a failure says whether the keys reached the
window at all instead of blaming the field.

## Native Windows

Windows verification is intentionally limited to:

1. strict native application compilation;
2. the complete regression and unit test suite.

Run the single authoritative target:

```text
PROFILE_VM_NAME=<domain> make platform-test-windows
```

The runner starts the VM if it is off and never stops it. Required toolchain,
dependency, QGA, and source-integrity checks are setup safeguards, not additional
product gates. VM performance, benchmarks, stability workloads, standards,
sanitizers, binary inspection, smoke, SPICE, presentation, and input automation are
outside the Windows verification scope.