/* UIM layout document: neutral model, four-layer validation, UIRJ section
 * codec and write-time transaction. See uim_layout_document.h.
 * UIM 布局文档：中性模型、四层校验、UIRJ 节编解码与写盘事务。 */
#include "uim_layout_document.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <unistd.h>
#endif

/* ---- Diagnostic code aliases (public codes in the header) ---------------- */
#define LSYNTAX_TRUNCATED    UIM_DIAG_LSYNTAX_TRUNCATED
#define LSYNTAX_BAD_TOKEN    UIM_DIAG_LSYNTAX_BAD_TOKEN
#define LSYNTAX_BAD_NUMBER   UIM_DIAG_LSYNTAX_BAD_NUMBER
#define LSCHEMA_BAD_VERSION  UIM_DIAG_LSCHEMA_BAD_VERSION
#define LSCHEMA_MISSING_FIELD UIM_DIAG_LSCHEMA_MISSING_FIELD
#define LSCHEMA_BAD_TYPE     UIM_DIAG_LSCHEMA_BAD_TYPE
#define LSEM_DUP_NODE        UIM_DIAG_LSEM_DUP_NODE
#define LSEM_DANGLING_PARENT UIM_DIAG_LSEM_DANGLING_PARENT
#define LSEM_PARENT_CYCLE    UIM_DIAG_LSEM_PARENT_CYCLE
#define LSEM_DANGLING_PAGE   UIM_DIAG_LSEM_DANGLING_PAGE
#define LSEM_ACTION_UNREGISTERED UIM_DIAG_LSEM_ACTION_UNREGISTERED
#define LSEM_BAD_RANGE       UIM_DIAG_LSEM_BAD_RANGE
#define LSEM_BAD_STEP        UIM_DIAG_LSEM_BAD_STEP
#define LSEM_BAD_RECT        UIM_DIAG_LSEM_BAD_RECT
#define LTARGET_COMPONENT_UNSUPPORTED UIM_DIAG_LTARGET_COMPONENT_UNSUPPORTED
#define LTARGET_RESOURCE_MISSING UIM_DIAG_LTARGET_RESOURCE_MISSING

#define LAYOUT_NODE_TOKEN_COUNT 31u

/* ---- Internal helpers / 内部辅助 --------------------------------------- */

typedef struct DiagCollector {
    uim_LayoutDiag *diags;
    size_t cap;
    size_t count;
    size_t errors;
    size_t warnings;
    uim_LayoutFallback fallback;
} DiagCollector;

static void collector_init(DiagCollector *c, uim_LayoutDiag *diags, size_t cap) {
    c->diags = diags;
    c->cap = cap;
    c->count = 0u;
    c->errors = 0u;
    c->warnings = 0u;
    c->fallback = UIM_FALLBACK_NONE;
}

static int fallback_rank(uim_LayoutFallback f) {
    switch (f) {
    case UIM_FALLBACK_RESOURCE: return 1;
    case UIM_FALLBACK_FORMAT: return 2;
    case UIM_FALLBACK_FEATURE: return 3;
    case UIM_FALLBACK_CONTENT: return 4;
    default: return 0;
    }
}

static void collector_push(DiagCollector *c, uim_LayoutDiagLayer layer,
                           uim_LayoutSeverity severity, uint32_t code,
                           const char *path, const char *node_id, const char *message,
                           const char *source, bool recoverable, int32_t line,
                           uim_LayoutFallback fallback) {
    uim_LayoutDiag *slot;
    if (severity == UIM_DIAG_ERROR) ++c->errors;
    else ++c->warnings;
    if (fallback_rank(fallback) > fallback_rank(c->fallback)) c->fallback = fallback;
    if (c->count >= c->cap) return;
    slot = &c->diags[c->count++];
    slot->layer = layer;
    slot->severity = severity;
    slot->code = code;
    slot->line = line;
    slot->recoverable = recoverable;
    if (path) snprintf(slot->path, sizeof(slot->path), "%s", path);
    else slot->path[0] = '\0';
    if (node_id) snprintf(slot->node_id, sizeof(slot->node_id), "%s", node_id);
    else slot->node_id[0] = '\0';
    if (message) snprintf(slot->message, sizeof(slot->message), "%s", message);
    else slot->message[0] = '\0';
    if (source) snprintf(slot->source, sizeof(slot->source), "%s", source);
    else slot->source[0] = '\0';
}

static void collector_finish(const DiagCollector *c, size_t *out_count, uim_LayoutReport *report) {
    if (out_count) *out_count = c->count;
    if (report) {
        report->error_count = c->errors;
        report->warning_count = c->warnings;
        if (c->errors > 0u) {
            report->status = UIM_LAYOUT_FAILED;
            report->fallback = c->fallback;
        } else if (c->warnings > 0u) {
            report->status = UIM_LAYOUT_DEGRADED;
            report->fallback = c->fallback == UIM_FALLBACK_NONE ? UIM_FALLBACK_CONTENT : c->fallback;
        } else {
            report->status = UIM_LAYOUT_NORMAL;
            report->fallback = UIM_FALLBACK_NONE;
        }
    }
}

static char *xstrdup(const char *s) {
    char *out;
    size_t n;
    if (!s) s = "";
    n = strlen(s);
    out = (char *)malloc(n + 1u);
    if (!out) return NULL;
    if (n) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static void set_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static bool tokenize_line(char *line, char **tokens, size_t token_cap, size_t *out_count) {
    char *p = line;
    size_t count = 0u;
    if (!line || !tokens || !out_count) return false;
    *out_count = 0u;
    while (*p) {
        char *start;
        char *write;
        while (*p == ' ' || *p == '\t' || *p == '\r') ++p;
        if (!*p || *p == '#') break;
        if (count >= token_cap) return false;
        if (*p == '"') {
            start = p;
            write = p;
            ++p;
            while (*p && *p != '"') {
                if (*p == '\\') {
                    ++p;
                    switch (*p) {
                    case 'n': *write++ = '\n'; ++p; break;
                    case 'r': *write++ = '\r'; ++p; break;
                    case 't': *write++ = '\t'; ++p; break;
                    case '"': *write++ = '"'; ++p; break;
                    case '\\': *write++ = '\\'; ++p; break;
                    default: return false;
                    }
                } else {
                    *write++ = *p++;
                }
            }
            if (*p != '"') return false;
            ++p;
            *write = '\0';
            tokens[count++] = start;
        } else {
            start = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\r') ++p;
            if (*p) *p++ = '\0';
            tokens[count++] = start;
        }
    }
    *out_count = count;
    return true;
}

static bool parse_u64(const char *s, uint64_t *out) {
    char *end = NULL;
    unsigned long long v;
    if (!s || !s[0] || !out) return false;
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || !end || *end != '\0') return false;
    *out = (uint64_t)v;
    return true;
}

static bool parse_i64(const char *s, int64_t *out) {
    char *end = NULL;
    long long v;
    if (!s || !s[0] || !out) return false;
    errno = 0;
    v = strtoll(s, &end, 10);
    if (errno != 0 || !end || *end != '\0') return false;
    *out = (int64_t)v;
    return true;
}

static bool parse_float(const char *s, float *out) {
    char *end = NULL;
    double v;
    if (!s || !s[0] || !out) return false;
    errno = 0;
    v = strtod(s, &end);
    if (errno != 0 || !end || *end != '\0' || isnan(v) || isinf(v)) return false;
    *out = (float)v;
    return true;
}

static bool parse_double(const char *s, double *out) {
    char *end = NULL;
    if (!s || !s[0] || !out) return false;
    errno = 0;
    *out = strtod(s, &end);
    return errno == 0 && end && *end == '\0' && !isnan(*out) && !isinf(*out);
}

/* ---- Model structure / 模型结构 ---------------------------------------- */

typedef struct PassthroughList {
    char **items;
    size_t count;
    size_t cap;
} PassthroughList;

