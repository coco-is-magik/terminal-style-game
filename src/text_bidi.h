/**
 * text_bidi.h — the UAX#9 subset a cell row can act on
 *
 * V1-4's D5 deferred bidi to this phase with an explicit interim rule ("RTL is refused with a typed
 * diagnostic"). V1-6 took that rule (D-C) and this module is the increment it deferred. It is a **subset**,
 * stated up front so nobody mistakes it for the algorithm:
 *
 * - **What it does:** paragraph direction from the first strong character, levels 0–2, and rule L2
 *   (reverse maximal level-1 runs, then maximal level-2 runs inside them). That is exactly enough to lay
 *   out "Latin with a Hebrew phrase in it" and "a Hebrew phrase with Latin in it" correctly, and to keep
 *   digits in reading order in both.
 * - **What it does not do:** no explicit embeddings, overrides or isolates — authored text refuses them as
 *   format characters (`ui_text`, I3), so they cannot reach here; no bracket pairing (N0); no mirroring of
 *   punctuation. Each is a later increment with its own tests, not a silent gap in this one.
 *
 * Pure: codepoints in, codepoints out, no I/O, no globals. The drawing side will call it with the clusters
 * of one row, which is the unit a cell grid has.
 */

#ifndef TEXT_BIDI_H
#define TEXT_BIDI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TEXT_BIDI_LTR = 0,
    TEXT_BIDI_RTL
} TextBidiDirection;

/* True when any codepoint in the run is strongly right-to-left. The ingest rule (D-C) asks this; once
   drawing handles it, so will the decision to accept rather than refuse. */
bool text_bidi_has_right_to_left(const uint32_t *codepoints, size_t count);

/* The paragraph's base direction: the first strong character wins; with no strong character the answer is
   LTR, which is what a terminal does with a row of digits and punctuation. */
TextBidiDirection text_bidi_paragraph_direction(const uint32_t *codepoints, size_t count);

/**
 * Reorder `codepoints` in place into visual order for a cell row.
 *
 * The buffer is not resized and every element is preserved: this decides *order*, not content. Returns
 * false for an unusable argument and leaves the buffer untouched.
 */
bool text_bidi_reorder(uint32_t *codepoints, size_t count, TextBidiDirection paragraph);

/* The largest run this module will reorder: one row of cells, generously. Above this the caller must split
   the run (and should know that a run split in two is reordered as two). */
#define TEXT_BIDI_MAX_RUN 512U

/**
 * The visual order of a run, as a permutation of its indices.
 *
 * This is what a cell writer needs: it holds *clusters*, not codepoints, and a cluster's first codepoint is
 * what decides its direction. `out_indices[i]` is the source index that belongs at visual position `i`, so a
 * writer walks the output array and emits `clusters[out_indices[i]]`. Returns the number of indices written
 * (0 for an unusable argument or a run longer than TEXT_BIDI_MAX_RUN).
 */
size_t text_bidi_order(const uint32_t *codepoints, size_t count, TextBidiDirection paragraph,
                       size_t *out_indices, size_t capacity);

/* The resolved level of each codepoint (0, 1 or 2), for tests and for a caller that wants to know why an
   order came out as it did. Writes at most `capacity` entries and reports how many it wrote. */
size_t text_bidi_levels(const uint32_t *codepoints, size_t count, TextBidiDirection paragraph,
                        unsigned char *levels, size_t capacity);

/**
 * Mirroring, for rule L4: a character is drawn mirrored when its resolved level is odd *and* it is one this
 * project can map. `text_bidi_mirrors` answers the second half; `text_bidi_mirror` returns the partner, or the
 * codepoint itself when there is none.
 *
 * The mapping is curated in `text_bidi.c` because the vendored `utf8proc` carries Unicode's `Bidi_Mirrored`
 * flag but not the `BidiMirroring.txt` pairs. `text_bidi_mirror_pair_count` / `text_bidi_mirror_pair` expose
 * the table so a test can assert every pair really is flagged as mirrored in the vendored data.
 */
bool text_bidi_mirrors(uint32_t codepoint);
uint32_t text_bidi_mirror(uint32_t codepoint);
size_t text_bidi_mirror_pair_count(void);
void text_bidi_mirror_pair(size_t index, uint32_t *out_left, uint32_t *out_right);

#endif /* TEXT_BIDI_H */
