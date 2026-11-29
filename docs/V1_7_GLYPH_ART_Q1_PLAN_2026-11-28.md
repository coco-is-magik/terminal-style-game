# V1-7 — Unicode Glyph-Art Formats and Authoring Tools: Q1 Plan — 2026-11-28

## Provenance and status

**Design only. No implementation has started.** This satisfies the roadmap's Q1 gate for V1-7, which was
unblocked on 2026-11-25 by the V1-5 exit gate. It is written against the tree as it stands at `4ab9ec1` plus the
uncommitted containment work, and every claim about current code below was read from the source, not remembered.

**Update, same day: I0 and I1 are implemented.** `src/glyph_ref.{c,h}` and its runner exist (**6/6**, with an
exhaustive encode→parse round trip for every value 0..0xFFFF and a refusal table). I1 is done too: a material's
four distance bands are cell references now, the loader reads both the canonical and the legacy form, and the
writer emits canonical. `make test` is **99 runners / 1,120 cases / 0 failures**. Two things the plan got wrong
are recorded under I1, because they were found by building it, not by reading it.

The phase exists because one byte of glyph cannot express what a face can now deliver: V1-5 made a cell's glyph a
16-bit codepoint, `glyph_source` resolves set → built-in ASCII → sentinel, and `fontconv` produces real faces from
TTF and from `.hex`. The *documents* still store 8-bit glyphs, so everything a face can draw is reachable from
code but not from an authored asset.

## What V1-7 commits to

From the roadmap, unchanged:

1. Version material, sprite, decal, and authored-UI glyph fields with an explicit, unambiguous cell
   representation; a raw UTF-8 byte count never substitutes for a cell count.
2. Preserve legacy ASCII reads, per-owner space/transparency semantics, deterministic migration, canonical
   writes, and transactional failure.
3. Keep the four material distance bands, replacing each byte glyph with a glyph reference.
4. Add a searchable glyph browser: Unicode identity and name, project font coverage, fallback/missing state,
   one-cell suitability, recents, favourites.
5. Add glyph-art clipboard paste: preserve lines, grow applicable canvases transactionally within measured
   limits, never clip silently, and make paste plus any resize one undoable operation.
6. Add a validated font importer, project font roles (`text`, `display`, `glyph-art`, `symbol`), explicit
   fallback manifests, atomic refresh, hashes, face/style selection, and recorded redistribution status.

## What the glyph fields are today — measured

| Owner | Field | Type | On-disk form |
|---|---|---|---|
| Material (world) | `Material.glyphs[4]` — one per distance band (near/mid/far/very-far) | `uint8_t[4]` | `glyphs=%c%c%c%c` — four raw characters (`material_document.c:289`) |
| Pattern cell (decals, sprites) | `PatternCell.glyph` | `uint8_t` | as part of its owner's pattern rows |
| Authored UI | `UiElementVisual.fill_glyph`, `.border_glyph` | `uint8_t` | `fill_glyph=%u`, `border_glyph=%u` — decimal byte (`ui_document.c:1128`) |
| Cell (runtime) | `Cell.glyph` | `uint16_t` | not persisted directly; scene blocks carry their own encoding |

Scene files are versioned and already migrate in stages: `SCENE_VERSION_V1` … `SCENE_VERSION_V8`
(`scene_types.h`), with `scene_format.c` walking `source_version` upward one step at a time. That machinery is
what a glyph-reference change extends — it does not need inventing.

Two consequences worth stating plainly:

- **The UI case is not text.** `content=` is validated UTF-8 (V1-6) and stays text; `fill_glyph`/`border_glyph`
  are the UI's *glyph* fields, and they are bytes today.
- **There is no single glyph codec.** Each owner parses its own form (a 4-character string, a decimal byte, a
  pattern row), which is why outcome 1 says "explicit, unambiguous": today three owners mean three encodings.

## Required, forbidden, preserved, deferred

**Required.** Every owner's glyph field can name any codepoint a cell can address (U+0000–U+FFFF, with the
reserved values the V1-5 decision already fixed). Legacy documents written by the current build load unchanged.
Writes are canonical: one form per value, so two equal documents produce identical bytes. Failures are
transactional: a rejected document leaves the file and the in-memory document untouched.

