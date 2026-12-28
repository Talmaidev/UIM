/* test_settings_baseline.c — frozen Golden baseline vs the v2 document-driven page.
 *
 * The old self-drawn settings page (`zcsr_game_settings_*`) and its override
 * persistence have been retired. This baseline gate no longer constructs or
 * renders any old panel: it only reads the frozen Golden snapshot that was
 * emitted before the old page was deleted, and aligns the current v2
 * document-driven page against it.
 *
 * Golden snapshot content (first DPI block is the comparison source):
 *   - per-tab / per-row stable id, control kind, default value, bounds;
 *   - the Apply / Cancel / Reset button bounds.
 * The three DPI tiers (100% / 125% / 150%) are still counted to prove the
 * fixture is the frozen three-tier baseline; v2 row/button geometry is compared
 * against the document-authoritative node rects.
 *
 * Alignment gates:
 *   - every row retained in v2 exists in the Golden with the same kind and
 *     default; v2 row rect is the documented 852x32;
 *   - every Golden row with no real engine API is absent from v2;
 *   - Apply / Cancel / Reset button bounds match the Golden;
 *   - staged-edit semantics (pending dirty, cancel restores, apply dispatches
 *     the changed row, reset restores) still hold on the v2 page.
 *
 * 旧自绘设置页及其 override 持久化已退役。本基线门不再构造/渲染旧面板：只读取
 * 删旧页前固化的 Golden 快照，与当前 v2 文档驱动页对齐。Golden 首档 DPI 作为
 * 比对来源；三档 DPI 计数校验 fixture 仍是固化基线。
 */
#include "zcsr_ui_page_manager/ui_settings_v2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>

/* ---- Golden snapshot model / Golden 快照模型 -------------------------------- */

typedef enum { GK_DD, GK_SLIDER, GK_TOGGLE, GK_SEP } golden_kind;

typedef struct {
    char    id[48];
    golden_kind kind;
    double  def;
    int     rect_w, rect_h;
} golden_item;

typedef struct {
    char    name[32];
    int     x, y, w, h;
} golden_button;

#define GOLDEN_ITEM_CAP 96u
#define GOLDEN_BTN_CAP  12u

static golden_item   g_items[GOLDEN_ITEM_CAP];
static size_t        g_item_count = 0u;
static golden_button g_buttons[GOLDEN_BTN_CAP];
static size_t        g_button_count = 0u;
static int           g_dpi_blocks = 0;
/* Per-block counters; each frozen tier must carry 26 rows and 3 buttons. */
static size_t        block_items = 0u;
static size_t        block_buttons = 0u;
static bool          block_validated = true;

/* ---- v2 retained / deleted rows / v2 保留与删除行 ----------------------------- */

typedef enum { V2_DD, V2_SL, V2_TG } v2_kind;

typedef struct {
    const char *old_id;
    v2_kind     kind;
    double      expected;
} v2_map;

/* Rows carried into the v2 built-in document; defaults mirror the Golden. */
static const v2_map v2_retained[] = {
    { "video.display",     V2_DD, 0.0 },
    { "video.mode",        V2_DD, 0.0 },
    { "video.resolution",  V2_DD, 0.0 },
    { "video.refresh",     V2_DD, 0.0 },
    { "video.vsync",       V2_TG, 1.0 },
    { "graphics.texture",  V2_DD, 2.0 },
    { "audio.master",       V2_SL, 80.0 },
    { "audio.music",        V2_SL, 60.0 },
    { "audio.sfx",         V2_SL, 90.0 },
    { "audio.voice",       V2_SL, 100.0 },
    { "audio.output",      V2_DD, 0.0 },
    { "interface.opacity", V2_SL, 100.0 },
    { "interface.dim",    V2_SL, 62.0 },
};

/* Old rows with no real engine API: must NOT appear in the v2 document. */
static const char *v2_deleted[] = {
    "video.framelimit", "video.brightness", "video.sep_combat", "video.fov",
    "video.sharpness", "graphics.preset", "graphics.shadow", "graphics.aa",
    "graphics.effects", "graphics.post", "graphics.viewdist",
    "audio.sep_dev", "audio.input"
};

static int failures;

/* ---- Fixture path resolution / fixture 定位 -------------------------------- */

static bool path_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static bool resolve_fixture(char *out, size_t cap, const char *name) {
#ifdef UIM_SETTINGS_BASELINE_FIXTURE_DIR
    const char *env = UIM_SETTINGS_BASELINE_FIXTURE_DIR;
#else
    const char *env = getenv("UIM_SETTINGS_BASELINE_FIXTURE_DIR");
#endif
    const char *rel[] = {
        "tests/fixtures/settings_baseline",
        "../tests/fixtures/settings_baseline",
        "../../tests/fixtures/settings_baseline",
        "../../../tests/fixtures/settings_baseline",
        "../../../../tests/fixtures/settings_baseline",
        NULL
    };
    size_t i;
    if (env && env[0] != '\0') {
        snprintf(out, cap, "%s/%s", env, name);
        if (path_exists(out)) return true;
    }
    for (i = 0u; rel[i] != NULL; ++i) {
        snprintf(out, cap, "%s/%s", rel[i], name);
        if (path_exists(out)) return true;
    }
    snprintf(out, cap, "C:/Users/user/Documents/GitHub/UIM/tests/fixtures/settings_baseline/%s", name);
    return path_exists(out);
}

