/* Per-owner UIM document -> Paint translator.
 *
 * This is the single translation chain for a .uireproj page: it reads the UIM
 * document tree (read-only), assembles neutral engine Paint primitives into a
 * command buffer, and hands the finalized buffer to the paint GL consumer.
 * It does not touch the legacy ZCSR_UI widget runtime; the bridge file itself
 * is untouched.
 *
 * 归属清晰的 UIM 文档 → Paint 翻译者。这是页面唯一翻译链：只读 UIM 文档树，把中立
 * Paint 原语组装进命令缓冲，再交给 paint GL 消费者；不触碰旧 ZCSR_UI 控件运行时，
 * bridge 文件本身不改。
 */
#include "uim_page_view.h"
#include "uim_text_layout.h"
#include "uim_rich_text.h"
#include "uim_nine_slice.h"

#include "zcsr/ui_paint.h"
#include "zcsr/gl_render.h"
#include "zcsr/assets.h"
#include "zcsr/ui_text_edit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define UIPAGE_RESOURCE_CAP 32u
#define UIPAGE_ASSET_PATH_CAP 192u
#define UIPAGE_DEFAULT_FONT_SIZE 14.0f
#define UIPAGE_GLYPH_CAP 256u
#define UIPAGE_GLYPH_BYTES (128u * 128u)
#define UIPAGE_SCROLL_CAP 32u
#define UIPAGE_SCROLL_KEY_CAP 96u
#define UIPAGE_CHILD_SORT_CAP 256u

typedef struct UIPageScrollEntry {
    char key[UIPAGE_SCROLL_KEY_CAP];
    float offset_x;
    float offset_y;
} UIPageScrollEntry;

/* Per-codepoint resolved metric, cached under the current font handle. */
typedef struct uim_glyph_metric {
    uint32_t codepoint;
    bool     found;
    float    advance;   /* engine advance_x in the font's reference pixel space */
} uim_glyph_metric;

/* UIR editor component ids (same numeric domain as zcsr_editor's
 * ui_editor_component_registry.h; duplicated here because this integration is
 * built by UIM and must stay independent of the editor target). */
#define UIR_C_PANEL       0x00010001u
#define UIR_C_BUTTON      0x00010002u
#define UIR_C_TOGGLE      0x00010003u
#define UIR_C_SLIDER      0x00010004u
#define UIR_C_DROPDOWN    0x00010005u
#define UIR_C_LABEL       0x00010006u
#define UIR_C_SEPARATOR   0x00010007u
#define UIR_C_IMAGE       0x00010008u
#define UIR_C_TEXT_INPUT  0x00010009u
#define UIR_C_SCROLL_VIEW 0x0001000Au
#define UIR_C_NUMERIC_FIELD 0x0001000Fu
#define UIR_C_STEPPER     0x00010010u
#define UIR_C_PROGRESS    0x00010011u
#define UIR_C_TABS        0x00010012u
#define UIR_C_SCROLLBAR   0x00010013u
#define UIR_C_BADGE       0x00010014u
#define UIR_C_RICH_TEXT   0x00010015u
#define UIR_C_NINE_SLICE  0x00010016u
#define UIR_C_DIALOG      0x00010017u
#define UIR_C_VIRTUAL_GRID 0x00010018u

/* Property ids used by the editor registry (uim_component_registry.h). */
#define UIR_PROP_TEXT       1u
#define UIR_PROP_COLOR      2u
#define UIR_PROP_BACKGROUND 3u
#define UIR_PROP_VALUE      4u
#define UIR_PROP_CHECKED    5u
#define UIR_PROP_ASSET      6u
#define UIR_PROP_FONT_SIZE  7u
#define UIR_PROP_ALIGN      8u   /* 0=START, 1=CENTER, 2=END (ZCSR_Alignment order) */
#define UIR_PROP_MIN        19u
#define UIR_PROP_MAX        20u
#define UIR_PROP_STEP       21u
#define UIR_PROP_PRECISION  22u
#define UIR_PROP_VARIANT    24u
#define UIR_PROP_BORDER     25u

typedef struct UIPageResource {
    char path[UIPAGE_ASSET_PATH_CAP];
    zcsr_paint_texture_handle handle;
    zcsr_gl_texture texture;
    uint32_t source_w;   /* source pixel size, 0 = unknown (stretch fallback) */
    uint32_t source_h;
} UIPageResource;

struct UIPageView {
    zcsr_gl_renderer* renderer;          /* borrowed, outlives the view */
    float scale;
    float dpi_scale;                     /* runtime-supplied; not hard-coded */
    char project_root[512];
    UIPageResource resources[UIPAGE_RESOURCE_CAP];
    size_t resource_count;
    zcsr_paint_retire_queue* retire;     /* delayed texture release (GPU fence) */

    /* Engine font provider (borrowed; outlives the view). */
    const zcsr_font* font;
    uint32_t font_index;
    uint32_t font_generation;
    uim_glyph_metric glyphs[UIPAGE_GLYPH_CAP];
    size_t glyph_count;
    unsigned char glyph_scratch[UIPAGE_GLYPH_BYTES];
    size_t missing_glyphs;

    /* Build cache keyed by page / viewport / DPI; invalidated by font or DPI change. */
    zcsr_paint_buffer* cached_buffer;
    zcsr_paint_target cached_target;
    uint64_t cache_key;
    bool cache_valid;
    uint32_t build_count;
    uint32_t cache_hits;

    /* Theme bound to this view (default Dark preset at create). Role colors
     * feed the translator defaults when a node has no explicit color property. */
    uim_Theme theme;

    /* Scroll offsets keyed by scroll-view node stable key. */
    UIPageScrollEntry scrolls[UIPAGE_SCROLL_CAP];
    size_t scroll_count;
};

/* -------------------------------------------------------------------------- */
/* Small property / color helpers                                              */
/* -------------------------------------------------------------------------- */

static bool is_visual_type(uint32_t type) {
    switch (type) {
        case UIR_C_PANEL: case UIR_C_BUTTON: case UIR_C_TOGGLE: case UIR_C_SLIDER:
        case UIR_C_DROPDOWN: case UIR_C_LABEL: case UIR_C_SEPARATOR: case UIR_C_IMAGE:
        case UIR_C_TEXT_INPUT: case UIR_C_SCROLL_VIEW:
        case UIR_C_NUMERIC_FIELD: case UIR_C_STEPPER:
        case UIR_C_PROGRESS: case UIR_C_TABS: case UIR_C_SCROLLBAR:
        case UIR_C_BADGE: case UIR_C_RICH_TEXT: case UIR_C_NINE_SLICE:
        case UIR_C_DIALOG: case UIR_C_VIRTUAL_GRID:
            return true;
        default:
            return false;
    }
}

static ZCSR_Color color_from_u32(int64_t packed) {
    ZCSR_Color c;
    uint32_t v = (uint32_t)packed;
    /* UIM stores colors as 0xAARRGGBB; ZCSR_Color is RGBA floats. */
    c.a = (float)((v >> 24) & 0xFFu) / 255.0f;
    c.r = (float)((v >> 16) & 0xFFu) / 255.0f;
    c.g = (float)((v >> 8) & 0xFFu) / 255.0f;
    c.b = (float)(v & 0xFFu) / 255.0f;
    return c;
}