**Forbidden.** A raw UTF-8 byte count standing in for a cell count. Silent truncation of a multi-byte glyph to its
first byte. Migration that rewrites a file without a version marker change. Any owner reaching into another
owner's glyph encoding directly instead of through the shared codec.

**Preserved.** Today's meaning of every existing value: space stays "blank" where it is blank today, `0` stays
"unset" where it is unset today, and the four material bands keep their distances and ordering. Rendering parity
is asserted by frame checksum, not by eye.

**Deferred.** Emoji and sequences that need more than one cell (the V1-6 `B2` width question is still open — see
`TODO.md`). Per-owner glyph *animation*. Anything that would change how a codepoint is rasterised; V1-7 is
plumbing plus tools, not raster work.


## Decisions

### D-A — Representation: one codec, `uint16_t`, canonical `U+XXXX`

**Chosen.** A single new module, `src/glyph_ref.{c,h}`, converts between three things and nothing else:

- the in-memory reference: `uint16_t`, the same domain as `Cell.glyph` (`0x0000` blank, `0xFFFF` unset/absent,
  otherwise a codepoint), so no widening or narrowing happens at any boundary;
- the **canonical on-disk form**: `U+XXXX` in text formats (uppercase, four digits, e.g. `U+3042`) and the same
  numeric value in binary scene blocks;
- the **legacy forms** it must read: four raw characters (materials), a decimal byte (`.tui`), a pattern-row byte.

**Amended during I0: three parse entry points, no guessing.** The first implementation tried to accept every
legacy form from one function, and the tests found the flaw immediately: `"0"` is either the character `'0'`
(U+0030) or the decimal value 0, and no amount of cleverness resolves that from the text alone. So the codec now
has `glyph_ref_parse` (canonical `U+XXXX` only), `glyph_ref_parse_character` (exactly one byte, ≤ 0x7F) and
`glyph_ref_parse_decimal` (0..255). Each owner calls the one its own format used — knowledge the codec does not
have and must not invent. The ambiguous byte (`0xE9`) is refused by `parse_character`, which is the only place
that can see it.

**Why a module rather than three parsers.** The failure mode of the current arrangement is that three owners mean
three definitions of "what a glyph is in a file". One codec means one place to fix, one place to test, and one
definition of canonical. It is pure: no I/O, no allocation, no rendering, so it is testable with no display and no
filesystem — the same shape as `glyph_set` and `font_hex`.

**Why `U+XXXX` and not the bare character.** A bare character is ambiguous in a file: is that one cell, or the
first byte of a UTF-8 sequence? V1-7's own forbidden list bans that ambiguity. `U+XXXX` is self-delimiting, reads
the same in a diff, and cannot be silently truncated by a byte-oriented editor.

### D-B — Per-owner "nothing here" keeps its current meaning

| Owner | Current blank/unset | Kept as |
|---|---|---|
| Material band | `' '` draws the background | `U+0020` = blank, drawn the same way |
| Pattern cell | `' '` is an empty cell | `U+0020` = blank |
| UI `fill_glyph` | `' '` = no fill drawn | `U+0020` = none |
| UI `border_glyph` | `'#'` default; `0` means unset in the file | `U+0000` = unset, `U+0023` = default |

**Unresolved until I1.** Whether any owner distinguishes "explicitly blank" from "never set". `U+FFFF` exists for
that distinction, but nothing uses it today; if an owner needs it, it is named in that increment, not guessed here.

### D-C — Migration: additive readers, version-marked writers