struct uim_LayoutDocument {
    char document_id[UIM_LAYOUT_ID_CAP];
    uint64_t layout_revision;
    char *page_ids[UIM_LAYOUT_MAX_PAGES];
    char page_names[UIM_LAYOUT_MAX_PAGES][UIM_LAYOUT_ID_CAP];
    size_t page_count;
    uim_LayoutDocumentNode *nodes;
    size_t node_count;
    size_t node_cap;
    uim_LayoutDocumentGuide guides[UIM_LAYOUT_MAX_GUIDES];
    size_t guide_count;
    PassthroughList body;    /* lines outside the layout section, verbatim / 节外原文 */
    PassthroughList unknown; /* unrecognized layout-section lines, verbatim / 节内未知行 */
};

static bool passthrough_push(PassthroughList *list, const char *line) {
    char *copy;
    char **grown;
    if (!line) line = "";
    copy = xstrdup(line);
    if (!copy) return false;
    if (list->count >= list->cap) {
        size_t new_cap = list->cap ? list->cap * 2u : 8u;
        grown = (char **)realloc(list->items, new_cap * sizeof(char *));
        if (!grown) { free(copy); return false; }
        list->items = grown;
        list->cap = new_cap;
    }
    list->items[list->count++] = copy;
    return true;
}

static void passthrough_free(PassthroughList *list) {
    size_t i;
    if (!list) return;
    for (i = 0u; i < list->count; ++i) free(list->items[i]);
    free(list->items);
    list->items = NULL;
    list->count = 0u;
    list->cap = 0u;
}

static void layout_node_clear(uim_LayoutDocumentNode *node) {
    size_t i;
    if (!node) return;
    memset(node, 0, sizeof(*node));
    node->constraints = (uim_LayoutConstraints){ 0 };
    for (i = 0u; i < UIM_LAYOUT_MAX_META; ++i) {
        node->meta[i].key[0] = '\0';
        node->meta[i].value[0] = '\0';
    }
}

static uim_Result copy_node(uim_LayoutDocumentNode *dst, const uim_LayoutDocumentNode *src) {
    size_t i;
    if (!dst || !src) return uim_ERR_ARGUMENT;
    layout_node_clear(dst);
    set_str(dst->node_id, sizeof(dst->node_id), src->node_id);
    set_str(dst->page_id, sizeof(dst->page_id), src->page_id);
    set_str(dst->parent_id, sizeof(dst->parent_id), src->parent_id);
    set_str(dst->component_type, sizeof(dst->component_type), src->component_type);
    set_str(dst->style_tokens, sizeof(dst->style_tokens), src->style_tokens);
    set_str(dst->action_binding, sizeof(dst->action_binding), src->action_binding);
    dst->local_rect = src->local_rect;
    dst->constraints = src->constraints;
    dst->visible = src->visible;
    dst->z_order = src->z_order;
    dst->child_order = src->child_order;
    dst->locked = src->locked;
    dst->meta_count = src->meta_count > UIM_LAYOUT_MAX_META ? UIM_LAYOUT_MAX_META : src->meta_count;
    for (i = 0u; i < dst->meta_count; ++i) {
        set_str(dst->meta[i].key, sizeof(dst->meta[i].key), src->meta[i].key);
        set_str(dst->meta[i].value, sizeof(dst->meta[i].value), src->meta[i].value);
    }
    return uim_OK;
}

/* ---- Public lifecycle / 公开生命周期 ---------------------------------- */

uim_LayoutDocument *uim_layout_document_create(void) {
    uim_LayoutDocument *doc = (uim_LayoutDocument *)calloc(1u, sizeof(*doc));
    if (!doc) return NULL;
    doc->layout_revision = 0u;
    return doc;
}

void uim_layout_document_destroy(uim_LayoutDocument *doc) {
    size_t i;
    if (!doc) return;
    for (i = 0u; i < doc->page_count; ++i) free(doc->page_ids[i]);
    free(doc->nodes);
    passthrough_free(&doc->body);
    passthrough_free(&doc->unknown);
    free(doc);
}

uint32_t uim_layout_document_schema_version(const uim_LayoutDocument *doc) {
    (void)doc;
    return UIM_LAYOUT_SCHEMA_VERSION;
}

uint64_t uim_layout_document_layout_revision(const uim_LayoutDocument *doc) {
    return doc ? doc->layout_revision : 0u;
}

uim_Result uim_layout_document_set_layout_revision(uim_LayoutDocument *doc, uint64_t revision) {
    if (!doc) return uim_ERR_ARGUMENT;
    doc->layout_revision = revision;
    return uim_OK;
}

const char *uim_layout_document_document_id(const uim_LayoutDocument *doc) {
    return doc ? doc->document_id : "";
}

uim_Result uim_layout_document_set_document_id(uim_LayoutDocument *doc, const char *document_id) {
    if (!doc) return uim_ERR_ARGUMENT;
    set_str(doc->document_id, sizeof(doc->document_id), document_id);
    return uim_OK;
}

/* ---- Pages / 页面 ------------------------------------------------------ */

size_t uim_layout_document_page_count(const uim_LayoutDocument *doc) {
    return doc ? doc->page_count : 0u;
}

uim_Result uim_layout_document_add_page_named(uim_LayoutDocument *doc, const char *page_id,
                                              const char *page_name) {
    char *copy;
    size_t i, len;
    if (!doc || !page_id || !page_id[0]) return uim_ERR_ARGUMENT;
    len = strlen(page_id);
    if (len >= UIM_LAYOUT_ID_CAP) return uim_ERR_ARGUMENT;
    if (page_name && page_name[0] && strlen(page_name) >= UIM_LAYOUT_ID_CAP)
        return uim_ERR_ARGUMENT;
    if (uim_layout_document_find_page(doc, page_id, &i) == uim_OK) {
        if (page_name && page_name[0])
            memcpy(doc->page_names[i], page_name, strlen(page_name) + 1u);
        return uim_ERR_EXISTS;
    }
    if (doc->page_count >= UIM_LAYOUT_MAX_PAGES) return uim_ERR_RANGE;
    copy = xstrdup(page_id);
    if (!copy) return uim_ERR_NOMEM;
    doc->page_ids[doc->page_count] = copy;
    memcpy(doc->page_names[doc->page_count],
           (page_name && page_name[0]) ? page_name : page_id,
           strlen((page_name && page_name[0]) ? page_name : page_id) + 1u);
    ++doc->page_count;
    return uim_OK;
}

uim_Result uim_layout_document_add_page(uim_LayoutDocument *doc, const char *page_id) {
    return uim_layout_document_add_page_named(doc, page_id, page_id);
}

uim_Result uim_layout_document_set_page_name(uim_LayoutDocument *doc, const char *page_id,
                                             const char *page_name) {
    size_t i;
    const char *src;
    if (!doc || !page_id) return uim_ERR_ARGUMENT;
    if (uim_layout_document_find_page(doc, page_id, &i) != uim_OK) return uim_ERR_NOT_FOUND;
    src = (page_name && page_name[0]) ? page_name : page_id;
    if (strlen(src) >= UIM_LAYOUT_ID_CAP) return uim_ERR_ARGUMENT;
    memcpy(doc->page_names[i], src, strlen(src) + 1u);
    return uim_OK;
}

const char *uim_layout_document_get_page_name(const uim_LayoutDocument *doc, const char *page_id) {
    size_t i;
    if (!doc || !page_id) return NULL;
    if (uim_layout_document_find_page(doc, page_id, &i) != uim_OK) return NULL;
    return doc->page_names[i][0] ? doc->page_names[i] : doc->page_ids[i];
}