static bool prop_string(const UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                        uim_PropertyId prop, const char** data, size_t* size) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type != uim_VALUE_STRING) return false;
    *data = v.as.string.data;
    *size = v.as.string.size;
    return v.as.string.data != NULL;
}

static bool prop_int64(const UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                       uim_PropertyId prop, int64_t* out) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type != uim_VALUE_INT64) return false;
    *out = v.as.integer;
    return true;
}

static bool prop_real(const UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                      uim_PropertyId prop, double* out) {
    uim_Value v;
    if (inst == uim_COMPONENT_INSTANCE_INVALID) return false;
    if (uim_component_instance_get_property(m, inst, prop, &v) != uim_OK) return false;
    if (v.type == uim_VALUE_FLOAT64) {
        *out = v.as.real;
        return true;
    }
    if (v.type == uim_VALUE_INT64) {
        *out = (double)v.as.integer;
        return true;
    }
    return false;
}

static bool prop_color(const UIM_ComponentManager* m, uim_ComponentInstanceId inst,
                       uim_PropertyId prop, ZCSR_Color* out) {
    int64_t packed;
    if (!prop_int64(m, inst, prop, &packed)) return false;
    *out = color_from_u32(packed);
    return true;
}

/* Pick the node's visual component. Behavior components (Rule/Health/Motion)
 * must not decide the primitive kind. */
static uint32_t node_visual_type(const UIM_ComponentManager* m, uim_NodeId node,
                                 uim_ComponentInstanceId* out_instance) {
    size_t count = 0u;
    size_t i;
    if (out_instance) *out_instance = uim_COMPONENT_INSTANCE_INVALID;
    if (uim_node_component_count(m, node, &count) == uim_OK) {
        for (i = 0u; i < count; ++i) {
            uim_ComponentInstanceInfo info;
            if (uim_node_component_get_at(m, node, i, &info) == uim_OK &&
                is_visual_type(info.type_id)) {
                if (out_instance) *out_instance = info.instance_id;
                return info.type_id;
            }
        }
    }
    return 0u;
}

static uim_NodeId page_root(UIM_ComponentManager* manager, uim_PageId page) {
    size_t count = 0u;
    size_t i;
    if (uim_page_get_node_count(manager, page, &count) != uim_OK) return uim_NODE_INVALID;
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        if (uim_page_get_node_at(manager, page, i, &info) == uim_OK &&
            (info.parent_id == uim_NODE_INVALID || info.parent_id == 0u)) {
            return info.id;
        }
    }
    return uim_NODE_INVALID;
}

/* -------------------------------------------------------------------------- */
/* Texture cache: owned by the view, referenced by handle + generation          */
/* -------------------------------------------------------------------------- */

static UIPageResource* resource_find(UIPageView* view, const char* path) {
    size_t i;
    for (i = 0u; i < view->resource_count; ++i) {
        if (strcmp(view->resources[i].path, path) == 0) return &view->resources[i];
    }
    return NULL;
}

/* Load an asset once. Failure is cached with texture=0 so a bad asset does not
 * retry every frame; the paint consumer draws a missing-resource placeholder. */
static UIPageResource* resource_ensure(UIPageView* view, zcsr_gl_renderer* renderer,
                                      const char* asset_path) {
    UIPageResource* res;
    zcsr_gl_texture texture = 0;
    int tex_w = 0;
    int tex_h = 0;
    unsigned char* encoded = NULL;
    void* arena = NULL;
    size_t encoded_cap = 0u;
    size_t arena_cap = 0u;
    FILE* file = NULL;
    long file_size = 0;
    char resolved[ZCSR_ASSET_PATH_CAP];

    if (asset_path == NULL || asset_path[0] == '\0') return NULL;
    res = resource_find(view, asset_path);
    if (res != NULL) return res;
    if (view->resource_count >= UIPAGE_RESOURCE_CAP || renderer == NULL) return NULL;

    if (zcsr_assets_resolve(asset_path, resolved, (int)sizeof(resolved)) &&
        (file = fopen(resolved, "rb")) != NULL) {
        if (fseek(file, 0, SEEK_END) == 0) file_size = ftell(file);
        fclose(file);
        file = NULL;
        if (file_size > 0) {
            encoded_cap = (size_t)file_size;
            arena_cap = encoded_cap * 16u + (4u * 1024u * 1024u);
            encoded = (unsigned char*)malloc(encoded_cap);
            arena = malloc(arena_cap);
            if (encoded && arena) {
                (void)zcsr_assets_texture_with_buffers(renderer, asset_path,
                                                       encoded, encoded_cap,
                                                       arena, arena_cap,
                                                       &texture, &tex_w, &tex_h);
            }
        }
    }
    free(encoded);
    free(arena);

    res = &view->resources[view->resource_count++];
    snprintf(res->path, sizeof(res->path), "%s", asset_path);
    res->handle.index = (uint32_t)view->resource_count;
    res->handle.generation = 1u;
    res->texture = texture;
    res->source_w = texture != 0 && tex_w > 0 ? (uint32_t)tex_w : 0u;
    res->source_h = texture != 0 && tex_h > 0 ? (uint32_t)tex_h : 0u;
    return res;
}

/* -------------------------------------------------------------------------- */
/* Document -> Paint translation                                                */
/* -------------------------------------------------------------------------- */

typedef struct {
    UIM_ComponentManager* manager;
    UIPageView* view;
    zcsr_gl_renderer* renderer;
    zcsr_paint_buffer* paint;
    float scale;
    float ox;
    float oy;
    float tx;
    float ty;
} TranslateCtx;

static ZCSR_Rect client_rect(const uim_NodeInfo* info, TranslateCtx* ctx, bool is_root) {
    ZCSR_Rect r;
    r.x = info->local_rect.x * ctx->scale + (is_root ? ctx->ox : 0.0f) + ctx->tx;
    r.y = info->local_rect.y * ctx->scale + (is_root ? ctx->oy : 0.0f) + ctx->ty;
    r.width = info->local_rect.width * ctx->scale;
    r.height = info->local_rect.height * ctx->scale;
    return r;
}

static const UIPageScrollEntry* scroll_for_key(const UIPageView* view, const char* key) {
    size_t i;
    if (!view || !key || key[0] == '\0') return NULL;
    for (i = 0u; i < view->scroll_count; ++i) {
        if (strcmp(view->scrolls[i].key, key) == 0) return &view->scrolls[i];
    }
    return NULL;
}

/* Resolve one codepoint through the engine font and cache the metric under the
 * current font handle. Missing glyphs take the documented full-em fallback and
 * are counted; the fallback is observable through uipage_view_missing_glyphs.
 * 经 engine 字体解析单个码点并按当前字体句柄入缓存；缺字形走整字宽 fallback 并计数，
 * 可经 missing_glyphs 观测，不静默猜宽度。 */
