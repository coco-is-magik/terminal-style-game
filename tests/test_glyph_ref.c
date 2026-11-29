/**
 * tests/test_glyph_ref.c — the V1-7 glyph-reference codec.
 *
 * The exhaustive case is the important one: every value a cell can hold must survive encode → parse unchanged.
 * The refusal table matters as much, because each refusal is a class of defect this phase exists to prevent —
 * an over-wide codepoint, a truncated buffer, and above all the ambiguous single byte that once turned 0xE9 into
 * U+FFE9.
 */

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <string.h>

#include "../src/glyph_ref.h"

static GlyphRefResult parse(const char *text, uint16_t *value) {
    return glyph_ref_parse(text, strlen(text), value);
}

static void test_canonical_form_is_upper_hex_four_digits(void **state) {
    char buffer[GLYPH_REF_TEXT_CAPACITY];
    (void)state;

    assert_int_equal(glyph_ref_encode(0x0041U, buffer, sizeof(buffer)), GLYPH_REF_OK);
    assert_string_equal(buffer, "U+0041");
    assert_int_equal(glyph_ref_encode(0x3042U, buffer, sizeof(buffer)), GLYPH_REF_OK);
    assert_string_equal(buffer, "U+3042");
    assert_int_equal(glyph_ref_encode(0x0000U, buffer, sizeof(buffer)), GLYPH_REF_OK);
    assert_string_equal(buffer, "U+0000");
    /* The reserved "unset" value is storable, so it must be writable and readable. */
    assert_int_equal(glyph_ref_encode(0xFFFFU, buffer, sizeof(buffer)), GLYPH_REF_OK);
    assert_string_equal(buffer, "U+FFFF");
}

static void test_every_legal_value_round_trips(void **state) {
    char buffer[GLYPH_REF_TEXT_CAPACITY];
    unsigned long value;
    (void)state;

    for (value = 0UL; value <= 0xFFFFUL; value++) {
        uint16_t parsed = 0U;
        assert_int_equal(glyph_ref_encode((uint16_t)value, buffer, sizeof(buffer)), GLYPH_REF_OK);
        assert_int_equal(parse(buffer, &parsed), GLYPH_REF_OK);
        if (parsed != (uint16_t)value) {
            fail_msg("round trip changed %04lX into %04X", value, (unsigned)parsed);
        }
    }
}

