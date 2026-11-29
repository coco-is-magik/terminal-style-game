/*
 * test_text_bidi.c — the UAX#9 subset (V1-6's deferral from D-C)
 *
 * The cases are the ones a cell row actually meets: Latin with a Hebrew phrase in it, a Hebrew phrase with
 * Latin in it, digits that must keep their order either way, and the neutrals that decide whether two runs
 * are one run or two.
 */

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>

#include <cmocka.h>

#include "../src/text_bidi.h"
#include "../src/text_utf8.h"

#include <stddef.h>
#include <string.h>

/* U+05D0..U+05D3 HEBREW LETTERS alef, bet, gimel, dalet: pure RTL, one cluster each. */
#define HE_ALEF 0x05D0U
#define HE_BET 0x05D1U
#define HE_GIMEL 0x05D2U

static void test_classes_come_from_the_vendored_data(void **state) {
    (void)state;

    assert_int_equal(text_utf8_bidi_class('a'), TEXT_UTF8_BIDI_L);
    assert_int_equal(text_utf8_bidi_class(0x3042U), TEXT_UTF8_BIDI_L);      /* あ */
    assert_int_equal(text_utf8_bidi_class(HE_ALEF), TEXT_UTF8_BIDI_R);
    assert_int_equal(text_utf8_bidi_class(0x0627U), TEXT_UTF8_BIDI_AL);     /* Arabic alef */
    assert_int_equal(text_utf8_bidi_class('7'), TEXT_UTF8_BIDI_EN);
    assert_int_equal(text_utf8_bidi_class(0x0660U), TEXT_UTF8_BIDI_AN);     /* Arabic-Indic zero */
    assert_int_equal(text_utf8_bidi_class(' '), TEXT_UTF8_BIDI_NEUTRAL);
    assert_int_equal(text_utf8_bidi_class('.'), TEXT_UTF8_BIDI_NEUTRAL);

    assert_true(text_utf8_bidi_is_right_to_left(TEXT_UTF8_BIDI_R));
    assert_true(text_utf8_bidi_is_right_to_left(TEXT_UTF8_BIDI_AL));
    assert_false(text_utf8_bidi_is_right_to_left(TEXT_UTF8_BIDI_L));
    assert_false(text_utf8_bidi_is_right_to_left(TEXT_UTF8_BIDI_EN));
    assert_string_equal(text_utf8_bidi_class_name(TEXT_UTF8_BIDI_NEUTRAL), "NEUTRAL");
}

static void test_paragraph_direction_follows_the_first_strong_character(void **state) {
    const uint32_t digits[] = {'1', '2', '3', ' ', '.'};
    const uint32_t latin_first[] = {'a', ' ', HE_ALEF};
    const uint32_t hebrew_first[] = {HE_ALEF, ' ', 'a'};
    (void)state;

    /* No strong character at all: LTR, which is what a row of digits and punctuation means. */
    assert_int_equal(text_bidi_paragraph_direction(digits, 5U), TEXT_BIDI_LTR);
    assert_int_equal(text_bidi_paragraph_direction(latin_first, 3U), TEXT_BIDI_LTR);
    assert_int_equal(text_bidi_paragraph_direction(hebrew_first, 3U), TEXT_BIDI_RTL);
    assert_false(text_bidi_has_right_to_left(digits, 5U));
    assert_true(text_bidi_has_right_to_left(hebrew_first, 3U));
}

static void test_ltr_text_is_untouched(void **state) {
    uint32_t text[] = {'a', 'b', ' ', 0x3042U, 'c'};
    const uint32_t expected[] = {'a', 'b', ' ', 0x3042U, 'c'};
    (void)state;

    assert_true(text_bidi_reorder(text, 5U, TEXT_BIDI_LTR));
    assert_memory_equal(text, expected, sizeof(expected));
}

static void test_one_hebrew_run_is_reversed_and_nothing_else_moves(void **state) {
    uint32_t text[] = {'a', 'b', ' ', HE_ALEF, HE_BET, HE_GIMEL, ' ', 'c', 'd'};
    /* The three Hebrew letters are one run: it reverses, the Latin either side does not. */
    const uint32_t expected[] = {'a', 'b', ' ', HE_GIMEL, HE_BET, HE_ALEF, ' ', 'c', 'd'};
    (void)state;

    assert_true(text_bidi_reorder(text, 9U, TEXT_BIDI_LTR));
    assert_memory_equal(text, expected, sizeof(expected));
}

static void test_digits_keep_their_order_inside_a_right_to_left_run(void **state) {
    uint32_t text[] = {HE_ALEF, HE_BET, ' ', '1', '2', '3'};
    /* Visual order: the number stays "123" and the words reverse around it, because L2 reverses the
       deeper level first and then the run that contains it. */
    const uint32_t expected[] = {'1', '2', '3', ' ', HE_BET, HE_ALEF};
    (void)state;

    assert_true(text_bidi_reorder(text, 6U, TEXT_BIDI_RTL));
    assert_memory_equal(text, expected, sizeof(expected));
}

static void test_right_to_left_paragraph_places_latin_runs_readably(void **state) {
    uint32_t text[] = {HE_ALEF, HE_BET, ' ', 'o', 'k'};
    /* A right-to-left paragraph: the Hebrew belongs at the right of the row and reads right to left, so in a
       left-to-right cell buffer the Latin run comes first and stays in reading order. */
    const uint32_t expected[] = {'o', 'k', ' ', HE_BET, HE_ALEF};
    (void)state;

    assert_true(text_bidi_reorder(text, 5U, TEXT_BIDI_RTL));
    assert_memory_equal(text, expected, sizeof(expected));
}

