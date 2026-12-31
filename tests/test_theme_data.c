/* test_theme_data.c — uim_theme_data.h / theme scaling contract (§12.2). */
#include "uim_theme.h"
#include "uim_theme_data.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failures++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_NEAR(a, b) CHECK(fabsf((float)(a) - (float)(b)) < 0.001f)

static void test_scaled_init(void) {
    uim_Theme t;
    uim_Result rc;
    rc = uim_theme_init_scaled(&t, uim_THEME_DARK, 1.0f, 1.5f, 16.0f);
    CHECK(rc == uim_OK);
    CHECK_NEAR(t.dpi_scale, 1.0f);
    CHECK_NEAR(t.ui_scale, 1.5f);
    CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 24.0f);
    CHECK_NEAR(t.space[0], 6.0f);
    CHECK_NEAR(t.radius[uim_THEME_RADIUS_SM], 6.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_CONTROL_HEIGHT], 48.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_CONTROL_PADDING_X], 18.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_ROW_HEIGHT], 42.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_GAP], 12.0f);
    CHECK_NEAR(uim_theme_metric(&t, uim_THEME_METRIC_GAP), 12.0f);
    CHECK_NEAR(uim_theme_hairline(&t), 1.0f);
    /* max effective = 4.0 * 3.0 = 12.0, never truncated */
    rc = uim_theme_init_scaled(&t, uim_THEME_LIGHT, 4.0f, 3.0f, 16.0f);
    CHECK(rc == uim_OK);
    CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 16.0f * 12.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_CONTROL_HEIGHT], 32.0f * 12.0f);
    CHECK_NEAR(uim_theme_hairline(&t), 4.0f);
    /* clamp reports RANGE */
    rc = uim_theme_init_scaled(&t, uim_THEME_DARK, 0.1f, 9.0f, 2.0f);
    CHECK(rc == uim_ERR_RANGE);
    CHECK_NEAR(t.dpi_scale, 0.5f);
    CHECK_NEAR(t.ui_scale, 3.0f);
    CHECK_NEAR(t.base_font_px, 8.0f);
    /* legacy init keeps ui_scale = 1 and fills metrics */
    rc = uim_theme_init(&t, uim_THEME_DARK, 1.25f, 16.0f);
    CHECK(rc == uim_OK);
    CHECK_NEAR(t.ui_scale, 1.0f);
    CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 20.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_CONTROL_HEIGHT], 40.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_GAP], 10.0f);
    CHECK(uim_theme_init_scaled(NULL, uim_THEME_DARK, 1.0f, 1.0f, 16.0f) == uim_ERR_ARGUMENT);
    CHECK(uim_theme_init_scaled(&t, (uim_ThemeMode)7, 1.0f, 1.0f, 16.0f) == uim_ERR_ARGUMENT);
}

static void test_parse_ok(void) {
    const char *text =
        "# comment\n"
        "// second comment\n"
        "\n"
        "preset = light\n"
        "ui.scale=1.5\n"
        "font.base_px=18\n"
        "font.title_px = 30\n"
        "space.step2=10\n"
        "radius.md=6\n"
        "metric.gap=5\n"
        "color.accent=#112233\n"
        "color.overlay=#00000080\n"
        "color.accent=#FF0000\n"; /* duplicate wins */
    uim_ThemeData d;
    uim_ThemeDataError err;
    memset(&err, 0, sizeof(err));
    CHECK(uim_theme_data_parse(&d, text, strlen(text), &err) == uim_OK);
    CHECK(d.has_preset && d.preset == uim_THEME_LIGHT);
    CHECK(d.has_ui_scale && fabsf(d.ui_scale - 1.5f) < 0.0001f);
    CHECK(d.has_base_font_px && fabsf(d.base_font_px - 18.0f) < 0.0001f);
    CHECK((d.font_mask & (1u << (unsigned)uim_THEME_FONT_TITLE)) != 0u);
    CHECK(fabsf(d.fonts[uim_THEME_FONT_TITLE] - 30.0f) < 0.0001f);
    CHECK((d.space_mask & (1u << 2)) != 0u);
    CHECK(fabsf(d.space[2] - 10.0f) < 0.0001f);
    CHECK((d.radius_mask & (1u << (unsigned)uim_THEME_RADIUS_MD)) != 0u);
    CHECK(fabsf(d.radius[uim_THEME_RADIUS_MD] - 6.0f) < 0.0001f);
    CHECK((d.metric_mask & (1u << (unsigned)uim_THEME_METRIC_GAP)) != 0u);
    CHECK(fabsf(d.metrics[uim_THEME_METRIC_GAP] - 5.0f) < 0.0001f);
    CHECK((d.color_mask & (1u << (unsigned)uim_THEME_ACCENT)) != 0u);
    CHECK(fabsf(d.colors[uim_THEME_ACCENT].r - 1.0f) < 0.001f);
    CHECK(fabsf(d.colors[uim_THEME_ACCENT].g - 0.0f) < 0.001f);
    CHECK((d.color_mask & (1u << (unsigned)uim_THEME_OVERLAY)) != 0u);
    CHECK(fabsf(d.colors[uim_THEME_OVERLAY].a - (128.0f / 255.0f)) < 0.002f);
    /* 6-digit color defaults to opaque */
    {
        const char *t2 = "color.hover=#0A0B0C\n";
        uim_ThemeData d2;
        CHECK(uim_theme_data_parse(&d2, t2, strlen(t2), NULL) == uim_OK);
        CHECK(fabsf(d2.colors[uim_THEME_HOVER].a - 1.0f) < 0.001f);
    }
}