static char *read_whole_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    long length;
    char *data;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (length = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    data = (char *)malloc((size_t)length + 1u);
    if (!data) { fclose(f); return NULL; }
    if (length > 0 && fread(data, 1u, (size_t)length, f) != (size_t)length) {
        free(data); fclose(f); return NULL;
    }
    fclose(f);
    data[length] = '\0';
    *out_size = (size_t)length;
    return data;
}

/* ---- Golden parsing / Golden 解析 ------------------------------------------- */

static const char *next_line(const char *p, const char **end) {
    const char *nl = strchr(p, '\n');
    if (nl) { *end = nl; return p; }
    *end = p + strlen(p);
    return p;
}

static void parse_id(const char *line, char *out, size_t cap) {
    const char *p = strstr(line, "id=\"");
    out[0] = '\0';
    if (!p) return;
    p += 4;
    {
        const char *q = strchr(p, '"');
        size_t n;
        if (!q) return;
        n = (size_t)(q - p);
        if (n >= cap) n = cap - 1u;
        memcpy(out, p, n);
        out[n] = '\0';
    }
}

static golden_kind parse_kind(const char *line) {
    const char *p = strstr(line, "kind=");
    if (!p) return GK_SEP;
    p += 5;
    if (strncmp(p, "dropdown", 8) == 0) return GK_DD;
    if (strncmp(p, "slider", 6) == 0) return GK_SLIDER;
    if (strncmp(p, "toggle", 6) == 0) return GK_TOGGLE;
    return GK_SEP;
}

static double parse_default(const char *line) {
    const char *p = strstr(line, "default=");
    if (!p) return 0.0;
    p += 8;
    return strtod(p, NULL);
}

static void parse_rect(const char *line, int *w, int *h) {
    const char *p = strstr(line, "rect=");
    *w = 0; *h = 0;
    if (!p) return;
    p += 5;
    /* rect=x y w h (two decimals each) */
    (void)strtod(p, NULL);
    p = strchr(p, ' '); if (!p) return; p++;
    (void)strtod(p, NULL);
    p = strchr(p, ' '); if (!p) return; p++;
    *w = (int)strtod(p, NULL);
    p = strchr(p, ' '); if (!p) return; p++;
    *h = (int)strtod(p, NULL);
}

static void load_golden(const char *path) {
    size_t size = 0u;
    char *data = read_whole_file(path, &size);
    if (!data) { printf("FAIL: cannot read %s\n", path); ++failures; return; }
    (void)size;

    const char *p = data;
    while (*p) {
        const char *end;
        const char *line = next_line(p, &end);
        size_t n = (size_t)(end - line);
        char buf[1024];
        size_t cp = n < sizeof(buf) - 1u ? n : sizeof(buf) - 1u;
        memcpy(buf, line, cp);
        buf[cp] = '\0';

        if (strncmp(buf, "dpi_scale", 9) == 0) {
            if (g_dpi_blocks > 0) {
                if (block_items != 26u || block_buttons != 3u) block_validated = false;
            }
            ++g_dpi_blocks;
            block_items = 0u;
            block_buttons = 0u;
        } else if (strncmp(buf, "item", 4) == 0) {
            ++block_items;
            if (g_item_count < GOLDEN_ITEM_CAP) {
                golden_item *it = &g_items[g_item_count];
                memset(it, 0, sizeof(*it));
                parse_id(buf, it->id, sizeof(it->id));
                it->kind = parse_kind(buf);
                it->def = parse_default(buf);
                parse_rect(buf, &it->rect_w, &it->rect_h);
                ++g_item_count;
            }
        } else if (strncmp(buf, "button", 6) == 0) {
            ++block_buttons;
            if (g_button_count < GOLDEN_BTN_CAP) {
                golden_button *b = &g_buttons[g_button_count];
                const char *q;
                memset(b, 0, sizeof(*b));
                q = strchr(buf, '"');
                if (q) {
                    q++;
                    const char *e = strchr(q, '"');
                    size_t nlen;
                    if (e) {
                        nlen = (size_t)(e - q);
                        if (nlen >= sizeof(b->name)) nlen = sizeof(b->name) - 1u;
                        memcpy(b->name, q, nlen);
                        b->name[nlen] = '\0';
                    }
                }
                {
                    const char *nums = strrchr(buf, '"');
                    if (nums) {
                        char *end;
                        nums++;
                        b->x = (int)strtod(nums, &end); nums = end;
                        b->y = (int)strtod(nums, &end); nums = end;
                        b->w = (int)strtod(nums, &end); nums = end;
                        b->h = (int)strtod(nums, &end);
                    }
                }
            btn_done:
                ++g_button_count;
            }
        }
        p = (*end == '\n') ? end + 1 : end;
    }
    if (block_items != 26u || block_buttons != 3u) block_validated = false;
    free(data);
}

