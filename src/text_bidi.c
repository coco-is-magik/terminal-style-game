/** text_bidi.c — see text_bidi.h for the exact subset and what it declines to do. */

#include "text_bidi.h"

#include "text_utf8.h"

#include <string.h>

static TextUtf8BidiClass class_of(uint32_t codepoint) {
    return text_utf8_bidi_class(codepoint);
}

bool text_bidi_has_right_to_left(const uint32_t *codepoints, size_t count) {
    size_t i;
    if (!codepoints) return false;
    for (i = 0U; i < count; i++) {
        if (text_utf8_bidi_is_right_to_left(class_of(codepoints[i]))) return true;
    }
    return false;
}

TextBidiDirection text_bidi_paragraph_direction(const uint32_t *codepoints, size_t count) {
    size_t i;
    if (!codepoints) return TEXT_BIDI_LTR;
    for (i = 0U; i < count; i++) {
        TextUtf8BidiClass class_ = class_of(codepoints[i]);
        if (text_utf8_bidi_is_right_to_left(class_)) return TEXT_BIDI_RTL;
        if (class_ == TEXT_UTF8_BIDI_L) return TEXT_BIDI_LTR;
    }
    return TEXT_BIDI_LTR;
}

/* The direction a character imposes on its neighbours, for N1: numbers act as R, everything else as its own
   class. Returns 1 for right-to-left, 0 for left-to-right, -1 for a neutral (which imposes nothing). */
static int strong_direction(uint32_t codepoint) {
    TextUtf8BidiClass class_ = class_of(codepoint);
    if (text_utf8_bidi_is_right_to_left(class_) || class_ == TEXT_UTF8_BIDI_EN ||
        class_ == TEXT_UTF8_BIDI_AN) return 1;
    if (class_ == TEXT_UTF8_BIDI_L) return 0;
    return -1;
}

/* Resolve one level per codepoint.
 *
 * The rules this subset keeps, in UAX#9's order:
 *   - X: a strong character takes its own direction's level (a right-to-left character inside a
 *     right-to-left paragraph is level 1, an L is level 2 there and 0 otherwise).
 *   - W/first pass on numbers: a number takes the deeper level when a right-to-left character precedes it,
 *     so that rule L2 reverses it twice and its digits are read left to right.
 *   - N1/N2 for neutrals: a run of neutrals takes the direction of the strong text on *both* sides when
 *     those agree, and the paragraph's direction otherwise, with the ends of the row counting as the
 *     paragraph. Two corrections came from tests, and both matter: looking only backwards attaches a
 *     trailing space to the right-to-left run before it, and comparing *levels* instead of *directions*
 *     lets a space between digits and Latin join the wrong run — N1 says a number acts as R, so that space
 *     belongs to the paragraph, not to the level-2 stretch on either side of it.
 */
