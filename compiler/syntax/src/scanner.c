#include "scanner.h"

#include <string.h>

AE_VECTOR_DEFINE(SyntaxCommentVector, syntax_comment_vector, SyntaxComment)

static bool is_ascii_letter(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool is_dec_digit(uint8_t c) {
    return c >= '0' && c <= '9';
}

static bool is_hex_digit(uint8_t c) {
    return is_dec_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool is_ident_continue(uint8_t c) {
    return is_ascii_letter(c) || is_dec_digit(c);
}

static bool is_whitespace(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r' ||
           c == '\n';
}

static uint32_t hex_value(uint8_t c) {
    if (c >= '0' && c <= '9') {
        return (uint32_t)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return (uint32_t)(c - 'a' + 10);
    }
    return (uint32_t)(c - 'A' + 10);
}

typedef struct Utf8DecodeResult {
    bool ok;
    SyntaxDiagnosticCode error_code;
    size_t byte_length;
    uint32_t codepoint;
} Utf8DecodeResult;

static bool is_cont(uint8_t b) {
    return (b & 0xC0u) == 0x80u;
}

static Utf8DecodeResult decode_utf8(const uint8_t *data, size_t length, size_t pos) {
    uint8_t b0 = data[pos];
    if (b0 == 0x00) {
        return (Utf8DecodeResult){false, SYNTAX_ERROR_EMBEDDED_NUL, 1, 0};
    }
    if (b0 <= 0x7F) {
        return (Utf8DecodeResult){true, 0, 1, b0};
    }
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        if (pos + 1 < length && is_cont(data[pos + 1])) {
            uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(data[pos + 1] & 0x3Fu);
            return (Utf8DecodeResult){true, 0, 2, cp};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if (b0 == 0xE0) {
        if (pos + 1 < length && data[pos + 1] >= 0xA0 && data[pos + 1] <= 0xBF) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                              ((uint32_t)(data[pos + 1] & 0x3Fu) << 6) |
                              (uint32_t)(data[pos + 2] & 0x3Fu);
                return (Utf8DecodeResult){true, 0, 3, cp};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if (b0 == 0xED) {
        if (pos + 1 < length && data[pos + 1] >= 0x80 && data[pos + 1] <= 0x9F) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                              ((uint32_t)(data[pos + 1] & 0x3Fu) << 6) |
                              (uint32_t)(data[pos + 2] & 0x3Fu);
                return (Utf8DecodeResult){true, 0, 3, cp};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if ((b0 >= 0xE1 && b0 <= 0xEC) || (b0 >= 0xEE && b0 <= 0xEF)) {
        if (pos + 1 < length && is_cont(data[pos + 1])) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                              ((uint32_t)(data[pos + 1] & 0x3Fu) << 6) |
                              (uint32_t)(data[pos + 2] & 0x3Fu);
                return (Utf8DecodeResult){true, 0, 3, cp};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if (b0 == 0xF0) {
        if (pos + 1 < length && data[pos + 1] >= 0x90 && data[pos + 1] <= 0xBF) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                if (pos + 3 < length && is_cont(data[pos + 3])) {
                    uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) |
                                  ((uint32_t)(data[pos + 1] & 0x3Fu) << 12) |
                                  ((uint32_t)(data[pos + 2] & 0x3Fu) << 6) |
                                  (uint32_t)(data[pos + 3] & 0x3Fu);
                    return (Utf8DecodeResult){true, 0, 4, cp};
                }
                return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 3, 0};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if (b0 >= 0xF1 && b0 <= 0xF3) {
        if (pos + 1 < length && is_cont(data[pos + 1])) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                if (pos + 3 < length && is_cont(data[pos + 3])) {
                    uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) |
                                  ((uint32_t)(data[pos + 1] & 0x3Fu) << 12) |
                                  ((uint32_t)(data[pos + 2] & 0x3Fu) << 6) |
                                  (uint32_t)(data[pos + 3] & 0x3Fu);
                    return (Utf8DecodeResult){true, 0, 4, cp};
                }
                return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 3, 0};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    if (b0 == 0xF4) {
        if (pos + 1 < length && data[pos + 1] >= 0x80 && data[pos + 1] <= 0x8F) {
            if (pos + 2 < length && is_cont(data[pos + 2])) {
                if (pos + 3 < length && is_cont(data[pos + 3])) {
                    uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) |
                                  ((uint32_t)(data[pos + 1] & 0x3Fu) << 12) |
                                  ((uint32_t)(data[pos + 2] & 0x3Fu) << 6) |
                                  (uint32_t)(data[pos + 3] & 0x3Fu);
                    return (Utf8DecodeResult){true, 0, 4, cp};
                }
                return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 3, 0};
            }
            return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 2, 0};
        }
        return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
    }
    return (Utf8DecodeResult){false, SYNTAX_ERROR_INVALID_UTF8, 1, 0};
}

static Token make_token(TokenKind kind, size_t begin, size_t end) {
    return (Token){kind, {begin, end}, 0};
}

static Token make_error(SyntaxDiagnosticCode code, size_t begin, size_t end) {
    return (Token){TOKEN_ERROR, {begin, end}, code};
}

static bool skip_trivia(Scanner *s, SyntaxCommentVector *out_comments, Token *out_error) {
    while (s->pos < s->length) {
        uint8_t c = s->data[s->pos];
        if (c == '\r') {
            s->pos += 1;
            if (s->pos < s->length && s->data[s->pos] == '\n') {
                s->pos += 1;
            }
            s->line += 1u;
            s->line_has_code = false;
            continue;
        }
        if (c == '\n') {
            s->pos += 1;
            s->line += 1u;
            s->line_has_code = false;
            continue;
        }
        if (is_whitespace(c)) {
            s->pos += 1;
            continue;
        }
        if (c == '/' && s->pos + 1 < s->length && s->data[s->pos + 1] == '/') {
            size_t cbegin = s->pos;
            s->pos += 2;
            while (s->pos < s->length) {
                uint8_t ch = s->data[s->pos];
                if (ch == '\r' || ch == '\n') {
                    break;
                }
                Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
                if (!r.ok) {
                    *out_error = make_error(r.error_code, s->pos, s->pos + r.byte_length);
                    s->pos += r.byte_length;
                    return false;
                }
                s->pos += r.byte_length;
            }
            if (out_comments != NULL) {
                size_t cend = s->pos;
                SyntaxComment cm;
                cm.span = ae_span_make(cbegin, cend);
                cm.line = s->line;
                cm.is_doc = (cend - cbegin >= 3u && s->data[cbegin + 2u] == '/');
                cm.is_inline = s->line_has_code;
                cm.blank_before = (s->last_nonempty_line > 0u && s->line > s->last_nonempty_line + 1u);
                syntax_comment_vector_push(out_comments, cm);
            }
            s->last_nonempty_line = s->line;
            continue;
        }
        break;
    }
    return true;
}

static TokenKind match_keyword(const uint8_t *data, size_t len) {
    switch (len) {
    case 2:
        if (memcmp(data, "if", 2) == 0) return TOKEN_KW_IF;
        if (memcmp(data, "is", 2) == 0) return TOKEN_KW_IS;
        if (memcmp(data, "as", 2) == 0) return TOKEN_KW_AS;
        break;
    case 3:
        if (memcmp(data, "let", 3) == 0) return TOKEN_KW_LET;
        if (memcmp(data, "var", 3) == 0) return TOKEN_KW_VAR;
        if (memcmp(data, "set", 3) == 0) return TOKEN_KW_SET;
        break;
    case 4:
        if (memcmp(data, "func", 4) == 0) return TOKEN_KW_FUNC;
        if (memcmp(data, "enum", 4) == 0) return TOKEN_KW_ENUM;
        if (memcmp(data, "else", 4) == 0) return TOKEN_KW_ELSE;
        break;
    case 5:
        if (memcmp(data, "never", 5) == 0) return TOKEN_KW_NEVER;
        if (memcmp(data, "union", 5) == 0) return TOKEN_KW_UNION;
        if (memcmp(data, "match", 5) == 0) return TOKEN_KW_MATCH;
        if (memcmp(data, "while", 5) == 0) return TOKEN_KW_WHILE;
        if (memcmp(data, "break", 5) == 0) return TOKEN_KW_BREAK;
        if (memcmp(data, "defer", 5) == 0) return TOKEN_KW_DEFER;
        break;
    case 6:
        if (memcmp(data, "struct", 6) == 0) return TOKEN_KW_STRUCT;
        if (memcmp(data, "return", 6) == 0) return TOKEN_KW_RETURN;
        break;
    case 7:
        if (memcmp(data, "variant", 7) == 0) return TOKEN_KW_VARIANT;
        if (memcmp(data, "require", 7) == 0) return TOKEN_KW_REQUIRE;
        break;
    case 8:
        if (memcmp(data, "continue", 8) == 0) return TOKEN_KW_CONTINUE;
        if (memcmp(data, "readonly", 8) == 0) return TOKEN_KW_READONLY;
        if (memcmp(data, "noaccess", 8) == 0) return TOKEN_KW_NOACCESS;
        break;
    case 9:
        if (memcmp(data, "writeonly", 9) == 0) return TOKEN_KW_WRITEONLY;
        break;
    default:
        break;
    }
    return TOKEN_IDENTIFIER;
}

static bool is_int_suffix_exact(const uint8_t *p, size_t len) {
    if (len == 1) {
        return p[0] == 'i' || p[0] == 'u';
    }
    if (len == 2) {
        return (p[0] == 'i' || p[0] == 'u') && p[1] == '8';
    }
    if (len == 3) {
        if (p[0] != 'i' && p[0] != 'u') {
            return false;
        }
        return (p[1] == '1' && p[2] == '6') ||
               (p[1] == '3' && p[2] == '2') ||
               (p[1] == '6' && p[2] == '4');
    }
    return false;
}

static bool is_float_suffix_exact(const uint8_t *p, size_t len) {
    return len == 3 && p[0] == 'f' &&
           ((p[1] == '3' && p[2] == '2') || (p[1] == '6' && p[2] == '4'));
}

static bool starts_with_valid_suffix_followed_by_junk(
    const uint8_t *p,
    size_t len,
    bool allow_int,
    bool allow_float
) {
    if (allow_float && len > 3 && is_float_suffix_exact(p, 3)) {
        return true;
    }
    if (allow_int) {
        if (len > 3 && is_int_suffix_exact(p, 3)) {
            return true;
        }
        if (len > 2 && is_int_suffix_exact(p, 2)) {
            return true;
        }
        if (len > 1 && (p[0] == 'i' || p[0] == 'u') && !is_dec_digit(p[1])) {
            return true;
        }
    }
    return false;
}

static bool is_digit_for_base(uint8_t c, int base) {
    if (base == 2) {
        return c == '0' || c == '1';
    }
    if (base == 8) {
        return c >= '0' && c <= '7';
    }
    return is_hex_digit(c);
}

static Token classify_non_decimal(
    const uint8_t *data,
    size_t start,
    size_t end
) {
    uint8_t prefix = data[start + 1];
    if (prefix == 'B' || prefix == 'O' || prefix == 'X') {
        return make_error(SYNTAX_ERROR_INVALID_NUMERIC_PREFIX, start, end);
    }
    int base = (prefix == 'b') ? 2 : ((prefix == 'o') ? 8 : 16);
    size_t p = start + 2;
    if (p == end) {
        return make_error(SYNTAX_ERROR_MISSING_DIGITS, start, end);
    }

    bool saw_digit = false;
    bool prev_underscore = false;
    if (data[p] == '_') {
        p += 1;
        prev_underscore = true;
        if (p == end) {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
        }
        if (data[p] == '_') {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
        }
    }

    while (p < end) {
        uint8_t c = data[p];
        if (is_digit_for_base(c, base)) {
            saw_digit = true;
            prev_underscore = false;
            p += 1;
            continue;
        }
        if (c == '_') {
            if (prev_underscore || p + 1 == end) {
                return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
            }
            if (saw_digit && (data[p + 1] == 'i' || data[p + 1] == 'u' ||
                              (base != 16 && data[p + 1] == 'f'))) {
                const uint8_t *suf = data + p + 1;
                size_t suf_len = end - (p + 1);
                if (is_int_suffix_exact(suf, suf_len)) {
                    return make_token(TOKEN_INT_LIT, start, end);
                }
                if (starts_with_valid_suffix_followed_by_junk(suf, suf_len, true, false)) {
                    return make_error(SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, start, end);
                }
                return make_error(SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, start, end);
            }
            prev_underscore = true;
            p += 1;
            continue;
        }

        if (!saw_digit) {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT, start, end);
        }
        if (is_dec_digit(c)) {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT, start, end);
        }
        if (c == 'i' || c == 'u' || c == 'f') {
            const uint8_t *suf = data + p;
            size_t suf_len = end - p;
            if (is_int_suffix_exact(suf, suf_len)) {
                return make_token(TOKEN_INT_LIT, start, end);
            }
            if (starts_with_valid_suffix_followed_by_junk(suf, suf_len, true, false)) {
                return make_error(SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, start, end);
            }
            return make_error(SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, start, end);
        }
        return make_error(SYNTAX_ERROR_INVALID_DIGIT, start, end);
    }

    if (!saw_digit) {
        return make_error(SYNTAX_ERROR_MISSING_DIGITS, start, end);
    }
    if (prev_underscore) {
        return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
    }
    return make_token(TOKEN_INT_LIT, start, end);
}