static const uim_glyph_metric* glyph_resolve(UIPageView* view, uint32_t cp, float size) {
    size_t i;
    uim_glyph_metric slot;
    zcsr_font_glyph_info info;
    bool found = false;
    float advance = 0.0f;

    for (i = 0u; i < view->glyph_count; ++i) {
        if (view->glyphs[i].codepoint == cp) return &view->glyphs[i];
    }

    if (view->font != NULL) {
        if (zcsr_font_rasterize(view->font, cp, view->glyph_scratch,
                                UIPAGE_GLYPH_BYTES, &info)) {
            found = true;
            advance = info.advance_x;
        }
    }
    if (!found) {
        /* Documented fallback: one em advance for a missing codepoint. */
        advance = size;
        ++view->missing_glyphs;
    }

    if (view->glyph_count < UIPAGE_GLYPH_CAP) {
        slot.codepoint = cp;
        slot.found = found;
        slot.advance = advance;
        view->glyphs[view->glyph_count] = slot;
        return &view->glyphs[view->glyph_count++];
    }
    /* Cache full: compute the caller-owned value without storing. */
    slot.codepoint = cp;
    slot.found = found;
    slot.advance = advance;
    view->glyphs[UIPAGE_GLYPH_CAP - 1u] = slot;
    return &view->glyphs[UIPAGE_GLYPH_CAP - 1u];
}

/* Advance callback for the layout atom: cached engine advance per codepoint. */
static float text_advance(void* user, uint32_t cp) {
    UIPageView* view = (UIPageView*)user;
    const uim_glyph_metric* g = glyph_resolve(view, cp, UIPAGE_DEFAULT_FONT_SIZE);
    return g != NULL ? g->advance : 0.0f;
}

/* Sum engine kerning between adjacent codepoints of a UTF-8 string. */
static float kerning_sum(UIPageView* view, const char* utf8, size_t bytes) {
    size_t pos = 0u;
    uint32_t prev = 0u;
    bool have_prev = false;
    float kern = 0.0f;

    if (view->font == NULL || utf8 == NULL || bytes == 0u) return 0.0f;
    while (pos < bytes) {
        uint32_t cp = 0u;
        size_t seq = 0u;
        if (!zcsr_text_utf8_codepoint(utf8, bytes, pos, &cp, &seq)) break;
        if (have_prev) {
            float k = 0.0f;
            if (zcsr_font_get_kerning(view->font, prev, cp, &k)) kern += k;
        }
        prev = cp;
        have_prev = true;
        pos += seq;
    }
    return kern;
}

static ZCSR_Alignment prop_align(const UIM_ComponentManager* m, uim_ComponentInstanceId inst) {
    int64_t v;
    if (!prop_int64(m, inst, UIR_PROP_ALIGN, &v)) return ZCSR_ALIGN_START;
    if (v == (int64_t)ZCSR_ALIGN_CENTER) return ZCSR_ALIGN_CENTER;
    if (v == (int64_t)ZCSR_ALIGN_END) return ZCSR_ALIGN_END;
    return ZCSR_ALIGN_START;
}

static void append_text(TranslateCtx* ctx, const ZCSR_Rect* rect,
                        const char* text, size_t text_bytes, ZCSR_Color color,
                        double font_size, ZCSR_Alignment align) {
    zcsr_paint_text_run run;
    UIPageView* view = ctx->view;
    float size = (float)font_size > 0.0f ? (float)font_size : UIPAGE_DEFAULT_FONT_SIZE;
    float measured_h = size;
    if (text == NULL || text_bytes == 0u) return;

    if (view->font != NULL) {
        zcsr_font_metrics_info m;
        if (zcsr_font_get_metrics(view->font, &m)) measured_h = m.line_height;
    }

    {
        uim_Result rc;
        float measured_w = 0.0f;
        rc = uim_text_measure(text, text_bytes, text_advance, view, &measured_w);
        if (rc == uim_OK) measured_w += kerning_sum(view, text, text_bytes);
        memset(&run, 0, sizeof(run));
        run.utf8 = text;
        run.byte_count = text_bytes;
        run.font_index = view->font_index;
        run.font_generation = view->font_generation;
        run.font_size = size;
        run.color = color;
        run.align = align;
        run.measured_width = measured_w;
        run.measured_height = measured_h;
    }
    run.clip = *rect;
    run.shaped = false;   /* shaping request; metrics come from the layout/font provider */
    run.line_count = 0u;
    run.line_y_offsets = NULL;
    (void)zcsr_paint_append_text(ctx->paint, rect, &run);
}

static ZCSR_Color color_from_uim(uim_Color c) {
    ZCSR_Color out;
    out.r = c.r; out.g = c.g; out.b = c.b; out.a = c.a;
    return out;
}

/* Resolve a semantic theme role from the view's bound uim_Theme. */
static ZCSR_Color theme_role_color(const UIPageView* view, uim_ThemeColor role) {
    return color_from_uim(uim_theme_color(&view->theme, role));
}

/* Append inline rich spans as consecutive left-aligned text runs. */
static void append_rich_text(TranslateCtx* ctx, const ZCSR_Rect* rect,
                             const char* source, size_t source_bytes,
                             ZCSR_Color base_color, double font_size,
                             ZCSR_Alignment align) {
    char plain[768];
    uim_TextSpan spans[UIM_RICH_MAX_SPANS];
    size_t plain_len = 0u, span_count = 0u, i;
    float total_w = 0.0f, cursor_x = rect->x;
    uim_Color base;
    if (source == NULL || source_bytes == 0u) return;
    base.r = base_color.r; base.g = base_color.g; base.b = base_color.b; base.a = base_color.a;
    if (uim_rich_parse(source, source_bytes, base, plain, sizeof(plain), &plain_len,
                       spans, UIM_RICH_MAX_SPANS, &span_count) != uim_OK)
        return;
    for (i = 0u; i < span_count; ++i) {
        size_t len = spans[i].end - spans[i].start;
        float w = 0.0f;
        if (uim_text_measure(plain + spans[i].start, len, text_advance, ctx->view, &w) == uim_OK)
            total_w += w + kerning_sum(ctx->view, plain + spans[i].start, len);
    }
    if (align == ZCSR_ALIGN_CENTER) cursor_x = rect->x + (rect->width - total_w) * 0.5f;
    else if (align == ZCSR_ALIGN_END) cursor_x = rect->x + rect->width - total_w;
    for (i = 0u; i < span_count; ++i) {
        size_t len = spans[i].end - spans[i].start;
        float w = 0.0f;
        ZCSR_Rect sub = *rect;
        (void)uim_text_measure(plain + spans[i].start, len, text_advance, ctx->view, &w);
        w += kerning_sum(ctx->view, plain + spans[i].start, len);
        if (w <= 0.0f) w = 1.0f;
        sub.x = cursor_x;
        sub.width = w;
        append_text(ctx, &sub, plain + spans[i].start, len,
                    color_from_uim(spans[i].color), font_size, ZCSR_ALIGN_START);
        cursor_x += w;
    }
}

