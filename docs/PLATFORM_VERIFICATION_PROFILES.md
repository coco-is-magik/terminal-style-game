# Platform Verification Profiles

This document defines what constitutes platform evidence. A profile is not marked
verified until its commands run on the named native environment or an explicitly
appropriate container.

## Common required evidence

Linux profiles record the full applicable verification set:

- OS/distribution and release, kernel where applicable, architecture, compiler,
  linker, C library/runtime, SDL, SDL_mixer, enet, and cmocka versions, plus the
  vendored utf8proc tag (V1-4 D3 pins the Unicode data release, so the tag is part of
  the environment identity rather than an implementation detail);
- strict C11 application build with `-Wall -Wextra -Wpedantic -Werror`;
- complete `make test`, including SMC runners;
- `make standards`, or a typed tool failure under `VERIFICATION_POLICY.md`;
- `make smoke`;
- ASan/LeakSanitizer and UBSan where the compiler/runtime support them;
- `make benchmark-headless` and `make stability-headless`, with results treated as
  platform-specific rather than compared blindly across unlike hardware;
- native display startup, presentation, resize, keyboard input, and pointer checks
  where a graphical session is available.

Native Windows verification is intentionally narrower. It requires only the strict
application build and the complete `make test` aggregate. VM timing, benchmarks,
stability workloads, standards, sanitizers, binary inspection, smoke, and display/input
automation are not Windows acceptance gates.

Reproducible Linux survey mechanics and current compiler/libc results are defined in
[`PLATFORM_TESTING.md`](PLATFORM_TESTING.md). Survey completion means all configured
profiles were attempted and classified; it is not itself a support claim.

## Target profiles

| Profile | Appropriate execution | Additional evidence | Current state |
|---|---|---|---|
| Gentoo Linux | Native developer host | glibc/loader/tool compatibility and real display | Native X11 display/input acceptance passes through the repository procedure; headless functional/benchmark/stability evidence available; native Valgrind remains diagnostic |
| Ubuntu Linux | Container for headless gates; native/VM for display | packaged GCC/Clang and SDL runtime | GCC complete headless profile passes; Clang reaches strict app build and fails only on four pinned SMC final newlines; focused canonical Valgrind passes; display evidence deferred |
| Fedora Linux | Container for headless gates; native/VM for display | current GCC/glibc behavior | Fedora 43 GCC complete headless profile passes; display evidence deferred |
| Steam Deck / SteamOS | Native device or representative self-hosted SteamOS environment | Gamescope display, controller, touch/pointer, suspend/resume, constrained stability | Informational for v1; no target environment is available |
| Windows x64 | Native Windows runner | Strict application compilation and complete regression/unit test execution | Passed on 2026-09-15: strict application build and all 64 test runners; run only `PROFILE_VM_NAME=<domain> make platform-test-windows` |
| macOS | Native macOS runner on supported architecture | Apple toolchain/runtime and native SDL presentation/input | Post-v1; no v1 support claim or release gate |

## Container boundary

Linux containers are valid evidence for headless distro/toolchain behavior. They are
not evidence for native Windows, macOS, Steam Deck Gamescope/controller behavior, or
host display/input behavior.

The canonical focused Valgrind image is defined under
`tools/valgrind-container/`. It pins Ubuntu by digest, Ubuntu package versions,
and exact SDL/SDL_mixer commits and archive hashes. Image construction owns the
dependency build and is separate from verification execution. `make leak` mounts
the project read-only, excludes host build/dependency artifacts, builds in tmpfs,
disables networking, and persists only logs/manifest output. This is valid focused
Ubuntu amd64 headless memory-safety evidence, not native display/input evidence or
a complete Ubuntu platform profile. Multi-architecture publication remains deferred
because Docker Buildx is not available on the current host.
See [`DOCKER_VALGRIND_GATE.md`](DOCKER_VALGRIND_GATE.md) for the complete verified
Gentoo host profile, kernel/cgroup requirements, image identity, trust boundary,
commands, and troubleshooting record.
The broader Linux compiler/libc survey uses the same security boundary and is
documented in [`PLATFORM_TESTING.md`](PLATFORM_TESTING.md).

## Display-backed boundary

Headless cell, layout, interaction, smoke, benchmark, and stability checks do not
prove native window presentation or application-edge pointer coordinate conversion.
Display-backed checks must identify the video backend, logical/window dimensions,
scale factor, input device, and whether the session is physical, virtual, or remote.
The reproducible host/guest procedure, evidence fields, phase controls, and safe
cleanup policy are defined in [`DISPLAY_INPUT_ACCEPTANCE.md`](DISPLAY_INPUT_ACCEPTANCE.md).
Reliable authored Button pointer activation is not part of the verified R12 foundation;
it is a committed v1 pointer-model outcome. Keyboard activation remains required
throughout its implementation. Native Linux and Windows evidence is required before the
v1 pointer boundary is called verified.

## Verification rule — read before recording anything as impossible

**Never write "cannot be done on this host" without running the repository's own gate and grepping the
existing evidence first.** On 2026-11-25 this document claimed the native acceptance "needs hardware this
environment does not have". That was false: `DISPLAY=:0` with a live X.Org server and a GPU node was present
the whole time, and `make display-acceptance-linux` **passes** here — as it had already passed and been
recorded in [`V1_0_REQUIREMENTS_AND_EVIDENCE_PLAN_2026-09-14.md`](V1_0_REQUIREMENTS_AND_EVIDENCE_PLAN_2026-09-14.md)
(L1 result, 2026-09-16). A wrong "impossible" is worse than a wrong "works": the second gets caught by the
next run, the first silently excuses the work forever. Before using the marker:

