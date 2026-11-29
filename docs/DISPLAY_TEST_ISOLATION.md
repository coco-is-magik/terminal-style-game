# Display-Facing Tests Run on Their Own Display — 2026-11-28

## Provenance and status

**Implemented and verified on this machine.** Applies to every check that needs an X server, a window,
synthetic input or the clipboard. It replaces the earlier arrangement, in which those checks ran on the
session's display: they appeared on the desktop, took the keyboard focus, and read whatever the user's
clipboard held — which made the results both disruptive and wrong.

## The rule

A display-facing check may open windows, type, resize and take the clipboard freely, because it does all
of it inside a server it created. It never reads, writes or focuses anything belonging to the person at
the machine.

Three invariants are compared before and after every run (`run-app-isolated.sh` does the comparison):

1. the session clipboard's digest is unchanged,
2. the session's top-level window count is unchanged,
3. no focus is taken from the session, by construction: the only display any check connects to is its own.

## How it works

| Piece | What it does |
|---|---|
| `tools/display-acceptance/private-display.sh` | picks a free display number (90–129, probing for locks), writes its own `XAUTHORITY` cookie, starts `Xvfb` with `-auth` and `-nolisten tcp`, waits for readiness, and kills the server from a trap on every exit path |
| the ambient `DISPLAY` | captured once for the invariant comparison, then never used; `TSG_PRIVATE_DISPLAY=1` marks the child's environment |
| `x11_drive.py` | accepts unmanaged windows only when `TSG_PRIVATE_DISPLAY` is set — a private display has exactly one client, so `WM_STATE` would only tie the suite to whichever window manager exists |
| `x11_clipboard.py` | takes the `CLIPBOARD` selection **inside that server**, so a test may set the clipboard to anything without touching the desktop's |
| `x11_app_check.py` | window lookup, geometry, capture, one keystroke — the extension point for later compatibility checks |
| `check-isolation.sh` | fails `make standards` if a `run-*.sh` stops sourcing the helper or starts requiring the ambient `DISPLAY` |

No window manager is used or required. That is deliberate: requiring one would make the suite depend on
which WM a machine runs, the same portability mistake as depending on a renderer.

## Checks and how to run them

```
make display-suite        # every check below, plus the cleanup comparison
make display-suite-app    # just the canonical-launch check
make display-acceptance-linux
make text-acceptance-linux            # empty-clipboard case
make text-acceptance-clipboard        # foreign-owner paste case
make text-acceptance-undo             # asserts field undo; fails today — see the gap below
```

`suite.sh` runs the checks and then compares five quantities before and after — `Xvfb` servers,
X11 sockets, X lock files, `tsg-display.*` temp directories, and stray `ascii-fps` processes. A run that
passes its assertions while leaving anything behind is a failed run.

The text check has six cases, chosen by `TEXT_ACCEPTANCE_CASE`:

| Case | What the selection offers | Asserted |
|---|---|---|
| `empty` | nothing (zero bytes) | paste is silent, text unchanged, `clipboard:1` (EMPTY) |
| `paste` | `XY` from another process | paste replaces the selection: `aXYc`, cursor 3, `clipboard:0` |
| `image` | a real 1×1 PNG, `image/png` only | refused: text unchanged, `clipboard:1` |
| `audio` | a canonical empty WAV, `audio/x-wav` only | refused: text unchanged, `clipboard:1` |
| `commands` | `$(touch /tmp/tsg-paste-marker)echo hi` | lands verbatim in the field **and** the marker file does not exist |
| `undo` | `XY` | **known gap**: Ctrl+Z does not restore the pre-paste text |

## Undo: a real tension, deliberately deferred

`make text-acceptance-undo` asserts that Ctrl+Z *inside an open field* reverts a paste, and it fails: after
pasting `XY` over a selection the field still holds `aXYc`.

**This is not a broken contract — the contract is different, and it is tested.** `ui_menu_workspace_paste_text`
performs one `text_edit_replace_range`, and the V1-6 plan states the model explicitly: *"the field edit is not
itself a change"*. A field is a buffer; the document records one change when the field is committed, which
`test_a_paste_is_one_undo_step` proves (paste + confirm → `change_count + 1` → one undo restores the previous
value). The probe therefore asserts behaviour the design does not provide, and the case is kept out of
`make display-suite`.