static void translate_node(TranslateCtx* ctx, uim_NodeId node_id, bool is_root) {
    uim_NodeInfo info;
    uim_ComponentInstanceId instance = uim_COMPONENT_INSTANCE_INVALID;
    uint32_t type;
    ZCSR_Rect rect;
    /* Defaults come from the view's bound UIM theme (single theme source,
     * an authored color property on the node overrides them below. */
    ZCSR_Color bg = theme_role_color(ctx->view, uim_THEME_SURFACE);
    ZCSR_Color fg = theme_role_color(ctx->view, uim_THEME_TEXT);
    ZCSR_Color value_color = theme_role_color(ctx->view, uim_THEME_ACCENT);
    const char* text = NULL;
    size_t text_bytes = 0u;
    const char* asset = NULL;
    size_t asset_bytes = 0u;
    double value = 100.0;
    double vmin = 0.0, vmax = 100.0, vstep = 1.0;
    double vprecision = 1.0;
    int64_t variant = 0;
    int64_t border = 12;
    double font_size = UIPAGE_DEFAULT_FONT_SIZE;
    ZCSR_Alignment align = ZCSR_ALIGN_START;
    char num_buf[32];
    const char* value_text = NULL;
    size_t value_text_bytes = 0u;
    (void)asset_bytes;

    if (uim_node_get(ctx->manager, node_id, &info) != uim_OK) return;
    if (!info.visible) return;   /* invisible node and its subtree are skipped */

    type = node_visual_type(ctx->manager, node_id, &instance);
    if (type == 0u) type = UIR_C_PANEL;
    rect = client_rect(&info, ctx, is_root);

    /* Role-based defaults per visual type (before authored properties). */
    switch (type) {
        case UIR_C_BUTTON:
        case UIR_C_TOGGLE:
        case UIR_C_SLIDER:
        case UIR_C_SCROLLBAR:
        case UIR_C_NUMERIC_FIELD:
        case UIR_C_STEPPER:
        case UIR_C_DIALOG:
            bg = theme_role_color(ctx->view, uim_THEME_SURFACE_ELEVATED);
            break;
        case UIR_C_PROGRESS:
        case UIR_C_TABS:
        case UIR_C_BADGE:
            bg = theme_role_color(ctx->view, uim_THEME_SURFACE_SUNKEN);
            break;
        default:
            break;
    }

    (void)prop_color(ctx->manager, instance, UIR_PROP_BACKGROUND, &bg);
    (void)prop_color(ctx->manager, instance, UIR_PROP_COLOR, &fg);
    (void)prop_string(ctx->manager, instance, UIR_PROP_TEXT, &text, &text_bytes);
    (void)prop_string(ctx->manager, instance, UIR_PROP_ASSET, &asset, &asset_bytes);
    (void)prop_real(ctx->manager, instance, UIR_PROP_VALUE, &value);
    (void)prop_real(ctx->manager, instance, UIR_PROP_MIN, &vmin);
    (void)prop_real(ctx->manager, instance, UIR_PROP_MAX, &vmax);
    (void)prop_real(ctx->manager, instance, UIR_PROP_STEP, &vstep);
    (void)prop_real(ctx->manager, instance, UIR_PROP_PRECISION, &vprecision);
    (void)prop_int64(ctx->manager, instance, UIR_PROP_VARIANT, &variant);
    (void)prop_int64(ctx->manager, instance, UIR_PROP_BORDER, &border);
    (void)prop_real(ctx->manager, instance, UIR_PROP_FONT_SIZE, &font_size);
    align = prop_align(ctx->manager, instance);
    value_color = fg;   /* neutral accent from the control's text/color token */

    /* Clamp the numeric value to its declared [min, max] (defaults 0..100). */
    if (vmax < vmin) { double t = vmin; vmin = vmax; vmax = t; }
    if (value < vmin) value = vmin;
    if (value > vmax) value = vmax;

    switch (type) {
        case UIR_C_PANEL: {
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            break;
        }
        case UIR_C_BUTTON: {
            (void)zcsr_paint_append_rounded_rect(ctx->paint, &rect, 6.0f, bg,
                                                  ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (text != NULL) append_text(ctx, &rect, text, text_bytes, fg, font_size, align);
            break;
        }
        case UIR_C_LABEL:
        case UIR_C_TEXT_INPUT:
        case UIR_C_DROPDOWN: {
            if (text != NULL) append_text(ctx, &rect, text, text_bytes, fg, font_size, align);
            break;
        }
        case UIR_C_TOGGLE: {
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (text != NULL) append_text(ctx, &rect, text, text_bytes, fg, font_size, align);
            break;
        }
        case UIR_C_SLIDER: {
            ZCSR_Rect fill = rect;
            double range = vmax - vmin;
            double t = range > 0.0 ? (value - vmin) / range : 0.0;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (t < 0.0) t = 0.0;
            if (t > 1.0) t = 1.0;
            fill.width = rect.width * (float)t;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &fill, value_color,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            break;
        }
        case UIR_C_NUMERIC_FIELD: {
            int prec = (int)vprecision;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_stroke_rect(ctx->paint, &rect, 1.0f, fg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (text != NULL) {
                value_text = text;
                value_text_bytes = text_bytes;
            } else {
                if (prec < 0) prec = 0;
                if (prec > 6) prec = 6;
                snprintf(num_buf, sizeof(num_buf), "%.*f", prec, value);
                value_text = num_buf;
                value_text_bytes = strlen(num_buf);
            }
            append_text(ctx, &rect, value_text, value_text_bytes, fg, font_size, align);
            break;
        }
        case UIR_C_STEPPER: {
            ZCSR_Rect minus = rect;
            ZCSR_Rect plus = rect;
            ZCSR_Rect mid = rect;
            float btn_w = rect.width * 0.28f;
            int prec = (int)vprecision;
            minus.width = btn_w;
            plus.x = rect.x + rect.width - btn_w;
            plus.width = btn_w;
            mid.x = minus.x + btn_w;
            mid.width = rect.width - 2.0f * btn_w;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_stroke_rect(ctx->paint, &rect, 1.0f, fg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_fill_rect(ctx->paint, &minus, value_color,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_stroke_rect(ctx->paint, &minus, 1.0f, fg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_fill_rect(ctx->paint, &plus, value_color,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_stroke_rect(ctx->paint, &plus, 1.0f, fg,
                                               ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (text != NULL) {
                value_text = text;
                value_text_bytes = text_bytes;
            } else {
                if (prec < 0) prec = 0;
                if (prec > 6) prec = 6;
                snprintf(num_buf, sizeof(num_buf), "%.*f", prec, value);
                value_text = num_buf;
                value_text_bytes = strlen(num_buf);
            }
            append_text(ctx, &mid, value_text, value_text_bytes, fg, font_size,
                        ZCSR_ALIGN_CENTER);
            break;
        }
        case UIR_C_SEPARATOR: {
            zcsr_paint_point p0 = { rect.x, rect.y + rect.height * 0.5f };
            zcsr_paint_point p1 = { rect.x + rect.width, rect.y + rect.height * 0.5f };
            (void)zcsr_paint_append_line(ctx->paint, &p0, &p1, 1.0f, fg,
                                         ZCSR_PAINT_BLEND_SOURCE_OVER);
            break;
        }
        case UIR_C_IMAGE: {
            UIPageResource* res = NULL;
            zcsr_paint_texture_slot slot;
            ZCSR_Rect dst = rect;
            ZCSR_Rect uv = { 0.0f, 0.0f, 1.0f, 1.0f };
            if (asset != NULL) res = resource_ensure(ctx->view, ctx->renderer, asset);
            if (res == NULL) {
                /* Headless / missing texture fallback: a visible placeholder block. */
                ZCSR_Color ph = fg;
                ph.a = 0.16f;
                (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, ph,
                                                  ZCSR_PAINT_BLEND_SOURCE_OVER);
                (void)zcsr_paint_append_stroke_rect(ctx->paint, &rect, 1.0f, fg,
                                                    ZCSR_PAINT_BLEND_SOURCE_OVER);
                break;
            }
            if (res != NULL)
                uipage_view_image_fit((uint32_t)variant, (float)res->source_w,
                                      (float)res->source_h, rect, &dst, &uv);
            memset(&slot, 0, sizeof(slot));
            slot.texture = res->handle;
            slot.uv_rect = uv;
            slot.filter = ZCSR_PAINT_FILTER_LINEAR;
            slot.color_space = ZCSR_COLOR_SPACE_DISPLAY;
            slot.source_w = res->source_w;
            slot.source_h = res->source_h;
            slot.has_alpha = true;
            slot.tint = fg;
            (void)zcsr_paint_append_texture(ctx->paint, &dst, &slot);
            break;
        }
        case UIR_C_SCROLL_VIEW: {
            /* Clip the subtree to this container; restored after children below. */
            (void)zcsr_paint_append_clip_push(ctx->paint, &rect);
            break;
        }
        case UIR_C_PROGRESS: {
            double range = vmax - vmin;
            float t = range > 0.0 ? (float)((value - vmin) / range) : 0.0f;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            if (variant == 1) {
                /* Radial progress/cooldown ring using line segments. */
                float cx = rect.x + rect.width * 0.5f;
                float cy = rect.y + rect.height * 0.5f;
                float radius = fminf(rect.width, rect.height) * 0.42f;
                const int segs = 24;
                int count = (int)((float)segs * t + 0.5f);
                int k;
                for (k = 0; k < count; ++k) {
                    float a0 = -1.5707963f + (float)k * 6.2831853f / (float)segs;
                    float a1 = -1.5707963f + (float)(k + 1) * 6.2831853f / (float)segs;
                    zcsr_paint_point p0 = { cx + cosf(a0) * radius, cy + sinf(a0) * radius };
                    zcsr_paint_point p1 = { cx + cosf(a1) * radius, cy + sinf(a1) * radius };
                    (void)zcsr_paint_append_line(ctx->paint, &p0, &p1, 3.0f, value_color,
                                                 ZCSR_PAINT_BLEND_SOURCE_OVER);
                }
            } else {
                ZCSR_Rect fill = rect;
                (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                                  ZCSR_PAINT_BLEND_SOURCE_OVER);
                fill.width = rect.width * t;
                (void)zcsr_paint_append_fill_rect(ctx->paint, &fill, value_color,
                                                  ZCSR_PAINT_BLEND_SOURCE_OVER);
            }
            if (text != NULL && text_bytes > 0u)
                append_text(ctx, &rect, text, text_bytes, fg, font_size, ZCSR_ALIGN_CENTER);
            break;
        }
        case UIR_C_TABS: {
            const char* labels[16];
            size_t lens[16];
            size_t n = 0u, pos = 0u, start = 0u, i;
            int active = (int)(value + 0.5);
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (text != NULL) {
                for (pos = 0u; pos <= text_bytes && n < 16u; ++pos) {
                    if (pos == text_bytes || text[pos] == '|') {
                        labels[n] = text + start;
                        lens[n] = pos - start;
                        ++n;
                        start = pos + 1u;
                    }
                }
            }
            if (n > 0u) {
                float seg_w = rect.width / (float)n;
                if (active < 0) active = 0;
                if ((size_t)active >= n) active = (int)n - 1;
                for (i = 0u; i < n; ++i) {
                    ZCSR_Rect seg = rect;
                    ZCSR_Color seg_color = fg;
                    seg.x = rect.x + (float)i * seg_w;
                    seg.width = seg_w;
                    if ((int)i == active) {
                        ZCSR_Color hl = value_color;
                        hl.a = 0.22f;
                        (void)zcsr_paint_append_fill_rect(ctx->paint, &seg, hl,
                                                          ZCSR_PAINT_BLEND_SOURCE_OVER);
                        {
                            ZCSR_Rect line = seg;
                            line.y = rect.y + rect.height - 2.0f;
                            line.height = 2.0f;
                            (void)zcsr_paint_append_fill_rect(ctx->paint, &line, value_color,
                                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
                        }
                    }
                    if (lens[i] > 0u)
                        append_text(ctx, &seg, labels[i], lens[i], seg_color,
                                    variant == 1 ? font_size * 0.9 : font_size,
                                    ZCSR_ALIGN_CENTER);
                }
            }
            break;
        }
        case UIR_C_SCROLLBAR: {
            double range = vmax - vmin;
            float t = range > 0.0 ? (float)((value - vmin) / range) : 0.0f;
            ZCSR_Rect thumb = rect;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            if (variant == 1) {
                thumb.width = fmaxf(rect.width * 0.35f, 8.0f);
                thumb.x = rect.x + (rect.width - thumb.width) * t;
            } else {
                thumb.height = fmaxf(rect.height * 0.35f, 8.0f);
                thumb.y = rect.y + (rect.height - thumb.height) * t;
            }
            (void)zcsr_paint_append_rounded_rect(ctx->paint, &thumb, 4.0f, value_color,
                                                  ZCSR_PAINT_BLEND_SOURCE_OVER);
            break;
        }
        case UIR_C_BADGE: {
            if (text != NULL && text_bytes > 0u) {
                (void)zcsr_paint_append_rounded_rect(ctx->paint, &rect,
                                                      rect.height * 0.5f, bg,
                                                      ZCSR_PAINT_BLEND_SOURCE_OVER);
                append_text(ctx, &rect, text, text_bytes, fg, font_size, ZCSR_ALIGN_CENTER);
            } else if (value > 0.0) {
                float dot = fminf(rect.width, rect.height);
                ZCSR_Rect r = rect;
                r.x = rect.x + (rect.width - dot) * 0.5f;
                r.y = rect.y + (rect.height - dot) * 0.5f;
                r.width = dot; r.height = dot;
                (void)zcsr_paint_append_rounded_rect(ctx->paint, &r, dot * 0.5f, bg,
                                                      ZCSR_PAINT_BLEND_SOURCE_OVER);
            }
            break;
        }
        case UIR_C_RICH_TEXT: {
            if (text != NULL)
                append_rich_text(ctx, &rect, text, text_bytes, fg, font_size, align);
            break;
        }
        case UIR_C_NINE_SLICE: {
            UIPageResource* res = NULL;
            uim_NineSlice ns;
            int k;
            if (asset != NULL && asset[0] != '\0')
                res = resource_ensure(ctx->view, ctx->renderer, asset);
            if (res == NULL) {
                /* Asset-free fallback keeps the frame visible in template and
                 * headless previews: neutral panel + border. */
                (void)zcsr_paint_append_rounded_rect(ctx->paint, &rect, 8.0f, bg,
                                                      ZCSR_PAINT_BLEND_SOURCE_OVER);
                (void)zcsr_paint_append_stroke_rect(ctx->paint, &rect, 1.5f, fg,
                                                    ZCSR_PAINT_BLEND_SOURCE_OVER);
                if (text != NULL)
                    append_text(ctx, &rect, text, text_bytes, fg, font_size, ZCSR_ALIGN_CENTER);
                break;
            }
            if (border < 0) border = 0;
            {
                uim_Rect view_rect = { rect.x, rect.y, rect.width, rect.height };
                if (uim_nine_slice_build((float)res->source_w, (float)res->source_h,
                                         (float)border, (float)border, (float)border,
                                         (float)border, view_rect, &ns) != uim_OK) {
                zcsr_paint_texture_slot slot;
                memset(&slot, 0, sizeof(slot));
                slot.texture = res->handle;
                slot.uv_rect = (ZCSR_Rect){ 0.0f, 0.0f, 1.0f, 1.0f };
                slot.filter = ZCSR_PAINT_FILTER_LINEAR;
                slot.color_space = ZCSR_COLOR_SPACE_DISPLAY;
                slot.source_w = res->source_w;
                slot.source_h = res->source_h;
                slot.has_alpha = true;
                slot.tint = fg;
                (void)zcsr_paint_append_texture(ctx->paint, &rect, &slot);
                    break;
                }
            }
            for (k = 0; k < 9; ++k) {
                zcsr_paint_texture_slot slot;
                ZCSR_Rect dr = { ns.dst[k].x, ns.dst[k].y, ns.dst[k].width, ns.dst[k].height };
                ZCSR_Rect sr = { ns.src[k].x, ns.src[k].y, ns.src[k].width, ns.src[k].height };
                if (dr.width <= 0.0f || dr.height <= 0.0f ||
                    sr.width <= 0.0f || sr.height <= 0.0f) continue;
                memset(&slot, 0, sizeof(slot));
                slot.texture = res->handle;
                slot.uv_rect = (ZCSR_Rect){
                    sr.x / (float)res->source_w, sr.y / (float)res->source_h,
                    sr.width / (float)res->source_w, sr.height / (float)res->source_h
                };
                slot.filter = ZCSR_PAINT_FILTER_LINEAR;
                slot.color_space = ZCSR_COLOR_SPACE_DISPLAY;
                slot.source_w = res->source_w;
                slot.source_h = res->source_h;
                slot.has_alpha = true;
                slot.tint = fg;
                (void)zcsr_paint_append_texture(ctx->paint, &dr, &slot);
            }
            break;
        }
        case UIR_C_DIALOG: {
            ZCSR_Rect title = rect;
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_stroke_rect(ctx->paint, &rect, 1.0f, value_color,
                                                ZCSR_PAINT_BLEND_SOURCE_OVER);
            title.height = fminf(rect.height, 32.0f);
            title.x += 12.0f;
            if (text != NULL)
                append_text(ctx, &title, text, text_bytes, fg, font_size, ZCSR_ALIGN_START);
            break;
        }
        case UIR_C_VIRTUAL_GRID: {
            (void)zcsr_paint_append_fill_rect(ctx->paint, &rect, bg,
                                              ZCSR_PAINT_BLEND_SOURCE_OVER);
            (void)zcsr_paint_append_clip_push(ctx->paint, &rect);
            break;
        }
        default:
            break;
    }

    {
        /* Stable z-order traversal: ascending z_order, then child_order, then
         * document enumeration index as the final tie-breaker. */
        typedef struct UIPageChildRef {
            uim_NodeId id;
            int32_t z_order;
            uint32_t child_order;
            size_t seq;
        } UIPageChildRef;
        UIPageChildRef refs[UIPAGE_CHILD_SORT_CAP];
        size_t n = 0u, idx = 0u, k;
        uim_NodeInfo child;
        float saved_tx = ctx->tx, saved_ty = ctx->ty;
        const UIPageScrollEntry* scroll = scroll_for_key(ctx->view, info.stable_key);

        while (n < UIPAGE_CHILD_SORT_CAP &&
               uim_node_get_child(ctx->manager, node_id, idx, &child) == uim_OK) {
            refs[n].id = child.id;
            refs[n].z_order = child.z_order;
            refs[n].child_order = child.child_order;
            refs[n].seq = idx;
            ++n;
            ++idx;
        }
        for (k = 1u; k < n; ++k) {
            UIPageChildRef cur = refs[k];
            size_t j = k;
            while (j > 0u) {
                const UIPageChildRef* prev = &refs[j - 1u];
                bool greater = prev->z_order > cur.z_order ||
                               (prev->z_order == cur.z_order && prev->child_order > cur.child_order) ||
                               (prev->z_order == cur.z_order && prev->child_order == cur.child_order &&
                                prev->seq > cur.seq);
                if (!greater) break;
                refs[j] = *prev;
                --j;
            }
            refs[j] = cur;
        }
        if (scroll != NULL) {
            ctx->tx -= scroll->offset_x;
            ctx->ty -= scroll->offset_y;
        }
        for (k = 0u; k < n; ++k) translate_node(ctx, refs[k].id, false);
        ctx->tx = saved_tx;
        ctx->ty = saved_ty;
    }

    if (type == UIR_C_SCROLL_VIEW || type == UIR_C_VIRTUAL_GRID) {
        (void)zcsr_paint_append_clip_pop(ctx->paint);
    }
}

/* -------------------------------------------------------------------------- */
/* View lifecycle                                                              */
/* -------------------------------------------------------------------------- */

/* Drop the cached finalized buffer and mark the build cache stale. */
static void cache_invalidate(UIPageView* view) {
    if (view->cached_buffer != NULL) {
        zcsr_paint_buffer_destroy(view->cached_buffer);
        view->cached_buffer = NULL;
    }
    view->cache_valid = false;
}

UIPageView* uipage_view_create(void) {
    UIPageView* view = (UIPageView*)calloc(1, sizeof(*view));
    if (view == NULL) return NULL;
    view->scale = 1.0f;
    view->dpi_scale = 1.0f;
    (void)uim_theme_init(&view->theme, uim_THEME_DARK, 1.0f, 16.0f);
    view->retire = zcsr_paint_retire_create(8u);
    if (view->retire == NULL) {
        free(view);
        return NULL;
    }
    return view;
}

bool uipage_view_set_theme(UIPageView* view, const uim_Theme* theme) {
    if (view == NULL) return false;
    if (theme != NULL) {
        view->theme = *theme;
    } else {
        (void)uim_theme_init(&view->theme, uim_THEME_DARK, 1.0f, 16.0f);
    }
    cache_invalidate(view);   /* role colors are baked into the cached buffer */
    return true;
}

const uim_Theme* uipage_view_theme(const UIPageView* view) {
    return view != NULL ? &view->theme : NULL;
}

uim_Result uipage_view_set_scroll(UIPageView* view, const char* node_stable_key,
                                  float offset_x, float offset_y) {
    size_t i;
    if (view == NULL || node_stable_key == NULL || node_stable_key[0] == '\0' ||
        strlen(node_stable_key) >= UIPAGE_SCROLL_KEY_CAP ||
        !isfinite(offset_x) || !isfinite(offset_y)) {
        return uim_ERR_ARGUMENT;
    }
    for (i = 0u; i < view->scroll_count; ++i) {
        if (strcmp(view->scrolls[i].key, node_stable_key) == 0) {
            view->scrolls[i].offset_x = offset_x;
            view->scrolls[i].offset_y = offset_y;
            cache_invalidate(view);
            return uim_OK;
        }
    }
    if (view->scroll_count >= UIPAGE_SCROLL_CAP) return uim_ERR_FULL;
    snprintf(view->scrolls[view->scroll_count].key,
             sizeof(view->scrolls[view->scroll_count].key), "%s", node_stable_key);
    view->scrolls[view->scroll_count].offset_x = offset_x;
    view->scrolls[view->scroll_count].offset_y = offset_y;
    ++view->scroll_count;
    cache_invalidate(view);   /* scroll table is part of the build cache key */
    return uim_OK;
}

uim_Result uipage_view_clear_scroll(UIPageView* view) {
    if (view == NULL) return uim_ERR_ARGUMENT;
    view->scroll_count = 0u;
    cache_invalidate(view);
    return uim_OK;
}

void uipage_view_image_fit(uint32_t variant, float source_w, float source_h,
                           ZCSR_Rect target, ZCSR_Rect* out_dst, ZCSR_Rect* out_uv) {
    ZCSR_Rect dst = target;
    ZCSR_Rect uv = { 0.0f, 0.0f, 1.0f, 1.0f };
    if ((variant == 1u || variant == 2u) && source_w > 0.0f && source_h > 0.0f &&
        target.width > 0.0f && target.height > 0.0f) {
        float sx = target.width / source_w;
        float sy = target.height / source_h;
        if (variant == 1u) {
            float s = sx < sy ? sx : sy;
            dst.width = source_w * s;
            dst.height = source_h * s;
            dst.x = target.x + (target.width - dst.width) * 0.5f;
            dst.y = target.y + (target.height - dst.height) * 0.5f;
            uv = (ZCSR_Rect){ 0.0f, 0.0f, 1.0f, 1.0f };
        } else {
            float s = sx > sy ? sx : sy;
            float dw = source_w * s;
            float dh = source_h * s;
            float uw = target.width / dw;
            float uh = target.height / dh;
            uv.x = (1.0f - uw) * 0.5f;
            uv.y = (1.0f - uh) * 0.5f;
            uv.width = uw;
            uv.height = uh;
            dst = target;
        }
    }
    if (out_dst) *out_dst = dst;
    if (out_uv) *out_uv = uv;
}

bool uipage_view_set_project_root(UIPageView* view, const char* root) {
    if (view == NULL) return false;
    if (root == NULL) root = "";
    if (strlen(root) >= sizeof(view->project_root)) return false;
    snprintf(view->project_root, sizeof(view->project_root), "%s", root);
    cache_invalidate(view);
    return true;
}

bool uipage_view_set_dpi_scale(UIPageView* view, float dpi_scale) {
    if (view == NULL) return false;
    if (!isfinite(dpi_scale) || dpi_scale <= 0.0f) return false;
    view->dpi_scale = dpi_scale;
    cache_invalidate(view);   /* DPI-keyed build cache: old scaled geometry must not survive */
    return true;
}

float uipage_view_dpi_scale(const UIPageView* view) {
    return view != NULL && view->dpi_scale > 0.0f ? view->dpi_scale : 1.0f;
}

bool uipage_view_set_font(UIPageView* view, uint32_t font_index,
                          uint32_t font_generation, const zcsr_font* font) {
    if (view == NULL) return false;
    view->font = font;
    view->font_index = font_index;
    view->font_generation = font_generation;
    view->glyph_count = 0u;
    view->missing_glyphs = 0u;
    cache_invalidate(view);   /* new handle/generation rebuilds the glyph + build caches */
    return true;
}

uint32_t uipage_view_font_index(const UIPageView* view) {
    return view != NULL ? view->font_index : 0u;
}

uint32_t uipage_view_font_generation(const UIPageView* view) {
    return view != NULL ? view->font_generation : 0u;
}

size_t uipage_view_missing_glyphs(const UIPageView* view) {
    return view != NULL ? view->missing_glyphs : 0u;
}

uint32_t uipage_view_build_count(const UIPageView* view) {
    return view != NULL ? view->build_count : 0u;
}

uint32_t uipage_view_cache_hits(const UIPageView* view) {
    return view != NULL ? view->cache_hits : 0u;
}

/* Drain every retired texture whose fence has reached `completed_fence`, match
 * the retired handle to its cached resource and release the GL texture. Entries
 * above the fence stay queued. Returns the number of entries drained. */
static size_t drain_retired(UIPageView* view, uint64_t completed_fence) {
    zcsr_paint_retire_entry drained[UIPAGE_RESOURCE_CAP];
    size_t n, k, i;
    UIPageResource* res;
    if (view == NULL || view->retire == NULL) return 0u;
    n = zcsr_paint_retire_drain(view->retire, completed_fence, drained,
                                (size_t)UIPAGE_RESOURCE_CAP);
    for (k = 0u; k < n; ++k) {
        if (view->renderer == NULL) continue;
        for (i = 0u; i < view->resource_count; ++i) {
            res = &view->resources[i];
            if (zcsr_paint_texture_handle_equal(res->handle, drained[k].texture)) {
                if (res->texture != 0u)
                    zcsr_gl_texture_destroy(view->renderer, res->texture);
                res->texture = 0u;
            }
        }
    }
    return n;
}

void uipage_view_destroy(UIPageView* view) {
    size_t i;
    if (view == NULL) return;

    cache_invalidate(view);

    /* Drain any retired textures pending a fence; release through the borrowed
     * renderer while it is still alive. */
    if (view->retire != NULL) {
        drain_retired(view, (uint64_t)-1);
        zcsr_paint_retire_destroy(view->retire);
    }

    if (view->renderer != NULL) {
        for (i = 0u; i < view->resource_count; ++i) {
            if (view->resources[i].texture != 0u) {
                zcsr_gl_texture_destroy(view->renderer, view->resources[i].texture);
            }
        }
    }
    free(view);
}

size_t uipage_view_retired_count(const UIPageView* view) {
    if (view == NULL || view->retire == NULL) return 0u;
    return zcsr_paint_retire_pending(view->retire);
}

uim_Result uipage_view_drain_retired(UIPageView* view, uint64_t fence_ns) {
    if (view == NULL) return uim_ERR_ARGUMENT;
    (void)drain_retired(view, fence_ns);
    return uim_OK;
}

uim_Result uipage_view_submit_retired(UIPageView* view,
                                      zcsr_paint_texture_handle texture, uint64_t fence) {
    ZCSR_Result r;
    if (view == NULL) return uim_ERR_ARGUMENT;
    if (view->retire == NULL) return uim_ERR_STATE;
    r = zcsr_paint_retire_submit(view->retire, texture, fence, 0u);
    return r == ZCSR_OK ? uim_OK : uim_ERR_NOMEM;
}

float uipage_view_scale(const UIPageView* view) {
    return view != NULL ? view->scale : 1.0f;
}

static uint64_t build_cache_key(uim_PageId page, int w, int h, float dpi) {
    uint64_t key = (uint64_t)page;
    key ^= (uint64_t)(w & 0x7fffffff) << 32;
    key ^= (uint64_t)(h & 0x7fffffff) << 16;
    key ^= (uint64_t)(int32_t)(dpi * 1000.0f);
    return key;
}

static uint64_t document_hash_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

static uint64_t document_hash_float(uint64_t h, float f) {
    uint32_t bits = 0u;
    if (!isfinite(f)) f = 0.0f;
    memcpy(&bits, &f, sizeof(bits));
    return document_hash_mix(h, (uint64_t)bits);
}

static uint64_t document_hash_string(uint64_t h, const char* s, size_t n) {
    size_t i;
    for (i = 0u; i < n; ++i)
        h = document_hash_mix(h, (uint64_t)(unsigned char)s[i]);
    return document_hash_mix(h, (uint64_t)n);
}

/* Hash document geometry, flags and component property overrides so a cached
 * buffer is never reused after an in-place property/geometry mutation. */
static uint64_t document_hash(UIM_ComponentManager* manager, uim_PageId page) {
    uint64_t h = 1469598103934665603ULL;
    size_t count = 0u, i;
    if (uim_page_get_node_count(manager, page, &count) != uim_OK) return h;
    h = document_hash_mix(h, (uint64_t)count);
    for (i = 0u; i < count; ++i) {
        uim_NodeInfo info;
        size_t cc = 0u, k;
        if (uim_page_get_node_at(manager, page, i, &info) != uim_OK) continue;
        h = document_hash_mix(h, (uint64_t)info.id);
        h = document_hash_float(h, info.local_rect.x);
        h = document_hash_float(h, info.local_rect.y);
        h = document_hash_float(h, info.local_rect.width);
        h = document_hash_float(h, info.local_rect.height);
        h = document_hash_mix(h, (uint64_t)(info.visible ? 1u : 0u));
        h = document_hash_mix(h, (uint64_t)(info.enabled ? 1u : 0u));
        h = document_hash_mix(h, (uint64_t)(uint32_t)info.z_order);
        h = document_hash_mix(h, (uint64_t)info.child_order);
        h = document_hash_mix(h, (uint64_t)info.action_id);
        if (info.stable_key != NULL)
            h = document_hash_string(h, info.stable_key, strlen(info.stable_key));
        if (uim_node_component_count(manager, info.id, &cc) == uim_OK) {
            for (k = 0u; k < cc; ++k) {
                uim_ComponentInstanceInfo ci;
                size_t pc = 0u, p;
                if (uim_node_component_get_at(manager, info.id, k, &ci) != uim_OK) continue;
                h = document_hash_mix(h, (uint64_t)ci.type_id);
                if (uim_component_instance_property_count(manager, ci.instance_id, &pc) != uim_OK)
                    continue;
                for (p = 0u; p < pc; ++p) {
                    uim_PropertyId pid = 0u;
                    uim_Value v;
                    if (uim_component_instance_property_get_at(manager, ci.instance_id,
                                                               p, &pid, &v) != uim_OK)
                        continue;
                    h = document_hash_mix(h, (uint64_t)pid);
                    h = document_hash_mix(h, (uint64_t)v.type);
                    switch (v.type) {
                        case uim_VALUE_STRING:
                            if (v.as.string.data != NULL)
                                h = document_hash_string(h, v.as.string.data, v.as.string.size);
                            break;
                        case uim_VALUE_INT64:
                            h = document_hash_mix(h, (uint64_t)v.as.integer);
                            break;
                        case uim_VALUE_FLOAT64: {
                            double dv = v.as.real;
                            uint64_t bits = 0u;
                            memcpy(&bits, &dv, sizeof(bits));
                            h = document_hash_mix(h, bits);
                            break;
                        }
                        case uim_VALUE_BOOL:
                            h = document_hash_mix(h, (uint64_t)(v.as.boolean ? 1u : 0u));
                            break;
                        default:
                            break;
                    }
                }
            }
        }
    }
    return h;
}

bool uipage_view_build_paint(UIPageView* view, UIM_ComponentManager* manager,
                             uim_PageId page, int x, int y, int w, int h,
                             zcsr_paint_buffer** out_buffer,
                             zcsr_paint_target* out_target) {
    uim_NodeId root;
    uim_NodeInfo root_info;
    zcsr_paint_buffer* paint;
    TranslateCtx ctx;
    zcsr_paint_target target;
    float base_w = 1280.0f;
    float base_h = 800.0f;
    float scale, ox, oy;
    uint64_t key;

    if (view == NULL || manager == NULL || out_buffer == NULL || out_target == NULL ||
        page == uim_PAGE_INVALID || w <= 0 || h <= 0) {
        return false;
    }
    if (view->project_root[0] != '\0') {
        (void)zcsr_assets_set_base_dir(view->project_root);
    }

    root = page_root(manager, page);
    if (root == uim_NODE_INVALID) return false;
    if (uim_node_get(manager, root, &root_info) != uim_OK) return false;
    if (root_info.local_rect.width > 0.0f && root_info.local_rect.height > 0.0f) {
        base_w = root_info.local_rect.width;
        base_h = root_info.local_rect.height;
    }
    scale = (float)w / base_w;
    if ((float)h / base_h < scale) scale = (float)h / base_h;
    if (scale <= 0.0f) scale = 1.0f;
    ox = (float)x + ((float)w - base_w * scale) * 0.5f;
    oy = (float)y + ((float)h - base_h * scale) * 0.5f;

    target.dpi_scale = view->dpi_scale > 0.0f ? view->dpi_scale : 1.0f;
    target.target_width_px = w;
    target.target_height_px = h;
    target.root_clip.x = (float)x;
    target.root_clip.y = (float)y;
    target.root_clip.width = (float)w;
    target.root_clip.height = (float)h;

    key = build_cache_key(page, w, h, target.dpi_scale);
    key = document_hash_mix(key, document_hash(manager, page));
    for (size_t si = 0u; si < view->scroll_count; ++si) {
        key = document_hash_string(key, view->scrolls[si].key,
                                   strlen(view->scrolls[si].key));
        key = document_hash_float(key, view->scrolls[si].offset_x);
        key = document_hash_float(key, view->scrolls[si].offset_y);
    }

    /* DPI/page/viewport-keyed build cache: a matching key reuses the finalized
     * buffer; any mismatch invalidates and rebuilds. */
    if (view->cache_valid && view->cached_buffer != NULL && key == view->cache_key) {
        ++view->cache_hits;
        *out_buffer = view->cached_buffer;
        *out_target = target;
        view->scale = scale;
        return true;
    }
    cache_invalidate(view);

    paint = zcsr_paint_buffer_create(NULL);
    if (paint == NULL) return false;

    ctx.manager = manager;
    ctx.view = view;
    ctx.renderer = view->renderer;
    ctx.paint = paint;
    ctx.scale = scale;
    ctx.ox = ox;
    ctx.oy = oy;
    ctx.tx = 0.0f;
    ctx.ty = 0.0f;

    translate_node(&ctx, root, true);

    if (zcsr_paint_buffer_finalize(paint) != ZCSR_OK) {
        zcsr_paint_buffer_destroy(paint);
        return false;
    }

    view->cached_buffer = paint;
    view->cached_target = target;
    view->cache_key = key;
    view->cache_valid = true;
    ++view->build_count;

    *out_buffer = paint;
    *out_target = target;
    view->scale = scale;
    return true;
}

bool uipage_view_render(UIPageView* view, zcsr_gl_renderer* renderer,
                        UIM_ComponentManager* manager, uim_PageId page,
                        int x, int y, int w, int h) {
    zcsr_paint_buffer* paint;
    zcsr_paint_target target;
    zcsr_paint_view view_out;
    size_t i;
    zcsr_paint_gl_binding bindings[UIPAGE_RESOURCE_CAP];
    size_t binding_count = 0u;

    if (view == NULL || renderer == NULL || manager == NULL ||
        page == uim_PAGE_INVALID || w <= 0 || h <= 0) {
        return false;
    }
    view->renderer = renderer;

    if (!uipage_view_build_paint(view, manager, page, x, y, w, h, &paint, &target)) {
        return false;
    }
    if (zcsr_paint_submit(paint, &target, &view_out) != ZCSR_OK) return false;

    for (i = 0u; i < view->resource_count; ++i) {
        if (view->resources[i].texture != 0u) {
            bindings[binding_count].handle = view->resources[i].handle;
            bindings[binding_count].gl_texture = view->resources[i].texture;
            ++binding_count;
        }
    }

    (void)zcsr_paint_gl_render(renderer, &view_out, bindings, binding_count);

    zcsr_paint_release(paint, &view_out);
    return true;
}
