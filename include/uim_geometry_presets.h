#ifndef UIM_GEOMETRY_PRESETS_H
#define UIM_GEOMETRY_PRESETS_H
/* Basic geometry presets owned by UIM Component Manager.
 *
 * This catalog is renderer-independent value data: it defines stable shape
 * identity, normalized default dimensions, tessellation defaults and
 * validation for customized parameters. A consumer (runtime, engine or tool
 * layer) maps a validated preset to vertices/indices; UIM never calls a
 * graphics API and never owns a GPU resource.
 *
 * Defaults are intentionally usable as-is. Customization is parameter
 * override on top of the built-in preset, not a replacement for the catalog.
 */
#include "uim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define uim_GEOMETRY_PRESET_SCHEMA_VERSION 1u
#define uim_GEOMETRY_PRESET_MAX_SIZE       100000.0f
#define uim_GEOMETRY_PRESET_MAX_SEGMENTS   256u

typedef enum uim_GeometryPresetKind {
    uim_GEOMETRY_PRESET_QUAD = 0u,
    uim_GEOMETRY_PRESET_PLANE,
    uim_GEOMETRY_PRESET_CUBE,
    uim_GEOMETRY_PRESET_SPHERE,
    uim_GEOMETRY_PRESET_CYLINDER,
    uim_GEOMETRY_PRESET_CAPSULE,
    uim_GEOMETRY_PRESET_CONE,
    uim_GEOMETRY_PRESET_COUNT
} uim_GeometryPresetKind;

typedef struct uim_GeometryPresetDesc {
    uint32_t struct_size;
    uim_GeometryPresetKind kind;
    uint32_t schema_version;
    const char *stable_key;
    const char *display_name_key;
    float default_size[3]; /* width, height, depth / diameter, height, diameter */
    uint32_t default_radial_segments;
    uint32_t default_height_segments;
} uim_GeometryPresetDesc;

typedef struct uim_GeometryPresetParams {
    float size[3]; /* width, height, depth; zero depth is valid only for QUAD/PLANE */
    uint32_t radial_segments;
    uint32_t height_segments;
} uim_GeometryPresetParams;

/* Enumerate the built-in catalog. The returned descriptors are borrowed from
 * static storage and remain valid for the process lifetime. */
uim_Result uim_geometry_preset_count(size_t *out_count);
uim_Result uim_geometry_preset_get(uim_GeometryPresetKind kind,
                                   uim_GeometryPresetDesc *out_desc);
uim_Result uim_geometry_preset_get_at(size_t index,
                                      uim_GeometryPresetDesc *out_desc);
uim_Result uim_geometry_preset_find(const char *stable_key,
                                    uim_GeometryPresetDesc *out_desc);

/* Copy the preset's default parameters, or validate a caller-customized
 * parameter block. Both leave out_params / the inputs untouched on failure. */
uim_Result uim_geometry_preset_defaults(uim_GeometryPresetKind kind,
                                        uim_GeometryPresetParams *out_params);
uim_Result uim_geometry_preset_validate(uim_GeometryPresetKind kind,
                                        const uim_GeometryPresetParams *params);

#ifdef __cplusplus
}
#endif
#endif /* UIM_GEOMETRY_PRESETS_H */