static void test_parse_errors(void) {
    uim_ThemeData d, ref;
    uim_ThemeDataError err;
    const char *cases[][2] = {
        { "unknown.key=1\n", NULL },
        { "font.body_px=16\n", NULL },
        { "preset=blue\n", NULL },
        { "ui.scale=nan\n", NULL },
        { "ui.scale=9\n", NULL },
        { "ui.scale=0.1\n", NULL },
        { "metric.gap=100\n", NULL },
        { "metric.control_height=4\n", NULL },
        { "space.step0=300\n", NULL },
        { "radius.lg=200\n", NULL },
        { "font.caption_px=200\n", NULL },
        { "color.accent=#12345\n", NULL },
        { "color.nope=#112233\n", NULL },
        { "color.accent=red\n", NULL },
        { "no_equals_sign\n", NULL },
        { "=value\n", NULL },
        { "color.accent=\n", NULL },
        { "ui.scale=1e\n", NULL },
        { "ui.scale=1.0x\n", NULL },
        { NULL, NULL }
    };
    uim_Result expect[] = {
        uim_ERR_NOT_FOUND, uim_ERR_NOT_FOUND, uim_ERR_ARGUMENT, uim_ERR_ARGUMENT,
        uim_ERR_RANGE, uim_ERR_RANGE, uim_ERR_RANGE, uim_ERR_RANGE,
        uim_ERR_RANGE, uim_ERR_RANGE, uim_ERR_RANGE, uim_ERR_ARGUMENT,
        uim_ERR_NOT_FOUND, uim_ERR_ARGUMENT, uim_ERR_ARGUMENT, uim_ERR_ARGUMENT,
        uim_ERR_ARGUMENT, uim_ERR_ARGUMENT, uim_ERR_ARGUMENT
    };
    int i;
    memset(&ref, 0x5A, sizeof(ref));
    for (i = 0; cases[i][0]; i++) {
        uim_Result rc;
        d = ref;
        memset(&err, 0, sizeof(err));
        rc = uim_theme_data_parse(&d, cases[i][0], strlen(cases[i][0]), &err);
        CHECK(rc == expect[i]);
        CHECK(memcmp(&d, &ref, sizeof(ref)) == 0);
        CHECK(err.code == expect[i]);
        CHECK(err.line == 1u);
    }
    /* error line number + key */
    {
        const char *text = "preset=dark\nui.scale=1.0\nmetric.gap=999\n";
        d = ref;
        memset(&err, 0, sizeof(err));
        CHECK(uim_theme_data_parse(&d, text, strlen(text), &err) == uim_ERR_RANGE);
        CHECK(err.line == 3u);
        CHECK(strcmp(err.key, "metric.gap") == 0);
        CHECK(memcmp(&d, &ref, sizeof(ref)) == 0);
    }
    /* line > 255 bytes -> BUFFER */
    {
        char buf[300];
        memset(buf, 'a', 260);
        buf[260] = '=';
        buf[261] = '1';
        buf[262] = '\n';
        buf[263] = '\0';
        d = ref;
        CHECK(uim_theme_data_parse(&d, buf, strlen(buf), &err) == uim_ERR_BUFFER);
        CHECK(err.line == 1u);
    }
    /* valid '#' inside value is color, not comment */
    {
        const char *text = "  # indented comment\ncolor.text=#abcdef\n";
        d = ref;
        CHECK(uim_theme_data_parse(&d, text, strlen(text), NULL) == uim_OK);
    }
}

