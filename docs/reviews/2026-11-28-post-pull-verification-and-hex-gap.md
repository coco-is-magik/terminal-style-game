# Post-Pull Verification and the `.hex` Gap — 2026-11-28

## Provenance and status

**Measurement, not decision.** This records what one machine found after fast-forwarding `dev` from
`b632998` to `ed6388c` (five commits authored elsewhere on 2026-11-28: the block-cache/atlas
deletion, `font_hex`, `glyph_missing`, `text_utf8`/`text_bidi`/`text_edit`, `ui_text`, UTF-8 in
`grid_print`, clipboard, IME, and the Linux X11 acceptance harness). Two of the findings change what
the V1-5 record may claim; nothing here overturns a decision.

## What was verified, and how

| Gate | Command | Result |
|---|---|---|
| History | `git merge --ff-only origin/dev` | fast-forward, `HEAD == origin/dev == ed6388c`, tree clean, `0 5` divergence |
| Environment | `make` | **failed first**: `No rule to make target 'vendor/src/utf8proc/utf8proc.c'` — `vendor/` is gitignored, and this machine had no utf8proc. Fixed by cloning `v2.12.0` exactly as `vendor.sh` pins it |
| Standards | `make standards` | 10 PASS/OK, including *every focused test source is included in `make test`* and cppcheck |
| Build | `make -j4` | clean under `-Wall -Wextra -Wpedantic -Werror` |
| Tests | `make test` | **98 runners, 98 `[  PASSED  ]`, 0 failures** (was 88 runners at `b632998`) |
| Parity | `make matrix` | **7/7** — seven modes, not eight, because `USE_GLYPH_CACHE` left with the deleted cache |
| TTF conversion | `fontconv --convert misaki-gothic` on the real 2021-05-05 archive | 7,171 glyphs, 0 refused, digest `5e85b3e4a2912e0ce386a26ec243422eb58bbd603691feb0518b7aaa52dac863` — **byte-identical to the pre-pull record**, so the converter's five-hundred-line growth did not disturb the TTF path or the set format |
| Runtime, no set | `ascii-fps --smoke-test` | `{"smoke":"ok",...}` |
| Runtime, real set | `ascii-fps --smoke-test` with the 7,171-glyph Misaki set at `assets/fonts.tsgfont` | `glyphs: loaded 7171 glyphs`, then `{"smoke":"ok",...}` |

## Finding 1 — the real `unscii-8.hex` does not convert, and the reachable figure is 2,840, not 3,191

The V1-5 record lists the unscii conversion as unrun, "not to be claimed". It has now been run, and it
refuses — twice, for two different reasons, in the same file:

1. **Line 1** is `00000:` followed by **32** hex digits — U+0000 as an 8×16 glyph. Of 3,191 lines,
   3,190 carry 16 digits and exactly this one carries 32. `font_hex` requires exactly 16 and refuses
   the whole file. The refusal code is `LINE_SYNTAX`, not `LINE_WIDTH`: the row loop consumes 16
   digits, then line 117 sees the remaining 16 as trailing junk. The decision is right; the code names
   the wrong cause, which slows diagnosis.
2. **351 lines are above U+FFFF** (U+1D300 … U+1FBF9). `GLYPH_SET_MAX_CODEPOINT` is 0xFFFF, so
   `fontconv` refuses at line 2,840 with `CODEPOINT_RANGE (U+1D300)`. The ceiling is the accepted
   `GLYPH_SET` decision, not a defect — but it means **"unscii-8 converts to 3,191 glyphs" is
   unreachable by construction**: the BMP-legal maximum is 3,191 − 351 = **2,840** glyphs, which is
   48 + 2,840×16 = **45,488 bytes**, not the 51,104 the record derives from 3,191.

Measured, with that one blank line normalised to 16 digits and the above-BMP lines dropped:
2,840 glyphs, 45,488 bytes, digest `a04f622c5abbe9f765b4cc87b0dc1e0acd01500b032339edbbf176ffe85edfbf`,
two independent runs byte-identical; `--check-set` renders `A` upright (`..####..` on row 2 — a wrong
bit order would mirror it), U+2588 solid, and **U+3042 missing → the derived sentinel**, which is the
first time the magenta-on-red `X` has been observed on a real converted set rather than a fixture.

