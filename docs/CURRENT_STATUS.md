# Current Status

## Locked visual identity

**Black, White, Red, Green, Blue and flowy, smooth motion** — locked 2026-10-09 in
[`UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md`](UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md) ("Change of
direction recorded 2026-10-09 — the visual identity, locked"). Display surfaces — the authored menus,
the HUD, the transitions and the world — are a black `canvas` (`#05080A`) with white `text_primary`
(`#F2F7F8`), the neutral `text_secondary` fabric (`#A8B4B8`), and the three additive primaries — red
`#FF2B2B`, green `#2BFF4F`, blue `#2B55FF` — as chromatic aberration and nothing else. Motion is one
continuous material: waves travel across the fabric, and a state change surges in and retraces out
instead of cutting between two pictures. Hues the editor-interface roles name outside that identity are
recorded as open reconciliations in that document and in [`TODO.md`](TODO.md).

## Current verified foundation

**2026-11-28 — V1-6's increments are done and the display tests no longer touch the desktop.** All eight
V1-6 increments plus the bidi subset are in, and 1,116 headless cases pass. Every check that needs a
window, synthetic input or the clipboard now runs on a private X server it creates and destroys
(`docs/DISPLAY_TEST_ISOLATION.md`): the session's clipboard digest and window count are unchanged across a
run, and the suite compares servers, sockets, locks, temp directories and stray processes before and after.
The clipboard path is exercised with text from another process, a picture, a sound, and text that looks
like commands (which lands verbatim and does not execute). **V1-6's exit gate is now open only on the CJK
IME** — the native keyboard, clipboard (including a foreign owner) and Linux acceptance all pass — with
Windows parked by the owner and "a real CJK face for the budgets" satisfied by the converted Misaki set.
One product tension is recorded and deferred: Ctrl+Z does nothing inside an open field (see
[`TODO.md`](TODO.md), *Field-local undo*), because the field edit is not a document change by design.

**2026-11-25 — V1-6 has begun: Unicode text reaches the screen.** V1-5 closed all six of its outcomes
(the face is a property of the surface, the missing glyph is loud by property, residency replaced the
cache at 26.8% of the 1 MiB cap, and `utf8proc` v2.12.0 is vendored). V1-6's Q1 plan is approved and its
first three increments are in: `grid_print` decodes UTF-8 grapheme clusters — one cell per cluster,
refusing anything above U+FFFF rather than quietly truncating it; `src/text_edit.*` owns cluster-aware
boundary, Backspace and capacity decisions headlessly (no callers yet, by design); and the chrome now
adopts an installed face **only when that set contains every printable ASCII codepoint**, checked against
the set's bytes rather than the manifest's `coverage=` line, so a CJK-only face cannot turn the menus
into sentinels; and authored `UiDocument` content is now **validated UTF-8** — strict encoding, no
control or format characters, no backslash, and — since the drawing side learned to lay out and mirror it —
right-to-left text is accepted rather than refused (D-C was lifted; bracket *pairing* is still not
implemented and says so in `ui_text.h`), with a
refusal naming the line, column and codepoint because a refusal nobody can locate cannot be fixed.
The editor's own fields gained the caret outcome 3 assumed they had: Left/Right move by cluster (and
still decrease/increase a value outside a text field), Shift extends a selection, Backspace deletes
one cluster or the selection, and a field at capacity refuses the keystroke instead of splitting a
character. Clipboard paste is a single transaction under D-E: an empty
clipboard is silent, a malformed or oversized or unrepresentable paste is refused whole with a byte
offset, and a successful paste is one undo step. IME composition
arrives through SDL's text-input path: it is drawn in braces after the caret, never committed
until the platform reports the commit, and it cannot be left behind by a focus change. Every refusal those paths
produce is drawn in the editor with its reason and byte offset, so a refused keystroke no longer looks
like nothing happening.
`TSG-ASSET-ENV-0001` now names the surface (`world`/`ui`) and keeps a separate report
state per face, because one state serving both would re-report the same gaps forever. On the migrated
host: `make all`, `make test` (**98 runners / 1106 tests, 0 failures**), `make matrix` (7/7),
`standards-core` 6/6, `make style`, `make check-ui-workbench-frame` (checksums match) and the
containerised leak gate (`memcheck-clean`) all pass. V1-6's eight increments have all landed. Native Linux acceptance is **verified** for the window and input path:
`make display-acceptance-linux` passes. A second harness, `make text-acceptance-linux`, types into a real text
field with real X keys and asserts the result — four consecutive passes on an idle machine, one failure in a batch
of three while `cppcheck` saturated the CPU, and the run now reports `text_events` so a failure says whether the
keys arrived at all. One clipboard item is still open — a *foreign* owner for the X selection, which the driver can provide.
Three are marked **Must do**: a CJK IME, a real CJK face for the budgets, and Windows — and only the last is a
hardware limit. The grouping, with the checklist
that must precede the marker, is in
[`PLATFORM_VERIFICATION_PROFILES.md`](PLATFORM_VERIFICATION_PROFILES.md#what-is-verified-natively-on-this-host),
and the mistake that made it necessary is in
[`handoffs/2026-11-25-false-unrunnable-claim.md`](handoffs/2026-11-25-false-unrunnable-claim.md).
The bidi subset D-C deferred is **delivered**: `src/text_bidi.*` resolves paragraph direction and levels 0-2,
applies rule L2, and reorders each row for the cell writer (`grid_print` buffers a row of clusters and writes
visual order, with ASCII frames still byte-identical); mirroring follows UAX#9 **L4** from a curated table that a
test checks against the vendored `Bidi_Mirrored` flag, and the ingest refusal was lifted accordingly. The
documented gap is bracket *pairing* (N0), which no current content needs. The evaluation that closed this phase —
gate results as measured, what the leak gate does not cover, and the standards findings that were recorded rather
than fixed — is in
[`handoffs/2026-11-28-gates-leaks-and-standards-evaluation.md`](handoffs/2026-11-28-gates-leaks-and-standards-evaluation.md).
Records, decisions and deviations are in
[`V1_6_TEXT_Q1_PLAN_2026-11-25.md`](V1_6_TEXT_Q1_PLAN_2026-11-25.md).

**2026-11-25 — host migration.** The working tree was copied to a different machine. History, tracked
files and the older baseline were intact; the copied `build/` artifacts were not usable (compiled for
a wider x86-64 ISA than the new host provides) and were discarded and rebuilt locally. The first clean
rebuild exposed one defect that had been hidden since 2026-11-07 by a missing header dependency in the
test build: `test-r9-optical-semantics` still asserted the pre-2048×1024 cell count. The expectations
were corrected; no production source changed. On the migrated host `make all`, `make test`
(**91 runners / 1005 tests, 0 failures**), `make standards`, `make matrix` (8/8) and smoke all pass.
Full evidence, the runtime caveat for the cppcheck gate, and the remaining unverified gates are in
[`handoffs/2026-11-25-host-migration-and-suite-recovery.md`](handoffs/2026-11-25-host-migration-and-suite-recovery.md).

**Roadmap position, 2026-11-25 — superseded by the paragraph above; kept as the record of where V1-5
stood before it closed.** V1-5 is the active phase. V1-0 through V1-4 are closed, with
V1-3 carrying one outstanding item (the display-backed native review of pointer motion) and V1-G
running beside the chain with M0 and M1 complete. **V1-5 (glyph identity, raster service, cache,
mandatory SMC migration)** has landed its converter, font manifest, fit policy, resolver, glyph-set
format and loader, and the cell-identity migration: `Cell.glyph` is a 16-bit codepoint, `Cell` is 10
bytes, and `CellState` remains exactly 64 bits, so the SMC batch kernel and every tracker mode are
unchanged in shape. Outcomes 1, 3 and 5 of that phase are done, 2 is partly done (`utf8proc`
normalization/segmentation is its own increment), and 4 and 6 are open. V1-6 and V1-7 stay blocked
until the V1-5 exit gate passes. The remaining work, its order, and the amendments it makes to D7 and
D8 are in
[`V1_5_GLYPH_FACE_FALLBACK_AND_CACHE_PLAN_2026-11-25.md`](V1_5_GLYPH_FACE_FALLBACK_AND_CACHE_PLAN_2026-11-25.md).
This file previously did not mention V1-4 or V1-5 at all; that gap is why the position had to be
reconstructed from the decision records.

**2026-10-19 — editing workspaces.** The game-flow workspace is now a deterministic node graph and
the authored-Menu workspace is preview-first on the workbench palette. Both use the shared editor
panel module; the R12 controllers, mutations, history and Save/Discard behaviour are unchanged. An
interaction pass replaced the flow workspace's three-screen `NODES → CONNECTIONS → TARGETS`
descent with a node `INSPECTOR`: the selected node's ports and explicit `+ Add node…` /
`- Remove node` actions share one cursor, `Enter` acts on the focused row, `Backspace` disconnects
a port, and the destination choice is a centred `CONNECT '<port>' TO…` modal. The workspace opens
on the selected node's inspector; `Left/Esc` shows the `NODES` list. It clears
to the black canvas, the graph highlights the focused port's edge, the inspector row owns the only
moving perimeter, and short (200%-scale) viewports keep the focused action and `A=add` hint
visible while dialogs stay below the header. `A` is the explicit Add action and refuses with a
header reason when every port is connected. Focused ASan/UBSan runs also found and fixed a
stack-use-after-return in the authored-Menu test mode's preview theme, which now lives in
`UnifiedEditorState`. See
[`reviews/2026-10-19-editor-workspaces.md`](reviews/2026-10-19-editor-workspaces.md). Every
editor dialog now draws on the same shared panel — the selected choice is framed rather than
marked with `>`, long prompt text wraps instead of being cropped, and the block keeps clear of the
footer — and in the flow workspace's `NODES` step a click on a node box selects that node; see
[`reviews/2026-11-06-edit-dialog-panels-and-graph-pointer.md`](reviews/2026-11-06-edit-dialog-panels-and-graph-pointer.md).
The first two phases of the pointer model also landed: every editor pointer surface takes
its rectangle from the painter's own geometry (removing the literal origin that misplaced
authored-Menu test clicks), pointer hover marks the element and node a click would take,
and a grabbed drag pans the game-flow view without touching the document; see
[`reviews/2026-11-06-pointer-region-contract.md`](reviews/2026-11-06-pointer-region-contract.md).
The rest of this page's verified foundation remains as recorded below.

