# Test Suite Audit — 2026-11-28

## Provenance and status

**Measurement, and one fix.** The suite is large (97 test sources, 1,108 test functions, 98 runner binaries,
1,116 reported cases). This records what a mechanical audit found, so the size question can be answered with
numbers instead of opinion, and notes the single defect it turned up.

## Method

Source-level scan (`tests/test_*.c`): per file, count test functions and `assert_*` calls; normalise each
function body (whitespace-collapsed) and hash it to find copy-paste duplicates across the whole suite; flag
functions with no assertions and bodies of three lines or fewer; list names defined in more than one file.
Assertions inside a helper the test calls are **not** counted, so "no assertion" was verified by reading each
of the five hits rather than trusted from the scan.

## Results

| Measure | Value |
|---|---|
| Test sources / test functions / reported cases | 97 / 1,108 / 1,116 |
| Assertions per test (mean) | ≈ 5.4 |
| Duplicate bodies (identical, whitespace-normalised) | **0** |
| Functions with no assertions | 5 |
| Functions with ≤ 3 lines | 13 |
| Names reused across files | 8 distinct names |

Largest sources, by design rather than by accident: `test_unified_editor.c` (105 tests, 1,924 assertions),
`test_core.c` (62 / 330), `test_scene_document.c` (50 / 641), `test_command_system.c` (45 / 497).

## What the five assertion-free functions turned out to be

- `test_grid_destroy_safety`, `test_decal_io.c:test_free_null`, `test_renderer_destroy_null`,
  `test_editor_highlight.c:test_null_inputs_are_safe` — **legitimate**: they call with `NULL` and the
  assertion is that nothing crashes, which the memory gates then make meaningful. No change needed.
- `test_selected_outline_all_cardinal_faces` — **legitimate**: its assertions live in `render_cardinal_case`,
  which the test calls four times. The scan cannot see across the call; reading it settles it.
- `test_renderer_backend_instrumentation` — **misnamed, fixed.** Its body was `renderer_destroy(NULL)`, so it
  claimed to cover backend instrumentation while testing null-destroy. Renamed to
  `test_renderer_destroy_null`; `test-core` rebuilt and 62/62 pass.

Names reused across files (`test_init_destroy_empty`, `test_rejects_invalid_arguments`,
`test_result_commit_classification`, …) are the same *shape* of test against different modules. Not
duplication; the runner name disambiguates a failure. Worth a module-prefix convention eventually, not worth
renaming eight tests now.

## Verdict

No junk, no copy-paste, no vacuous coverage beyond the one misnomer. The suite is large because the surface
is: 1,108 tests at ~5 assertions each, with the biggest files concentrated on the editor, scene documents and
the command system, which are the largest behaviours. **Recommendation: do not thin it.** If size itself
becomes a cost, the lever is runner count (98 binaries, each compiled and linked separately on this NFS
workspace), not test count — merging tests into fewer binaries would cut wall-clock without losing coverage.

The audit script itself is throwaway (`/tmp`), deliberately: a permanent copy would become another thing to
maintain for a one-off question.