The gap is therefore not in the reader, which behaves correctly on data that satisfies its contract.
It is that **no documented, reproducible way exists to convert the file as shipped**, and the record
carries a figure (3,191 / 51,104) the format's own ceiling cannot reach.

## Finding 2 — the X11 acceptance gate is not hermetic, and its two failures here are both environmental

`make text-acceptance-linux` was run twice on this machine:

- **On the live desktop (`DISPLAY=:0`)**: the app's own report was
  `{"text":"a/home/danbo/danbo-scripts/remote-desktop stoc","length":46,"cursor":45,"clipboard":0,"text_events":3}`.
  `xclip -o -selection clipboard` returns `/home/danbo/danbo-scripts/remote-desktop stop`. The field
  contains the **host clipboard**, pasted by the script's Ctrl+V. The script assumes the clipboard is
  empty (D-E rule 1) and asserts `"clipboard":1`; on a desktop where it is not, the run ends in
  `FAIL-PRODUCT` — a product alarm raised by host state. The harness distinguishes `FAIL-TOOL` for
  harness problems but cannot detect this one.
- **Under a private `Xvfb :77`** (1024×768×24, started and trap-killed inside one bounded command;
  no server left behind, `pgrep -c Xvfb` → 0): the app started and ran, but the driver reported
  `RuntimeError: window not found: ASCII FPS Prototype` after ten seconds, and the script correctly
  said `FAIL-TOOL: no text events reached the window`. Under a bare Xvfb with no window manager or GL,
  SDL3 presents no window the driver can find.

So on this host the gate is **unverified in both directions**: live desktop contaminates it, Xvfb hides
the window. That is an environment finding, not evidence about the text path. The text path's own
evidence stands on the 98-suite run (`test_text_utf8`, `test_text_edit`, `test_text_bidi`, `test_ui_text`,
`test_text_acceptance`'s logic) plus the live-desktop run's partial success: **three text events did
reach the field**, and Backspace did delete a character, which is the plumbing the harness exists to
prove.

## Resolution — both findings closed the same day

**Finding 1 is fixed in code and re-measured on the published file.** Two changes, both in the path
that owns them rather than in a shell pipeline:

- `font_hex` now classifies what follows the eight rows a cell holds: more rows than a cell is
  `LINE_WIDTH` (it used to be reported as trailing-junk `LINE_SYNTAX`, which sent the reader looking
  for a stray character), and extra rows that are **all zero** are accepted, because blank rows carry
  no pixels and cannot change what is drawn. That is exactly unscii's U+0000.
- `font_hex_parse_bmp_only` plus `fontconv --skip-above-bmp` drop codepoints a 16-bit cell cannot
  address **and report how many**. Refusing remains the default; the drop is a caller's explicit,
  counted decision.

Measured on `unscii-8.hex` as published, unedited, with `--hex --skip-above-bmp`:
**2,840 glyphs, 45,488 bytes, `dropped 351`**, two runs byte-identical, `--check-set` rendering `A`
upright. Its set digest is `0eaae021c214cc80fed71be8423decdf75a3886816479efb9c980c441c8cf5be` — and it
differs from the hand-filtered run's `a04f622c…` only in the 48-byte header, which carries the source
file's provenance digest; `cmp -i 48` shows the glyph payloads **byte-identical**. Two independent
routes — an awk pre-filter and the tool's own policy — therefore agree on every glyph.

**Finding 2 — resolved for the clipboard, and the reason it was failing is now a documented cost.** The
harness takes the X `CLIPBOARD` selection from the driver's own process (`x11_clipboard.py`), so the
clipboard's content is part of the test instead of a property of the desktop. Two cases exist:
`empty` offers zero bytes and `paste` offers `XY` from another process. Observed results on the desk
this was written on — whose own clipboard held a file path — were `ac`/`clipboard:1` for `empty` and
`aXYc`/`cursor:3`/`clipboard:0` for `paste`, i.e. the paste replaced the selected `b` and the read
returned OK. Before ownership, that same desk produced `FAIL-PRODUCT` on the `empty` case.

What is *not* resolved is the harness's footprint, and it deserves to be stated plainly because it was
the reason the gate was being run repeatedly: **the run owns the machine's keyboard focus while it
runs**. It calls `XSetInputFocus` and types through XTest, so keys typed during the run go to the test
window, and a window manager that moves focus mid-run sends them elsewhere and yields a failure that
says nothing about the product. It is deliberately outside `make test`, and it is not a gate to loop on
a machine in use. Running it beside other work needs a private X server it can focus inside; a bare
`Xvfb` was tried earlier and the application presented no window the driver could find, so that is a
piece of work, not a flag.

## New measurement — a CJK face does not arrive free

Installing the real face as V1-5's multilingual item asks (`assets/fonts.tsgfont`, the 7,171-glyph
Misaki set) changes two things on this host, both measured twice:

| Workload | Without a face | With the 7,171-glyph face |
|---|---|---|
| `make benchmark` (`--benchmark-raycast 5`) | worst 1.57 ms, `ideal` | worst 1.39 ms, `ideal` |
| `make stability` (`--stability-test 30`) | min spare **+1.84 / +5.71 ms** | min spare **−2.38 / −5.98 ms** |
| framebuffer checksum | 243293914 | 2542646534 |

The throughput workload is unmoved; the **worst frame** of the stability run goes from keeping 2–6 ms
of spare to overrunning the deadline by 2–6 ms, consistently in four runs. The checksum change is
expected — the face covers ASCII, so ASCII is now drawn from Misaki's own bitmaps rather than
`font8x8_basic`, which is I2's rule working. Whether the overrun is a budget failure or this host
(NFS workspace, live desktop) is the question the agreed measuring host exists to answer; it should
not be recorded as passing on this evidence.


**Correction, same day.** The paragraph that stood here said no code was found incorrect. That was true
of the first pass and false by the end of it: widening the leak gate found three defects, two of them in
modules this programme wrote. They are recorded below, because a record that stops at "no code was found
incorrect" would repeat the mistake the 3,191 figure made — a claim outliving its evidence.

## Defects found by widening the leak gate

The canonical gate covers two runners (`test-core`, `test-decal-io`) because this host's `-march=native`
build emits AVX-512, which valgrind cannot execute (`vex amd64->IR: unhandled instruction`, `0x62` =
EVEX, exit 132). Widening it to the fifteen glyph/text runners inside the same image — same mounts, same
valgrind flags — found:

| Defect | Where | Consequence |
|---|---|---|
| Entry bytes 13–15 never written | `glyph_set_write` | every set file carried 3 uninitialised bytes per glyph (21,513 for Misaki); determinism held only because fresh `malloc` returns zeroed pages |
| Second nibble read before the first was validated | `sha256_from_hex` | an odd-length `sha256=` value read one byte past its terminator |
| `<cmocka.h>` without the stdarg/stddef/setjmp preamble | 3 test files | invisible on the host, a hard compile error in the container image |

The first is the one that matters: the format documents those bytes as "reserved, zero", and
"byte-identical digest across runs and sessions" is a recorded verification — so the guarantee was
resting on allocator behaviour. Mutation-verified both ways: with the `memset` removed and
`MALLOC_PERTURB_=165` the Misaki digest is `48232812…`; with it, `5e85b3e4…` (the recorded value) under
the same pattern. Regression tests pin both fixes: the writer must zero the reserved bytes in a buffer
pre-filled with `0xA5`, and a short hex value must be refused without touching the output buffer.

Also worth naming: a first attempt at widening ran valgrind over binaries that `make matrix`'s clean had
deleted, so every "0 findings" was an absent-binary artefact. Every number above comes from a run that
checked the binaries existed first, and the widened gate now reports **15/15 runners clean**.