static void test_legacy_forms_are_read_by_the_function_that_owns_them(void **state) {
    uint16_t value = 0U;
    (void)state;

    /* Materials and pattern rows: exactly one raw character, so a digit here is the character, not a number. */
    assert_int_equal(glyph_ref_parse_character("#", 1U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0023U);
    assert_int_equal(glyph_ref_parse_character(" ", 1U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0020U);
    assert_int_equal(glyph_ref_parse_character("0", 1U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0030U);

    /* `.tui`: a decimal byte, so "0" here is the value zero. The same text, a different answer, decided by the
       caller instead of guessed by the codec. */
    assert_int_equal(glyph_ref_parse_decimal("0", 1U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0000U);
    assert_int_equal(glyph_ref_parse_decimal("32", 2U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0020U);
    assert_int_equal(glyph_ref_parse_decimal("255", 3U, &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x00FFU);

    /* Canonical: lowercase prefix and short digit runs are the same value. */
    assert_int_equal(parse("u+0041", &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0041U);
    assert_int_equal(parse("U+41", &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x0041U);
}

static void test_refusals_name_their_reason(void **state) {
    uint16_t value = 0U;
    char buffer[GLYPH_REF_TEXT_CAPACITY];
    (void)state;

    assert_int_equal(parse("", &value), GLYPH_REF_INVALID_TEXT);
    assert_int_equal(parse("U+", &value), GLYPH_REF_INVALID_TEXT);
    assert_int_equal(parse("U+GGGG", &value), GLYPH_REF_INVALID_TEXT);
    assert_int_equal(parse("U+0041 ", &value), GLYPH_REF_INVALID_TEXT);
    assert_int_equal(parse("U+1234567", &value), GLYPH_REF_INVALID_TEXT);
    /* The canonical parser refuses the legacy forms rather than guessing which one was meant. */
    assert_int_equal(parse("41", &value), GLYPH_REF_INVALID_TEXT);
    assert_int_equal(parse("#", &value), GLYPH_REF_INVALID_TEXT);

    /* Legible, but not addressable by a 16-bit cell. */
    assert_int_equal(parse("U+1F600", &value), GLYPH_REF_OUT_OF_RANGE);
    assert_int_equal(glyph_ref_parse_decimal("300", 3U, &value), GLYPH_REF_OUT_OF_RANGE);
    assert_int_equal(glyph_ref_parse_decimal("65536", 5U, &value), GLYPH_REF_OUT_OF_RANGE);
    assert_int_equal(glyph_ref_parse_character("AB", 2U, &value), GLYPH_REF_INVALID_TEXT);

    /* The ambiguous byte: Latin-1 or the start of a UTF-8 sequence, indistinguishable in a file. */
    assert_int_equal(glyph_ref_parse_character("\xE9", 1U, &value), GLYPH_REF_AMBIGUOUS_BYTE);
    assert_int_equal(glyph_ref_parse_character("\x80", 1U, &value), GLYPH_REF_AMBIGUOUS_BYTE);
    /* ...while the same value written canonically is perfectly legal. */
    assert_int_equal(parse("U+00E9", &value), GLYPH_REF_OK);
    assert_int_equal(value, 0x00E9U);

    assert_int_equal(glyph_ref_encode(0x0041U, buffer, GLYPH_REF_TEXT_CAPACITY - 1U),
                     GLYPH_REF_BUFFER_TOO_SMALL);
    assert_int_equal(glyph_ref_encode(0x0041U, NULL, GLYPH_REF_TEXT_CAPACITY),
                     GLYPH_REF_INVALID_ARGUMENT);
    assert_int_equal(glyph_ref_encode(0x0041U, buffer, 0U), GLYPH_REF_BUFFER_TOO_SMALL);
    assert_int_equal(glyph_ref_parse(NULL, 4U, &value), GLYPH_REF_INVALID_ARGUMENT);
    assert_int_equal(parse("U+0041", NULL), GLYPH_REF_INVALID_ARGUMENT);
}

static void test_a_refused_encode_leaves_the_buffer_alone(void **state) {
    char buffer[GLYPH_REF_TEXT_CAPACITY];
    (void)state;

    memset(buffer, 'x', sizeof(buffer));
    buffer[sizeof(buffer) - 1U] = '\0';
    assert_int_equal(glyph_ref_encode(0x3042U, buffer, 3U), GLYPH_REF_BUFFER_TOO_SMALL);
    /* Not "U+" cut short, not a partial form: untouched, so a writer cannot persist half a reference. */
    assert_string_equal(buffer, "xxxxxx");
}

static void test_result_names_are_stable(void **state) {
    (void)state;
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_OK), "OK");
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_INVALID_ARGUMENT), "INVALID_ARGUMENT");
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_INVALID_TEXT), "INVALID_TEXT");
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_OUT_OF_RANGE), "OUT_OF_RANGE");
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_AMBIGUOUS_BYTE), "AMBIGUOUS_BYTE");
    assert_string_equal(glyph_ref_result_name(GLYPH_REF_BUFFER_TOO_SMALL), "BUFFER_TOO_SMALL");
}

int main(void) {
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_canonical_form_is_upper_hex_four_digits),
        cmocka_unit_test(test_every_legal_value_round_trips),
        cmocka_unit_test(test_legacy_forms_are_read_by_the_function_that_owns_them),
        cmocka_unit_test(test_refusals_name_their_reason),
        cmocka_unit_test(test_a_refused_encode_leaves_the_buffer_alone),
        cmocka_unit_test(test_result_names_are_stable),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