static Token scan_number(Scanner *s) {
    size_t start = s->pos;

    /* Check for 0b / 0o / 0x (and uppercase invalid prefixes 0B / 0O / 0X) */
    if (s->data[start] == '0' && start + 1 < s->length) {
        uint8_t next = s->data[start + 1];
        if (next == 'b' || next == 'B' || next == 'o' || next == 'O' ||
            next == 'x' || next == 'X') {
            s->pos = start + 2;
            while (s->pos < s->length && is_ident_continue(s->data[s->pos])) {
                s->pos += 1;
            }
            return classify_non_decimal(s->data, start, s->pos);
        }
    }

    /* Decimal integer or float: first determine full candidate span */
    size_t p = start;
    while (p < s->length && (is_dec_digit(s->data[p]) || s->data[p] == '_')) {
        p += 1;
    }
    if (p < s->length && s->data[p] == '.' && p + 1 < s->length &&
        is_dec_digit(s->data[p + 1])) {
        p += 1;
        while (p < s->length && (is_dec_digit(s->data[p]) || s->data[p] == '_')) {
            p += 1;
        }
    }
    while (p < s->length && (s->data[p] == 'e' || s->data[p] == 'E')) {
        p += 1;
        if (p < s->length && (s->data[p] == '+' || s->data[p] == '-')) {
            p += 1;
        }
        while (p < s->length && (is_dec_digit(s->data[p]) || s->data[p] == '_')) {
            p += 1;
        }
    }
    while (p < s->length && is_ident_continue(s->data[p])) {
        p += 1;
    }
    size_t end = p;
    s->pos = end;

    /* Now validate decimal integer/float over [start, end) */
    p = start;
    if (s->data[p] == '0' && p + 1 < end && is_dec_digit(s->data[p + 1])) {
        return make_error(SYNTAX_ERROR_LEADING_ZERO, start, end);
    }

    bool is_float = false;
    bool prev_underscore = false;

    /* Integer digits */
    p += 1;
    while (p < end) {
        uint8_t c = s->data[p];
        if (is_dec_digit(c)) {
            if (s->data[start] == '0' && prev_underscore) {
                return make_error(SYNTAX_ERROR_LEADING_ZERO, start, end);
            }
            prev_underscore = false;
            p += 1;
        } else if (c == '_') {
            if (prev_underscore) {
                return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
            }
            if (p + 1 < end && (s->data[p + 1] == 'i' || s->data[p + 1] == 'u' ||
                                s->data[p + 1] == 'f')) {
                break;
            }
            if (p + 1 == end) {
                return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
            }
            prev_underscore = true;
            p += 1;
        } else {
            break;
        }
    }
    if (prev_underscore) {
        return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
    }

    /* Optional fraction */
    if (p < end && s->data[p] == '.') {
        is_float = true;
        p += 1;
        bool frac_digit = false;
        prev_underscore = false;
        while (p < end) {
            uint8_t c = s->data[p];
            if (is_dec_digit(c)) {
                frac_digit = true;
                prev_underscore = false;
                p += 1;
            } else if (c == '_') {
                if (!frac_digit || prev_underscore) {
                    return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
                }
                if (p + 1 < end && (s->data[p + 1] == 'i' || s->data[p + 1] == 'u' ||
                                    s->data[p + 1] == 'f')) {
                    break;
                }
                if (p + 1 == end) {
                    return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
                }
                prev_underscore = true;
                p += 1;
            } else {
                break;
            }
        }
        if (prev_underscore) {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
        }
    }

    /* Optional exponent */
    if (p < end && (s->data[p] == 'e' || s->data[p] == 'E')) {
        if (s->data[p] == 'E') {
            return make_error(SYNTAX_ERROR_INVALID_EXPONENT, start, end);
        }
        is_float = true;
        p += 1;
        if (p < end && (s->data[p] == '+' || s->data[p] == '-')) {
            p += 1;
        }
        if (p == end || !is_dec_digit(s->data[p])) {
            return make_error(SYNTAX_ERROR_INVALID_EXPONENT, start, end);
        }
        prev_underscore = false;
        while (p < end) {
            uint8_t c = s->data[p];
            if (is_dec_digit(c)) {
                prev_underscore = false;
                p += 1;
            } else if (c == '_') {
                if (prev_underscore) {
                    return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
                }
                if (p + 1 < end && (s->data[p + 1] == 'i' || s->data[p + 1] == 'u' ||
                                    s->data[p + 1] == 'f')) {
                    break;
                }
                if (p + 1 == end) {
                    return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
                }
                prev_underscore = true;
                p += 1;
            } else {
                break;
            }
        }
        if (prev_underscore) {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
        }
        if (p < end && (s->data[p] == 'e' || s->data[p] == 'E')) {
            return make_error(SYNTAX_ERROR_INVALID_NUMBER, start, end);
        }
    }

    if (p == end) {
        return make_token(is_float ? TOKEN_FLOAT_LIT : TOKEN_INT_LIT, start, end);
    }

    /* Suffix handling */
    size_t suf_start = p;
    if (s->data[suf_start] == '_') {
        suf_start += 1;
        if (suf_start == end || s->data[suf_start] == '_') {
            return make_error(SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, start, end);
        }
    }

    const uint8_t *suf = s->data + suf_start;
    size_t suf_len = end - suf_start;

    if (is_float_suffix_exact(suf, suf_len)) {
        return make_token(TOKEN_FLOAT_LIT, start, end);
    }
    if (!is_float && is_int_suffix_exact(suf, suf_len)) {
        return make_token(TOKEN_INT_LIT, start, end);
    }

    if (starts_with_valid_suffix_followed_by_junk(suf, suf_len, !is_float, true)) {
        return make_error(SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, start, end);
    }
    if (suf[0] == 'i' || suf[0] == 'u' || suf[0] == 'f') {
        return make_error(SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, start, end);
    }
    return make_error(SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, start, end);
}

