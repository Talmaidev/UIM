/* Contract test for UIM's built-in basic geometry preset catalog. */
#include "uim_geometry_presets.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

int main(void)
{
    static const char *const expected_keys[uim_GEOMETRY_PRESET_COUNT] = {
        "geometry.quad", "geometry.plane", "geometry.cube", "geometry.sphere",
        "geometry.cylinder", "geometry.capsule", "geometry.cone"
    };
    size_t count = 0;
    size_t i;
    uim_GeometryPresetDesc desc;

    CHECK(uim_geometry_preset_count(&count) == uim_OK);
    CHECK(count == (size_t)uim_GEOMETRY_PRESET_COUNT);
    CHECK(uim_geometry_preset_count(NULL) == uim_ERR_ARGUMENT);

    for (i = 0; i < count; ++i) {
        uim_GeometryPresetDesc found;
        uim_GeometryPresetParams params;
        CHECK(uim_geometry_preset_get_at(i, &desc) == uim_OK);
        CHECK(desc.kind == (uim_GeometryPresetKind)i);
        CHECK(desc.schema_version == uim_GEOMETRY_PRESET_SCHEMA_VERSION);
        CHECK(desc.stable_key != NULL);
        CHECK(strcmp(desc.stable_key, expected_keys[i]) == 0);
        CHECK(desc.default_radial_segments >= 1u);
        CHECK(desc.default_height_segments >= 1u);
        CHECK(uim_geometry_preset_get(desc.kind, &found) == uim_OK);
        CHECK(strcmp(found.stable_key, desc.stable_key) == 0);
        CHECK(uim_geometry_preset_find(desc.stable_key, &found) == uim_OK);
        CHECK(found.kind == desc.kind);
        CHECK(uim_geometry_preset_defaults(desc.kind, &params) == uim_OK);
        CHECK(uim_geometry_preset_validate(desc.kind, &params) == uim_OK);
    }

    /* Stable key lookup misses are not errors in the ABI sense. */
    CHECK(uim_geometry_preset_find("geometry.unknown", &desc) == uim_ERR_NOT_FOUND);
    CHECK(uim_geometry_preset_find(NULL, &desc) == uim_ERR_ARGUMENT);
    CHECK(uim_geometry_preset_get_at(count, &desc) == uim_ERR_RANGE);
    CHECK(uim_geometry_preset_get((uim_GeometryPresetKind)99, &desc) == uim_ERR_RANGE);

    /* Defaults exist before customization: cube is unit-sized, capsule taller. */
    {
        uim_GeometryPresetParams params;
        CHECK(uim_geometry_preset_defaults(uim_GEOMETRY_PRESET_CUBE, &params) == uim_OK);
        CHECK(params.size[0] == 1.0f && params.size[1] == 1.0f && params.size[2] == 1.0f);
        CHECK(uim_geometry_preset_defaults(uim_GEOMETRY_PRESET_CAPSULE, &params) == uim_OK);
        CHECK(params.size[1] == 2.0f);

        /* Customization keeps the catalog identity; only parameters change. */
        params.size[0] = 2.5f;
        params.size[1] = 4.0f;
        params.size[2] = 1.5f;
        params.radial_segments = 32u;
        params.height_segments = 12u;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_CAPSULE, &params) == uim_OK);

        params.size[0] = 0.0f;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_CAPSULE, &params) == uim_ERR_RANGE);
        params.size[0] = 2.5f;
        params.radial_segments = 0u;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_CAPSULE, &params) == uim_ERR_RANGE);
        params.radial_segments = uim_GEOMETRY_PRESET_MAX_SEGMENTS + 1u;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_CAPSULE, &params) == uim_ERR_RANGE);
    }

    /* Quad/plane require zero depth; solid presets require positive depth. */
    {
        uim_GeometryPresetParams params;
        CHECK(uim_geometry_preset_defaults(uim_GEOMETRY_PRESET_QUAD, &params) == uim_OK);
        CHECK(params.size[2] == 0.0f);
        params.size[2] = 0.5f;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_QUAD, &params) == uim_ERR_RANGE);
        CHECK(uim_geometry_preset_defaults(uim_GEOMETRY_PRESET_CUBE, &params) == uim_OK);
        params.size[2] = 0.0f;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_CUBE, &params) == uim_ERR_RANGE);
    }

    /* NaN/Inf are rejected without modifying a failed output block. */
    {
        uim_GeometryPresetParams params;
        uim_GeometryPresetParams before;
        CHECK(uim_geometry_preset_defaults(uim_GEOMETRY_PRESET_SPHERE, &params) == uim_OK);
        before = params;
        CHECK(uim_geometry_preset_defaults((uim_GeometryPresetKind)99, &params) == uim_ERR_RANGE);
        CHECK(memcmp(&before, &params, sizeof(params)) == 0);
        params.size[0] = NAN;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_SPHERE, &params) == uim_ERR_RANGE);
        params.size[0] = INFINITY;
        CHECK(uim_geometry_preset_validate(uim_GEOMETRY_PRESET_SPHERE, &params) == uim_ERR_RANGE);
    }

    if (failures == 0) printf("UIM geometry presets contract: ALL PASS (%zu presets)\n", count);
    else printf("%d failures\n", failures);
    return failures;
}