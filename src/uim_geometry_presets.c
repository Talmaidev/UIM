/* uim_geometry_presets.c - built-in basic geometry presets.
 *
 * Pure value catalog: no allocation, no globals, no renderer. Consumers map
 * validated parameters to their own mesh format.
 *
 * 内置基础几何 preset。纯值目录：不分配内存、无全局状态、不依赖 renderer；消费方
 * 将已校验参数映射到自己的 mesh 格式。 */
#include "uim_geometry_presets.h"

#include <stddef.h>
#include <string.h>

static const uim_GeometryPresetDesc g_geometry_presets[uim_GEOMETRY_PRESET_COUNT] = {
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_QUAD,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.quad", "geometry.quad",
        { 1.0f, 1.0f, 0.0f }, 1u, 1u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_PLANE,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.plane", "geometry.plane",
        { 1.0f, 1.0f, 0.0f }, 1u, 1u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_CUBE,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.cube", "geometry.cube",
        { 1.0f, 1.0f, 1.0f }, 1u, 1u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_SPHERE,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.sphere", "geometry.sphere",
        { 1.0f, 1.0f, 1.0f }, 16u, 8u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_CYLINDER,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.cylinder", "geometry.cylinder",
        { 1.0f, 1.0f, 1.0f }, 16u, 1u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_CAPSULE,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.capsule", "geometry.capsule",
        { 1.0f, 2.0f, 1.0f }, 16u, 8u
    },
    {
        sizeof(uim_GeometryPresetDesc), uim_GEOMETRY_PRESET_CONE,
        uim_GEOMETRY_PRESET_SCHEMA_VERSION, "geometry.cone", "geometry.cone",
        { 1.0f, 1.0f, 1.0f }, 16u, 1u
    }
};

static bool kind_valid(uim_GeometryPresetKind kind)
{
    return (uint32_t)kind < (uint32_t)uim_GEOMETRY_PRESET_COUNT;
}

static bool value_in_range(float value)
{
    return value == value && value > 0.0f && value <= uim_GEOMETRY_PRESET_MAX_SIZE;
}

uim_Result uim_geometry_preset_count(size_t *out_count)
{
    if (out_count == NULL) return uim_ERR_ARGUMENT;
    *out_count = (size_t)uim_GEOMETRY_PRESET_COUNT;
    return uim_OK;
}

uim_Result uim_geometry_preset_get(uim_GeometryPresetKind kind,
                                   uim_GeometryPresetDesc *out_desc)
{
    if (out_desc == NULL) return uim_ERR_ARGUMENT;
    if (!kind_valid(kind)) return uim_ERR_RANGE;
    *out_desc = g_geometry_presets[(size_t)kind];
    return uim_OK;
}

uim_Result uim_geometry_preset_get_at(size_t index,
                                      uim_GeometryPresetDesc *out_desc)
{
    if (out_desc == NULL) return uim_ERR_ARGUMENT;
    if (index >= (size_t)uim_GEOMETRY_PRESET_COUNT) return uim_ERR_RANGE;
    *out_desc = g_geometry_presets[index];
    return uim_OK;
}

uim_Result uim_geometry_preset_find(const char *stable_key,
                                    uim_GeometryPresetDesc *out_desc)
{
    size_t i;
    if (stable_key == NULL || out_desc == NULL) return uim_ERR_ARGUMENT;
    for (i = 0; i < (size_t)uim_GEOMETRY_PRESET_COUNT; ++i) {
        if (strcmp(stable_key, g_geometry_presets[i].stable_key) == 0) {
            *out_desc = g_geometry_presets[i];
            return uim_OK;
        }
    }
    return uim_ERR_NOT_FOUND;
}

uim_Result uim_geometry_preset_defaults(uim_GeometryPresetKind kind,
                                        uim_GeometryPresetParams *out_params)
{
    const uim_GeometryPresetDesc *desc;
    if (out_params == NULL) return uim_ERR_ARGUMENT;
    if (!kind_valid(kind)) return uim_ERR_RANGE;
    desc = &g_geometry_presets[(size_t)kind];
    out_params->size[0] = desc->default_size[0];
    out_params->size[1] = desc->default_size[1];
    out_params->size[2] = desc->default_size[2];
    out_params->radial_segments = desc->default_radial_segments;
    out_params->height_segments = desc->default_height_segments;
    return uim_OK;
}

uim_Result uim_geometry_preset_validate(uim_GeometryPresetKind kind,
                                        const uim_GeometryPresetParams *params)
{
    const uim_GeometryPresetDesc *desc;
    if (params == NULL) return uim_ERR_ARGUMENT;
    if (!kind_valid(kind)) return uim_ERR_RANGE;
    desc = &g_geometry_presets[(size_t)kind];
    if (!value_in_range(params->size[0]) || !value_in_range(params->size[1])) {
        return uim_ERR_RANGE;
    }
    if (desc->default_size[2] == 0.0f) {
        if (params->size[2] != 0.0f) return uim_ERR_RANGE;
    } else if (!value_in_range(params->size[2])) {
        return uim_ERR_RANGE;
    }
    if (params->radial_segments == 0u ||
        params->radial_segments > uim_GEOMETRY_PRESET_MAX_SEGMENTS) {
        return uim_ERR_RANGE;
    }
    if (params->height_segments == 0u ||
        params->height_segments > uim_GEOMETRY_PRESET_MAX_SEGMENTS) {
        return uim_ERR_RANGE;
    }
    return uim_OK;
}