1. Run the gate (`make display-acceptance-linux`, `make test`, the tool's own command) and read the result.
2. `grep` the docs for an earlier pass — evidence ages better than assumptions.
3. `command -v` the tool it needs, and say which one is missing.
4. Then classify honestly: **hardware**, **software not installed**, **data file we do not have**, **work
   nobody has written**, or **a different operating system**. Only the last two are about the machine.

The mistake, its cost and the checklist are recorded in
[`handoffs/2026-11-25-false-unrunnable-claim.md`](handoffs/2026-11-25-false-unrunnable-claim.md).

## What is verified natively on this host

`make display-acceptance-linux` **PASSES**: native X11 window, OpenGL renderer, EWMH fullscreen and resize,
XTest pointer motion/press/release, a keyboard event, an application state transition, and a captured
screenshot — 675 frames in 8.042 s, 1366x768, evidence in `build/display-acceptance/linux-x11/`
(`application.log`, `host.log`, `presentation.png`). Native window presentation and the native input path are
therefore **verified for Linux**, not outstanding.

`make text-acceptance-linux` exercises the same thing with a text field: a real X11 window holding a real text
field, typed into with real X key events through `input_process` → the editor host → the workspace field. It types
`abc`, moves the caret with Left, selects with Shift+Left, presses Ctrl+V (the system reader answers **EMPTY**, so
D-E rule 1 stays silent), and deletes the selection with Backspace; the application reports
`{"text":"ac","cursor":1,"clipboard":1,"text_events":3,"handled":7}` and the runner asserts it. That is the text
path proven **at** the event, which no headless test could do.

It has passed four times in a row on an idle machine and failed once in a batch of three while `cppcheck` saturated
the CPU. The run now reports `text_events` (frames carrying committed text), so a failure tells you which thing
broke: the runner exits `FAIL-TOOL` when no text events arrived at all, and only blames the product when they did
arrive and the field is still wrong.

## Acceptance still outstanding — grouped by what actually blocks it

Group A is **not** marked `Must do`: it is work this host can do today, and calling it blocked is the mistake
this section exists to prevent. Groups B and C carry the marker.

### A. Do it **here** — no new dependency, just work nobody has written

| Item | What it needs |
|---|---|
| A **foreign** clipboard owner, including a non-text clipboard | **Text: done 2026-11-28** — `tools/display-acceptance/x11_clipboard.py` takes the X `CLIPBOARD` selection from the driver's own process and answers `TARGETS`/`UTF8_STRING`/`TEXT`/`STRING`, and `make text-acceptance-clipboard` asserts that a paste arriving from it lands in the field ("abc" with "b" selected, `Ctrl+V` → `aXYc`, `clipboard: 0` = OK). Taking the selection also made the *empty* case hermetic, because the same process can offer zero bytes instead of whatever the desktop held. **Still open:** a non-text/image clipboard (offering `image/png` and proving the application refuses it rather than pasting bytes). |
| Make `text-acceptance-linux` reliable under load | It passed four times running on an idle machine and failed once in a batch of three while `cppcheck` saturated the CPU. The runner separates `FAIL-TOOL` (no keys arrived) from a product failure and reports `text_events` — but *why* heavy load loses keystrokes is still unexplained. **2026-11-28:** the checks now run on private displays (`DISPLAY_TEST_ISOLATION.md`), which removes focus stealing from the picture; whether load-related keystroke loss survives that change is **unverified** — the suite has not been run under saturation since |

### B. Blocked on something installed, not on the machine

| Item | What is missing |
|---|---|
| A representative CJK IME: composition in braces, commit replacing it, cancel discarding it, focus change leaving nothing | No input-method daemon and no engine: `ibus-daemon` and `fcitx5` are absent, and `/usr/share/ibus`, `/usr/lib/ibus`, `/usr/lib/fcitx5` and `/usr/libexec/ibus*` do not exist. Needs packages |
| Multilingual layout tests and benchmark/stability budgets under a real CJK face | No face in a format `fontconv` reads. The only CJK faces installed are X11 **PCF/OTB bitmaps**: four typefaces (`12x13ja`, `18x18ja`, `18x18ko`, `k14`) as seven files, at 12x13, 14 and 18x18. The project's cell is 8x8 and `assets/fonts/` does not exist. Needs a font file or a PCF conversion path |

### C. Needs another machine

| Item | Why |
|---|---|
| Windows keyboard, clipboard and IME acceptance | There is no Windows host here. This is the only item that is genuinely about the hardware available |

Everything the phase claims *is* covered by `make test` (**98 runners / 1106 tests, 0 failures**), the frame
checksums, the matrix, `standards-core`, cppcheck, the containerised leak gate and the display-acceptance run
above, and each increment's record in
[`V1_6_TEXT_Q1_PLAN_2026-11-25.md`](V1_6_TEXT_Q1_PLAN_2026-11-25.md) says what it does and does not establish.

## Failure reporting

Use the outcome taxonomy and investigation procedure in
[`VERIFICATION_POLICY.md`](VERIFICATION_POLICY.md). Missing native runners,
containers, display servers, controllers, or supported analysis tools are incomplete
platform evidence. They cannot be recorded as pass and do not imply product failure.