R12 is Verified and closed as of 2026-09-11. R0–R12 are verified roadmap
foundations, not a claim that the editor or game-making experience is
feature-complete.

The latest closeout evidence is in
[`reviews/2026-09-11-roadmap-r12-closeout.md`](reviews/2026-09-11-roadmap-r12-closeout.md).
R12 implemented the authored game-flow and responsive UI/menu-authoring
foundation through I1–I17, including the post-review correction rounds. Final
manual hierarchy and Flow display-backed checks passed on 2026-09-11. Test-mode
pointer activation remains deferred; keyboard Enter is the accepted R12 Test-mode
activation path.

## Next safe action

The dependency-aware roadmap from the verified R0-R12 foundation through v1.0 was
accepted on 2026-09-14. **V1-0 — Baseline, required-platform remediation, and
evidence reconciliation** is Verified and closed as of 2026-09-16. B0/C1, W1-W5,
native Linux display/input acceptance, P1-P3 performance work, byte inventory, and
mirror disposition are complete.
Native Windows verification is deliberately limited to two product checks under one command:
strict `make all` compilation and complete `make test` execution. On 2026-09-15 the single
`PROFILE_VM_NAME=win10-survey make platform-test-windows` invocation passed strict application
compilation and all 64 test runners (the suite count at that checkpoint; the
current Linux aggregate on the migrated host is 91 runners / 1005 tests, measured
2026-11-25). The runner starts the VM only
when it is off and never stops it. Windows VM benchmarks, stability workloads, standards,
sanitizers, binary inspection, smoke, and SPICE/display automation are outside this scope. The
previous expanded Windows procedure and its acceptance-only F6/F7 controls were removed. Its VM
performance measurements are non-qualifying and are not Windows product failures. The VM was
already running and remained running. Pinned-SMC newline maintenance is deferred to V1-20.
The display procedure is defined in
[`DISPLAY_INPUT_ACCEPTANCE.md`](DISPLAY_INPUT_ACCEPTANCE.md).
Its focused execution authority is
[`V1_0_REQUIREMENTS_AND_EVIDENCE_PLAN_2026-09-14.md`](V1_0_REQUIREMENTS_AND_EVIDENCE_PLAN_2026-09-14.md).
Production portability changes are underway through isolated platform capabilities and
owner-by-owner persistence migrations.