uim_Result uim_layout_document_find_page(const uim_LayoutDocument *doc, const char *page_id,
                                        size_t *out_index) {
    size_t i;
    if (!doc || !page_id) return uim_ERR_ARGUMENT;
    for (i = 0u; i < doc->page_count; ++i) {
        if (strcmp(doc->page_ids[i], page_id) == 0) {
            if (out_index) *out_index = i;
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

/* ---- Nodes / 节点 ------------------------------------------------------ */

size_t uim_layout_document_node_count(const uim_LayoutDocument *doc) {
    return doc ? doc->node_count : 0u;
}

size_t uim_layout_document_guide_count(const uim_LayoutDocument *doc) {
    return doc ? doc->guide_count : 0u;
}

uim_Result uim_layout_document_get_guide(const uim_LayoutDocument *doc, size_t index,
                                         uim_LayoutDocumentGuide *out_guide) {
    if (!doc || !out_guide || index >= doc->guide_count) return uim_ERR_ARGUMENT;
    *out_guide = doc->guides[index];
    return uim_OK;
}

uim_Result uim_layout_document_set_guides(uim_LayoutDocument *doc,
                                          const uim_LayoutDocumentGuide *guides, size_t count) {
    size_t i;
    if (!doc || (!guides && count != 0u) || count > UIM_LAYOUT_MAX_GUIDES)
        return uim_ERR_ARGUMENT;
    for (i = 0u; i < count; ++i) {
        if (!isfinite(guides[i].position)) return uim_ERR_ARGUMENT;
    }
    if (count != 0u) memcpy(doc->guides, guides, count * sizeof(*guides));
    if (count < UIM_LAYOUT_MAX_GUIDES)
        memset(doc->guides + count, 0, (UIM_LAYOUT_MAX_GUIDES - count) * sizeof(*guides));
    doc->guide_count = count;
    return uim_OK;
}

uim_Result uim_layout_document_find_node(const uim_LayoutDocument *doc, const char *node_id,
                                         size_t *out_index) {
    size_t i;
    if (!doc || !node_id) return uim_ERR_ARGUMENT;
    for (i = 0u; i < doc->node_count; ++i) {
        if (strcmp(doc->nodes[i].node_id, node_id) == 0) {
            if (out_index) *out_index = i;
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_layout_document_add_node(uim_LayoutDocument *doc, const uim_LayoutDocumentNode *desc,
                                        size_t *out_index) {
    uim_LayoutDocumentNode *grown;
    if (!doc || !desc) return uim_ERR_ARGUMENT;
    if (!desc->node_id[0]) return uim_ERR_ARGUMENT;
    if (uim_layout_document_find_node(doc, desc->node_id, NULL) == uim_OK) return uim_ERR_EXISTS;
    if (doc->node_count >= UIM_LAYOUT_MAX_NODES) return uim_ERR_RANGE;
    if (doc->node_count >= doc->node_cap) {
        size_t new_cap = doc->node_cap ? doc->node_cap * 2u : 16u;
        grown = (uim_LayoutDocumentNode *)realloc(doc->nodes, new_cap * sizeof(uim_LayoutDocumentNode));
        if (!grown) return uim_ERR_NOMEM;
        doc->nodes = grown;
        doc->node_cap = new_cap;
    }
    layout_node_clear(&doc->nodes[doc->node_count]);
    if (copy_node(&doc->nodes[doc->node_count], desc) != uim_OK) return uim_ERR_ARGUMENT;
    if (out_index) *out_index = doc->node_count;
    ++doc->node_count;
    return uim_OK;
}

uim_Result uim_layout_document_update_node(uim_LayoutDocument *doc, const char *node_id,
                                           const uim_LayoutDocumentNode *desc) {
    size_t index;
    if (!doc || !node_id || !desc) return uim_ERR_ARGUMENT;
    if (uim_layout_document_find_node(doc, node_id, &index) != uim_OK) return uim_ERR_NOT_FOUND;
    return copy_node(&doc->nodes[index], desc);
}

uim_Result uim_layout_document_remove_node(uim_LayoutDocument *doc, const char *node_id) {
    size_t index;
    if (!doc || !node_id) return uim_ERR_ARGUMENT;
    if (uim_layout_document_find_node(doc, node_id, &index) != uim_OK) return uim_ERR_NOT_FOUND;
    if (index + 1u < doc->node_count) {
        memmove(&doc->nodes[index], &doc->nodes[index + 1u],
                (doc->node_count - index - 1u) * sizeof(uim_LayoutDocumentNode));
    }
    --doc->node_count;
    layout_node_clear(&doc->nodes[doc->node_count]);
    return uim_OK;
}

uim_Result uim_layout_document_get_node(const uim_LayoutDocument *doc, size_t index,
                                       uim_LayoutDocumentNode *out_node) {
    if (!doc || !out_node || index >= doc->node_count) return uim_ERR_ARGUMENT;
    return copy_node(out_node, &doc->nodes[index]);
}

size_t uim_layout_document_retained_body_count(const uim_LayoutDocument *doc) {
    return doc ? doc->body.count : 0u;
}

const char *uim_layout_document_retained_body(const uim_LayoutDocument *doc, size_t index) {
    if (!doc || index >= doc->body.count) return NULL;
    return doc->body.items[index];
}

/* ---- Validation helpers / 校验辅助 ------------------------------------- */

static const uim_LayoutDocumentNode *find_node_ptr(const uim_LayoutDocument *doc, const char *node_id) {
    size_t i;
    if (!node_id || !node_id[0]) return NULL;
    for (i = 0u; i < doc->node_count; ++i) {
        if (strcmp(doc->nodes[i].node_id, node_id) == 0) return &doc->nodes[i];
    }
    return NULL;
}

static const uim_LayoutMetaEntry *node_meta(const uim_LayoutDocumentNode *node, const char *key) {
    uint32_t i;
    if (!node || !key) return NULL;
    for (i = 0u; i < node->meta_count; ++i) {
        if (strcmp(node->meta[i].key, key) == 0) return &node->meta[i];
    }
    return NULL;
}

static bool meta_double(const uim_LayoutDocumentNode *node, const char *key, double *out) {
    const uim_LayoutMetaEntry *entry = node_meta(node, key);
    if (!entry) return false;
    return parse_double(entry->value, out);
}

/* Walk the ancestor chain from `node`; detect cycles and dangling parents.
 * 沿祖先链上溯，检测悬空父引用与父子环。 */
static void check_parent_chain(const uim_LayoutDocument *doc, const uim_LayoutDocumentNode *node,
                               DiagCollector *c) {
    const uim_LayoutDocumentNode *cursor = node;
    size_t hops = 0u;
    char path[UIM_LAYOUT_ID_CAP];
    snprintf(path, sizeof(path), "layout/node/%s", node->node_id);
    while (cursor->parent_id[0] != '\0') {
        const uim_LayoutDocumentNode *parent = find_node_ptr(doc, cursor->parent_id);
        if (!parent) {
            collector_push(c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_DANGLING_PARENT,
                           path, cursor->node_id, "parent_id does not resolve to a node",
                           "validate", true, 0, UIM_FALLBACK_CONTENT);
            return;
        }
        if (hops >= doc->node_count) {
            collector_push(c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_PARENT_CYCLE,
                           path, node->node_id, "parent chain forms a cycle",
                           "validate", false, 0, UIM_FALLBACK_CONTENT);
            return;
        }
        cursor = parent;
        ++hops;
    }
}

uim_Result uim_layout_document_validate(const uim_LayoutDocument *doc,
                                        const uim_LayoutCallbacks *callbacks,
                                        uim_LayoutDiag *diags, size_t diag_cap,
                                        size_t *out_diag_count, uim_LayoutReport *report) {
    DiagCollector c;
    size_t i, j;
    if (!doc) return uim_ERR_ARGUMENT;
    collector_init(&c, diags, diag_cap);

    if (doc->node_count > 0u && doc->document_id[0] == '\0') {
        collector_push(&c, UIM_LAYER_SCHEMA, UIM_DIAG_WARNING, LSCHEMA_MISSING_FIELD,
                       "layout", "", "document_id is empty", "validate", true, 0,
                       UIM_FALLBACK_CONTENT);
    }

    for (i = 0u; i < doc->node_count; ++i) {
        const uim_LayoutDocumentNode *node = &doc->nodes[i];
        char path[UIM_LAYOUT_ID_CAP];
        double min_v = 0.0, max_v = 0.0, step_v = 0.0;
        bool has_min, has_max, has_step;

        snprintf(path, sizeof(path), "layout/node/%s", node->node_id);

        if (!node->node_id[0]) {
            collector_push(&c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_MISSING_FIELD,
                           path, "", "node_id is empty", "validate", false, 0,
                           UIM_FALLBACK_CONTENT);
            continue;
        }
        if (!node->component_type[0]) {
            collector_push(&c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_MISSING_FIELD,
                           path, node->node_id, "component_type is empty", "validate",
                           false, 0, UIM_FALLBACK_CONTENT);
        }
        if (!node->page_id[0]) {
            collector_push(&c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_MISSING_FIELD,
                           path, node->node_id, "page_id is empty", "validate",
                           false, 0, UIM_FALLBACK_CONTENT);
        }
        /* Duplicate stable id: compare against earlier nodes only. */
        for (j = 0u; j < i; ++j) {
            if (strcmp(doc->nodes[j].node_id, node->node_id) == 0) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_DUP_NODE,
                               path, node->node_id, "duplicate stable node_id", "validate",
                               false, 0, UIM_FALLBACK_CONTENT);
                break;
            }
        }
        if (node->page_id[0] != '\0' &&
            uim_layout_document_find_page(doc, node->page_id, NULL) != uim_OK) {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_DANGLING_PAGE,
                           path, node->node_id, "page_id does not resolve to a page",
                           "validate", true, 0, UIM_FALLBACK_CONTENT);
        }
        if (node->local_rect.width < 0.0f || node->local_rect.height < 0.0f) {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_BAD_RECT,
                           path, node->node_id, "rect width/height must be non-negative",
                           "validate", true, 0, UIM_FALLBACK_CONTENT);
        }
        has_min = meta_double(node, "min", &min_v);
        has_max = meta_double(node, "max", &max_v);
        has_step = meta_double(node, "step", &step_v);
        if (has_min && has_max && min_v > max_v) {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_BAD_RANGE,
                           path, node->node_id, "meta min exceeds max", "validate",
                           true, 0, UIM_FALLBACK_CONTENT);
        }
        if (has_step && step_v <= 0.0) {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_BAD_STEP,
                           path, node->node_id, "meta step must be greater than 0",
                           "validate", true, 0, UIM_FALLBACK_CONTENT);
        }
        check_parent_chain(doc, node, &c);

        if (node->action_binding[0] != '\0' && callbacks && callbacks->action_exists) {
            if (!callbacks->action_exists(callbacks->ctx, node->action_binding)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_ACTION_UNREGISTERED,
                               path, node->node_id, "action_binding is not registered",
                               "validate", false, 0, UIM_FALLBACK_CONTENT);
            }
        }
        if (node->component_type[0] != '\0' && callbacks && callbacks->component_supported) {
            if (!callbacks->component_supported(callbacks->ctx, node->component_type)) {
                collector_push(&c, UIM_LAYER_TARGET, UIM_DIAG_ERROR, LTARGET_COMPONENT_UNSUPPORTED,
                               path, node->node_id, "component type is unsupported by target",
                               "target", true, 0, UIM_FALLBACK_FEATURE);
            }
        }
        {
            const uim_LayoutMetaEntry *res = node_meta(node, "resource_ref");
            if (res && res->value[0] != '\0' && callbacks && callbacks->resource_available) {
                if (!callbacks->resource_available(callbacks->ctx, res->value)) {
                    collector_push(&c, UIM_LAYER_TARGET, UIM_DIAG_ERROR, LTARGET_RESOURCE_MISSING,
                                   path, node->node_id, "referenced resource is unavailable",
                                   "target", true, 0, UIM_FALLBACK_RESOURCE);
                }
            }
        }
    }

    collector_finish(&c, out_diag_count, report);
    return uim_OK;
}

