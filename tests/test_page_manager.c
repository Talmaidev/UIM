#include "zcsr_ui_page_manager/page_manager.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond, name) do { \
    if (!(cond)) { printf("FAIL %s (line %d)\n", (name), __LINE__); ++failures; } \
} while (0)

int main(void) {
    zcsr_ui_page_manager pm;
    zcsr_setting_page_id video = ZCSR_SETTING_PAGE_INVALID;
    zcsr_setting_page_id audio = ZCSR_SETTING_PAGE_INVALID;
    zcsr_setting_page_id found = ZCSR_SETTING_PAGE_INVALID;

    zcsr_ui_page_manager_init(&pm);
    CHECK(zcsr_ui_page_manager_count(&pm) == 0, "initial count");
    CHECK(zcsr_ui_page_manager_key(&pm, video) == NULL, "unknown key");

    video = zcsr_ui_page_manager_create(&pm, "video");
    CHECK(video != ZCSR_SETTING_PAGE_INVALID, "create video");
    audio = zcsr_ui_page_manager_create(&pm, "audio");
    CHECK(audio != ZCSR_SETTING_PAGE_INVALID, "create audio");
    CHECK(video != audio, "distinct ids");
    CHECK(zcsr_ui_page_manager_count(&pm) == 2, "count two");
    CHECK(strcmp(zcsr_ui_page_manager_key(&pm, video), "video") == 0, "video key");
    CHECK(zcsr_ui_page_manager_create(&pm, "video") == ZCSR_SETTING_PAGE_INVALID,
          "duplicate reject");
    CHECK(zcsr_ui_page_manager_create(&pm, "") == ZCSR_SETTING_PAGE_INVALID,
          "empty key reject");

    CHECK(zcsr_ui_page_manager_find(&pm, "audio", &found) == true, "find audio");
    CHECK(found == audio, "find id");
    CHECK(zcsr_ui_page_manager_find(&pm, "missing", &found) == false, "missing key");

    CHECK(zcsr_ui_page_manager_visible(&pm, video) == true, "visible by default");
    CHECK(zcsr_ui_page_manager_set_visible(&pm, video, false) == true, "hide video");
    CHECK(zcsr_ui_page_manager_visible(&pm, video) == false, "video hidden");
    CHECK(zcsr_ui_page_manager_set_visible(&pm, video, true) == true, "show video");
    CHECK(zcsr_ui_page_manager_visible(&pm, video) == true, "video visible");

    CHECK(zcsr_ui_page_manager_destroy(&pm, audio) == true, "destroy audio");
    CHECK(zcsr_ui_page_manager_count(&pm) == 1, "count one");
    CHECK(zcsr_ui_page_manager_key(&pm, audio) == NULL, "destroyed key");
    CHECK(zcsr_ui_page_manager_destroy(&pm, audio) == false, "destroy again");

    zcsr_ui_page_manager_init(&pm);
    {
        static char keys[ZCSR_SETTING_PAGE_MANAGER_CAPACITY][24];
        for (size_t i = 0; i < ZCSR_SETTING_PAGE_MANAGER_CAPACITY; ++i) {
            snprintf(keys[i], sizeof keys[i], "page_%zu", i);
            CHECK(zcsr_ui_page_manager_create(&pm, keys[i]) != ZCSR_SETTING_PAGE_INVALID,
                  "fill capacity");
        }
    }
    CHECK(zcsr_ui_page_manager_create(&pm, "overflow") == ZCSR_SETTING_PAGE_INVALID,
          "capacity reject");

    /* ---------- Owned keys: caller buffer may be overwritten/released ---------- */
    zcsr_ui_page_manager_init(&pm);
    {
        char buf[32];
        char long_key[ZCSR_SETTING_PAGE_KEY_CAP + 8];
        zcsr_setting_page_id id;
        snprintf(buf, sizeof(buf), "owned.key");
        id = zcsr_ui_page_manager_create(&pm, buf);
        CHECK(id != ZCSR_SETTING_PAGE_INVALID, "create owned key");
        /* Overwrite then wipe the caller buffer: find/key keep working. */
        memset(buf, 'X', sizeof(buf) - 1u);
        buf[sizeof(buf) - 1u] = '\0';
        CHECK(zcsr_ui_page_manager_find(&pm, "owned.key", &found) == true,
              "find after caller buffer overwritten");
        CHECK(found == id, "find id after caller buffer overwritten");
        CHECK(zcsr_ui_page_manager_key(&pm, id) != NULL &&
              strcmp(zcsr_ui_page_manager_key(&pm, id), "owned.key") == 0,
              "owned key copy survives caller overwrite");
        memset(buf, 0, sizeof(buf));
        CHECK(zcsr_ui_page_manager_find(&pm, "owned.key", &found) == true,
              "find after caller buffer wiped");

        /* Length boundary: capacity-1 chars accepted, capacity chars rejected (no truncation). */
        memset(long_key, 'k', sizeof(long_key));
        long_key[ZCSR_SETTING_PAGE_KEY_CAP - 1] = '\0';
        CHECK(zcsr_ui_page_manager_create(&pm, long_key) != ZCSR_SETTING_PAGE_INVALID,
              "max-length key accepted");
        long_key[ZCSR_SETTING_PAGE_KEY_CAP - 1] = 'k';
        long_key[ZCSR_SETTING_PAGE_KEY_CAP] = '\0';
        CHECK(zcsr_ui_page_manager_create(&pm, long_key) == ZCSR_SETTING_PAGE_INVALID,
              "overlong key rejected, not truncated");
        CHECK(zcsr_ui_page_manager_find(&pm, long_key, &found) == false,
              "overlong key not stored");
    }

    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("page manager: all checks passed\n");
    return 0;
}
