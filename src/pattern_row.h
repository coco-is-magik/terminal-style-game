/**
 * pattern_row.h — one pattern row, in either of the two encodings a pattern file may use.
 *
 * A pattern file is a grid of cells: decals (`pattern_<n>=`, `art=`), sprites (`pattern_<n>=`). Historically a
 * row was **one byte per cell**, which cannot express anything a converted face can draw beyond Latin-1. The
 * second encoding, declared per file with `glyph_encoding=refs`, is one `U+XXXX` token per cell separated by a
 * single space.
 *
 * **Why the form is declared per file and never per row.** A row cannot be classified by looking at it: `U + 4 1`
 * is valid ASCII art *and* looks like references. Guessing is the ambiguity this phase exists to remove, so the
 * file says which it is, once.
 *
 * **Why these are `static inline` and not a `.c`.** Four owners need them (the decal reader and writer, the
 * sprite reader and writer). Folding a single object file into three different source variables puts it on some
 * link lines twice — a mistake made once already in this phase with `glyph_ref.c`. Internal linkage has no such
 * failure mode, and the functions are a few lines of pure arithmetic.
 *
 * Both functions are total: they refuse rather than truncate, and never write a partial row.
 */

#ifndef PATTERN_ROW_H
#define PATTERN_ROW_H

#include "glyph_ref.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One row of `count` cells in byte form needs no separators; reference form needs at most `count` tokens of seven
   characters each. Callers size their buffer with this. */
#define PATTERN_ROW_BYTES(count) ((count) + 1U)
#define PATTERN_ROW_REFS_BYTES(count) ((count) * (GLYPH_REF_TEXT_CAPACITY + 1U) + 1U)

/**
 * Write `count` cells into `out` as a NUL-terminated row.
 *
 * `references` selects the encoding. In byte form a cell above 0x7F is refused (it cannot be carried); in
 * reference form any addressable codepoint is written. Returns false when a cell cannot be encoded or the buffer
 * is too small, leaving nothing that could be mistaken for a complete row.
 */
static inline bool pattern_row_encode(const uint16_t *cells, unsigned count, bool references, char *out,
                                      size_t capacity) {
    size_t used = 0U;
    unsigned index;

    if (!cells || !out || capacity == 0U) return false;
    for (index = 0U; index < count; index++) {
        if (index > 0U) {
            if (references) {
                if (used + 1U >= capacity) return false;
                out[used++] = ' ';
            }
        }
        if (references) {
            char form[GLYPH_REF_TEXT_CAPACITY];
            size_t length;
            if (glyph_ref_encode(cells[index], form, sizeof(form)) != GLYPH_REF_OK) return false;
            for (length = 0U; form[length] != '\0'; length++) {
                if (used + 1U >= capacity) return false;
                out[used++] = form[length];
            }
        } else {
            if (cells[index] > 0x7FU) return false;
            if (used + 1U >= capacity) return false;
            out[used++] = (char)(unsigned char)cells[index];
        }
    }
    out[used] = '\0';
    return true;
}

/**
 * Read exactly `count` cells from `size` bytes of `text`.
 *
 * Reference form requires exactly `count` tokens; a row with too many or too few is refused, because a half-read
 * grid is a corrupted asset. Byte form pads a short row with blanks (files may omit trailing blanks) and ignores
 * anything past `count` — that is what the previous reader did, and existing assets depend on it; a byte above
 * 0x7F is refused.
 */
static inline bool pattern_row_decode(const char *text, size_t size, bool references, uint16_t *cells,
                                      unsigned count) {
    unsigned index = 0U;
    size_t cursor = 0U;

    if (!text || !cells) return false;
    if (references) {
        while (index < count) {
            size_t start = cursor;
            while (cursor < size && text[cursor] != ' ') cursor++;
            if (cursor == start) return false; /* empty token: two spaces, or a trailing one */
            if (glyph_ref_parse(text + start, cursor - start, &cells[index]) != GLYPH_REF_OK) return false;
            index++;
            if (cursor < size) cursor++; /* the separator */
            if (cursor >= size) break;
        }
        /* Anything left over is an extra token, i.e. a row wider than the grid. */
        if (cursor < size) return false;
        if (index != count) return false;
        return true;
    }

    while (index < count) {
        uint16_t cell = (uint16_t)' ';
        if (cursor < size) {
            unsigned char byte = (unsigned char)text[cursor++];
            if (byte > 0x7FU) return false;
            cell = (uint16_t)byte;
        }
        cells[index++] = cell;
    }
    return true;
}

#endif /* PATTERN_ROW_H */
