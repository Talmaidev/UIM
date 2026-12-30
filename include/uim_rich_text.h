#ifndef UIM_RICH_TEXT_H
#define UIM_RICH_TEXT_H
/* uim_rich_text.h — inline rich span model + markup parser.
 *
 * The single shaping stack stays in the engine font/text_layout path. This
 * atom only splits inline styling from a small, dependency-free markup:
 *   {c=#RRGGBB}colored{/c}   {b}bold{/b}
 * Everything else is copied verbatim as UTF-8 bytes. Output is caller-owned
 * (plain buffer + fixed span array); no allocation, no globals.
 *
 * Spans are byte ranges [start, end) in the plain output; adjacent runs with
 * identical style are merged. A base color is applied to unstyled text.
 */
#include "uim_color.h"
#include "uim_types.h"

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_RICH_MAX_SPANS 32u

typedef struct uim_TextSpan {
    size_t start;
    size_t end;
    uim_Color color;
    bool bold;
    bool underline;
} uim_TextSpan;

typedef struct uim_RichStyle {
    uim_Color color;
    bool bold;
    bool underline;
} uim_RichStyle;

static inline bool uim_rich__same_style(const uim_RichStyle *a, const uim_RichStyle *b) {
    return a->bold == b->bold && a->underline == b->underline &&
           fabsf(a->color.r - b->color.r) < 1e-6f &&
           fabsf(a->color.g - b->color.g) < 1e-6f &&
           fabsf(a->color.b - b->color.b) < 1e-6f &&
           fabsf(a->color.a - b->color.a) < 1e-6f;
}

static inline uim_Result uim_rich_parse(const char *src, size_t src_len,
                                        uim_Color base_color,
                                        char *plain, size_t plain_cap,
                                        size_t *out_plain_len,
                                        uim_TextSpan *spans, size_t span_cap,
                                        size_t *out_span_count) {
    uim_RichStyle stack[8];
    size_t depth = 0u;
    size_t i = 0u, out_len = 0u, span_count = 0u;
    uim_RichStyle current;
    size_t run_start = 0u;
    if (!src || !plain || !out_span_count || !out_plain_len ||
        (span_cap > 0u && !spans))
        return uim_ERR_ARGUMENT;
    current.color = base_color;
    current.bold = false;
    current.underline = false;
    *out_span_count = 0u;
    *out_plain_len = 0u;
    if (plain_cap > 0u) plain[0] = '\0';
    if (plain_cap == 0u) return uim_ERR_BUFFER;

    while (i < src_len) {
        uim_RichStyle next = current;
        size_t consumed = 0u;
        bool is_tag = false;
        if (src[i] == '{') {
            if (i + 3u <= src_len && src[i + 1] == '/' && src[i + 2] == 'c' &&
                src[i + 3] == '}') {
                if (depth > 0u) current = stack[--depth];
                consumed = 4u; is_tag = true;
            } else if (i + 3u <= src_len && src[i + 1] == 'b' && src[i + 2] == '}') {
                if (depth < 8u) stack[depth++] = current;
                current.bold = true;
                consumed = 3u; is_tag = true;
            } else if (i + 4u <= src_len && src[i + 1] == '/' && src[i + 2] == 'b' &&
                       src[i + 3] == '}') {
                if (depth > 0u) current = stack[--depth];
                consumed = 4u; is_tag = true;
            } else if (i + 12u <= src_len && src[i + 1] == 'c' && src[i + 2] == '=' &&
                       src[i + 3] == '#') {
                char hex[10];
                size_t k;
                uim_Color parsed;
                if (src[i + 10] == '}') {
                    memcpy(hex, src + i + 3, 7u);
                    hex[7] = '\0';
                    if (uim_color_parse(hex, &parsed) == uim_OK) {
                        if (depth < 8u) stack[depth++] = current;
                        current.color = parsed;
                        consumed = 11u; is_tag = true;
                    }
                } else if (i + 13u <= src_len && src[i + 11] == '}') {
                    for (k = 0u; k < 9u; ++k) hex[k] = src[i + 3u + k];
                    hex[9] = '\0';
                    if (uim_color_parse(hex, &parsed) == uim_OK) {
                        if (depth < 8u) stack[depth++] = current;
                        current.color = parsed;
                        consumed = 12u; is_tag = true;
                    }
                }
            }
        }
        if (is_tag) {
            size_t next_start = out_len;
            if (!uim_rich__same_style(&current, &next)) {
                if (out_len > run_start) {
                    if (span_count >= span_cap) return uim_ERR_BUFFER;
                    spans[span_count].start = run_start;
                    spans[span_count].end = out_len;
                    spans[span_count].color = next.color;
                    spans[span_count].bold = next.bold;
                    spans[span_count].underline = next.underline;
                    ++span_count;
                }
                run_start = next_start;
            }
            i += consumed;
            continue;
        }
        if (out_len + 1u >= plain_cap) return uim_ERR_BUFFER;
        plain[out_len++] = src[i++];
    }
    if (out_len > run_start) {
        if (span_count >= span_cap) return uim_ERR_BUFFER;
        spans[span_count].start = run_start;
        spans[span_count].end = out_len;
        spans[span_count].color = current.color;
        spans[span_count].bold = current.bold;
        spans[span_count].underline = current.underline;
        ++span_count;
    }
    plain[out_len] = '\0';
    *out_plain_len = out_len;
    *out_span_count = span_count;
    return uim_OK;
}

/* Convenience: highlight every literal occurrence of `keyword` by appending
 * spans with `highlight` color. Existing spans are split at boundaries. This
 * is intentionally simple (byte matching) and is meant for short UI keywords
 * / card rules, not full text search. Returns uim_ERR_BUFFER if spans fill up. */
static inline uim_Result uim_rich_highlight_keyword(const char *plain, size_t plain_len,
                                                    const char *keyword, size_t keyword_len,
                                                    uim_Color highlight,
                                                    uim_TextSpan *spans, size_t span_cap,
                                                    size_t *span_count) {
    size_t pos = 0u, k;
    if (!plain || !keyword || !spans || !span_count || keyword_len == 0u)
        return uim_ERR_ARGUMENT;
    while (pos + keyword_len <= plain_len) {
        bool match = true;
        for (k = 0u; k < keyword_len; ++k) {
            if (plain[pos + k] != keyword[k]) { match = false; break; }
        }
        if (match) {
            size_t end = pos + keyword_len;
            size_t i;
            for (i = 0u; i < *span_count && i < span_cap; ++i) {
                uim_TextSpan s = spans[i];
                if (s.end <= pos || s.start >= end) continue;
                if (s.start < pos) {
                    uim_TextSpan left = s;
                    left.end = pos;
                    if (*span_count < span_cap) {
                        size_t j;
                        for (j = *span_count; j > i + 1u; --j) spans[j] = spans[j - 1u];
                        spans[i] = left;
                        ++(*span_count);
                        s = spans[i + 1u];
                    }
                }
                if (s.end > end) {
                    uim_TextSpan right = s;
                    right.start = end;
                    if (*span_count < span_cap) {
                        size_t j;
                        for (j = *span_count; j > i + 1u; --j) spans[j] = spans[j - 1u];
                        spans[i + 1u] = right;
                        s.end = end;
                        spans[i] = s;
                    }
                }
                spans[i].color = highlight;
            }
            pos = end;
        } else {
            ++pos;
        }
    }
    return uim_OK;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_RICH_TEXT_H */