static void test_init_with_data(void) {
    uim_ThemeData project, user;
    uim_Theme t;
    const char *pt =
        "preset=dark\n"
        "ui.scale=2.0\n"
        "font.base_px=20\n"
        "color.surface=#010203\n"
        "metric.gap=20\n";
    const char *ut =
        "color.surface=#040506\n"
        "metric.gap=10\n"
        "font.caption_px=12\n";
    uim_Result rc;
    memset(&project, 0, sizeof(project));
    memset(&user, 0, sizeof(user));
    CHECK(uim_theme_data_parse(&project, pt, strlen(pt), NULL) == uim_OK);
    CHECK(uim_theme_data_parse(&user, ut, strlen(ut), NULL) == uim_OK);
    rc = uim_theme_init_with_data(&t, uim_THEME_LIGHT, 1.25f, 16.0f, &project, &user);
    CHECK(rc == uim_OK);
    /* preset from project (user has none) */
    CHECK(t.mode == uim_THEME_DARK);
    CHECK_NEAR(t.ui_scale, 2.0f);
    CHECK_NEAR(t.dpi_scale, 1.25f);
    /* effective = 1.25 * 2.0 = 2.5 */
    CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 20.0f * 2.5f);
    CHECK_NEAR(t.base_font_px, 20.0f);
    CHECK_NEAR(t.fonts[uim_THEME_FONT_CAPTION], 12.0f * 2.5f);
    /* user metric.gap=10 overrides project 20, scaled by effective */
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_GAP], 25.0f);
    /* user color overrides project */
    CHECK(fabsf(t.colors[uim_THEME_SURFACE].r - (4.0f / 255.0f)) < 0.003f);
    CHECK(fabsf(t.colors[uim_THEME_SURFACE].g - (5.0f / 255.0f)) < 0.003f);
    /* defaults not overridden */
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_CONTROL_HEIGHT], 32.0f * 2.5f);
    /* user preset beats project */
    {
        const char *ut2 = "preset=light\n";
        CHECK(uim_theme_data_parse(&user, ut2, strlen(ut2), NULL) == uim_OK);
        rc = uim_theme_init_with_data(&t, uim_THEME_DARK, 1.0f, 16.0f, &project, &user);
        CHECK(rc == uim_OK);
        CHECK(t.mode == uim_THEME_LIGHT);
        /* ui.scale still from project when user has none */
        CHECK_NEAR(t.ui_scale, 2.0f);
    }
    /* no data at all -> fallback mode + argument font + ui_scale 1.0 */
    rc = uim_theme_init_with_data(&t, uim_THEME_LIGHT, 1.5f, 18.0f, NULL, NULL);
    CHECK(rc == uim_OK);
    CHECK(t.mode == uim_THEME_LIGHT);
    CHECK_NEAR(t.ui_scale, 1.0f);
    CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 27.0f);
    CHECK_NEAR(t.metrics[uim_THEME_METRIC_GAP], 12.0f);
    /* parameter clamping reports RANGE */
    rc = uim_theme_init_with_data(&t, uim_THEME_DARK, 9.0f, 100.0f, NULL, NULL);
    CHECK(rc == uim_ERR_RANGE);
    CHECK_NEAR(t.dpi_scale, 4.0f);
    CHECK_NEAR(t.base_font_px, 48.0f);
    /* empty text parses to empty data (all defaults) */
    {
        uim_ThemeData empty;
        const char *et = "\n# only comments\n";
        CHECK(uim_theme_data_parse(&empty, et, strlen(et), NULL) == uim_OK);
        CHECK(!empty.has_preset && !empty.has_ui_scale && !empty.has_base_font_px);
        rc = uim_theme_init_with_data(&t, uim_THEME_DARK, 1.0f, 16.0f, &empty, NULL);
        CHECK(rc == uim_OK);
        CHECK(t.mode == uim_THEME_DARK);
        CHECK_NEAR(t.fonts[uim_THEME_FONT_BODY], 16.0f);
    }
}

int main(void) {
    test_scaled_init();
    test_parse_ok();
    test_parse_errors();
    test_init_with_data();
    printf("theme_data: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