/* ---- Section encoding / 布局节编码 ------------------------------------- */

static void append_quoted(char *out, size_t cap, const char *value) {
    size_t at = 0u;
    const char *p = value ? value : "";
#define QPUT(ch) do { if (at + 1u < cap) out[at++] = (ch); } while (0)
    QPUT('"');
    while (*p) {
        unsigned char ch = (unsigned char)*p++;
        switch (ch) {
        case '"': if (at + 2u < cap) { out[at++] = '\\'; out[at++] = '"'; } break;
        case '\\': if (at + 2u < cap) { out[at++] = '\\'; out[at++] = '\\'; } break;
        case '\n': if (at + 2u < cap) { out[at++] = '\\'; out[at++] = 'n'; } break;
        case '\r': if (at + 2u < cap) { out[at++] = '\\'; out[at++] = 'r'; } break;
        case '\t': if (at + 2u < cap) { out[at++] = '\\'; out[at++] = 't'; } break;
        default:
            if (ch < 32u) {
                at += (size_t)snprintf(out + at, cap - at, "\\x%02x", (unsigned)ch);
            } else if (at + 1u < cap) {
                out[at++] = (char)ch;
            }
            break;
        }
    }
    QPUT('"');
    out[at] = '\0';
#undef QPUT
}

static uim_Result encode_node_line(const uim_LayoutDocumentNode *node, char *out, size_t cap) {
    char q_node[UIM_LAYOUT_ID_CAP + 2u];
    char q_page[UIM_LAYOUT_ID_CAP + 2u];
    char q_parent[UIM_LAYOUT_ID_CAP + 2u];
    char q_type[UIM_LAYOUT_TYPE_CAP + 2u];
    char q_style[UIM_LAYOUT_TOKEN_CAP + 2u];
    char q_action[UIM_LAYOUT_ID_CAP + 2u];
    char meta[UIM_LAYOUT_TOKEN_CAP];
    char q_meta[UIM_LAYOUT_TOKEN_CAP + 2u];
    uint32_t i;
    int n;
    if (!node) return uim_ERR_ARGUMENT;

    append_quoted(q_node, sizeof(q_node), node->node_id);
    append_quoted(q_page, sizeof(q_page), node->page_id);
    append_quoted(q_parent, sizeof(q_parent), node->parent_id);
    append_quoted(q_type, sizeof(q_type), node->component_type);
    append_quoted(q_style, sizeof(q_style), node->style_tokens);
    append_quoted(q_action, sizeof(q_action), node->action_binding);

    meta[0] = '\0';
    for (i = 0u; i < node->meta_count; ++i) {
        int written = snprintf(meta + strlen(meta), sizeof(meta) - strlen(meta),
                               "%s%s=%s", i == 0u ? "" : ";",
                               node->meta[i].key, node->meta[i].value);
        if (written <= 0) break;
    }
    append_quoted(q_meta, sizeof(q_meta), meta);

    char tail[16];
    tail[0] = '\0';
    if (node->locked) snprintf(tail, sizeof(tail), " locked 1");
    n = snprintf(out, cap,
        "lnode %s %s %s %s %s visible %u z %d child %u action %s "
        "rect %.9g %.9g %.9g %.9g anchors %u %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g meta %s%s\n",
        q_node, q_page, q_parent, q_type, q_style,
        node->visible ? 1u : 0u, node->z_order, node->child_order, q_action,
        node->local_rect.x, node->local_rect.y, node->local_rect.width, node->local_rect.height,
        node->constraints.enabled ? 1u : 0u,
        node->constraints.anchor_min_x, node->constraints.anchor_min_y,
        node->constraints.anchor_max_x, node->constraints.anchor_max_y,
        node->constraints.offset_left, node->constraints.offset_top,
        node->constraints.offset_right, node->constraints.offset_bottom,
        q_meta, tail);
    return (n > 0 && (size_t)n < cap) ? uim_OK : uim_ERR_BUFFER;
}

