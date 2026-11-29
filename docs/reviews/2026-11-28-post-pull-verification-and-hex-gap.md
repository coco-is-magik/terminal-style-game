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

**Finding 2 stands, and it is not a code problem.** The X11 text gate remains unrunnable here for the
two environmental reasons already recorded. Both host-doable acceptance items (a foreign clipboard
owner, typing into the editor's fields) would be *unverified code* on this machine, so they are left
undone rather than written blind.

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


Nothing in the code was found incorrect. Every refusal observed was a documented rule firing on input
that violated it; every green gate covers the work that landed. The two findings are about *reach*:
one input file that cannot be consumed, and one acceptance gate that cannot run hermetically here.
