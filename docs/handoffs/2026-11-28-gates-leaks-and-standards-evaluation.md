# Handoff — the gates, the leaks, and a standards evaluation — 2026-11-28

## What happened

The V1-6 work was finished increment by increment, and each increment's verification line was written when it
landed. Over the following days those lines aged badly in a way that mattered: a sentence got truncated by a bad
write, numbers from one tree were quoted under another, and a whole batch of gate claims (`make style`,
`make leak`, `make matrix`) belonged to code that no longer existed — while the final acceptance harness sat on
the tree with **no** gate run against it at all.

The owner's instruction was blunt and correct: stop editing, work out what was actually done, and then evaluate
the two things that matter — **leaks** and **coding standards**. This document is that evaluation, plus the
record of what the numbers really are.

Everything below was produced on one idle machine, in one sitting, with nothing else running (the CPU load from a
concurrent `cppcheck` had already been shown to break the text harness, so the runs were serialised).

## The gates, run on the current tree

| Gate | Result | Evidence |
|---|---|---|
| `make test` | **98 runners / 1106 tests, 0 failures** | `/tmp/gate_test_final.log` |
| `make standards-core` | **6/6 PASS** | unsafe calls, project structure, test inventory, legacy symbols, renderer APIs, workbench boundaries |
| `make style` (cppcheck over all of `src`) | **PASS** | `/tmp/gate_style_final.log` |
| `make leak` (containerised valgrind) | **PASS — `reason=memcheck-clean`** | `0 bytes in use at exit`, `All heap blocks were freed -- no leaks are possible`, `0 errors`, 1,516 allocs / 1,516 frees |
| `make matrix` | **7 PASS / 0 FAIL** | `/tmp/gate_matrix_final.log` |
| `make check-ui-workbench-frame` | **PASS — checksums match** | ASCII frames still byte-identical |

The logs live in `/tmp` and will not survive a reboot; the numbers are reproduced here so the record does. Nothing
in `src/` was changed to produce them — the tree those gates describe is the tree that was evaluated.

## Leaks

The gate is clean, and four places that own memory were read rather than trusted:

- **`src/platform_clipboard.c:57-68`** — `SDL_GetClipboardText()`'s string is `SDL_free`d on the `OK` *and* the
  `TOO_LARGE` path; the `!text` early return has nothing to free. Balanced.
- **`src/text_utf8.c:50-78`** — the only other allocation in the new code. `utf8proc_map`'s buffer is freed
  exactly once on all three exits (negative length, buffer too small, success). No double free, and the
  too-small path writes nothing before returning — capacity is a refusal in this codebase, never a truncation.
- **`text_bidi.c`, `ui_text.c`, `text_edit.c`, `text_acceptance.c`** — allocate nothing at all; every buffer is
  fixed. Stack cost is trivial: `UI_DOCUMENT_CONTENT_CAPACITY` is 256, so the largest local is 256×6+8.
- **`text_acceptance_destroy`** calls `ui_menu_workspace_clear`, so the workspace cannot outlive the run.

**The scope caveat that stops "no leaks" from being a stronger claim than it is:** `make leak` valgrinds the
**test binaries** (the runner that printed the summary had 62 tests), not the SDL application. Nothing in this
repository valgrinds `app.c` — `SDL_Init`/`SDL_Quit`, the renderer, the clipboard read, `SDL_StartTextInput` and
the X11 path — and it cannot inside the display-less container. So the gate is silent about exactly the code that
the clipboard and IME increments added to the application. This is the real hole in leak coverage; it is not a
failing, and closing it needs a headless or X-forwarded valgrind run, not another test.

## Coding standards

The automated side is clean: those six `standards-core` checks are the enforced rules (no banned unsafe calls, C
and Make only, warnings-as-errors, every focused test registered in `make test`, no deprecated symbols or renderer
entry points in production, workbench boundaries intact). Reviewing the new code against the conventions the
surrounding modules actually follow turned up four things the gates cannot see, plus one requirement gap. They
are recorded, **not** fixed — the owner's instruction was to stop changing the tree, so the decisions stay theirs.

1. **`text_acceptance.c:120-131` hides half the results.** `acceptance_result_name` ends with
   `default: return "OTHER";`, so **7 of the 14** `UiMenuWorkspaceResult` values (`CATALOG_FAILED`, `LOAD_FAILED`,
   `INVALID_NAME`, `SAVE_FAILED`, `HISTORY_FULL`, `OK_DURABILITY_WARNING`, and one more) report as `OTHER`. Its
   siblings written in the same phase are exhaustive with no `default` — `ui_text_result_name`
   (`src/ui_text.c:10-20`) and `platform_clipboard_result_name` (`src/platform_clipboard.c:10-19`) — which also
   keeps `-Wswitch` able to fail the build when the enum grows. The current key script cannot reach the hidden
   values, so this is a reporting blind spot rather than a live bug; it is the same shape as the I7 defect, where
   a reason existed with nowhere to show itself.
