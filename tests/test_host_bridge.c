/* Host bridge contracts: safe-area inset, IME preedit/commit isolation, and
 * clipboard copy/cut/paste through uim_TextInput. */
#include "uim_host_bridge.h"
#include "uim_layout.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } } while (0)

int main(void) {
    /* Safe area */
    {
        uim_Rect view = { 0.0f, 0.0f, 1280.0f, 720.0f }, safe;
        uim_Insets ins = { 24.0f, 16.0f, 24.0f, 20.0f };
        CHECK(uim_layout_safe_area(&view, &ins, &safe) == uim_OK);
        CHECK(safe.x == 24.0f && safe.y == 16.0f && safe.width == 1232.0f && safe.height == 684.0f);
        ins.left = -1.0f;
        CHECK(uim_layout_safe_area(&view, &ins, &safe) == uim_ERR_ARGUMENT);
        ins.left = 900.0f; ins.right = 900.0f;
        CHECK(uim_layout_safe_area(&view, &ins, &safe) == uim_OK && safe.width == 0.0f);
        CHECK(uim_layout_safe_area(NULL, &ins, &safe) == uim_ERR_ARGUMENT);
    }

    /* IME composition: preedit stays out of committed text, cancel restores cleanly */
    {
        uim_TextInput ti;
        uim_ImeComposition ime;
        const char *text = NULL;
        size_t bytes = 0u;
        CHECK(uim_text_input_init(&ti, 64u) == uim_OK);
        CHECK(uim_text_input_focus(&ti) == uim_OK);
        CHECK(uim_text_input_insert(&ti, "hi ", 3u) == uim_OK);
        uim_ime_init(&ime);
        CHECK(uim_ime_set_preedit(&ime, "\xE4\xBD\xA0\xE5\xA5\xBD", 6u, 6u) == uim_OK);
        CHECK(ime.active && ime.preedit_len == 6u);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && bytes == 3u);
        CHECK(strcmp(text, "hi ") == 0);
        uim_ime_cancel(&ime);
        CHECK(!ime.active && ime.preedit_len == 0u);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && bytes == 3u);
        /* Empty commit inserts the current preedit. */
        CHECK(uim_ime_set_preedit(&ime, "a", 1u, 1u) == uim_OK);
        CHECK(uim_ime_commit(&ti, &ime, NULL, 0u) == uim_OK);
        CHECK(!ime.active);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hi a") == 0);
        /* Explicit committed string wins and clears preedit. */
        CHECK(uim_ime_set_preedit(&ime, "x", 1u, 1u) == uim_OK);
        CHECK(uim_ime_commit(&ti, &ime, "\xE4\xBD\xA0", 3u) == uim_OK);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hi a\xE4\xBD\xA0") == 0);
        CHECK(uim_ime_set_preedit(&ime, "abc", 3u, 9u) == uim_ERR_ARGUMENT);
        /* Buffer rejection keeps the composition for retry/cancel. */
        {
            uim_TextInput small;
            CHECK(uim_text_input_init(&small, 4u) == uim_OK);
            CHECK(uim_text_input_focus(&small) == uim_OK);
            CHECK(uim_text_input_insert(&small, "abc", 3u) == uim_OK);
            CHECK(uim_ime_set_preedit(&ime, "0123456789", 10u, 10u) == uim_OK);
            CHECK(uim_ime_commit(&small, &ime, NULL, 0u) == uim_ERR_BUFFER);
            CHECK(ime.active && ime.preedit_len == 10u);
            CHECK(uim_text_input_get_text(&small, &text, &bytes) == uim_OK && strcmp(text, "abc") == 0);
            uim_ime_cancel(&ime);
        }
    }

    /* Clipboard copy / cut / paste */
    {
        uim_TextInput ti;
        uim_ClipboardOp op;
        const char *text = NULL;
        size_t bytes = 0u;
        CHECK(uim_text_input_init(&ti, 64u) == uim_OK);
        CHECK(uim_text_input_focus(&ti) == uim_OK);
        CHECK(uim_text_input_insert(&ti, "hello world", 11u) == uim_OK);
        CHECK(uim_text_input_set_selection(&ti, 6u, 11u) == uim_OK);
        memset(&op, 0, sizeof(op));
        CHECK(uim_clipboard_copy(&ti, &op) == uim_OK);
        CHECK(op.type == uim_CLIPBOARD_COPY && op.length == 5u && strcmp(op.text, "world") == 0);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hello world") == 0);
        CHECK(uim_clipboard_cut(&ti, &op) == uim_OK);
        CHECK(op.type == uim_CLIPBOARD_CUT && strcmp(op.text, "world") == 0);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hello ") == 0);
        CHECK(uim_text_input_cursor_end(&ti) == uim_OK);
        CHECK(uim_clipboard_paste_request("there", 5u, 0u, &op) == uim_OK);
        CHECK(uim_clipboard_apply(&ti, &op) == uim_OK);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hello there") == 0);
        /* Paste at explicit cursor offset. */
        CHECK(uim_clipboard_paste_request("!", 1u, 5u, &op) == uim_OK);
        CHECK(uim_clipboard_apply(&ti, &op) == uim_OK);
        CHECK(uim_text_input_get_text(&ti, &text, &bytes) == uim_OK && strcmp(text, "hello! there") == 0);
        CHECK(uim_clipboard_paste_request(NULL, 2u, 0u, &op) == uim_ERR_ARGUMENT);
        op.type = uim_CLIPBOARD_NONE;
        CHECK(uim_clipboard_apply(&ti, &op) == uim_ERR_ARGUMENT);
    }

    if (failures == 0) {
        printf("OK: host bridge (safe area / IME preedit commit cancel / clipboard copy cut paste)\n");
        return 0;
    }
    printf("%d failure(s)\n", failures);
    return 1;
}