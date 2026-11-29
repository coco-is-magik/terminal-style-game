/** glyph_ref.c — see glyph_ref.h for the contract and for why each refusal exists. */

#include "glyph_ref.h"

static const char HEX_DIGITS[] = "0123456789ABCDEF";

static int hex_value(char character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

GlyphRefResult glyph_ref_encode(uint16_t value, char *buffer, size_t capacity) {
    size_t index;

    if (!buffer) return GLYPH_REF_INVALID_ARGUMENT;
    if (capacity < GLYPH_REF_TEXT_CAPACITY) return GLYPH_REF_BUFFER_TOO_SMALL;

    buffer[0] = 'U';
    buffer[1] = '+';
    /* Four digits, most significant first, so the form is exactly as wide for every BMP value. */
    for (index = 0U; index < 4U; index++) {
        unsigned shift = (unsigned)(4U * (3U - index));
        buffer[2U + index] = HEX_DIGITS[(value >> shift) & 0x0FU];
    }
    buffer[6] = '\0';
    return GLYPH_REF_OK;
}

GlyphRefResult glyph_ref_parse(const char *text, size_t size, uint16_t *out_value) {
    unsigned long value = 0UL;
    size_t index;

    if (!text || !out_value) return GLYPH_REF_INVALID_ARGUMENT;
    if (size < 3U || size > 8U) return GLYPH_REF_INVALID_TEXT;
    if ((text[0] != 'U' && text[0] != 'u') || text[1] != '+') return GLYPH_REF_INVALID_TEXT;
    for (index = 2U; index < size; index++) {
        int nibble = hex_value(text[index]);
        if (nibble < 0) return GLYPH_REF_INVALID_TEXT;
        value = (value << 4) | (unsigned long)nibble;
    }
    if (value > 0xFFFFUL) return GLYPH_REF_OUT_OF_RANGE;
    *out_value = (uint16_t)value;
    return GLYPH_REF_OK;
}

GlyphRefResult glyph_ref_parse_character(const char *text, size_t size, uint16_t *out_value) {
    unsigned char only;

    if (!text || !out_value) return GLYPH_REF_INVALID_ARGUMENT;
    if (size != 1U) return GLYPH_REF_INVALID_TEXT;
    only = (unsigned char)text[0];
    if (only > 0x7FU) return GLYPH_REF_AMBIGUOUS_BYTE;
    *out_value = (uint16_t)only;
    return GLYPH_REF_OK;
}

GlyphRefResult glyph_ref_parse_decimal(const char *text, size_t size, uint16_t *out_value) {
    unsigned long value = 0UL;
    size_t index;

    if (!text || !out_value) return GLYPH_REF_INVALID_ARGUMENT;
    if (size == 0U) return GLYPH_REF_INVALID_TEXT;
    for (index = 0U; index < size; index++) {
        if (text[index] < '0' || text[index] > '9') return GLYPH_REF_INVALID_TEXT;
        value = value * 10UL + (unsigned long)(text[index] - '0');
        if (value > 0xFFFFUL) return GLYPH_REF_OUT_OF_RANGE;
    }
    if (value > 0xFFUL) return GLYPH_REF_OUT_OF_RANGE;
    *out_value = (uint16_t)value;
    return GLYPH_REF_OK;
}

const char *glyph_ref_result_name(GlyphRefResult result) {
    switch (result) {
    case GLYPH_REF_OK: return "OK";
    case GLYPH_REF_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case GLYPH_REF_INVALID_TEXT: return "INVALID_TEXT";
    case GLYPH_REF_OUT_OF_RANGE: return "OUT_OF_RANGE";
    case GLYPH_REF_AMBIGUOUS_BYTE: return "AMBIGUOUS_BYTE";
    case GLYPH_REF_BUFFER_TOO_SMALL: return "BUFFER_TOO_SMALL";
    }
    return "UNKNOWN";
}