2. **The harness window draws something other than the field it reports.** `text_acceptance.c:69-84` appends the
   caret as a literal `_` at the *end* of the string while the run reports `cursor:1`, and it prints the word
   `selection` instead of showing the selected span. Cosmetic — the assertion reads JSON — but a human watching
   the run is being told something untrue about the field.
3. **`text_acceptance.c:75-78` truncates** with `%.120s` / `%.180s` on a 256-byte field. Display-only and
   harmless, but it is the only truncation in the whole phase, in a codebase whose rule is "refuse, never
   truncate". Either justify it in a comment (display is not data) or remove it.
4. **Quiet failure paths.** `text_acceptance.c:95` returns 1 with no JSON at all when `renderer`/`grid` are NULL,
   and a failed `SDL_StartTextInput` (`:98`) still prints a result line that is indistinguishable from "the keys
   never arrived".

### The requirement gap, which is not a style question

`text_utf8_normalize_nfc` has **no production caller** — only `tests/test_text_utf8.c:81`. Authored text is
validated, never normalised, so two visually identical strings stored decomposed and composed stay unequal, and
`docs/V1_6_TEXT_Q1_PLAN_2026-11-25.md:52` ("Strict UTF-8, canonical NFC and bounded clusters already exist and
are tested") reads as if documents were NFC when what is true is that the *capability* exists and is tested.
Either the ingest path should call it, or the claim should say "available, not applied". This was missed in the
increment that added `ui_text`, because the tests exercised the function directly and nobody asked who calls it.

## The text acceptance harness, and what the failures were

`make text-acceptance-linux` drives a real text field with real X keys through `input_process` → the editor host →
the workspace field. It passed **four times in a row on an idle machine**, each run reporting
`{"text":"ac","cursor":1,"clipboard":1,"text_events":3,"handled":7}`, and it failed **once in a batch of three
while `cppcheck` was saturating the CPU**. Raising the run duration from 10 s to 20 s was not the fix; an idle
machine was.

An earlier version of this record said "flaky, cause unproven" and left it there. The application now reports
`text_events` (frames carrying committed text) and `handled` (frames the editor consumed), and the runner exits
**`FAIL-TOOL: no text events reached the window`** when the keys never arrived — so the next failure says whether
the harness broke or the product did, instead of costing another hour of guessing. The *why* of load-dependence
is still unexplained; treat a failure on a busy machine as a tool problem until it isn't.

What the harness still does not do: **a foreign clipboard owner**. The reader is exercised and answers `EMPTY`;
the driver can own the X `CLIPBOARD` selection itself (it is already an X11 client through ctypes) and answer
`SelectionRequest` for text and an image type. That is work, not hardware, and it is the cheapest remaining
native evidence in this phase.

## What was corrected, and what was wrong with it

Five claims were false or misleading, all written by me, all now fixed in the documents they lived in:

- **A truncated sentence.** The slice-3 verification paragraph ended mid-list, with an orphaned
  `make leak` fragment stranded at the bottom of a later section — the visible scar of a script write that
  reported success and did nothing.
- **Numbers under the wrong tree.** Slice 3's record quoted *1106* tests together with `matrix`/`style`/`leak`
  results that belonged to the 1105-era tree.
- **A pass count invented from memory.** "Six consecutive passes" went into five documents; the real number was
  four with the current build. Corrected everywhere, because a fabricated count is the same defect as a
  fabricated "unrunnable".
- **Gates claimed, never re-run.** `style`, `leak` and `matrix` had been killed mid-flight; their last pass
  belonged to code that no longer existed. Now genuinely run (table above).
- **Per-increment numbers presented as current.** The plan now says up front that each line records a run at the
  time that increment landed, that the counts rise down the page, and that only the final sections describe
  today.

## Cleanup

`tools/display-acceptance/__pycache__/x11_drive.cpython-314.pyc` had been **committed** — a stray artifact from
importing the driver. It is deleted, and `.gitignore` now covers `__pycache__/` and `*.pyc`. There is no other
Python left in the tree: the one driver is a tool, and the project itself is C and Make.

## State

- Committed earlier (`7382943`, `881ae5c`, `b5624d4`): I2–I7, all three bidi slices including UAX#9 **L4**
  mirroring, and the lifted RTL refusal.
- Uncommitted: the acceptance harness (`src/text_acceptance.{c,h}`, `tools/display-acceptance/x11_text_drive.py`,
  `run-x11-text.sh`), the `--text-field` modifier (`src/app.c`, `src/app_options.{c,h}`,
  `tests/test_app_options.c`, `Makefile`), the `text_events`/`handled` diagnostics, the `.gitignore` cleanup, and
  the documentation corrections.
- **Every gate is green on that tree.** The remaining work, in order: the four standards findings and the NFC
  decision above; the foreign clipboard owner; then the install-blocked items (a CJK IME, a real CJK face for the
  budgets) and Windows, which is still the only item that needs another machine.