uim_Result uim_layout_document_encode_section(const uim_LayoutDocument *doc,
                                              unsigned char **out_data, size_t *out_size) {
    FILE *mem = NULL;
    char line[1024];
    size_t i;
    long written;
    unsigned char *data = NULL;
    char q_id[UIM_LAYOUT_ID_CAP + 2u];
    if (!doc || !out_data || !out_size) return uim_ERR_ARGUMENT;
    *out_data = NULL;
    *out_size = 0u;

    mem = tmpfile();
    if (!mem) return uim_ERR_NOMEM;

    fprintf(mem, "layout begin\n");
    fprintf(mem, "layout schema %u\n", (unsigned)UIM_LAYOUT_SCHEMA_VERSION);
    fprintf(mem, "layout revision %llu\n", (unsigned long long)doc->layout_revision);
    append_quoted(q_id, sizeof(q_id), doc->document_id);
    fprintf(mem, "layout document_id %s\n", q_id);
    for (i = 0u; i < doc->page_count; ++i) {
        char q[UIM_LAYOUT_ID_CAP + 2u];
        append_quoted(q, sizeof(q), doc->page_ids[i]);
        if (doc->page_names[i][0] && strcmp(doc->page_names[i], doc->page_ids[i]) != 0) {
            char q_name[UIM_LAYOUT_ID_CAP + 2u];
            append_quoted(q_name, sizeof(q_name), doc->page_names[i]);
            fprintf(mem, "layout page %s %s\n", q, q_name);
        } else {
            fprintf(mem, "layout page %s\n", q);
        }
    }
    for (i = 0u; i < doc->guide_count; ++i) {
        fprintf(mem, "layout guide %s %.9g\n",
                doc->guides[i].vertical ? "v" : "h", (double)doc->guides[i].position);
    }
    for (i = 0u; i < doc->unknown.count; ++i) {
        fprintf(mem, "%s\n", doc->unknown.items[i]);
    }
    for (i = 0u; i < doc->node_count; ++i) {
        if (encode_node_line(&doc->nodes[i], line, sizeof(line)) != uim_OK) {
            fclose(mem);
            return uim_ERR_BUFFER;
        }
        fprintf(mem, "%s", line);
    }
    fprintf(mem, "layout end\n");

    fflush(mem);
    written = ftell(mem);
    if (written < 0) { fclose(mem); return uim_ERR_STATE; }
    data = (unsigned char *)malloc((size_t)written + 1u);
    if (!data) { fclose(mem); return uim_ERR_NOMEM; }
    rewind(mem);
    if (written > 0u && fread(data, 1u, (size_t)written, mem) != (size_t)written) {
        free(data);
        fclose(mem);
        return uim_ERR_STATE;
    }
    fclose(mem);
    data[written] = '\0';
    *out_data = data;
    *out_size = (size_t)written;
    return uim_OK;
}

/* ---- Section decoding / 布局节解码 ------------------------------------ */

static bool split_meta(const char *meta, uim_LayoutDocumentNode *node) {
    char buffer[UIM_LAYOUT_TOKEN_CAP];
    const char *p = meta ? meta : "";
    char *semi;
    if (!meta) return true;
    snprintf(buffer, sizeof(buffer), "%s", p);
    p = buffer;
    while (*p && node->meta_count < UIM_LAYOUT_MAX_META) {
    size_t len;
    char entry[UIM_LAYOUT_TOKEN_CAP];
    char *eq;
    semi = strchr(p, ';');
    len = semi ? (size_t)(semi - p) : strlen(p);
    if (len >= sizeof(entry)) len = sizeof(entry) - 1u;
    memcpy(entry, p, len);
    entry[len] = '\0';
    eq = strchr(entry, '=');
    if (eq) {
        *eq = '\0';
        set_str(node->meta[node->meta_count].key,
                sizeof(node->meta[node->meta_count].key), entry);
        set_str(node->meta[node->meta_count].value,
                sizeof(node->meta[node->meta_count].value), eq + 1);
        ++node->meta_count;
    }
    if (!semi) break;
    p = semi + 1;
    }
    return true;
}

static uim_Result decode_node_line(char **tokens, size_t count, uim_LayoutDocumentNode *node,
                                   DiagCollector *c, int32_t line_no) {
    uint64_t visible = 0u, child_order = 0u, anchors_enabled = 0u, locked = 0u;
    int64_t z_order = 0;
    if (count != LAYOUT_NODE_TOKEN_COUNT && count != LAYOUT_NODE_TOKEN_COUNT + 2u) {
        collector_push(c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_TOKEN,
                       "layout/node", "", "lnode line has wrong token count", "uirj",
                       true, line_no, UIM_FALLBACK_FORMAT);
        return uim_ERR_RANGE;
    }
    layout_node_clear(node);
    set_str(node->node_id, sizeof(node->node_id), tokens[1]);
    set_str(node->page_id, sizeof(node->page_id), tokens[2]);
    set_str(node->parent_id, sizeof(node->parent_id), tokens[3]);
    set_str(node->component_type, sizeof(node->component_type), tokens[4]);
    set_str(node->style_tokens, sizeof(node->style_tokens), tokens[5]);

    if (strcmp(tokens[6], "visible") != 0 || !parse_u64(tokens[7], &visible) || visible > 1u ||
        strcmp(tokens[8], "z") != 0 || !parse_i64(tokens[9], &z_order) ||
        strcmp(tokens[10], "child") != 0 || !parse_u64(tokens[11], &child_order) ||
        strcmp(tokens[12], "action") != 0) {
        collector_push(c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_TOKEN,
                       "layout/node", node->node_id, "lnode field labels do not match",
                       "uirj", true, line_no, UIM_FALLBACK_FORMAT);
        return uim_ERR_RANGE;
    }
    set_str(node->action_binding, sizeof(node->action_binding), tokens[13]);

    if (strcmp(tokens[14], "rect") != 0 ||
        !parse_float(tokens[15], &node->local_rect.x) ||
        !parse_float(tokens[16], &node->local_rect.y) ||
        !parse_float(tokens[17], &node->local_rect.width) ||
        !parse_float(tokens[18], &node->local_rect.height) ||
        strcmp(tokens[19], "anchors") != 0 || !parse_u64(tokens[20], &anchors_enabled) ||
        anchors_enabled > 1u ||
        !parse_float(tokens[21], &node->constraints.anchor_min_x) ||
        !parse_float(tokens[22], &node->constraints.anchor_min_y) ||
        !parse_float(tokens[23], &node->constraints.anchor_max_x) ||
        !parse_float(tokens[24], &node->constraints.anchor_max_y) ||
        !parse_float(tokens[25], &node->constraints.offset_left) ||
        !parse_float(tokens[26], &node->constraints.offset_top) ||
        !parse_float(tokens[27], &node->constraints.offset_right) ||
        !parse_float(tokens[28], &node->constraints.offset_bottom) ||
        strcmp(tokens[29], "meta") != 0) {
        collector_push(c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_NUMBER,
                       "layout/node", node->node_id, "lnode geometry/anchor fields malformed",
                       "uirj", true, line_no, UIM_FALLBACK_FORMAT);
        return uim_ERR_RANGE;
    }
    if (count == LAYOUT_NODE_TOKEN_COUNT + 2u &&
        (strcmp(tokens[31], "locked") != 0 || !parse_u64(tokens[32], &locked) || locked > 1u)) {
        collector_push(c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_TOKEN,
                       "layout/node", node->node_id, "lnode locked field malformed",
                       "uirj", true, line_no, UIM_FALLBACK_FORMAT);
        return uim_ERR_RANGE;
    }
    node->constraints.enabled = anchors_enabled != 0u;
    node->visible = visible != 0u;
    node->z_order = (int32_t)z_order;
    node->child_order = (uint32_t)child_order;
    node->locked = locked != 0u;
    split_meta(tokens[30], node);
    return uim_OK;
}

