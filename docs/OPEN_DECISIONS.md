# Open Decisions the Owner Must Answer Before v1.0

## Purpose and authority

A single place for decisions that **need the project owner**, are **not blocking current work**, and must
therefore not be lost. Each row is a question with options and a consequence for leaving it unanswered.

**The v1.0 exit gate includes this file being empty**: every row either answered here, or explicitly accepted
as "not in v1" with the reason. A row is not closed by someone deciding quietly in a commit message — the
answer goes in the row, with the date.

What is *not* in this register: engineering design that belongs to a phase plan (schema shapes, increment
order, migration mechanics). Those live in the phase's Q1 plan and are the implementer's job. This file holds
only the calls that are the owner's to make.

## The register

| ID | Decision needed | Options | If never answered | Recorded in |
|---|---|---|---|---|
| D-01 | **Field-local undo.** Should Ctrl+Z inside an open field undo the last edit (including a paste), rather than only after commit? | (a) one-step field undo; (b) bounded field stack shared with document history; (c) keep cancel-the-field as the documented recovery | Every mistaken paste costs a retype or the whole field. A user-visible difference from every mainstream editor | `TODO.md` → *Field-local undo*; evidence in `DISPLAY_TEST_ISOLATION.md` |
| D-02 | **CJK IME verification.** Prove the IME code path with synthetic editing events (runs anywhere), or defer until a machine has a real IME installed? | (a) synthetic events now, real IME later on an equipped machine; (b) defer both and except the V1-6 gate item | V1-6's exit gate cannot close on that item; the code path stays tested only headlessly | `PLATFORM_VERIFICATION_PROFILES.md`; V1-6 Q1 plan |
| D-03 | **Windows in v1 scope.** Parked by the owner on 2026-11-28 ("I don't care about windows support right now"). | (a) stays parked, re-answered before release; (b) drop from v1 platforms explicitly | v1's platform claim is undefined — silently a Linux-only product | `FEATURE_ROADMAP.md` (v1 release platforms) |
| D-04 | **Palette hues outside the locked display identity.** Which hues are allowed where the interface palette names something the identity does not? | (a) extend the identity; (b) allow a documented neutral set; (c) forbid | Interface roles keep drawing hues the identity document does not recognise | `TODO.md` → *Palette hues outside the locked display identity* |
| D-05 | **Material edit scope.** Are material edits shared/global or forked per use? | (a) global with explicit fork; (b) always forked; (c) hybrid with a visible marker | Editing one wall silently changes others, or silently does not — either way it surprises | `TODO.md` → *Material edit scope* |
| D-06 | **Per-cell block serialization extensibility.** Should a cell block carry extensible per-cell fields, or stay a fixed record? | (a) fixed, versioned (current); (b) tagged extensions; (c) side table | Future per-cell features force another format break instead of an extension | `TODO.md` → *Extensible per-cell block serialization* |
| D-07 | **Bulk selection and batch editing.** In or out of v1? | (a) in, with command-system integration; (b) out, single-selection only | Authoring at scale stays manual; the question resurfaces during V1-8/V1-10 | `TODO.md` → *Bulk selection and batch editing* |
| D-08 | **Theme and colour customization.** Are user themes and full-range colour picking v1 features? | (a) v1, after the token contract; (b) post-v1, tokens only | Half-built customization accumulates, or the palette stays fixed without an explicit decision | `TODO.md` → *Theme and interface color customization*, *Full-range color picking* |
| D-09 | **Data-first configuration surface.** Which files become user-editable first, and is external editing supported or tolerated? | (a) documented, validated schema per owner; (b) tolerated, unsupported; (c) read-only | Users discover file editing by accident and lose data to an unsupported path | `TODO.md` → *Data-first configuration and external editability* |

## Rule for adding a row

Add a row when all three are true: the question is the owner's (not an engineer's design choice), answering it
is **not** required to make progress now, and leaving it unanswered would be a defect at release. Anything that
blocks current work does not belong here — it blocks, so it is being decided now.