The distinct planar mirror projection defect was reproduced, corrected, manually
confirmed, and locked by analytic final-frame and continuation-path regressions on
2026-09-16. Native Linux X11 display/input acceptance also passed presentation, resize,
keyboard, pointer motion/down/up, state transition, and bounded teardown. The closeout
record is
[`reviews/2026-09-16-v1-0-closeout.md`](reviews/2026-09-16-v1-0-closeout.md).

The current design authority is **V1-1 Q1 requirements/design** under
[`V1_1_UI_RULES_AND_TOKENS_Q1_PLAN_2026-09-16.md`](V1_1_UI_RULES_AND_TOKENS_Q1_PLAN_2026-09-16.md).
The current UI literal/consumer inventory is complete in
[`reviews/2026-09-16-v1-1-ui-literal-consumer-inventory.md`](reviews/2026-09-16-v1-1-ui-literal-consumer-inventory.md).
Concrete D1-D7 recommendations with WCAG 2.2 sources are recorded in
[`reviews/2026-09-16-v1-1-d1-d7-candidate-decision.md`](reviews/2026-09-16-v1-1-d1-d7-candidate-decision.md).
The current static palette values and D6 motion vocabulary are manually approved. The pure
`ui_theme`/`ui_motion` seams, bounded application-menu adapter, static palette specimen,
isolated motion specimen, and first pause-context adapter now pass all fifteen UI standards
owners, the complete functional aggregate, real cppcheck/policy standards, focused
sanitizers, and strict default/no-state-tracker application builds. See
[`reviews/2026-09-16-v1-1-provisional-ui-theme-policy.md`](reviews/2026-09-16-v1-1-provisional-ui-theme-policy.md).
Q2 selected only the application menu focus/selection palette as the first reversible
consumer; it is now implemented as recorded in
[`reviews/2026-09-16-v1-1-application-menu-palette-adapter.md`](reviews/2026-09-16-v1-1-application-menu-palette-adapter.md).
The architecture decision remains in
[`reviews/2026-09-16-v1-1-q2-policy-architecture-review.md`](reviews/2026-09-16-v1-1-q2-policy-architecture-review.md).
The static and animated specimens were approved on 2026-09-16. V1-3 I1 now implements pause
as the first bounded major context: immediate menu-stack behavior, an unchanged interactive
menu, a separate decorative layer, explicit deterministic time, and a session-only
reduced-motion toggle. All fifteen UI standards owners, the complete functional aggregate,
standards, focused sanitizers, and strict tracker/no-tracker builds pass. Native visual review
is pending. No second context, pointer redesign, or motion persistence is authorized. See
[`V1_3_PAUSE_CONTEXT_MOTION_I1_PLAN_2026-09-16.md`](V1_3_PAUSE_CONTEXT_MOTION_I1_PLAN_2026-09-16.md).
The bounded application UI workbench is implemented as a dedicated `make ui-workbench` /
`--ui-workbench` early branch. It live-edits existing application element assets across main,
pause, settings, and quit confirmation with immediate canonical atomic writes and reloads;
supports parent, x/y, class-compatible style, transition, and focus/effect presets; and keeps
authored `.tui` menus, game/world/editor initialization, custom themes, click selection,
free-form creation, and history outside its ownership. Ctrl+N clones an existing reusable
element or fixed animation unit into the active layout; Backspace detaches a direct member while
preserving its reusable source. The pause glitch is now an ordinary selectable/removable
animation unit. `focus_pulse` and `focus_glitch`
render on the focused button in normal application menus without changing stable markers,
bounds, focus, or activation. Pause glitch, center-out glyph evacuation, perimeter burst, and
local glitch use one shared normal/workbench evaluator with context/focus/activate/visible
triggers, orientation, loop, deterministic bounded random placement, and Reduced Motion.
`input_hold_short` remains non-production. The preview loads and persists the same
`default_user.ini` / `user.ini`
100%, 125%, 150%, and 200% application scale preference as normal run. The preview uses that loaded
application scale, while workbench instructions use an independent session-local workbench scale.
Eighteen UI standards owners, the
complete functional aggregate,
cppcheck/inventory/structure checks, strict default/no-tracker builds, ASan, and UBSan pass.
See [`reviews/2026-09-17-ui-workbench-i1.md`](reviews/2026-09-17-ui-workbench-i1.md).
The copyable prompt-oriented asset reference is
[`UI_WORKBENCH_ASSET_REFERENCE.md`](UI_WORKBENCH_ASSET_REFERENCE.md).

The additive UI Scene Phase 2 runtime seam is implemented: deterministic explicit-time playback,
bounded Animation/effect rendering, typed report-only flow/system requests, host-owned action
policy, context enter/exit snapshots, and immediate Reduced Motion. It is intentionally not wired
into application composition yet; the legacy application UI remains the active product path until
the later migration gates. See
[`reviews/2026-09-17-ui-scene-phase2-runtime.md`](reviews/2026-09-17-ui-scene-phase2-runtime.md).

