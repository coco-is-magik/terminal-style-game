/**
 * tests/test_grid_print.c — V1-6 I0: one grapheme cluster, one cell
 *
 * The regression this guards is concrete: a UTF-8 `あ` used to be drawn as three unrelated Latin-1
 * glyphs because the writer read one byte per cell. The ASCII cases are here to prove the change is
 * invisible to the text that dominates the interface.
 */

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "../src/grid.h"
#include "../src/text_utf8.h"   /* TEXT_UTF8_MAX_CLUSTER_BYTES, used by the bound case */

static const SDL_Color k_fg = {255, 255, 255, 255};
static const SDL_Color k_bg = {0, 0, 0, 255};

static uint16_t cell_at(Grid *grid, int x, int y) {
    Cell cell;
    assert_true(grid_get(grid, x, y, &cell));
    return cell.glyph;
}

static void test_ascii_is_unchanged(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 1, 1, "AB", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 1, 1), 0x0041U);
    assert_int_equal(cell_at(grid, 2, 1), 0x0042U);
    grid_destroy(grid);
}

static void test_newline_still_breaks_the_line(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 0, 0, "A\nB", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 0, 0), 0x0041U);
    assert_int_equal(cell_at(grid, 0, 1), 0x0042U);
    grid_destroy(grid);
}

/* The bug this increment exists for: three bytes must be one cell, not three. */
static void test_multibyte_is_one_cell(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 0, 0, "\xE3\x81\x82", k_fg, k_bg));   /* あ */
    assert_int_equal(cell_at(grid, 0, 0), 0x3042U);
    assert_int_equal(cell_at(grid, 1, 0), 0x0000U);                     /* nothing spilled into column 1 */
    grid_destroy(grid);
}

static void test_two_byte_sequence_is_one_cell(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 0, 0, "\xC3\xA9", k_fg, k_bg));   /* é */
    assert_int_equal(cell_at(grid, 0, 0), 0x00E9U);
    assert_int_equal(cell_at(grid, 1, 0), 0x0000U);
    grid_destroy(grid);
}

/* A combining mark belongs to the cluster before it, so it costs no column of its own. */
static void test_combining_mark_shares_the_base_cell(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 0, 0, "e\xCC\x81" "X", k_fg, k_bg));   /* e + U+0301, then X */
    assert_int_equal(cell_at(grid, 0, 0), 0x0065U);   /* the cluster's first codepoint */
    assert_int_equal(cell_at(grid, 1, 0), 0x0058U);   /* X is the very next column */
    grid_destroy(grid);
}

/* U+1F600 is above what a 16-bit cell can address, so it is refused rather than truncated to a
   different character. Nothing is written, and the caller learns it did not all fit. */
static void test_astral_codepoint_is_refused_not_truncated(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    assert_false(grid_print(grid, 0, 0, "\xF0\x9F\x98\x80", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 0, 0), 0x0000U);
    grid_destroy(grid);
}

static void test_malformed_text_stops_the_walk(void **state) {
    Grid *grid = grid_create(8, 4);
    (void)state;
    assert_non_null(grid);
    /* A cluster is atomic: the malformed byte appears while the cluster starting at 'A' is still being
       read (a cluster ends at the *next* codepoint's boundary, and that codepoint is what fails), so
       neither the cluster nor anything after it is written. The trade-off is deliberate — committing
       half a cluster is worse than committing none of it — and it is why callers that care validate
       first rather than inspecting the grid afterwards. */
    assert_false(grid_print(grid, 0, 0, "A\x80" "B", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 0, 0), 0x0000U);
    grid_destroy(grid);
}

static void test_over_long_cluster_stops_the_walk(void **state) {
    /* Two bytes per combining mark, plus the base, plus room for the terminator that strlen needs. */
    char text[2U + (TEXT_UTF8_MAX_CLUSTER_BYTES * 2U)];
    Grid *grid = grid_create(8, 4);
    size_t i = 0U;
    (void)state;
    assert_non_null(grid);
    text[i++] = 'a';
    /* The loop writes two bytes per iteration, so it must stop two clear of the end to leave the
       terminator inside the buffer — the arithmetic that GCC's stringop analysis caught here. */
    while (i + 2U < sizeof(text)) {
        text[i++] = (char)0xCC;
        text[i++] = (char)0x81;
    }
    text[i] = '\0';
    assert_false(grid_print(grid, 0, 0, text, k_fg, k_bg));
    grid_destroy(grid);
}

static void test_null_arguments_are_refused(void **state) {
    Grid *grid = grid_create(4, 2);
    (void)state;
    assert_non_null(grid);
    assert_false(grid_print(NULL, 0, 0, "A", k_fg, k_bg));
    assert_false(grid_print(grid, 0, 0, NULL, k_fg, k_bg));
    grid_destroy(grid);
}

/* A Hebrew phrase inside a Latin row: the phrase reads right to left, everything around it does not move.
   This is the test that says the bidi subset is wired into the writer rather than merely available. */
