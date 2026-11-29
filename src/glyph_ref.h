/**
 * glyph_ref.h — one definition of what a glyph reference is, in memory and in text.
 *
 * V1-7's first increment, and deliberately only that: three owners (materials, patterns, authored UI) each parse
 * their own glyph form today, which is three answer to "what is a glyph in a file". This module answers it once.
 * It is pure — no I/O, no allocation, no rendering — so it can be tested with no display and no filesystem, the
 * same shape as `glyph_set` and `font_hex`.
 *
 * The in-memory value is `uint16_t`: the same domain as `Cell.glyph`, whose reserved values the V1-5 decision
 * already fixed (`0x0000` blank, `0xFFFF` unset/absent). Nothing narrows or widens at a boundary.
 *
 * The canonical text form is `U+XXXX` — uppercase, four digits for the BMP, e.g. `U+3042`. A *bare* character was
 * rejected as the canonical form because it is ambiguous in a byte-oriented file: is that one cell, or the first
 * byte of a UTF-8 sequence? That ambiguity is the defect V1-7 exists to remove, and `U+XXXX` cannot be produced
 * by truncating a multi-byte character.
 *
 * Legacy forms are still read, because documents written by every previous build must load:
 *
 *   - a single byte `0x00..0x7F` — the form materials (`glyphs=#@:.`) and pattern rows use today;
 *   - a decimal number `0..255` — the form `.tui` writes for `fill_glyph=`/`border_glyph=` today.
 *
 * A single byte **above** `0x7F` is refused rather than accepted as a Latin-1 codepoint: in a file it is
 * indistinguishable from the first byte of a UTF-8 sequence, which is exactly how `0xE9` once became `U+FFE9`.
 */

#ifndef GLYPH_REF_H
#define GLYPH_REF_H

#include <stddef.h>
#include <stdint.h>

/* `U+FFFF` plus a NUL. Encode refuses a smaller buffer instead of truncating. */
#define GLYPH_REF_TEXT_CAPACITY 7U

typedef enum {
    GLYPH_REF_OK = 0,
    /* A caller-supplied argument was unusable: no buffer, no output pointer, zero capacity. */
    GLYPH_REF_INVALID_ARGUMENT,
    /* The text is not any accepted form: empty, a bad prefix, a non-hex digit, trailing junk. */
    GLYPH_REF_INVALID_TEXT,
    /* A legible form naming a value this cell cannot hold (e.g. `U+1F600`, or decimal `300`). */
    GLYPH_REF_OUT_OF_RANGE,
    /* A single byte above 0x7F: ambiguous between Latin-1 and the start of a UTF-8 sequence. */
    GLYPH_REF_AMBIGUOUS_BYTE,
    /* The caller's buffer cannot hold the canonical form. */
    GLYPH_REF_BUFFER_TOO_SMALL
} GlyphRefResult;

/**
 * Write `value` as `U+XXXX` into `buffer`, NUL-terminated.
 *
 * `capacity` must be at least GLYPH_REF_TEXT_CAPACITY. Returns GLYPH_REF_BUFFER_TOO_SMALL without writing a
 * partial form, so a caller can never end up with half a reference in a file.
 */
GlyphRefResult glyph_ref_encode(uint16_t value, char *buffer, size_t capacity);

/**
 * Parse the canonical form, `U+XXXX`, into `*out_value`.
 *
 * This deliberately does **not** guess legacy forms. A single `'0'` is ambiguous — the character `'0'` (U+0030)
 * or the decimal value 0 — and a codec that guesses is the defect this module exists to remove. Each owner knows
 * which legacy form its own format used, so it calls the matching function below; nothing infers.
 */
GlyphRefResult glyph_ref_parse(const char *text, size_t size, uint16_t *out_value);

/**
 * Parse a legacy **single character** — the form materials (`glyphs=#@:.`) and pattern rows use today.
 *
 * `size` must be exactly 1. A byte above 0x7F is refused (`GLYPH_REF_AMBIGUOUS_BYTE`): in a file it is
 * indistinguishable from the first byte of a UTF-8 sequence.
 */
GlyphRefResult glyph_ref_parse_character(const char *text, size_t size, uint16_t *out_value);

/**
 * Parse a legacy **decimal byte** — the form `.tui` writes for `fill_glyph=`/`border_glyph=` today.
 *
 * Accepts 0..255; a larger decimal is `GLYPH_REF_OUT_OF_RANGE`, because those fields were bytes.
 */
GlyphRefResult glyph_ref_parse_decimal(const char *text, size_t size, uint16_t *out_value);

/* Stable short name for a result, for tool output and test failure messages. */
const char *glyph_ref_result_name(GlyphRefResult result);

#endif /* GLYPH_REF_H */