Readers accept every legacy form in perpetuity; writers emit only the canonical form and bump the version marker
(`SCENE_VERSION_V9` for scenes, and each text owner's own header). A file is never rewritten without its marker
changing, and a document that fails validation is left byte-identical on disk.

The V1-6-era migration path is the model: `scene_format.c` already upgrades V1→V2→…→V8 one step at a time, each
step independently testable, which is what makes "reads the old thing, writes the new thing" verifiable rather
than hopeful.

### D-D — Font roles live in the manifest, resolution stays in one function

Roles (`text`, `display`, `glyph-art`, `symbol`) are manifest data, not schema fields: an asset asks for a *role*,
and the project's manifest decides which face fills it, in a declared fallback order. Resolution remains
`glyph_source`'s job — V1-5 put that in one place deliberately, and V1-7 must not give owners a second opinion
about which face draws what.

### D-E — Glyph-art paste is a document edit, not a field edit

Pasted art becomes cells through the same transaction the command system already uses, so it is one undo step by
construction. It is explicitly *not* the text-field paste path, so the deferred field-undo question (`D-01` in
`OPEN_DECISIONS.md`) does not gate this increment — worth stating because the two look similar and are not.

### D-F — The browser is a view over existing modules

The glyph browser reads `font_manifest` (coverage, hashes, redistribution), `glyph_source` (which face answers a
codepoint, or the sentinel) and Unicode properties from vendored `utf8proc` (which carries category and name
data). It renders nothing itself; it hands a chosen reference to whoever asked. That keeps it inside the
deterministic boundary and out of the renderer.

## Ownership, APIs, and dependency direction

```
glyph_ref   (pure: value <-> canonical text <-> legacy forms)   no project dependencies
   ^                  ^                        ^
materials        patterns/decals/sprites    ui_document
   ^                  ^                        ^
scene_format(V9)  their format versions     .tui version
      all of them read through glyph_ref; none parses a glyph itself
```

`glyph_ref` depends on nothing project-side except the codepoint ceiling from `glyph_set`. That one-way arrow is

## Increments

Each is independently revertible and leaves the tree green. Order is dependency order: the codec first, then one
owner at a time, then the tools that consume references.

### I0 — `glyph_ref`: the codec, with no callers

**Purpose.** One definition of what a cell reference is, in memory and in text.
**Touches.** New `src/glyph_ref.{c,h}`, new `tests/test_glyph_ref.c`; Makefile runner variable, rule and `test`
line. Nothing else.
**Contract.** `glyph_ref_encode(value, buffer, size)` writes `U+XXXX` and refuses a buffer too small rather than
truncating; `glyph_ref_parse(text, size, *value)` accepts `U+XXXX`, a single raw character (legacy materials and
patterns), and a decimal number in 0..255 (legacy `.tui`), and refuses anything else with a named reason. Values
above the cell ceiling are refused, not clamped.
**Acceptance.** Round-trip for every legal value 0..0xFFFF; a refusal table for empty text, `U+`, `U+12`,
`U+GGGG`, `123456`, over-ceiling; canonical output byte-identical across two runs; no allocation; `standards` clean.
**Rollback.** Delete the two files and the runner; nothing imports them yet.

### I1 — Materials: four bands keep their distances, gain references — **DONE**

**Touched.** `assets.h`/`assets.c` (`uint16_t glyphs[4]`, plus a strict ASCII convenience for authoring),
`material_document.*` (signatures and canonical writer), `asset_loader.c` (`parse_glyph_bands`, both forms),
`unified_editor.c` (call sites), `raycast.c` (the intermediates), and the tests that build materials.

**Contract, as built.** `Material.glyphs[4]` is `uint16_t`; the writer emits `glyphs=U+0023,U+0040,U+003A,U+002E`;
the reader accepts that and the legacy `glyphs=#@:.`; a value is one form or the other (mixing is refused), and a
fifth band is refused. Distance bands and thresholds are untouched. Blank stays `U+0020`, which is what `' '` drew.

**Two things this plan got wrong, corrected here because the code says so:**

- **There is no scene V8→V9 step to write.** Scenes carry *material ids* (`material_id`, `default_material`,
  `wall_materials`), not glyph bytes; material definitions live in `assets/materials/<id>.txt`. The claim that
  scenes would need widening was wrong, and dropping it removed the riskiest part of the increment.
- **`raycast.c` had four `uint8_t` intermediates** (`wall_glyph`, and three `glyph` locals). They compiled cleanly
  after the type change — this build has no `-Wconversion` — so they would have truncated silently: `U+3042` would
  have reached the cell as `0x42`. They are `uint16_t` now, and `grid_set` already takes `uint16_t`, so the path is
  codepoint-safe end to end.

**A third finding, about the build.** Folding `glyph_ref.c` into both `$(SRC_ASSETS)` and `$(SRC_ASSET_LOADER)`
produced "multiple definition" for every rule that includes both, and defining `SRC_GLYPH_REF` *after*
`SRC_ASSETS := … $(SRC_GLYPH_REF)` expanded it to nothing because those are immediate assignments. It now lives in
one variable, defined first, folded only into `$(SRC_ASSETS)`.

**Verification.** `tests/test_asset_loader.c` gains two cases: both forms loading (with `U+3042` — a codepoint no
byte could have carried) and three malformed band lists each refusing their material without loading a
half-interpreted one. `tests/test_material_document.c` asserts the canonical write. `test-unified-editor` (107),
`test-asset-loading` paths, `test-core`, `test-decals`, `test-scene-document`, `test-optical-render` all pass, and
`make test` is **99 runners / 1,120 cases / 0 failures**.

**Not yet verified, and deliberately:** frame-checksum parity between a legacy-material scene and a canonical one.
The plan asked for it; it needs a rendering comparison the headless suite does not do, and the contained display
suite is the place for it — the next increment touches patterns, so that check is worth adding once, covering both.


### I2 — Patterns: decals and sprites — **DONE for decals; sprites owe the file encoding**

**Type safety (both owners).** `PatternCell.glyph` is `uint16_t`. Every narrowing site is gone: `decal_io.c`'s two
row readers and its writer, `asset_loader.c`'s sprite loader, `sprite_document.c`'s writer, `sprite_render.c`'s
blank test. Readers refuse a byte above 0x7F in a byte row instead of widening it, and writers refuse rather than
truncate when a cell cannot be carried.

**Decal files: the reference encoding is implemented.** A file may declare `glyph_encoding=refs`; its rows are then
space-separated `U+XXXX` tokens, one per cell, decoded by `pattern_row.c`'s codec (see below). Absent, rows are
byte rows — what every earlier build wrote. The writer chooses from content: ASCII-only patterns stay byte rows
(so no existing asset or fixture churns), and any codepoint a byte cannot carry writes `refs` plus the header.
`tests/test_decal_io.c` proves both halves: an ASCII decal contains no `glyph_encoding` line, and a decal holding
`U+3042` writes `glyph_encoding=refs` + `U+3042` and loads back with the codepoint intact (17/17 pass).

**Sprites: still owed, and stated.** `sprite_document.c` writes byte rows only, and its loader (`asset_loader.c`)
reads byte rows only — so a sprite with a non-ASCII cell cannot be saved (the writer refuses) rather than being
corrupted. The remaining work is the same two edits the decal path already has: honour `glyph_encoding` in the
sprite loader, and the content-based choice in the sprite writer.

**`src/pattern_row.h` — one row codec, header-only on purpose.** Four owners need it, and folding a `.c` into three
different source variables puts one object on some link lines twice — a mistake already made once in this phase
with `glyph_ref.c`. `static inline` has no such failure mode. It refuses a row with the wrong token count, refuses
an ambiguous high byte, and pads short byte rows (what the old reader did, and what existing assets rely on).

**Two findings worth keeping:**

- **A stride bug of my own, caught by the tests.** `PatternCell` is `{uint16_t glyph; uint16_t material_id}`, so
  decoding straight into `&pattern[cell].glyph` writes every other cell: the round-trip test failed with `67 != 66`
  (a glyph landing one cell off). The codec now decodes into a scratch row and copies per cell. The comment in the
  code says why, because the temptation to "just pass the address" is obvious.
- **A test that could not be re-run after a failure.** `test_engine_compatibility` builds a tree of directories and
  asserts `mkdir` succeeds; when an earlier run failed it left them behind and every later run failed at setup with
  `-1 != 0` — which looked like a product bug for two runs. Worth a cleanup in that fixture; recorded rather than
  fixed here because it is test hygiene, not the phase.

**Parity, delivered.** `tests/test_decals.c` gains `test_reference_and_ascii_material_render_identically`: a wall
scene rendered twice through `raycast_render` — once with a material built from `"#@:."`, once from
`{U+0023, U+0040, U+003A, U+002E}` — comparing every cell's glyph, foreground and background. That is the check I1
owed, and it needs no display.


**Verification.** `make test` **99 runners / 1,121 cases / 0 failures**; `make standards` 9/9; `test-decals` 30,
`test-decal-io` 16, `test-sprite-document` 7, `test-sprite-render` 6.


### I3 — Authored UI: `fill_glyph` and `border_glyph`

**Touches.** `ui_document.*`, `.tui` reader/writer, tests.
**Contract.** Both fields become references; the writer emits `U+XXXX`; the reader still accepts `fill_glyph=32`
(decimal); `0` keeps meaning "unset" for `border_glyph`.
**Acceptance.** An existing `.tui` loads to the same rendered frame; re-save and reload are identical; an
over-ceiling value is refused with line and column, and the document is untouched on disk.

### I4 — Glyph browser (read-only view)

**Touches.** New `src/glyph_browser.{c,h}` (model only: search, filter, recents, favourites) and its tests; a UI
surface comes later with the workbench, not here.
**Contract.** Search by codepoint, name, or coverage; report per codepoint which face answers it, whether that is
the sentinel, whether it is one-cell (as `font_fit` already decides), and recents/favourites as caller-owned
state. No rendering, no I/O.
**Acceptance.** With no set installed, every non-ASCII query reports missing/sentinel rather than failing; with the
Misaki set installed, a CJK query reports covered; recents are bounded and deterministic.

### I5 — Glyph-art paste

**Touches.** New pure `src/glyph_art.{c,h}` (text lines → cell rectangles, with validation and bounds), the paste
command in the command system, tests.
**Contract.** Lines preserved, clusters respected (`text_utf8`), target rectangle computed before mutation, growth
limited by measured canvas limits, refusal names the first offending cell, and paste+resize is one command (one
undo step). Never clips silently.
**Acceptance.** ASCII art pastes exactly; a paste one column too wide either grows or refuses per the limit, never
truncates; a malformed line is refused with its position and the canvas unchanged; undo restores the pre-paste
canvas in one step.

### I6 — Font importer, roles, and manifests

**Touches.** `font_manifest` (roles, fallback order, redistribution status), `fontconv` (import entry point),
`app_resources`, tests.
**Contract.** A project declares faces per role with a fallback order; import validates hashes and refuses a
partial set; refresh is atomic; resolution order is declared, not inferred; redistribution status is recorded per
face, and a face marked non-redistributable blocks export rather than being silently embedded.
**Acceptance.** A manifest with two faces and a role each resolves deterministically; a hash mismatch refuses the
whole import and leaves the previous set in place; a face with no recorded redistribution status refuses export
with a named reason.


## Failure modes that must be handled

| Failure | Required behaviour |
|---|---|
| Legacy file with a byte above 0x7F | Refused with its position — never truncated to a byte (the `0xE9 → U+FFE9` class of bug) |
| Over-ceiling codepoint in a document | Refused; document untouched on disk |
| Buffer too small for the canonical form | Refuse, never truncate |
| Partial write during a scene save | Existing atomic-save path; the document is not considered saved |
| Import with a hash mismatch or missing file | Whole import refused; the previous set stays active |
| Canvas too small for a paste, with no room to grow | Refused whole, naming the limit |
| Face present but not covering the role's characters | Resolves to the sentinel and is *reported*, not substituted silently |

## Verification

- Headless, `make test`: every increment adds a runner; no increment may require a display.
- Migration: load a V8 scene and a legacy `.tui`, render, compare frame checksums before and after re-save.
- Determinism: save twice, compare bytes.
- Contained display checks (`make display-suite`) only where a real window is genuinely involved — the authoring
  surface for I4/I5, not the codec.
- `make standards` stays green, including the display-isolation guard.

## Rejected shortcuts

- **Storing UTF-8 in the glyph field.** Recreates the byte-count confusion this phase exists to end.
- **One migration step that rewrites every owner at once.** A partial failure becomes indistinguishable from a
  partial success.
- **A per-owner glyph parser.** Three encodings is the current defect (D-A).
- **Resolving roles by filename convention.** The manifest already carries identity and hashes; guessing from a
  name is "a figure gaining authority by reuse" in file form.

## Open questions this plan does not answer

- `D-05` (material edit scope) and `D-06` (per-cell extensibility) in `OPEN_DECISIONS.md` touch the same files but
  do not block the glyph-reference change; I1 and I2 must not pre-empt them.
- Multi-cell glyphs (emoji, wide CJK) remain out of scope until the `B2` width question is decided.

## First action

`I0` only: create `src/glyph_ref.{c,h}` and `tests/test_glyph_ref.c`, wire the runner, and prove the codec against
the refusal table. It touches no existing file except the Makefile, so it can land and be reverted independently of
every schema decision above.

the whole point: formats depend on the codec, the codec knows no format.