static void test_hebrew_phrase_is_drawn_in_visual_order(void **state) {
    Grid *grid = grid_create(12, 2);
    (void)state;
    assert_non_null(grid);
    /* "ab " + alef bet + " c" — two Hebrew letters form one right-to-left run. */
    assert_true(grid_print(grid, 0, 0, "ab \xD7\x90\xD7\x91 c", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 0, 0), 'a');
    assert_int_equal(cell_at(grid, 1, 0), 'b');
    assert_int_equal(cell_at(grid, 2, 0), ' ');
    /* Reversed: bet then alef. */
    assert_int_equal(cell_at(grid, 3, 0), 0x05D1U);
    assert_int_equal(cell_at(grid, 4, 0), 0x05D0U);
    assert_int_equal(cell_at(grid, 5, 0), ' ');
    assert_int_equal(cell_at(grid, 6, 0), 'c');
    grid_destroy(grid);
}

/* A right-to-left row: its Hebrew is rightmost in reading order, so in a left-to-right cell buffer the
   Latin run comes first and the digits keep their own order. */
static void test_right_to_left_row_keeps_latin_and_digits_readable(void **state) {
    Grid *grid = grid_create(12, 2);
    (void)state;
    assert_non_null(grid);
    /* alef bet, space, 1 2, space, "ok": the first strong character is Hebrew, so the row is RTL. */
    assert_true(grid_print(grid, 0, 0, "\xD7\x90\xD7\x91 12 ok", k_fg, k_bg));
    /* Visual order for an RTL base: the Latin run is leftmost and reads forwards, then the digits in their
       own order, then the Hebrew reversed. */
    assert_int_equal(cell_at(grid, 0, 0), 'o');
    assert_int_equal(cell_at(grid, 1, 0), 'k');
    assert_int_equal(cell_at(grid, 2, 0), ' ');
    assert_int_equal(cell_at(grid, 3, 0), '1');
    assert_int_equal(cell_at(grid, 4, 0), '2');
    assert_int_equal(cell_at(grid, 5, 0), ' ');
    /* The Hebrew run reversed: bet then alef. */
    assert_int_equal(cell_at(grid, 6, 0), 0x05D1U);
    assert_int_equal(cell_at(grid, 7, 0), 0x05D0U);
    grid_destroy(grid);
}

/* Each row decides its own direction: a Latin row above a Hebrew row must not make the Latin row reverse. */
static void test_each_row_decides_its_own_direction(void **state) {
    Grid *grid = grid_create(12, 3);
    (void)state;
    assert_non_null(grid);
    assert_true(grid_print(grid, 0, 0, "ok\n\xD7\x90\xD7\x91", k_fg, k_bg));
    assert_int_equal(cell_at(grid, 0, 0), 'o');
    assert_int_equal(cell_at(grid, 1, 0), 'k');
    assert_int_equal(cell_at(grid, 0, 1), 0x05D1U);
    assert_int_equal(cell_at(grid, 1, 1), 0x05D0U);
    grid_destroy(grid);
}

/* UAX#9 L4 wants mirroring only where the level is odd, and only for characters the data marks mirrored.
   The asymmetric case is deliberate: "(א" distinguishes a mirrored bracket from an unmirrored one, where a
   symmetric "(א)" would look identical either way and prove nothing. */
static void test_bracket_mirrors_only_inside_right_to_left(void **state) {
    Grid *mirrored = grid_create(6, 2);
    Grid *plain = grid_create(6, 2);
    (void)state;
    assert_non_null(mirrored);
    assert_non_null(plain);

    /* Right-to-left: the opening paren is drawn as the closing one. */
    assert_true(grid_print(mirrored, 0, 0, "(\xD7\x90", k_fg, k_bg));
    assert_int_equal(cell_at(mirrored, 0, 0), 0x05D0U);
    assert_int_equal(cell_at(mirrored, 1, 0), 0x0029U);

    /* Left-to-right: the very same bytes keep their own brackets. */
    assert_true(grid_print(plain, 0, 0, "(a)", k_fg, k_bg));
    assert_int_equal(cell_at(plain, 0, 0), 0x0028U);
    assert_int_equal(cell_at(plain, 1, 0), 'a');
    assert_int_equal(cell_at(plain, 2, 0), 0x0029U);

    grid_destroy(mirrored);
    grid_destroy(plain);
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_ascii_is_unchanged),
        cmocka_unit_test(test_newline_still_breaks_the_line),
        cmocka_unit_test(test_multibyte_is_one_cell),
        cmocka_unit_test(test_two_byte_sequence_is_one_cell),
        cmocka_unit_test(test_combining_mark_shares_the_base_cell),
        cmocka_unit_test(test_astral_codepoint_is_refused_not_truncated),
        cmocka_unit_test(test_malformed_text_stops_the_walk),
        cmocka_unit_test(test_over_long_cluster_stops_the_walk),
        cmocka_unit_test(test_null_arguments_are_refused),
        cmocka_unit_test(test_hebrew_phrase_is_drawn_in_visual_order),
        cmocka_unit_test(test_right_to_left_row_keeps_latin_and_digits_readable),
        cmocka_unit_test(test_each_row_decides_its_own_direction),
        cmocka_unit_test(test_bracket_mirrors_only_inside_right_to_left),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