static uim_Result decode_section_line(char **tokens, size_t count, uim_LayoutDocument *doc,
                                     DiagCollector *c, int32_t line_no) {
    if (count == 0u) return uim_OK;
    if (strcmp(tokens[0], "layout") == 0 && count >= 2u) {
        if (strcmp(tokens[1], "schema") == 0) {
            uint64_t version = 0u;
            if (count != 3u || !parse_u64(tokens[2], &version)) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_BAD_TYPE,
                               "layout", "", "layout schema line malformed", "uirj",
                               true, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            if (version != UIM_LAYOUT_SCHEMA_VERSION) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_BAD_VERSION,
                               "layout", "", "unsupported layout schema version", "uirj",
                               false, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            return uim_OK;
        }
        if (strcmp(tokens[1], "revision") == 0) {
            uint64_t revision = 0u;
            if (count != 3u || !parse_u64(tokens[2], &revision)) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_BAD_TYPE,
                               "layout", "", "layout revision line malformed", "uirj",
                               true, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            doc->layout_revision = revision;
            return uim_OK;
        }
        if (strcmp(tokens[1], "document_id") == 0) {
            if (count != 3u) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_BAD_TYPE,
                               "layout", "", "layout document_id line malformed", "uirj",
                               true, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            set_str(doc->document_id, sizeof(doc->document_id), tokens[2]);
            return uim_OK;
        }
        if (strcmp(tokens[1], "page") == 0) {
            uim_Result r;
            if (count != 3u && count != 4u) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_BAD_TYPE,
                               "layout", "", "layout page line malformed", "uirj",
                               true, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            r = uim_layout_document_add_page_named(doc, tokens[2],
                                                    count == 4u ? tokens[3] : tokens[2]);
            if (r == uim_ERR_EXISTS) {
                if (count == 4u)
                    (void)uim_layout_document_set_page_name(doc, tokens[2], tokens[3]);
                collector_push(c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_DUP_NODE,
                               "layout", tokens[2], "duplicate layout page", "uirj",
                               true, line_no, UIM_FALLBACK_CONTENT);
            } else if (r != uim_OK) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_MISSING_FIELD,
                               "layout", tokens[2], "layout page rejected", "uirj",
                               true, line_no, UIM_FALLBACK_CONTENT);
                return uim_ERR_RANGE;
            }
            return uim_OK;
        }
        if (strcmp(tokens[1], "guide") == 0) {
            float pos = 0.0f;
            uim_LayoutDocumentGuide guide;
            if (count != 4u ||
                (strcmp(tokens[2], "v") != 0 && strcmp(tokens[2], "h") != 0) ||
                !parse_float(tokens[3], &pos) || !isfinite(pos) ||
                doc->guide_count >= UIM_LAYOUT_MAX_GUIDES) {
                collector_push(c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_TOKEN,
                               "layout", "", "layout guide line malformed", "uirj",
                               true, line_no, UIM_FALLBACK_FORMAT);
                return uim_ERR_RANGE;
            }
            guide.vertical = strcmp(tokens[2], "v") == 0;
            guide.position = pos;
            doc->guides[doc->guide_count++] = guide;
            return uim_OK;
        }
    }
    if (strcmp(tokens[0], "lnode") == 0) {
        uim_LayoutDocumentNode node;
        layout_node_clear(&node);
        if (decode_node_line(tokens, count, &node, c, line_no) == uim_OK) {
            uim_Result r = uim_layout_document_add_node(doc, &node, NULL);
            if (r == uim_ERR_EXISTS) {
                collector_push(c, UIM_LAYER_SEMANTIC, UIM_DIAG_ERROR, LSEM_DUP_NODE,
                               "layout/node", node.node_id, "duplicate stable node_id", "uirj",
                               false, line_no, UIM_FALLBACK_CONTENT);
            } else if (r != uim_OK) {
                collector_push(c, UIM_LAYER_SCHEMA, UIM_DIAG_ERROR, LSCHEMA_MISSING_FIELD,
                               "layout/node", node.node_id, "node rejected by model", "uirj",
                               true, line_no, UIM_FALLBACK_CONTENT);
            }
        }
        return uim_OK;
    }
    return uim_ERR_NOT_FOUND; /* unknown line -> passthrough */
}