static size_t resolve_levels(const uint32_t *codepoints, size_t count, TextBidiDirection paragraph,
                             unsigned char *levels, size_t capacity) {
    size_t limit = count < capacity ? count : capacity;
    unsigned char paragraph_level = paragraph == TEXT_BIDI_RTL ? 1U : 0U;
    unsigned char previous_strong = paragraph_level;
    size_t i;

    /* First pass: strong characters and numbers. Neutrals are marked with 0xFF for the second pass. */
    for (i = 0U; i < limit; i++) {
        TextUtf8BidiClass class_ = class_of(codepoints[i]);
        if (text_utf8_bidi_is_right_to_left(class_)) {
            levels[i] = 1U;
            previous_strong = 1U;
        } else if (class_ == TEXT_UTF8_BIDI_EN || class_ == TEXT_UTF8_BIDI_AN) {
            levels[i] = previous_strong == 1U ? 2U : 0U;
        } else if (class_ == TEXT_UTF8_BIDI_L) {
            levels[i] = paragraph == TEXT_BIDI_RTL ? 2U : 0U;
            previous_strong = levels[i];
        } else {
            levels[i] = 0xFFU;
        }
    }

    /* Second pass: each neutral run decides from the *directions* of its two neighbours. */
    for (i = 0U; i < limit;) {
        size_t start;
        size_t end;
        size_t scan;
        int before = -1;
        int after = -1;
        int direction;

        if (levels[i] != 0xFFU) { i++; continue; }
        start = i;
        while (i < limit && levels[i] == 0xFFU) i++;
        end = i;
        for (scan = start; scan > 0U && before < 0; ) {
            scan--;
            before = strong_direction(codepoints[scan]);
        }
        for (scan = end; scan < limit && after < 0; scan++) {
            after = strong_direction(codepoints[scan]);
        }
        if (before < 0) before = paragraph == TEXT_BIDI_RTL ? 1 : 0;
        if (after < 0) after = paragraph == TEXT_BIDI_RTL ? 1 : 0;
        direction = before == after ? before : (paragraph == TEXT_BIDI_RTL ? 1 : 0);
        for (; start < end; start++) {
            levels[start] = direction == 1 ? 1U : (paragraph == TEXT_BIDI_RTL ? 2U : 0U);
        }
    }
    return limit;
}


static void reverse_indices(size_t *indices, size_t start, size_t end) {
    while (start + 1U < end) {
        size_t temporary = indices[start];
        indices[start] = indices[end - 1U];
        indices[end - 1U] = temporary;
        start++;
        end--;
    }
}

size_t text_bidi_levels(const uint32_t *codepoints, size_t count, TextBidiDirection paragraph,
                        unsigned char *levels, size_t capacity) {
    if (!codepoints || !levels) return 0U;
    return resolve_levels(codepoints, count, paragraph, levels, capacity);
}

/* The mirrored pairs this project will draw.
 *
 * UAX#9 rule L4: a character is drawn mirrored when its resolved level is odd *and* it carries the
 * Bidi_Mirrored property. `utf8proc` gives the property but not the mapping, so the mapping is curated here —
 * and it is curated to the bracketing a cell row can actually contain: ASCII, Latin-1, general punctuation,
 * arrows-free maths brackets, and the CJK families an 8x8 face would ship. A test asserts every pair below
 * carries the vendored flag on both sides, so this table cannot claim a mirror the data does not.
 */
static const struct {
    uint32_t left;
    uint32_t right;
} kMirrorPairs[] = {
    {0x0028U, 0x0029U},   /* ( ) */
    {0x003CU, 0x003EU},   /* < > */
    {0x005BU, 0x005DU},   /* [ ] */
    {0x007BU, 0x007DU},   /* { } */
    {0x00ABU, 0x00BBU},   /* « » */
    {0x2039U, 0x203AU},   /* ‹ › */
    {0x2045U, 0x2046U},   /* ⁅ ⁆ */
    {0x207DU, 0x207EU},   /* ⁽ ⁾ */
    {0x208DU, 0x208EU},   /* ₍ ₎ */
    {0x2264U, 0x2265U},   /* ≤ ≥ */
    {0x2266U, 0x2267U},   /* ≦ ≧ */
    {0x2308U, 0x2309U},   /* ⌈ ⌉ */
    {0x230AU, 0x230BU},   /* ⌊ ⌋ */
    {0x2329U, 0x232AU},   /* 〈 〉 */
    {0x27E8U, 0x27E9U},   /* ⟨ ⟩ */
    {0x27EAU, 0x27EBU},   /* ⟪ ⟫ */
    {0x3008U, 0x3009U},   /* 〈 〉 */
    {0x300AU, 0x300BU},   /* 《 》 */
    {0x300CU, 0x300DU},   /* 「 」 */
    {0x300EU, 0x300FU},   /* 『 』 */
    {0x3010U, 0x3011U},   /* 【 】 */
    {0x3014U, 0x3015U},   /* 〔 〕 */
    {0x3016U, 0x3017U},   /* 〖 〗 */
    {0x3018U, 0x3019U},   /* 〘 〙 */
    {0x301AU, 0x301BU},   /* 〚 〛 */
    {0xFF08U, 0xFF09U},   /* （ ） */
    {0xFF3BU, 0xFF3DU},   /* ［ ］ */
    {0xFF5BU, 0xFF5DU},   /* ｛ ｝ */
    {0xFF62U, 0xFF63U}    /* ｢ ｣ */
};