This workbench is the **active application UI editing path** under the 2026-09-18 plan.
The 2026-09-17 UI Scene editor plan is withdrawn, not a current migration authority.
Sprite-painter behavior
characterization may proceed only under its own focused plan; final glyph-aware formats
still depend on the Unicode/glyph foundation.

**UI authoring authority (2026-09-18).** The active plan for application-UI authoring is
[`APPLICATION_UI_EDITOR_REQUIREMENTS_AND_IMPLEMENTATION_PLAN_2026-09-18.md`](APPLICATION_UI_EDITOR_REQUIREMENTS_AND_IMPLEMENTATION_PLAN_2026-09-18.md),
with the binding look-and-feel direction in
[`UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md`](UI_LOOK_AND_FEEL_REFERENCE_OF_RECORD.md). Step 1 evolves
`make ui-workbench` in place into a complete, readable, palette- and motion-directed application-UI
editor. The staged `.tui` UI Scene editor interface is **withdrawn and deferred to Step 2**: its
presentation used hardcoded colours instead of the accepted palette, had no preference or compositor
scale, overwrote its own footer line, drew selection markers inside the preview, and its "parity"
tests compared one function against itself. The earlier
[`UI_SCENE_SYSTEM_AND_EDITOR_IMPLEMENTATION_PLAN_2026-09-17.md`](UI_SCENE_SYSTEM_AND_EDITOR_IMPLEMENTATION_PLAN_2026-09-17.md)
is withdrawn and retained as reference. Its Phase 0-2 additive seams and the `ui_editor_*` /
`ui_menu_workspace` code remain in the tree, marked unratified; no interface claim from Phases 3-4
stands.

**Step 1 A1 close-out (2026-09-18).** Phase A1's code deliverables are implemented and verified
(see [`reviews/2026-09-18-application-ui-editor-a1-frame-oracle.md`](reviews/2026-09-18-application-ui-editor-a1-frame-oracle.md)):
the headless `ui_workbench_frame` oracle reproduces today's 260x160 workbench composition
byte-for-byte before any behaviour change, with five recorded contract checksums. Broad gates pass:
complete `make test` with no failures, `make test-ui-standards` with all nineteen UI rule owners
(including the new `test-ui-workbench-frame`), `make standards`, the existing
`test-ui-workbench` 6/6, `test-ui-workbench-store` 6/6, and `test-ui-app-theme-adapter` 4/4,
focused ASan/UBSan on the new runner, and the strict default application build. The only
remaining A1 items are native Valgrind, the native 1920x1080 display confirmation, and confirming
the frozen contract frame artifact is accepted — after which A2 may begin.

**Step 1 A2 close-out (2026-09-18).** Phase A2's code deliverables are implemented and verified
(see [`reviews/2026-09-18-application-ui-editor-a2-chrome-rebase.md`](reviews/2026-09-18-application-ui-editor-a2-chrome-rebase.md)):
`UiAppWorkbenchPalette` now carries the full editor-interface role set additively; `ui_workbench_chrome`
is the single owner of editor-interface geometry and token roles; both the live runtime and the headless
oracle compose footer and selection through it with all overlays token-derived and outside authored
bounds. Five contract checksums were refreshed with explicit review. Broad gates pass: complete
`make test` with no failures, `make test-ui-standards` with all twenty UI rule owners (including
the new `test-ui-workbench-chrome`), `make standards`, focused ASan/UBSan on the chrome and
adapter runners, and the strict default application build. Gates G3-G5 are enforced by
`test-ui-workbench-chrome` plus the refreshed contract artifact. The only remaining A2 items are
native Valgrind and the native 1920x1080 display confirmation. This is the historical A2 record;
the owner subsequently directed manual acceptance to be deferred until the end.

**Step 1 execution update (2026-09-19).** Independent interface scale now wraps guidance;
edit panels are progressively disclosed, F9 help/F5 reload/F10 reduced motion are available,
and additional authoring fields and cancellable content entry are implemented. Runtime pixel
snapshots supplement the historical cell oracle. Full tests, UI standards, frame checks,
strict build, static standards and dummy-driver smoke passed. Focused ASan/UBSan/leak checks
passed in isolated execution. Final native product acceptance is still pending.
See [the current closeout and verification record](reviews/2026-09-19-application-ui-editor-a6-closeout.md)
and its A3/A4/A5 companion records. Do not infer closure from passing aggregates.

The resumed continuation adds prepared membership compensation with injected commit/rollback
failure tests, retained recovery data, and outgoing-context decoration overlapping the incoming
preview. Follow-through adds automatic membership reconciliation after interruption,
independent incoming event clocks and shared authored-cell protection. Storage tests pass
11/11, animation 6/6 and interface 18/18; sanitizer/leak checks pass. Recovery is not
simultaneous cross-file visibility or concurrent-writer support. Named automated checks and
the final manual-only acceptance checklist are in the closeout record.

The current workbench behavior is now regression-guarded rather than open for further behavior
iteration. The scoped `MENU: Transition Add | ELEMENT: Style Text Visible Align Remove` row,
runtime-authentic bottom cards, preview-state cycling, help/footer discoverability, frame baselines,
palette/dependency policy, and persistence/recovery boundaries are covered by
[`reviews/2026-09-20-workbench-regression-coverage.md`](reviews/2026-09-20-workbench-regression-coverage.md).
The 2026-09-21 roadmap check reran `make check-ui-workbench-frame check-ui-workbench-policy
test-ui-standards` successfully. Final native 1920x1080 product acceptance, non-author walkthrough,
moving-reference review, and native Valgrind remain unclaimed manual/native evidence items; do not
infer A6 closure from automated gates alone.