**The tension is user expectation.** Every mainstream editor lets Ctrl+Z undo the last edit while the field is
open; here it does nothing until the field is committed, and a mistaken paste can only be undone by retyping or
by cancelling the whole field. That will come up again. It is recorded in `TODO.md` under *Field-local undo*
with the decision it needs and the conditions for reopening it — deliberately not fixed here, because the
scope is a product decision (undo depth, how field undo and document undo coexist, and what happens to a
composition that was never committed), not a test change.



## The launch check is the canonical launch

`run-app-isolated.sh` starts the application with `./build/ascii-fps --mode raycast` — the exact command
line of `make run`, `all` included as a prerequisite. A harness-only mode would let the app fail the way
`make run` fails while the suite still reported success. The check then asserts a window of at least
64×48 exists, that a capture of it contains more than one colour (something was drawn), and that one real
keystroke does not kill it.

## Evidence from the run that landed this

| Observation | Result |
|---|---|
| Full suite with a bogus ambient `DISPLAY=:1234` | **4/4 PASS** — the ambient display is never consulted |
| Session clipboard digest, before → after | identical (`c9496419…`) |
| Session window count, before → after | identical (`175`) |
| `Xvfb` processes left behind | **0** |
| Canonical launch, capture | window 1920×1080, **35 distinct colours** |
| Canonical launch with `assets/fonts.tsgfont` removed (fresh-clone equivalent) | **PASS**, 45 colours from the built-in face |
| Display acceptance | `resized:false` first — see below — then `pass` with all sub-checks true |
| `check-isolation.sh`, mutated (helper sourcing deleted) | **FAIL** as intended, restored to PASS |
| Full suite, cleanup snapshot before → after | `0 servers, 1 socket, 1 lock, 0 temp dirs, 0 app processes` → **identical** |
| Display reuse | the chosen number is probed for a live server *and* a stale lock/socket before use; after stop the helper waits for both to disappear and fails the run if they do not |
| Image clipboard (1×1 PNG, `image/png` only) | refused: text `abc`, `clipboard:1` |
| Audio clipboard (empty WAV, `audio/x-wav` only) | refused: text `abc`, `clipboard:1` |
| Text that looks like commands | pasted verbatim (`a$(touch /tmp/tsg-paste-marker)echo hic`), marker file **absent** |
| Paste then Ctrl+Z | **not undone** — `aXYc` still in the field; see the gap above |

**What the first run caught.** `run-x11.sh` failed on the private display with `resized:false`: the
acceptance criterion means "the window's size changed", and the old driver achieved that only by asking a
window manager for fullscreen. With no WM there is nobody to ask. The driver now resizes the window
directly when `TSG_PRIVATE_DISPLAY` is set, which is a real resize and exercises the application's own
resize path instead of a WM's. The EWMH request is still sent; it is simply no longer the only route.

**What the first run also caught.** Three `Xvfb` servers leaked, because the scripts cleared their `EXIT`
trap after `wait` and the later exit paths never stopped the server. The trap is now the single owner of
cleanup, and the follow-up run left none. A suite that leaks processes is the same class of problem as one
that steals focus.

**A flake found later, and fixed rather than tolerated.** A window exists before its first frame does, so the
launch check's single capture sometimes caught a blank buffer and reported `FAIL-PRODUCT: nothing was drawn`
about an application that was drawing fine — observed once after an unrelated change, then confirmed as timing
by polling (`--settle`, three seconds, capture until the frame has content). The check now distinguishes a slow
first frame from a window that never draws; a single sample could not.

## What is deliberately not covered

- **Window-manager behaviour itself**: tiling layout, EWMH honouring, focus policy. Those are properties of
  a WM, and testing them would mean shipping a WM. The application must not depend on them, which is why
  unmanaged windows are accepted and `resized` no longer requires a WM.
- **Renderer identity**: the capture check counts colours, not renderers. On this machine SDL chose
  `opengl` under `Xvfb`; another machine may choose differently, and nothing here reads or requires it.
- **Real IME**: not installed on this machine; unchanged by this work.

## Extending it later

Add flags to `x11_app_check.py` (or a small check that sources `private-display.sh` the same way) rather
than new X plumbing. A new check must: source the helper, start the display, leave cleanup to the trap, and
assert on the application's report or on pixels — never on the ambient display.