bool text_bidi_mirrors(uint32_t codepoint) {
    size_t i;
    for (i = 0U; i < sizeof(kMirrorPairs) / sizeof(kMirrorPairs[0]); i++) {
        if (kMirrorPairs[i].left == codepoint || kMirrorPairs[i].right == codepoint) return true;
    }
    return false;
}

uint32_t text_bidi_mirror(uint32_t codepoint) {
    size_t i;
    for (i = 0U; i < sizeof(kMirrorPairs) / sizeof(kMirrorPairs[0]); i++) {
        if (kMirrorPairs[i].left == codepoint) return kMirrorPairs[i].right;
        if (kMirrorPairs[i].right == codepoint) return kMirrorPairs[i].left;
    }
    return codepoint;
}

/* The number of curated pairs, for the test that checks them against the vendored flag. */
size_t text_bidi_mirror_pair_count(void) {
    return sizeof(kMirrorPairs) / sizeof(kMirrorPairs[0]);
}

void text_bidi_mirror_pair(size_t index, uint32_t *out_left, uint32_t *out_right) {
    if (index >= text_bidi_mirror_pair_count() || !out_left || !out_right) return;
    *out_left = kMirrorPairs[index].left;
    *out_right = kMirrorPairs[index].right;
}

size_t text_bidi_order(const uint32_t *codepoints, size_t count, TextBidiDirection paragraph,
                       size_t *out_indices, size_t capacity) {
    unsigned char levels[TEXT_BIDI_MAX_RUN];
    size_t i;

    if (!codepoints || !out_indices) return 0U;
    if (count > TEXT_BIDI_MAX_RUN || count > capacity) return 0U;

    (void)resolve_levels(codepoints, count, paragraph, levels, count);
    for (i = 0U; i < count; i++) out_indices[i] = i;

    /* Rule L2 on the *indices*: deepest level first, so a number inside a right-to-left run is reversed back
       into reading order, then the run that contains it. One implementation, used by both entry points. */
    for (i = 0U; i < count;) {
        if (levels[i] < 2U) { i++; continue; }
        {
            size_t start = i;
            while (i < count && levels[i] >= 2U) i++;
            reverse_indices(out_indices, start, i);
        }
    }
    for (i = 0U; i < count;) {
        if (levels[i] < 1U) { i++; continue; }
        {
            size_t start = i;
            while (i < count && levels[i] >= 1U) i++;
            reverse_indices(out_indices, start, i);
        }
    }
    return count;
}

bool text_bidi_reorder(uint32_t *codepoints, size_t count, TextBidiDirection paragraph) {
    size_t order[TEXT_BIDI_MAX_RUN];
    /* Zero-initialised so the copy below can never read a slot the loop did not fill — the analyser cannot
       prove `count > 0` reaches the loop, and neither should a reader have to. This path is not per-frame. */
    uint32_t visual[TEXT_BIDI_MAX_RUN] = {0};
    size_t written;
    size_t i;

    if (!codepoints) return false;
    if (count == 0U) return true;
    if (count > TEXT_BIDI_MAX_RUN) return false; /* one row of cells, not a document: refuse rather than lie */

    written = text_bidi_order(codepoints, count, paragraph, order, TEXT_BIDI_MAX_RUN);
    if (written != count) return false;
    for (i = 0U; i < count; i++) visual[i] = codepoints[order[i]];
    memcpy(codepoints, visual, count * sizeof(*codepoints));
    return true;
}