The owner has approved the workbench as sufficient for the current project place while keeping it
available for future targeted tweaks as UI needs expand. The next focused direction is no longer
workbench mechanics; it is building actual application UI assets one class at a time. The current
planning authority for that work is
[`APPLICATION_UI_ASSET_LIBRARY_B1_PLAN_2026-09-21.md`](APPLICATION_UI_ASSET_LIBRARY_B1_PLAN_2026-09-21.md):
start with a data-first button visual library, then button motion/chromatic effects through the shared
evaluator, then transitions, ASCII-art image-space support if needed, menu composition, and later
expanded non-menu UI benchmark surfaces.

**B1.1 bounded implementation update (2026-09-21).** Ten reusable button templates and a diagnostic
`button_gallery` layout now exercise the existing plain, bracket, inverse, focus-feedback, compact,
hero, marker, confirm, and cancel vocabulary without adding renderer behavior or changing shipping
menus. The gallery is registered for cache/render tests and workbench clone discovery, but it is not
a runtime menu or workbench context. Strict `test-ui-ele` passes 20/20, strict workbench tests pass
11/11, the UI standards aggregate passes, and focused ASan/leak and UBSan runs pass both owners.
Native visual review remains unclaimed; the following B1.2 slice builds on this foundation.

**B1.2 bounded implementation update (2026-09-21).** The shared application-UI evaluator now supports
`edge_trace`, `chromatic_register`, and `command_flash` as deterministic, Button-targeted 80 ms
feedback. Focus age resets explicitly when normal-menu focus identity changes; workbench authoring
normalizes constrained metadata and clones these units onto a valid Button target. Target cells,
labels, markers, bounds, actions, and hit targets remain stable; Reduced Motion draws nothing;
chromatic registration uses palette accent/focus material, not semantic state. Focused strict tests pass at
animation 7/7, element/gallery 20/20, workbench 11/11, and app modules 6/6, and the strict application
build passes. UI standards, workbench frame/policy gates, and focused ASan/leak and UBSan runs also
pass. Native visual review remains unclaimed; the following B1.3 slice builds on this foundation.

**B1.3 bounded implementation update (2026-09-22).** The shared evaluator now supports
`button_reassemble` and `panel_register` as deterministic context transitions using the accepted
160 ms enter / 120 ms exit roles. Button fragments and panel registration corners converge around
stable authored controls; exact endpoints are clean and Reduced Motion is immediate. Explicit units
strictly require Button and Container targets respectively, while menu-level generated transitions
skip incompatible element classes. Workbench selection normalizes constrained metadata and real clone
flows retarget to the first compatible destination element transactionally. Focused suites pass at
animation 9/9, element/gallery 20/20, workbench 12/12, and workbench interface 24/24. The interface
frame oracle was refreshed only for the deterministic four-to-six transition-card expansion. Native
visual review remains unclaimed.

The B1.3 gate record also passes the strict application build, app modules 6/6, the full UI standards
aggregate, workbench frame/policy gates, focused ASan with leak detection, focused UBSan, and
`git diff --check`. No authored `.tui` or `LICENSE` file changed. Native visual acceptance remains
unclaimed.

The initial bounded asset scan found no non-ASCII runtime-authored asset file.
`assets/README.md` contains non-ASCII documentation bytes and is classified separately;
no legacy code-page meaning has been assigned.

The 2026-09-14 B0 local baseline passes the strict default GCC/SMC-stream application
build, both focused mirror owners (4/4 and 19/19), the complete 62-runner build and
functional aggregate, all nine UI standards owners, `standards-core`, and smoke. A local
Clang 22 strict application build also passes, but does not replace Ubuntu Clang 18
informational diagnostic evidence. The first full `make test` attempt timed out during compilation; the
recorded narrower `test-build` then `test` recovery passed.

P1 reproduced the deterministic surface-render failure on the physical host without changing
code, flags, methodology, or the 6 ms budget. Five benchmark trials all failed with flat-path
median 7.526312 ms; three 1,000-iteration stability trials all failed with median 7.693334 ms.
All checksums were identical and deterministic. The affected stage was the current opaque
prepared-heightfield renderer, not optical composition. P1 reproduction and the subsequent
P2 optimization are complete. The B0 scan found 192
of 254 scoped production/test/pinned-SMC C files lacked final newlines, matching the
preserved Ubuntu Clang 18 failure class even though local Clang 22 accepted them.

C1 first-party remediation is complete. Exactly 188 tracked
first-party/test files are their original bytes plus one final LF; strict GCC and local
Clang builds, focused SMC owners, `standards-core`, the complete runner build, and all 62
functional runners pass. Four affected SMC files come from the image-owned pinned SMC
archive. Their trivial correction is deferred to owned-upstream dependency reconciliation
in V1-20. Ubuntu Clang is now informational but remains strict: `-Werror` is unchanged,
and a diagnostic-only `make -k` sweep with `-ferror-limit=0` compiles application and test
targets so the known four errors cannot mask additional findings. See
[`reviews/2026-09-14-v1-0-c1-final-newline-remediation.md`](reviews/2026-09-14-v1-0-c1-final-newline-remediation.md).

That statement describes the C1 checkpoint. After later W2 work arrived, a fresh local
Clang application build found six newly added private first-party headers without final
newlines (`flow_document_internal.h`, `flow_workspace_internal.h`,
`sprite_document_internal.h`, `ui_document_internal.h`, `ui_menu_workspace_internal.h`,
and `unified_editor_internal.h`) in addition to the four pinned SMC files. W2-C6's new
private header was corrected immediately and the decal owner passes strict Clang 7/7.
Any additional Clang finding is immediate work; only the exact four known SMC newline
errors are deferred.