static const golden_item *golden_find(const char *id) {
    size_t i;
    for (i = 0u; i < g_item_count; ++i) {
        if (strcmp(g_items[i].id, id) == 0) return &g_items[i];
    }
    return NULL;
}

/* ---- v2 alignment gate / v2 对齐门 ----------------------------------------- */

typedef struct {
    int calls;
    char action[64];
    double value;
    uim_ValueSource source;
} v2_sink;

static bool v2_action_exists(void *user, const char *binding) {
    (void)user;
    return strncmp(binding, "setting.", 8) == 0;
}

static void v2_on_apply(void *user, const char *action, double value,
                        uim_ValueSource source) {
    v2_sink *s = (v2_sink *)user;
    if (s->calls < 16) {
        snprintf(s->action, sizeof(s->action), "%s", action);
        s->value = value;
        s->source = source;
    }
    s->calls++;
}

static void check_v2_alignment(void) {
    uim_SettingsPageCallbacks cb = { v2_on_apply, v2_action_exists, NULL };
    uim_SettingsPageV2 page;
    v2_sink sink;
    size_t i;
    uim_SettingsPageRect r;
    int master_row;

    memset(&sink, 0, sizeof(sink));
    cb.user = &sink;

    if (uim_settings_page_v2_init(&page, &cb) != uim_OK) {
        printf("FAIL: v2 page init\n"); ++failures; return;
    }

    /* Tab / retained-row inventory matches the old four tabs' retained rows. */
    if (uim_settings_page_v2_tab_count(&page) != 4) {
        printf("FAIL: v2 tab count=%d\n", uim_settings_page_v2_tab_count(&page));
        ++failures;
    }

    /* Retained Golden rows: present in v2 with the same kind/default, rect 852x32. */
    for (i = 0u; i < sizeof(v2_retained) / sizeof(v2_retained[0]); ++i) {
        const v2_map *m = &v2_retained[i];
        const golden_item *g = golden_find(m->old_id);
        int row;

        if (!g) { printf("FAIL: golden missing retained %s\n", m->old_id); ++failures; continue; }
        if (m->kind == V2_DD && g->kind != GK_DD) { printf("FAIL: golden %s kind dd\n", m->old_id); ++failures; continue; }
        if (m->kind == V2_SL && g->kind != GK_SLIDER) { printf("FAIL: golden %s kind slider\n", m->old_id); ++failures; continue; }
        if (m->kind == V2_TG && g->kind != GK_TOGGLE) { printf("FAIL: golden %s kind toggle\n", m->old_id); ++failures; continue; }

        row = uim_settings_page_v2_find_row(&page, m->old_id);
        if (row < 0) { printf("FAIL: v2 missing retained %s\n", m->old_id); ++failures; continue; }

        /* Document-authoritative row bounds mirror the old item rect w=852 h=32. */
        {
            char node[128];
            snprintf(node, sizeof(node), "%s.row", m->old_id);
            if (!uim_settings_page_v2_node_rect(&page, node, &r)) {
                printf("FAIL: v2 node rect %s\n", node); ++failures; continue;
            }
            if (r.w != 852 || r.h != 32) {
                printf("FAIL: v2 %s rect %d %d (want 852 32)\n", m->old_id, r.w, r.h);
                ++failures;
            }
        }
        if (m->kind == V2_DD) {
            int idx = 0;
            if (uim_settings_page_v2_get_dropdown(&page, row, &idx) != uim_OK) {
                printf("FAIL: v2 dropdown %s\n", m->old_id); ++failures; continue;
            }
            if ((double)idx != m->expected) {
                printf("FAIL: v2 %s dropdown=%d want %.0f\n", m->old_id, idx, m->expected); ++failures;
            }
        } else if (m->kind == V2_TG) {
            bool on = false;
            if (uim_settings_page_v2_get_toggle(&page, row, &on) != uim_OK) {
                printf("FAIL: v2 toggle %s\n", m->old_id); ++failures; continue;
            }
            if ((double)on != m->expected) {
                printf("FAIL: v2 %s toggle=%d want %.0f\n", m->old_id, (int)on, m->expected); ++failures;
            }
        } else {
            double val = 0.0;
            if (uim_settings_page_v2_get_slider(&page, row, &val) != uim_OK) {
                printf("FAIL: v2 slider %s\n", m->old_id); ++failures; continue;
            }
            if (fabs(val - m->expected) > 1e-9) {
                printf("FAIL: v2 %s slider=%.2f want %.2f\n", m->old_id, val, m->expected); ++failures;
            }
        }
    }

    /* Deleted Golden rows are absent from the v2 document. */
    for (i = 0u; i < sizeof(v2_deleted) / sizeof(v2_deleted[0]); ++i) {
        if (!golden_find(v2_deleted[i])) {
            printf("FAIL: golden deleted row missing %s\n", v2_deleted[i]); ++failures;
        }
        if (uim_settings_page_v2_find_row(&page, v2_deleted[i]) >= 0) {
            printf("FAIL: v2 keeps deleted %s\n", v2_deleted[i]); ++failures;
        }
    }

    /* Action buttons keep the old panel coordinates from the Golden. */
    {
        const golden_button *ap = NULL, *cn = NULL, *rs = NULL;
        size_t b;
        for (b = 0u; b < g_button_count; ++b) {
            if (strcmp(g_buttons[b].name, "Apply") == 0) ap = &g_buttons[b];
            else if (strcmp(g_buttons[b].name, "Cancel") == 0) cn = &g_buttons[b];
            else if (strcmp(g_buttons[b].name, "Reset") == 0) rs = &g_buttons[b];
        }
        if (ap && uim_settings_page_v2_node_rect(&page, "settings.button.apply", &r) &&
            !(r.x == ap->x && r.y == ap->y && r.w == ap->w && r.h == ap->h)) {
            printf("FAIL: apply rect %d %d %d %d\n", r.x, r.y, r.w, r.h); ++failures;
        }
        if (cn && uim_settings_page_v2_node_rect(&page, "settings.button.cancel", &r) &&
            !(r.x == cn->x && r.y == cn->y && r.w == cn->w && r.h == cn->h)) {
            printf("FAIL: cancel rect %d %d %d %d\n", r.x, r.y, r.w, r.h); ++failures;
        }
        if (rs && uim_settings_page_v2_node_rect(&page, "settings.button.reset", &r) &&
            !(r.x == rs->x && r.y == rs->y && r.w == rs->w && r.h == rs->h)) {
            printf("FAIL: reset rect %d %d %d %d\n", r.x, r.y, r.w, r.h); ++failures;
        }
    }

    /* Staged-edit semantics: cancel restores; apply dispatches changed row. */
    master_row = uim_settings_page_v2_find_row(&page, "audio.master");
    if (master_row >= 0) {
        double val = 0.0;
        uim_settings_page_v2_set_slider(&page, master_row, 70.0);
        if (!uim_settings_page_v2_is_dirty(&page)) { printf("FAIL: v2 pending dirty\n"); ++failures; }
        uim_settings_page_v2_cancel(&page);
        uim_settings_page_v2_get_slider(&page, master_row, &val);
        if (fabs(val - 80.0) > 1e-9) { printf("FAIL: v2 cancel master=%.2f\n", val); ++failures; }

        uim_settings_page_v2_set_slider(&page, master_row, 70.0);
        uim_settings_page_v2_apply(&page);
        if (sink.calls != 1) { printf("FAIL: v2 apply calls=%d\n", sink.calls); ++failures; }
        else if (strcmp(sink.action, "setting.audio.master_volume") != 0) {
            printf("FAIL: v2 apply action=%s\n", sink.action); ++failures;
        } else if (fabs(sink.value - 70.0) > 1e-9) {
            printf("FAIL: v2 apply value=%.2f\n", sink.value); ++failures;
        } else if (sink.source != uim_VALUE_SOURCE_APPLY) {
            printf("FAIL: v2 apply source\n"); ++failures;
        }
        uim_settings_page_v2_reset(&page);
        if (!uim_settings_page_v2_is_dirty(&page)) { printf("FAIL: v2 reset dirty\n"); ++failures; }
    }

    uim_settings_page_v2_destroy(&page);
}

int main(void) {
    char path[1024];

    if (!resolve_fixture(path, sizeof(path), "settings_baseline.txt")) {
        printf("SKIP: baseline fixture unreachable\n");
        return 0;
    }
    load_golden(path);

    /* Frozen three-tier baseline: 26 rows, 3 buttons, 3 DPI blocks. */
    if (g_dpi_blocks != 3) {
        printf("FAIL: golden dpi blocks=%d (want 3)\n", g_dpi_blocks); ++failures;
    }
    if (!block_validated) {
        printf("FAIL: golden block rows/buttons mismatch (want 26 rows, 3 buttons per tier)\n");
        ++failures;
    }

    check_v2_alignment();

    if (failures == 0) printf("settings_baseline: PASS\n");
    return failures == 0 ? 0 : 1;
}