uim_Result uim_layout_document_decode_uirj_text(const unsigned char *data, size_t size,
                                                uim_LayoutDocument **out_doc,
                                                uim_LayoutDiag *diags, size_t diag_cap,
                                                size_t *out_diag_count, uim_LayoutReport *report) {
    uim_LayoutDocument *doc = NULL;
    DiagCollector c;
    char *copy = NULL;
    char *cursor;
    int32_t line_no = 0;
    bool in_section = false;
    uim_Result result = uim_OK;

    collector_init(&c, diags, diag_cap);
    if (!data || size == 0u || !out_doc) return uim_ERR_ARGUMENT;
    *out_doc = NULL;

    doc = uim_layout_document_create();
    if (!doc) {
        collector_finish(&c, out_diag_count, report);
        return uim_ERR_NOMEM;
    }

    copy = (char *)malloc(size + 1u);
    if (!copy) {
        uim_layout_document_destroy(doc);
        collector_finish(&c, out_diag_count, report);
        return uim_ERR_NOMEM;
    }
    memcpy(copy, data, size);
    copy[size] = '\0';
    cursor = copy;

    while (cursor && *cursor) {
        char *line_end = strchr(cursor, '\n');
        char *line = cursor;
        char *raw = NULL;
        char *tokens[LAYOUT_NODE_TOKEN_COUNT + 4u];
        size_t token_count = 0u;
        uim_Result line_result;
        bool passthrough;
        if (line_end) *line_end = '\0';
        cursor = line_end ? line_end + 1 : NULL;
        ++line_no;
        if (*line == '\0' || *line == '#') {
            raw = xstrdup(line);
            if (!raw) { result = uim_ERR_NOMEM; goto done; }
            if (in_section) { if (!passthrough_push(&doc->unknown, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; } }
            else { if (!passthrough_push(&doc->body, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; } }
            free(raw);
            continue;
        }
        /* Capture the verbatim line before the tokenizer rewrites its bytes.
         * 先复制原始行，避免分词改写后透传内容被截断。 */
        raw = xstrdup(line);
        if (!raw) { result = uim_ERR_NOMEM; goto done; }
        if (!tokenize_line(line, tokens, LAYOUT_NODE_TOKEN_COUNT + 4u, &token_count)) {
            collector_push(&c, UIM_LAYER_SYNTAX, UIM_DIAG_ERROR, LSYNTAX_BAD_TOKEN,
                           "layout", "", "line cannot be tokenized", "uirj", true, line_no,
                           UIM_FALLBACK_FORMAT);
            if (in_section) { if (!passthrough_push(&doc->unknown, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; } }
            else { if (!passthrough_push(&doc->body, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; } }
            free(raw);
            continue;
        }
        if (!in_section) {
            if (strcmp(tokens[0], "layout") == 0 && token_count >= 2u &&
                strcmp(tokens[1], "begin") == 0) {
                free(raw);
                in_section = true;
                continue;
            }
            if (!passthrough_push(&doc->body, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; }
            free(raw);
            continue;
        }
        if (strcmp(tokens[0], "layout") == 0 && token_count >= 2u &&
            strcmp(tokens[1], "end") == 0) {
            free(raw);
            in_section = false;
            continue;
        }
        line_result = decode_section_line(tokens, token_count, doc, &c, line_no);
        passthrough = (line_result != uim_OK);
        if (passthrough) {
            if (!passthrough_push(&doc->unknown, raw)) { free(raw); result = uim_ERR_NOMEM; goto done; }
        }
        free(raw);
    }

done:
    free(copy);
    if (result != uim_OK) {
        uim_layout_document_destroy(doc);
        collector_finish(&c, out_diag_count, report);
        return result;
    }
    collector_finish(&c, out_diag_count, report);
    *out_doc = doc;
    return uim_OK;
}

/* ---- Whole-file assembly / 整文件装配 ---------------------------------- */

static uim_Result assemble_uirj_text(const uim_LayoutDocument *doc, unsigned char **out_data,
                                     size_t *out_size) {
    unsigned char *section = NULL;
    size_t section_size = 0u;
    FILE *mem = NULL;
    size_t i;
    long written;
    unsigned char *data = NULL;
    uim_Result r;

    r = uim_layout_document_encode_section(doc, &section, &section_size);
    if (r != uim_OK) return r;

    mem = tmpfile();
    if (!mem) { free(section); return uim_ERR_NOMEM; }
    for (i = 0u; i < doc->body.count; ++i) fprintf(mem, "%s\n", doc->body.items[i]);
    if (section_size > 0u && fwrite(section, 1u, section_size, mem) != section_size) {
        free(section);
        fclose(mem);
        return uim_ERR_STATE;
    }
    free(section);
    fflush(mem);
    written = ftell(mem);
    if (written < 0) { fclose(mem); return uim_ERR_STATE; }
    data = (unsigned char *)malloc((size_t)written + 1u);
    if (!data) { fclose(mem); return uim_ERR_NOMEM; }
    rewind(mem);
    if (written > 0u && fread(data, 1u, (size_t)written, mem) != (size_t)written) {
        free(data);
        fclose(mem);
        return uim_ERR_STATE;
    }
    fclose(mem);
    data[written] = '\0';
    *out_data = data;
    *out_size = (size_t)written;
    return uim_OK;
}

/* ---- File IO transaction / 文件事务 ---------------------------------- */

static bool read_whole_file(const char *path, unsigned char **out, size_t *out_size) {
    FILE *f;
    long length;
    unsigned char *data;
    if (!path || !out || !out_size) return false;
    *out = NULL;
    *out_size = 0u;
    f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0 || (length = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    data = (unsigned char *)malloc((size_t)length + 1u);
    if (!data) { fclose(f); return false; }
    if (length > 0 && fread(data, 1u, (size_t)length, f) != (size_t)length) {
        free(data);
        fclose(f);
        return false;
    }
    fclose(f);
    data[length] = '\0';
    *out = data;
    *out_size = (size_t)length;
    return true;
}

uim_Result uim_layout_document_load_from_uirj_file(const char *path, uim_LayoutDocument **out_doc,
                                                  uim_LayoutDiag *diags, size_t diag_cap,
                                                  size_t *out_diag_count, uim_LayoutReport *report) {
    unsigned char *bytes = NULL;
    size_t size = 0u;
    uim_Result result;
    if (!path || !out_doc) return uim_ERR_ARGUMENT;
    *out_doc = NULL;
    if (!read_whole_file(path, &bytes, &size)) return uim_ERR_NOT_FOUND;
    result = uim_layout_document_decode_uirj_text(bytes, size, out_doc, diags, diag_cap,
                                                  out_diag_count, report);
    free(bytes);
    return result;
}

static bool copy_file(const char *source, const char *dest) {
#if defined(_WIN32)
    return CopyFileA(source, dest, FALSE) != 0;
#else
    FILE *in = fopen(source, "rb");
    FILE *out;
    unsigned char buffer[4096];
    size_t got;
    bool ok = true;
    if (!in) return false;
    out = fopen(dest, "wb");
    if (!out) { fclose(in); return false; }
    while ((got = fread(buffer, 1u, sizeof(buffer), in)) > 0u) {
        if (fwrite(buffer, 1u, got, out) != got) { ok = false; break; }
    }
    fclose(out);
    fclose(in);
    return ok;
#endif
}

static bool file_exists(const char *path) {
#if defined(_WIN32)
    return path && path[0] && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
#else
    return path && path[0] && access(path, F_OK) == 0;
#endif
}

uim_Result uim_layout_document_save_to_uirj_file(const uim_LayoutDocument *doc, const char *path,
                                                 const uim_LayoutCallbacks *callbacks,
                                                 uim_LayoutDiag *diags, size_t diag_cap,
                                                 size_t *out_diag_count, uim_LayoutReport *report) {
    uim_LayoutReport local_report;
    uim_LayoutDiag local_diags[16];
    uim_LayoutReport *report_ptr = report ? report : &local_report;
    uim_LayoutDiag *diag_ptr = diags ? diags : local_diags;
    size_t diag_local_cap = diags ? diag_cap : 16u;
    unsigned char *data = NULL;
    size_t data_size = 0u;
    char tmp_path[1024];
    char bak_path[1024];
    char journal_path[1024];
    FILE *f = NULL;
    bool ok = true;
    int n;

    if (!doc || !path || !path[0]) return uim_ERR_ARGUMENT;

    /* Step 1: validate. A FAILED document is never written back.
     * 第一步：校验；FAILED 文档绝不覆盖原文件。 */
    if (uim_layout_document_validate(doc, callbacks, diag_ptr, diag_local_cap,
                                      out_diag_count, report_ptr) != uim_OK) {
        return uim_ERR_STATE;
    }
    if (report_ptr->status == UIM_LAYOUT_FAILED) return uim_ERR_STATE;

    /* Step 2: serialize in memory. 第二步：内存序列化。 */
    if (assemble_uirj_text(doc, &data, &data_size) != uim_OK) return uim_ERR_STATE;

    n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) { free(data); return uim_ERR_BUFFER; }
    n = snprintf(bak_path, sizeof(bak_path), "%s.bak", path);
    if (n <= 0 || (size_t)n >= sizeof(bak_path)) { free(data); return uim_ERR_BUFFER; }
    n = snprintf(journal_path, sizeof(journal_path), "%s.journal", path);
    if (n <= 0 || (size_t)n >= sizeof(journal_path)) { free(data); return uim_ERR_BUFFER; }

    /* Step 3: write the temporary file. 第三步：写临时文件。 */
    f = fopen(tmp_path, "wb");
    if (!f) { free(data); return uim_ERR_STATE; }
    if (data_size > 0u && fwrite(data, 1u, data_size, f) != data_size) ok = false;
    if (fflush(f) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    f = NULL;
    if (!ok) { free(data); remove(tmp_path); return uim_ERR_STATE; }

    /* Step 4: backup the existing original before replacing. 第四步：备份原文件。 */
    if (file_exists(path) && !copy_file(path, bak_path)) {
        free(data);
        remove(tmp_path);
        return uim_ERR_STATE;
    }

    /* Step 5: atomic replace. 第五步：原子替换。 */
#if defined(_WIN32)
    if (!MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        free(data);
        remove(tmp_path);
        return uim_ERR_STATE;
    }
#else
    if (rename(tmp_path, path) != 0) {
        free(data);
        remove(tmp_path);
        return uim_ERR_STATE;
    }
#endif

    /* Step 6: migration journal. 第六步：迁移日志。 */
    f = fopen(journal_path, "a");
    if (f) {
        time_t now = time(NULL);
        fprintf(f, "journal schema %u revision %llu document \"%s\" epoch %lld\n",
                (unsigned)UIM_LAYOUT_SCHEMA_VERSION,
                (unsigned long long)doc->layout_revision, doc->document_id,
                (long long)now);
        fclose(f);
    }
    free(data);
    return uim_OK;
}

/* ---- Legacy settings_layout.txt migration / 旧覆盖文件迁移 -------------- */

static void migrate_add_color_meta(uim_LayoutDocument *doc, const char *node_id,
                                   double r, double g, double b) {
    size_t idx;
    uim_LayoutDocumentNode node;
    char value[UIM_LAYOUT_META_VALUE_CAP];
    static const char *keys[3] = { "legacy_color_r", "legacy_color_g", "legacy_color_b" };
    double values[3] = { r, g, b };
    int k;
    if (uim_layout_document_find_node(doc, node_id, &idx) != uim_OK) return;
    if (uim_layout_document_get_node(doc, idx, &node) != uim_OK) return;
    for (k = 0; k < 3; ++k) {
        if (node.meta_count >= UIM_LAYOUT_MAX_META) break;
        snprintf(value, sizeof(value), "%.3f", values[k]);
        set_str(node.meta[node.meta_count].key, sizeof(node.meta[node.meta_count].key), keys[k]);
        set_str(node.meta[node.meta_count].value, sizeof(node.meta[node.meta_count].value), value);
        ++node.meta_count;
    }
    (void)uim_layout_document_update_node(doc, node_id, &node);
}

uim_Result uim_layout_document_migrate_settings_layout(const char *text, size_t size,
                                                        uim_LayoutDocument *doc,
                                                        uim_LayoutDiag *diags, size_t diag_cap,
                                                        size_t *out_diag_count,
                                                        uim_LayoutReport *report) {
    DiagCollector c;
    char *copy = NULL;
    char *cursor;
    int32_t line_no = 0;
    uim_Result result = uim_OK;

    collector_init(&c, diags, diag_cap);
    if (!text || size == 0u || !doc) return uim_ERR_ARGUMENT;

    (void)uim_layout_document_add_page(doc, "settings");
    copy = (char *)malloc(size + 1u);
    if (!copy) { collector_finish(&c, out_diag_count, report); return uim_ERR_NOMEM; }
    memcpy(copy, text, size);
    copy[size] = '\0';
    cursor = copy;

    while (cursor && *cursor) {
        char *line_end = strchr(cursor, '\n');
        char *line = cursor;
        char *tokens[8u];
        size_t token_count = 0u;
        int tab = 0, item = 0, btn = 0;
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
        double cr = 0.0, cg = 0.0, cb = 0.0;
        char node_id[UIM_LAYOUT_ID_CAP];
        uim_LayoutDocumentNode node;

        if (line_end) *line_end = '\0';
        cursor = line_end ? line_end + 1 : NULL;
        ++line_no;
        if (*line == '\0' || *line == '#') continue;
        if (!tokenize_line(line, tokens, 8u, &token_count)) {
            collector_push(&c, UIM_LAYER_SYNTAX, UIM_DIAG_WARNING, LSYNTAX_BAD_TOKEN,
                           "settings_layout", "", "line cannot be tokenized; dropped",
                           "settings_layout", true, line_no, UIM_FALLBACK_FORMAT);
            continue;
        }

        layout_node_clear(&node);

        if (strcmp(tokens[0], "tab") == 0) {
            if (token_count != 6u || sscanf(tokens[1], "%d", &tab) != 1 || tab < 0 ||
                !parse_float(tokens[2], &x) || !parse_float(tokens[3], &y) ||
                !parse_float(tokens[4], &w) || !parse_float(tokens[5], &h)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_BAD_RECT,
                               "settings_layout", "", "malformed tab line; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            snprintf(node_id, sizeof(node_id), "settings.tab.%d", tab);
            set_str(node.node_id, sizeof(node.node_id), node_id);
            set_str(node.page_id, sizeof(node.page_id), "settings");
            set_str(node.component_type, sizeof(node.component_type), "tab");
            node.local_rect = (uim_Rect){ x, y, w, h };
            node.visible = true;
        } else if (strcmp(tokens[0], "item") == 0) {
            if (token_count != 7u || sscanf(tokens[1], "%d", &tab) != 1 ||
                sscanf(tokens[2], "%d", &item) != 1 || tab < 0 || item < 0 ||
                !parse_float(tokens[3], &x) || !parse_float(tokens[4], &y) ||
                !parse_float(tokens[5], &w) || !parse_float(tokens[6], &h)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_BAD_RECT,
                               "settings_layout", "", "malformed item line; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            snprintf(node_id, sizeof(node_id), "settings.item.%d.%d", tab, item);
            set_str(node.node_id, sizeof(node.node_id), node_id);
            set_str(node.page_id, sizeof(node.page_id), "settings");
            set_str(node.component_type, sizeof(node.component_type), "container");
            node.local_rect = (uim_Rect){ x, y, w, h };
            node.visible = true;
        } else if (strcmp(tokens[0], "btn") == 0) {
            if (token_count != 6u || sscanf(tokens[1], "%d", &btn) != 1 || btn < 0 || btn > 2 ||
                !parse_float(tokens[2], &x) || !parse_float(tokens[3], &y) ||
                !parse_float(tokens[4], &w) || !parse_float(tokens[5], &h)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_BAD_RECT,
                               "settings_layout", "", "malformed btn line; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            snprintf(node_id, sizeof(node_id), "settings.btn.%d", btn);
            set_str(node.node_id, sizeof(node.node_id), node_id);
            set_str(node.page_id, sizeof(node.page_id), "settings");
            set_str(node.component_type, sizeof(node.component_type), "button");
            node.local_rect = (uim_Rect){ x, y, w, h };
            node.visible = true;
        } else if (strcmp(tokens[0], "itemcolor") == 0) {
            if (token_count != 6u || sscanf(tokens[1], "%d", &tab) != 1 ||
                sscanf(tokens[2], "%d", &item) != 1 || tab < 0 || item < 0 ||
                !parse_double(tokens[3], &cr) || !parse_double(tokens[4], &cg) ||
                !parse_double(tokens[5], &cb)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSCHEMA_BAD_TYPE,
                               "settings_layout", "", "malformed itemcolor line; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            snprintf(node_id, sizeof(node_id), "settings.item.%d.%d", tab, item);
            if (uim_layout_document_find_node(doc, node_id, NULL) != uim_OK) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_DANGLING_PAGE,
                               "settings_layout", node_id, "itemcolor references unknown item; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            migrate_add_color_meta(doc, node_id, cr, cg, cb);
            continue;
        } else if (strcmp(tokens[0], "btncolor") == 0) {
            if (token_count != 5u || sscanf(tokens[1], "%d", &btn) != 1 || btn < 0 || btn > 2 ||
                !parse_double(tokens[2], &cr) || !parse_double(tokens[3], &cg) ||
                !parse_double(tokens[4], &cb)) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSCHEMA_BAD_TYPE,
                               "settings_layout", "", "malformed btncolor line; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            snprintf(node_id, sizeof(node_id), "settings.btn.%d", btn);
            if (uim_layout_document_find_node(doc, node_id, NULL) != uim_OK) {
                collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSEM_DANGLING_PAGE,
                               "settings_layout", node_id, "btncolor references unknown button; dropped",
                               "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
                continue;
            }
            migrate_add_color_meta(doc, node_id, cr, cg, cb);
            continue;
        } else {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSCHEMA_BAD_TYPE,
                           "settings_layout", "", "unknown settings_layout line kind; dropped",
                           "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
            continue;
        }

        if (uim_layout_document_find_node(doc, node_id, NULL) == uim_OK) {
            (void)uim_layout_document_update_node(doc, node_id, &node);
        } else if (uim_layout_document_add_node(doc, &node, NULL) != uim_OK) {
            collector_push(&c, UIM_LAYER_SEMANTIC, UIM_DIAG_WARNING, LSCHEMA_MISSING_FIELD,
                           "settings_layout", node_id, "node rejected; dropped",
                           "settings_layout", true, line_no, UIM_FALLBACK_CONTENT);
        }
    }

done:
    free(copy);
    collector_finish(&c, out_diag_count, report);
    return result;
}