P2 closes the opaque prepared-heightfield performance blocker. `HeightfieldTraceColumn`
now records contiguous uniform-height runs during its existing bounded DDA preparation.
The opaque renderer binary-searches horizontal ownership in each run and checks only the
run-edge boundary through the generic sampler's shared interval evaluator. Exact equivalence
fixtures cover flat and raised planes, material changes, missing surfaces, walls, camera
height, pitch, and invalid input. Final isolated timing evidence under the unchanged 6 ms
budget passed five benchmark trials (flat 2.403860–4.817409 ms; raised
3.896334–4.656326 ms) and three 1,000-iteration stability trials (flat
2.440316–3.378517 ms; raised 3.920074–4.968514 ms). All five canonical checksums remained
exact and every trial was deterministic. Loaded/concurrent attempts that exceeded the budget
are preserved as non-qualifying evidence rather than erased. At the P2 checkpoint, the broader
headless aggregates passed the surface owner but remained nonzero in the separate optical
transparent/mirror workload at about 10.3–10.4 ms; opaque optical parity was below budget.

P3 closes that optical aggregate finding. The composition path now uses the P2-equivalent
prepared nearest sampler, immediately emits legacy-equivalent samples with no render-affecting
material/cell override, and avoids clearing unused reflected-column storage. Sparse cell
overrides still use the validated runtime lookup and have a complete-frame rendering fixture.
The accepted unchanged sequence passed three benchmark trials (transparent
3.603454–3.818739 ms; mirror 3.586869–3.668715 ms) and three 1,000-frame stability trials
(transparent 3.357268–4.061780 ms; mirror 3.424079–4.000891 ms). Exact opaque,
transparent, and mirror checksums, one-bounce/cache behavior, and zero timed-loop allocations
remain unchanged. Earlier isolated failures moved among opaque, transparent, and mirror
scenarios under the loaded four-core host and are preserved; the accepted three-pass retry
matches the established host-variance policy. Final `benchmark-headless` and
`stability-headless` aggregates both pass.

The platform harness passes, including daemon-failure classification and all Windows
lifecycle/guest/dependency/product fixtures. A native Windows run completed without an
external timeout, reproduced the W1 `fsync`/`fchmod`, safe catalog, POSIX locale, and
two-argument `mkdir` compile blockers, and restored the `win10-survey` VM from `shut off`
back to `shut off` through QGA. That evidence supplied the native inputs for the completed
W1 capability decision. See
[`reviews/2026-09-14-v1-0-platform-profile-evidence.md`](reviews/2026-09-14-v1-0-platform-profile-evidence.md).

