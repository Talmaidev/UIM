#ifndef UIM_HOST_BRIDGE_H
#define UIM_HOST_BRIDGE_H
/* uim_host_bridge.h — host-side IME composition and clipboard bridge.
 *
 * The host (Windows IMM32/TSF, macOS, Linux IME, OS clipboard) owns the platform
 * event pump. This atom only holds the exchange state and applies committed
 * strings/actions to a caller-owned uim_TextInput; no platform headers, no
 * globals, no allocation. Preedit stays outside the committed text until the
 * host commits it, so cancellation never corrupts the field. */
#include "uim_text_input.h"

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define uim_IME_PREEDIT_MAX_BYTES 256u

typedef struct uim_ImeComposition {
    bool active;
    char preedit[uim_IME_PREEDIT_MAX_BYTES + 1u];
    size_t preedit_len;
    size_t caret; /* byte offset 0..preedit_len */
} uim_ImeComposition;

static inline void uim_ime_init(uim_ImeComposition *c) {
    if (!c) return;
    c->active = false;
    c->preedit[0] = '\0';
    c->preedit_len = 0u;
    c->caret = 0u;
}

/* Host callback for IME composition updates. bytes == 0 clears the preedit. */
static inline uim_Result uim_ime_set_preedit(uim_ImeComposition *c, const char *utf8,
                                             size_t bytes, size_t caret) {
    if (!c || (bytes > 0u && !utf8) || bytes > uim_IME_PREEDIT_MAX_BYTES || caret > bytes)
        return uim_ERR_ARGUMENT;
    if (bytes > 0u) memcpy(c->preedit, utf8, bytes);
    c->preedit[bytes] = '\0';
    c->preedit_len = bytes;
    c->caret = caret;
    c->active = bytes > 0u;
    return uim_OK;
}

static inline void uim_ime_cancel(uim_ImeComposition *c) {
    if (!c) return;
    c->active = false;
    c->preedit[0] = '\0';
    c->preedit_len = 0u;
    c->caret = 0u;
}

/* Host callback for a committed IME string. When `utf8` is empty the current
 * preedit is committed. The composition clears only when insertion succeeded. */
static inline uim_Result uim_ime_commit(uim_TextInput *input, uim_ImeComposition *c,
                                        const char *utf8, size_t bytes) {
    uim_Result rc;
    if (!input || !c) return uim_ERR_ARGUMENT;
    if (bytes > 0u) {
        if (!utf8) return uim_ERR_ARGUMENT;
        rc = uim_text_input_insert(input, utf8, bytes);
    } else if (c->preedit_len > 0u) {
        rc = uim_text_input_insert(input, c->preedit, c->preedit_len);
    } else {
        uim_ime_cancel(c);
        return uim_OK;
    }
    if (rc == uim_OK) uim_ime_cancel(c);
    return rc;
}

typedef enum uim_ClipboardOpType {
    uim_CLIPBOARD_NONE = 0,
    uim_CLIPBOARD_COPY,
    uim_CLIPBOARD_CUT,
    uim_CLIPBOARD_PASTE
} uim_ClipboardOpType;

typedef struct uim_ClipboardOp {
    uim_ClipboardOpType type;
    char text[uim_TEXT_INPUT_MAX_BYTES + 1u];
    size_t length;
    size_t cursor; /* PASTE: host-supplied caret byte offset into text; 0 = end */
} uim_ClipboardOp;

static inline uim_Result uim_clipboard_copy(const uim_TextInput *input, uim_ClipboardOp *out) {
    size_t start = 0u, len = 0u;
    if (!input || !out) return uim_ERR_ARGUMENT;
    if (uim_text_input_selection(input, &start, &len) != uim_OK) return uim_ERR_ARGUMENT;
    if (len > uim_TEXT_INPUT_MAX_BYTES) len = uim_TEXT_INPUT_MAX_BYTES;
    if (len > 0u) memcpy(out->text, input->text + start, len);
    out->text[len] = '\0';
    out->length = len;
    out->type = uim_CLIPBOARD_COPY;
    out->cursor = len;
    return uim_OK;
}

/* Copy selection then delete it through normal text-input editing. */
static inline uim_Result uim_clipboard_cut(uim_TextInput *input, uim_ClipboardOp *out) {
    uim_Result rc;
    if (!input || !out) return uim_ERR_ARGUMENT;
    rc = uim_clipboard_copy(input, out);
    if (rc != uim_OK) return rc;
    out->type = uim_CLIPBOARD_CUT;
    if (out->length == 0u) return uim_OK;
    /* backspace deletes the active selection as one edit */
    return uim_text_input_backspace(input);
}

/* Normalize a host PASTE request into `out`; caller then calls apply(). */
static inline uim_Result uim_clipboard_paste_request(const char *utf8, size_t bytes,
                                                     size_t cursor, uim_ClipboardOp *out) {
    if (!out || (bytes > 0u && !utf8) || bytes > uim_TEXT_INPUT_MAX_BYTES ||
        cursor > uim_TEXT_INPUT_MAX_BYTES)
        return uim_ERR_ARGUMENT;
    if (bytes > 0u) memcpy(out->text, utf8, bytes);
    out->text[bytes] = '\0';
    out->length = bytes;
    out->cursor = cursor;
    out->type = uim_CLIPBOARD_PASTE;
    return uim_OK;
}

/* Apply COPY/CUT/PASTE. For PASTE, out->cursor is respected when nonzero. */
static inline uim_Result uim_clipboard_apply(uim_TextInput *input, uim_ClipboardOp *op) {
    if (!input || !op) return uim_ERR_ARGUMENT;
    if (op->type == uim_CLIPBOARD_COPY) return uim_clipboard_copy(input, op);
    if (op->type == uim_CLIPBOARD_CUT) return uim_clipboard_cut(input, op);
    if (op->type == uim_CLIPBOARD_PASTE) {
        if (op->cursor > input->length) return uim_ERR_ARGUMENT;
        if (op->cursor > 0u &&
            uim_text_input_set_cursor(input, op->cursor) != uim_OK)
            return uim_ERR_ARGUMENT;
        return uim_text_input_insert(input, op->text, op->length);
    }
    return uim_ERR_ARGUMENT;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_HOST_BRIDGE_H */