static void test_neutrals_join_the_run_before_them(void **state) {
    uint32_t text[] = {HE_ALEF, ',', HE_BET};
    /* The comma takes the level of the Hebrew before it, so all three reverse as one run rather than leaving
       the comma stranded between two directions. */
    const uint32_t expected[] = {HE_BET, ',', HE_ALEF};
    (void)state;

    assert_true(text_bidi_reorder(text, 3U, TEXT_BIDI_LTR));
    assert_memory_equal(text, expected, sizeof(expected));
}

static void test_unusable_arguments_are_refused(void **state) {
    uint32_t text[] = {'a'};
    unsigned char levels[4];
    uint32_t big[TEXT_BIDI_MAX_RUN + 1U];
    size_t i;
    (void)state;

    assert_false(text_bidi_reorder(NULL, 3U, TEXT_BIDI_LTR));
    /* A row of cells, not a document: one codepoint past the documented bound is refused rather than lied
       about, and the bound itself is allowed. */
    for (i = 0U; i < TEXT_BIDI_MAX_RUN + 1U; i++) big[i] = HE_ALEF;
    assert_false(text_bidi_reorder(big, TEXT_BIDI_MAX_RUN + 1U, TEXT_BIDI_LTR));
    assert_int_equal(big[0], HE_ALEF);
    assert_true(text_bidi_reorder(big, TEXT_BIDI_MAX_RUN, TEXT_BIDI_LTR));
    /* Levels of an empty run: nothing to say, and no crash. */
    assert_int_equal(text_bidi_levels(text, 0U, TEXT_BIDI_LTR, levels, 4U), 0U);
    assert_int_equal(text_bidi_levels(NULL, 1U, TEXT_BIDI_LTR, levels, 4U), 0U);
}

/* A cell writer holds clusters, not codepoints, so it needs the permutation rather than a reordered array.
   The two entry points must agree, or a writer and a test would disagree about the same row. */
static void test_order_is_the_permutation_reorder_applies(void **state) {
    const uint32_t source[] = {'a', 'b', ' ', HE_ALEF, HE_BET, ' ', '1', '2'};
    uint32_t reordered[8];
    size_t order[8];
    size_t count;
    size_t i;
    (void)state;

    count = text_bidi_order(source, 8U, TEXT_BIDI_LTR, order, 8U);
    assert_int_equal(count, 8U);
    /* The Hebrew run reverses; the digits and the Latin keep their places. */
    memcpy(reordered, source, sizeof(source));
    assert_true(text_bidi_reorder(reordered, 8U, TEXT_BIDI_LTR));
    for (i = 0U; i < 8U; i++) assert_int_equal(reordered[i], source[order[i]]);

    /* An LTR row is the identity permutation, which is what keeps every ASCII frame unchanged. */
    {
        const uint32_t ascii[] = {'h', 'e', 'l', 'l', 'o'};
        count = text_bidi_order(ascii, 5U, TEXT_BIDI_LTR, order, 5U);
        assert_int_equal(count, 5U);
        for (i = 0U; i < 5U; i++) assert_int_equal(order[i], i);
    }
    /* Too little capacity is refused rather than half-filled. */
    assert_int_equal(text_bidi_order(source, 8U, TEXT_BIDI_LTR, order, 4U), 0U);
}

/* The mirror table is curated, so it must be checked against the data it claims to describe: every pair has
   to carry Unicode's Bidi_Mirrored flag on *both* sides in the vendored utf8proc. A pair that does not would
   be a mirror we invented. */
static void test_mirror_table_agrees_with_the_vendored_flag(void **state) {
    size_t count = text_bidi_mirror_pair_count();
    size_t i;
    (void)state;

    assert_true(count > 0U);
    for (i = 0U; i < count; i++) {
        uint32_t left = 0U;
        uint32_t right = 0U;
        text_bidi_mirror_pair(i, &left, &right);
        assert_true(text_utf8_bidi_mirrored(left));
        assert_true(text_utf8_bidi_mirrored(right));
        /* And the map is its own inverse, which is what stops a half-mirrored pair. */
        assert_int_equal(text_bidi_mirror(left), right);
        assert_int_equal(text_bidi_mirror(right), left);
    }

    /* A character with no partner is returned unchanged, and is not claimed as mirrorable. */
    assert_int_equal(text_bidi_mirror('a'), (uint32_t)'a');
    assert_false(text_bidi_mirrors('a'));
    assert_true(text_bidi_mirrors(0x0028U));
    assert_false(text_bidi_mirrors(0x05D0U)); /* a letter, not a bracket */
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_classes_come_from_the_vendored_data),
        cmocka_unit_test(test_paragraph_direction_follows_the_first_strong_character),
        cmocka_unit_test(test_ltr_text_is_untouched),
        cmocka_unit_test(test_one_hebrew_run_is_reversed_and_nothing_else_moves),
        cmocka_unit_test(test_digits_keep_their_order_inside_a_right_to_left_run),
        cmocka_unit_test(test_right_to_left_paragraph_places_latin_runs_readably),
        cmocka_unit_test(test_neutrals_join_the_run_before_them),
        cmocka_unit_test(test_unusable_arguments_are_refused),
        cmocka_unit_test(test_order_is_the_permutation_reorder_applies),
        cmocka_unit_test(test_mirror_table_agrees_with_the_vendored_flag)
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