W1 is complete as a design gate. W2-A now implements isolated `platform_fs` and
`platform_path` foundations plus a 63rd focused runner without migrating any document.
Strict GCC/Clang focused tests pass 6/6; focused ASan/LeakSanitizer and UBSan pass; strict
GCC and local Clang applications build; all 63 functional runners, `standards-core`, and the
platform harness pass. Native Windows accepts the new inventory and compiles both platform
modules without diagnostics, then remains `FAIL-PRODUCT` in the known unmigrated callers;
cleanup passed and the VM is `shut off`. W2-B1 now adds a mandatory isolated native
preflight: the focused executable is PE x86-64 without MSYS/Cygwin imports and passes 9/9.
It proves Unicode same-directory absent/existing replacement, hidden-attribute preservation,
read-only/sharing failure before commit with destination/temp preservation, and reparse
classification. Cross-volume is unavailable on the single-volume VM and outside native
scene's same-directory transaction. W2-B2 now routes native scene metadata, file sync,
replacement, and commit state through the adapter. Scene owner tests pass 48/48 under strict
GCC/Clang, ASan/LeakSanitizer, and UBSan; all accepted recovery/identity/dirty-state contracts
remain intact. Native strict compilation reports zero `scene_document.c` diagnostics, while
end-to-end native owner execution awaits W4 locale remediation. W2-C1 now routes UI
preference sync/replacement through the adapter. Pre-commit failures remain active-not-saved
and preserve destination bytes; committed durability warning is a distinct saved result with
accurate feedback. Focused strict/sanitizer tests pass 6/6 and native strict compilation has
zero `ui_preferences.c` diagnostics. W2-C2 now routes material sync/replacement through the
adapter. Pre-commit failure preserves destination/snapshot/path/dirty state; warning commit
updates path/snapshot/clean state, and asset refresh accepts both committed outcomes. Focused
strict/sanitizer tests pass 8/8, asset refresh passes 7/7, and native strict compilation has
zero `material_document.c` diagnostics. W2-C3 now routes object atomic creation through the
adapter. Uncommitted failure keeps `out_id` zero and preserves destination bytes; warning
commit publishes the lowest-free ID, while registry/generation remain untouched. Focused
strict/sanitizer tests pass 4/4 and native strict compilation has zero
`object_document.c` diagnostics. W2-C4 now routes flow-document sync, destination inspection,
and replacement through the adapter. Pre-commit failures preserve destination bytes and the
complete document; warning commits update path and clean-state identity. Flow workspace and
editor handling preserve committed state while reporting the warning truthfully. Strict
GCC/Clang flow-document tests pass 9/9, flow-workspace tests pass 10/10, sanitizer checks pass,
all 63 runners pass, and native strict compilation has zero `flow_document.c` diagnostics.
W2-C5 now routes authored UI-document sync, destination inspection, and replacement through
the adapter. Pre-commit failures preserve destination/document/workspace/history identity;
warning commits update clean-state identity, remain warning results through Save-and-close,
and receive truthful editor feedback. Strict GCC/Clang UI-document tests pass 14/14,
UI-menu-workspace tests pass 13/13, sanitizer checks pass, all 63 runners pass, and native
strict compilation has zero `ui_document.c` diagnostics. W2-D1 managed one-level directory
creation now uses `platform_fs_ensure_directory` in both owners. It creates exactly one
requested directory, accepts only ordinary existing directories, rejects files and
links/reparse points,
and does not repair missing parents. Platform tests pass 7/7 locally and 10/10 natively;
UI-menu-workspace tests pass 14/14 and unified-editor tests pass 98/98 under strict compilers
and sanitizers. Native strict compilation has zero owner `mkdir` diagnostics and now remains
blocked only in `decal_document`, `map_catalog`, `scene_format`, and `sprite_document`.
W2-D2 now routes sprite file sync, no-follow inspection, directory moves, restoration, and
flat cleanup through platform capabilities. Clean pre-commit/rollback failures remain ordinary
I/O errors; incomplete cleanup/restoration is explicit; committed durability/cleanup warnings
publish path and clean state. Editor callers commit warning saves to the registry/runtime and
display durability warning. Platform tests pass 8/8 locally and 11/11 natively, sprite tests
pass 7/7, unified editor passes 99/99 under strict compilers and sanitizers, and all 63 runners
pass. Native `sprite_document.c` diagnostics are zero. W2-C6 now routes decal sync,
no-follow destination inspection, and replacement through `platform_fs`. Uncommitted
failures preserve destination/document identity; committed durability warnings publish
path, saved snapshot, and clean state; asset refresh continues after every committed
result. Strict GCC/Clang decal tests pass 7/7, asset refresh passes 7/7, unified editor
passes 99/99, focused sanitizers pass, and all 63 runners pass. At the W2-C6 checkpoint,
native Windows strict compilation had no decal-owner diagnostic and stopped only in
`map_catalog` and `scene_format`. W3 now moves direct-child enumeration and no-follow metadata into
`platform_catalog`; `MapCatalog` retains filtering, owned snapshots, sorting, and
transactional replacement. Local strict/sanitizer tests pass, native platform capabilities
pass 13/13, native `MapCatalog` passes 7/7 with reparse and multilingual evidence, and the
W3 native application checkpoint stopped only in `scene_format`. W4 now moves finite ASCII
double conversion into stateless per-call POSIX/UCRT `platform_number` operations while
retaining exact scene grammar and canonical bytes. Strict GCC/Clang number tests pass 5/5,
scene tests pass 24/24, focused sanitizers pass, all 64 local runners pass, and native Windows
number/scene owners pass 5/5 and 24/24. W5 adds normal Windows ENet `winmm`/`ws2_32` Make policy,
portable test fixtures, write-capable Windows durability sync, canonical decal bytes, correct
legacy/sprite commit handling, and bounded heap ownership for oversized test snapshots. Native
Windows now passes all 64 runners, `standards-core`, and PE/import inspection of 65 binaries. See
[`reviews/2026-09-14-v1-0-w2a-platform-foundation.md`](reviews/2026-09-14-v1-0-w2a-platform-foundation.md).
See also
[`reviews/2026-09-14-v1-0-w2b1-native-replacement-prototype.md`](reviews/2026-09-14-v1-0-w2b1-native-replacement-prototype.md).
See also
[`reviews/2026-09-14-v1-0-w2b2-native-scene-save-migration.md`](reviews/2026-09-14-v1-0-w2b2-native-scene-save-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2c1-ui-preferences-migration.md`](reviews/2026-09-14-v1-0-w2c1-ui-preferences-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2c2-material-document-migration.md`](reviews/2026-09-14-v1-0-w2c2-material-document-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2c3-object-document-migration.md`](reviews/2026-09-14-v1-0-w2c3-object-document-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2c4-flow-document-migration.md`](reviews/2026-09-14-v1-0-w2c4-flow-document-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2c5-ui-document-migration.md`](reviews/2026-09-14-v1-0-w2c5-ui-document-migration.md).
See also
[`reviews/2026-09-14-v1-0-w2d1-managed-directory-creation.md`](reviews/2026-09-14-v1-0-w2d1-managed-directory-creation.md).
See also
[`reviews/2026-09-14-v1-0-w2d2-sprite-folder-publication.md`](reviews/2026-09-14-v1-0-w2d2-sprite-folder-publication.md).
See also
[`reviews/2026-09-14-v1-0-w2c6-decal-document-migration.md`](reviews/2026-09-14-v1-0-w2c6-decal-document-migration.md).
See also
[`reviews/2026-09-14-v1-0-w3-direct-child-catalog.md`](reviews/2026-09-14-v1-0-w3-direct-child-catalog.md).
See also
[`reviews/2026-09-14-v1-0-w4-locale-independent-number.md`](reviews/2026-09-14-v1-0-w4-locale-independent-number.md).
See also
[`reviews/2026-09-15-v1-0-w5-native-windows-functional.md`](reviews/2026-09-15-v1-0-w5-native-windows-functional.md).

The W1 design selects isolated `platform_fs`, `platform_catalog`,
`platform_number`, and `platform_path` responsibilities; preserves document-owned
serialization/history/dirty state; distinguishes commit state; keeps sprite-folder
publication separate; rejects Windows reparse points in managed directories/catalogs; and
requires strict UTF-8 wide APIs plus exact Linux/UCRT numeric parity. W4 has now proven that
parity, and W5 has proven the complete headless native Windows functional profile. Native Linux
L1 display/input acceptance passed on 2026-09-16; native Windows display automation is outside
the accepted Windows profile. See
[`V1_0_W1_WINDOWS_PLATFORM_CAPABILITY_DECISION_2026-09-14.md`](V1_0_W1_WINDOWS_PLATFORM_CAPABILITY_DECISION_2026-09-14.md).

The current future-work inventory is [`TODO.md`](TODO.md). Roadmap sequencing and
phase status belong in [`FEATURE_ROADMAP.md`](FEATURE_ROADMAP.md).

The roadmap commits Linux x64 and Windows x64 as required v1 release platforms,
Steam Deck / SteamOS as informational, and macOS as post-v1. It also promotes broad
Unicode/custom-font support, reliable pointer and major-context motion, the sprite
workbench follow-ups, directional sprites, sprite stacking, native project execution,
gameplay depth, audio, bounded cooperative multiplayer, and export. These are committed
outcomes, not claims of current implementation or Q1 readiness.

The 2026-09-12 verification-policy increment removed the temporary partial aggregate
suite, made `make test` the only complete functional aggregate, added strict
project-wide standards gates, and established typed tool-failure handling. The
implementation and current Gentoo Valgrind `FAIL-TOOL` evidence are recorded in
[`reviews/2026-09-12-verification-policy-and-tool-failure.md`](reviews/2026-09-12-verification-policy-and-tool-failure.md).
At that pre-expansion checkpoint, the complete 60-runner suite and repository-owned
standards guards passed. The 2026-09-14 B0 environment had no cppcheck on its command
path. Cppcheck 2.18.2 became available on 2026-09-16: its four serializer pointer-array
findings were resolved through explicit bounded-array initialization, its two
analysis-scope information IDs were narrowly classified, and real `make standards` plus
complete `make -j2 check` now pass. See
[`reviews/2026-09-16-cppcheck-gate-recovery.md`](reviews/2026-09-16-cppcheck-gate-recovery.md).
Native Valgrind also remains unavailable on the current command path; the canonical
pinned Ubuntu 24.04 amd64 container gate retains the recorded focused Memcheck evidence
for `test-decal-io` and `test-core`.
The complete Docker host/kernel requirements and operational handoff are in
[`DOCKER_VALGRIND_GATE.md`](DOCKER_VALGRIND_GATE.md).

The 2026-09-12 Linux platform survey now builds unchanged pinned-dependency profiles
for Ubuntu GCC, Ubuntu Clang, Fedora GCC, and informational Alpine musl GCC. Ubuntu
GCC, Fedora GCC, and Alpine pass strict application/test builds, all 62 runners, and
`standards-core`. Ubuntu Clang is `FAIL-PRODUCT` at strict application compilation
because many first-party and pinned SMC files lack final newlines. No source
remediation was performed. Current mechanics and evidence are in
[`PLATFORM_TESTING.md`](PLATFORM_TESTING.md) and
[`reviews/2026-09-12-linux-platform-survey.md`](reviews/2026-09-12-linux-platform-survey.md).

The follow-on regression increment expands the canonical suite to 62 runners with
direct config and asset-loader coverage, fixes and guards reflected-image curvature,
adds pure application-state transition coverage, enforces complete test registration,
defines the current UI and platform verification contracts, and adds current headless
benchmark/stability aggregates. The coverage map and residual risk ranking are in
[`reviews/2026-09-12-regression-coverage-audit.md`](reviews/2026-09-12-regression-coverage-audit.md).
The strict application build, complete 62-runner suite, UI standards aggregate,
standards-core, headless benchmarks, and focused extended stability workloads pass on
the current Gentoo host. Full ASan/LeakSanitizer, UBSan, the eight-mode matrix, and
gcov coverage generation also pass. External-tool, native-platform, and
display-backed residual gates remain explicitly deferred or unverified as recorded
in that audit.

## Current authority

- [`README.md`](../README.md) — project overview and user/developer entry points.
- [`README.md`](README.md) — documentation index and authority map for this
  directory.
- [`FEATURE_ROADMAP.md`](FEATURE_ROADMAP.md) — roadmap sequencing and phase
  status.
- [`TODO.md`](TODO.md) — unordered future/deferred work inventory.
- [`ARCHITECTURE.md`](ARCHITECTURE.md) — current architecture notes and data-flow
  ownership context.
- [`VERIFICATION_POLICY.md`](VERIFICATION_POLICY.md) — canonical complete-suite,
  standards, and tool-failure policy.
- [`EDITOR_REQUIREMENTS_AND_REGRESSION_TESTS.md`](EDITOR_REQUIREMENTS_AND_REGRESSION_TESTS.md)
  — accepted unified-editor regression contract.

## Deferred source-level TODOs known after R12

- `src/assets.h`: sprite ID widening remains deferred.
- `src/lighting.c`: lighting cache key map/world revisions remain hard-coded to
  `1`.

## Current documentation cleanup status

Pass 1 added this current-state summary and the documentation index. Pass 2A
rewrote `ARCHITECTURE.md` as current-state authority. Passes 2B-2D created
`docs/archive/`, moved obvious historical phase/planning clusters, archived the
long roadmap, and demoted `handoff.md` to a compatibility pointer.

Historical phase records now live under [`archive/`](archive/). The long R0-R12
roadmap was preserved at
[`archive/roadmap/FEATURE_ROADMAP_LONG_R0_R12_2026-09-11.md`](archive/roadmap/FEATURE_ROADMAP_LONG_R0_R12_2026-09-11.md),
and the prior long handoff was preserved at
[`archive/handoffs/handoff_R12_docs_cleanup_2026-09-11.md`](archive/handoffs/handoff_R12_docs_cleanup_2026-09-11.md).

## Code standards corrective-action status

The 2026-09-11 non-SMC audit corrective pass is implemented, automatically
verified, manually approved, and closed. Its individual finding dispositions and
evidence are recorded in
[`reviews/2026-09-11-code-standards-audit.md`](reviews/2026-09-11-code-standards-audit.md).
Strict shared RGBA and numeric parsers now reject malformed recognized
asset/UI/decal fields; audited unsafe conversion/copy calls were removed from
handwritten `src/`; malformed-input regressions were added; and the unified-editor
test hook declaration moved out of the production-facing header.

All 58 runners in that audit's historical non-SMC scope passed in bounded batches,
and focused ASan/UBSan runs passed for the changed parser/loader modules. The
temporary partial-suite Make target has since been removed; `make test` is the only
complete aggregate and includes SMC runners. `cppcheck` was missing, while installed
Valgrind terminated at dynamic-loader startup with `SIGILL`. Under
[`VERIFICATION_POLICY.md`](VERIFICATION_POLICY.md), those outcomes are respectively
`FAIL-MISSING-TOOL` and `FAIL-TOOL`, not successful verification or product defects.
No Valgrind leak claim is made. Large editor/scene module splits and app UI
code-to-data migrations remain deferred pending separately scoped requirements.
SMC was not changed by the historical audit and remained outside its corrective
action; it is not excluded from current project-wide testing.