static bool scan_escape(Scanner *s, uint8_t quote, bool allow_unicode, Token *out_error) {
    size_t esc_start = s->pos;
    s->pos += 1; /* consume '\' */
    if (s->pos >= s->length) {
        return true; /* caller reports unterminated literal */
    }
    uint8_t c = s->data[s->pos];
    if (c == '\r' || c == '\n') {
        return true; /* caller reports unterminated literal */
    }
    switch (c) {
    case '\'':
    case '"':
    case '\\':
    case '0':
    case 'n':
    case 'r':
    case 't':
        s->pos += 1;
        return true;
    case 'x': {
        s->pos += 1;
        uint32_t value = 0;
        for (int i = 0; i < 2; ++i) {
            if (s->pos >= s->length) {
                *out_error = make_error(SYNTAX_ERROR_INVALID_HEX_ESCAPE, esc_start, s->pos);
                return false;
            }
            uint8_t h = s->data[s->pos];
            if (h == quote || h == '\r' || h == '\n') {
                *out_error = make_error(SYNTAX_ERROR_INVALID_HEX_ESCAPE, esc_start, s->pos);
                return false;
            }
            if (!is_hex_digit(h)) {
                Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
                if (!r.ok) {
                    *out_error = make_error(r.error_code, s->pos, s->pos + r.byte_length);
                    return false;
                }
                s->pos += r.byte_length;
                *out_error = make_error(SYNTAX_ERROR_INVALID_HEX_ESCAPE, esc_start, s->pos);
                return false;
            }
            value = (value << 4) | hex_value(h);
            s->pos += 1;
        }
        if (value > 0x7Fu) {
            *out_error = make_error(SYNTAX_ERROR_INVALID_HEX_ESCAPE, esc_start, s->pos);
            return false;
        }
        return true;
    }
    case 'u': {
        if (!allow_unicode) {
            s->pos += 1;
            *out_error = make_error(SYNTAX_ERROR_INVALID_ESCAPE, esc_start, s->pos);
            return false;
        }
        s->pos += 1;
        if (s->pos >= s->length) {
            *out_error = make_error(SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, esc_start, s->pos);
            return false;
        }
        uint8_t brace = s->data[s->pos];
        if (brace != '{') {
            if (brace == quote || brace == '\r' || brace == '\n') {
                *out_error = make_error(SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, esc_start, s->pos);
                return false;
            }
            Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
            if (!r.ok) {
                *out_error = make_error(r.error_code, s->pos, s->pos + r.byte_length);
                return false;
            }
            s->pos += r.byte_length;
            *out_error = make_error(SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, esc_start, s->pos);
            return false;
        }
        s->pos += 1; /* consume '{' */
        size_t digits = 0;
        bool valid_hex = true;
        uint32_t cp = 0;
        bool closed = false;
        while (s->pos < s->length) {
            uint8_t ch = s->data[s->pos];
            if (ch == '}') {
                s->pos += 1;
                closed = true;
                break;
            }
            if (ch == quote || ch == '\r' || ch == '\n') {
                break;
            }
            if (is_hex_digit(ch)) {
                if (digits < 6) {
                    cp = (cp << 4) | hex_value(ch);
                }
                digits += 1;
                s->pos += 1;
            } else {
                Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
                if (!r.ok) {
                    *out_error = make_error(r.error_code, s->pos, s->pos + r.byte_length);
                    return false;
                }
                valid_hex = false;
                s->pos += r.byte_length;
            }
        }
        if (!closed || !valid_hex || digits == 0 || digits > 6) {
            *out_error = make_error(SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, esc_start, s->pos);
            return false;
        }
        if ((cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
            *out_error = make_error(SYNTAX_ERROR_INVALID_UNICODE_SCALAR, esc_start, s->pos);
            return false;
        }
        return true;
    }
    default: {
        Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
        if (!r.ok) {
            *out_error = make_error(r.error_code, s->pos, s->pos + r.byte_length);
            return false;
        }
        s->pos += r.byte_length;
        *out_error = make_error(SYNTAX_ERROR_INVALID_ESCAPE, esc_start, s->pos);
        return false;
    }
    }
}

static Token scan_byte(Scanner *s) {
    size_t start = s->pos;
    s->pos += 2; /* consume "b'" */
    size_t value_count = 0;

    while (s->pos < s->length) {
        uint8_t c = s->data[s->pos];
        if (c == '\'') {
            s->pos += 1;
            if (value_count == 0) {
                return make_error(SYNTAX_ERROR_EMPTY_BYTE, start, s->pos);
            }
            if (value_count > 1) {
                return make_error(SYNTAX_ERROR_MULTIPLE_BYTE_VALUES, start, s->pos);
            }
            return make_token(TOKEN_BYTE_LIT, start, s->pos);
        }
        if (c == '\r' || c == '\n') {
            return make_error(SYNTAX_ERROR_UNTERMINATED_BYTE, start, s->pos);
        }
        if (c == '\\') {
            Token err = {0};
            if (!scan_escape(s, '\'', false, &err)) {
                return err;
            }
            if (s->pos >= s->length || s->data[s->pos] == '\r' || s->data[s->pos] == '\n') {
                return make_error(SYNTAX_ERROR_UNTERMINATED_BYTE, start, s->pos);
            }
            value_count += 1;
            continue;
        }
        Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
        if (!r.ok) {
            size_t err_pos = s->pos;
            s->pos += r.byte_length;
            return make_error(r.error_code, err_pos, err_pos + r.byte_length);
        }
        if (r.codepoint > 0x7Fu) {
            size_t err_pos = s->pos;
            s->pos += r.byte_length;
            return make_error(SYNTAX_ERROR_NON_ASCII_BYTE, err_pos, err_pos + r.byte_length);
        }
        s->pos += r.byte_length;
        value_count += 1;
    }

    return make_error(SYNTAX_ERROR_UNTERMINATED_BYTE, start, s->pos);
}

static Token scan_rune(Scanner *s) {
    size_t start = s->pos;
    s->pos += 1; /* consume opening '\'' */
    size_t value_count = 0;

    while (s->pos < s->length) {
        uint8_t c = s->data[s->pos];
        if (c == '\'') {
            s->pos += 1;
            if (value_count == 0) {
                return make_error(SYNTAX_ERROR_EMPTY_RUNE, start, s->pos);
            }
            if (value_count > 1) {
                return make_error(SYNTAX_ERROR_MULTIPLE_RUNE_VALUES, start, s->pos);
            }
            return make_token(TOKEN_RUNE_LIT, start, s->pos);
        }
        if (c == '\r' || c == '\n') {
            return make_error(SYNTAX_ERROR_UNTERMINATED_RUNE, start, s->pos);
        }
        if (c == '\\') {
            Token err = {0};
            if (!scan_escape(s, '\'', true, &err)) {
                return err;
            }
            if (s->pos >= s->length || s->data[s->pos] == '\r' || s->data[s->pos] == '\n') {
                return make_error(SYNTAX_ERROR_UNTERMINATED_RUNE, start, s->pos);
            }
            value_count += 1;
            continue;
        }
        Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
        if (!r.ok) {
            size_t err_pos = s->pos;
            s->pos += r.byte_length;
            return make_error(r.error_code, err_pos, err_pos + r.byte_length);
        }
        s->pos += r.byte_length;
        value_count += 1;
    }

    return make_error(SYNTAX_ERROR_UNTERMINATED_RUNE, start, s->pos);
}

static Token scan_string(Scanner *s) {
    size_t start = s->pos;
    s->pos += 1; /* consume opening '"' */

    while (s->pos < s->length) {
        uint8_t c = s->data[s->pos];
        if (c == '"') {
            s->pos += 1;
            return make_token(TOKEN_STRING_LIT, start, s->pos);
        }
        if (c == '\r' || c == '\n') {
            return make_error(SYNTAX_ERROR_UNTERMINATED_STRING, start, s->pos);
        }
        if (c == '\\') {
            Token err = {0};
            if (!scan_escape(s, '"', true, &err)) {
                return err;
            }
            if (s->pos >= s->length || s->data[s->pos] == '\r' || s->data[s->pos] == '\n') {
                return make_error(SYNTAX_ERROR_UNTERMINATED_STRING, start, s->pos);
            }
            continue;
        }
        Utf8DecodeResult r = decode_utf8(s->data, s->length, s->pos);
        if (!r.ok) {
            size_t err_pos = s->pos;
            s->pos += r.byte_length;
            return make_error(r.error_code, err_pos, err_pos + r.byte_length);
        }
        s->pos += r.byte_length;
    }

    return make_error(SYNTAX_ERROR_UNTERMINATED_STRING, start, s->pos);
}

void ae_scanner_init(Scanner *scanner, const Source *source) {
    scanner->data = source->content.data;
    scanner->length = source->content.length;
    scanner->pos = 0;
    scanner->line = 1u;
    scanner->last_nonempty_line = 0u;
    scanner->line_has_code = false;
}

Token ae_scanner_next(Scanner *s, SyntaxCommentVector *out_comments) {
    Token trivia_err = {0};
    if (!skip_trivia(s, out_comments, &trivia_err)) {
        return trivia_err;
    }
    if (s->pos >= s->length) {
        return make_token(TOKEN_EOF, s->length, s->length);
    }

    s->line_has_code = true;
    s->last_nonempty_line = s->line;

    size_t start = s->pos;
    uint8_t c = s->data[start];

    if (c == 'b' && start + 1 < s->length && s->data[start + 1] == '\'') {
        return scan_byte(s);
    }

    if (is_ascii_letter(c)) {
        s->pos += 1;
        while (s->pos < s->length && is_ident_continue(s->data[s->pos])) {
            s->pos += 1;
        }
        TokenKind kind = match_keyword(s->data + start, s->pos - start);
        return make_token(kind, start, s->pos);
    }

    if (is_dec_digit(c)) {
        return scan_number(s);
    }

    if (c == '\'') {
        return scan_rune(s);
    }
    if (c == '"') {
        return scan_string(s);
    }

    uint8_t next = (start + 1 < s->length) ? s->data[start + 1] : 0;
    switch (c) {
    case '+': s->pos += 1; return make_token(TOKEN_PLUS, start, s->pos);
    case '-':
        if (next == '>') {
            s->pos += 2;
            return make_token(TOKEN_ARROW, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_MINUS, start, s->pos);
    case '*': s->pos += 1; return make_token(TOKEN_STAR, start, s->pos);
    case '/': s->pos += 1; return make_token(TOKEN_SLASH, start, s->pos);
    case '%': s->pos += 1; return make_token(TOKEN_PERCENT, start, s->pos);
    case '~': s->pos += 1; return make_token(TOKEN_TILDE, start, s->pos);
    case '^': s->pos += 1; return make_token(TOKEN_CARET, start, s->pos);
    case '(': s->pos += 1; return make_token(TOKEN_LPAREN, start, s->pos);
    case ')': s->pos += 1; return make_token(TOKEN_RPAREN, start, s->pos);
    case '[': s->pos += 1; return make_token(TOKEN_LBRACKET, start, s->pos);
    case ']': s->pos += 1; return make_token(TOKEN_RBRACKET, start, s->pos);
    case '{': s->pos += 1; return make_token(TOKEN_LBRACE, start, s->pos);
    case '}': s->pos += 1; return make_token(TOKEN_RBRACE, start, s->pos);
    case '.': s->pos += 1; return make_token(TOKEN_DOT, start, s->pos);
    case ',': s->pos += 1; return make_token(TOKEN_COMMA, start, s->pos);
    case ';': s->pos += 1; return make_token(TOKEN_SEMICOLON, start, s->pos);
    case '$':
        if (next == '[') {
            s->pos += 2;
            return make_token(TOKEN_DOLLAR_LBRACKET, start, s->pos);
        }
        s->pos += 1;
        return make_error(SYNTAX_ERROR_INVALID_CHARACTER, start, s->pos);
    case '@': s->pos += 1; return make_token(TOKEN_AT, start, s->pos);
    case '=':
        if (next == '=') {
            s->pos += 2;
            return make_token(TOKEN_EQUAL_EQUAL, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_EQUAL, start, s->pos);
    case '!':
        if (next == '=') {
            s->pos += 2;
            return make_token(TOKEN_BANG_EQUAL, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_BANG, start, s->pos);
    case '<':
        if (next == '=') {
            s->pos += 2;
            return make_token(TOKEN_LESS_EQUAL, start, s->pos);
        }
        if (next == '<') {
            s->pos += 2;
            return make_token(TOKEN_LESS_LESS, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_LESS, start, s->pos);
    case '>':
        if (next == '=') {
            s->pos += 2;
            return make_token(TOKEN_GREATER_EQUAL, start, s->pos);
        }
        if (next == '>') {
            s->pos += 2;
            return make_token(TOKEN_GREATER_GREATER, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_GREATER, start, s->pos);
    case '&':
        if (next == '&') {
            s->pos += 2;
            return make_token(TOKEN_AMP_AMP, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_AMP, start, s->pos);
    case '|':
        if (next == '|') {
            s->pos += 2;
            return make_token(TOKEN_PIPE_PIPE, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_PIPE, start, s->pos);
    case ':':
        if (next == ':') {
            s->pos += 2;
            return make_token(TOKEN_COLON_COLON, start, s->pos);
        }
        s->pos += 1;
        return make_token(TOKEN_COLON, start, s->pos);
    default: {
        Utf8DecodeResult r = decode_utf8(s->data, s->length, start);
        s->pos += r.byte_length;
        if (!r.ok) {
            return make_error(r.error_code, start, s->pos);
        }
        return make_error(SYNTAX_ERROR_INVALID_CHARACTER, start, s->pos);
    }
    }
}

Token ae_scanner_peek_at(const Scanner *scanner, size_t lookahead_index) {
    Scanner copy = *scanner;
    Token tok = make_token(TOKEN_EOF, copy.length, copy.length);
    for (size_t i = 0; i <= lookahead_index; ++i) {
        tok = ae_scanner_next(&copy, NULL);
        if (tok.kind == TOKEN_EOF || tok.kind == TOKEN_ERROR) {
            break;
        }
    }
    return tok;
}
