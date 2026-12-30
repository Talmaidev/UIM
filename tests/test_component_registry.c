/* Contract test for the 14 builtin UIM component descriptors. The registry is
 * the single owner of component identity/schema in the editor stack; this test
 * fails if a builtin is lost, duplicated, or registered without a usable
 * property surface. */
#include "uim_component_registry.h"
#include "uim_component_manager.h"
#include "uim_input_scale.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

int main(void) {
    static const uim_ComponentTypeId expected[] = {
        uim_COMPONENT_PANEL, uim_COMPONENT_BUTTON, uim_COMPONENT_TOGGLE,
        uim_COMPONENT_SLIDER, uim_COMPONENT_DROPDOWN, uim_COMPONENT_LABEL,
        uim_COMPONENT_SEPARATOR, uim_COMPONENT_IMAGE, uim_COMPONENT_TEXT_INPUT,
        uim_COMPONENT_SCROLL_VIEW, uim_COMPONENT_MOTION, uim_COMPONENT_HEALTH,
        uim_COMPONENT_RULE, uim_COMPONENT_GAME_DPI,
        uim_COMPONENT_NUMERIC_FIELD, uim_COMPONENT_STEPPER,
        uim_COMPONENT_PROGRESS, uim_COMPONENT_TABS, uim_COMPONENT_SCROLLBAR,
        uim_COMPONENT_BADGE, uim_COMPONENT_RICH_TEXT, uim_COMPONENT_NINE_SLICE,
        uim_COMPONENT_DIALOG, uim_COMPONENT_VIRTUAL_GRID
    };
    const size_t expected_count = sizeof(expected) / sizeof(expected[0]);
    uim_ComponentRegistryConfig config;
    uim_ComponentRegistry *registry = NULL;
    size_t i;

    memset(&config, 0, sizeof(config));
    config.initial_type_capacity = 16u;
    CHECK(uim_component_registry_create(&config, &registry) == uim_OK);
    CHECK(registry != NULL);

    CHECK(uim_component_registry_register_builtins(registry) == uim_OK);
    CHECK(uim_component_registry_count(registry) == expected_count);
    /* Idempotent: a second registration must not duplicate or corrupt types. */
    CHECK(uim_component_registry_register_builtins(registry) == uim_OK);
    CHECK(uim_component_registry_count(registry) == expected_count);

    for (i = 0; i < expected_count; ++i) {
        uim_ComponentTypeDesc desc;
        const uim_ComponentTypeDesc *builtin = uim_component_registry_builtin_desc(expected[i]);
        uim_ComponentTypeId resolved = 0;
        CHECK(builtin != NULL);
        CHECK(uim_component_registry_get(registry, expected[i], &desc) == uim_OK);
        CHECK(desc.type_id == expected[i]);
        CHECK(desc.schema_version == 1u);
        CHECK(desc.stable_key != NULL && strncmp(desc.stable_key, "builtin.", 8u) == 0);
        CHECK(desc.property_count > 0u);
        CHECK(desc.properties != NULL);
        CHECK(uim_component_registry_find(registry, desc.stable_key, &resolved) == uim_OK);
        CHECK(resolved == expected[i]);
    }

    /* The three behavior components are the Unity-equivalent "script-like"
     * builtins; each must expose at least one editable property. */
    {
        uim_ComponentTypeDesc desc;
        CHECK(uim_component_registry_get(registry, uim_COMPONENT_MOTION, &desc) == uim_OK);
        CHECK(desc.property_count >= 2u); /* VX/VY */
        CHECK(uim_component_registry_get(registry, uim_COMPONENT_HEALTH, &desc) == uim_OK);
        CHECK(desc.property_count >= 1u); /* HP */
        CHECK(uim_component_registry_get(registry, uim_COMPONENT_RULE, &desc) == uim_OK);
        CHECK(desc.property_count >= 3u); /* TRIGGER/SELECTOR/EFFECT */
        CHECK(uim_component_registry_get(registry, uim_COMPONENT_GAME_DPI, &desc) == uim_OK);
        CHECK(desc.property_count == 1u); /* multiplier only */
        CHECK(desc.properties[0].property_id == uim_PROPERTY_MULTIPLIER);
        CHECK(fabs(desc.properties[0].numeric_min - uim_INPUT_SCALE_SENSITIVITY_MIN) < 1e-6);
        CHECK(fabs(desc.properties[0].numeric_max - uim_INPUT_SCALE_SENSITIVITY_MAX) < 1e-6);
    }

    /* Numeric field / stepper: attach to a real node, read defaults, write the
     * editable numeric/string surface through the registry-validated setter, and
     * reject inconsistent range / step / out-of-range values. */
    {
        UIM_ComponentManagerConfig mcfg;
        UIM_ComponentManager *manager = NULL;
        uim_PageId page = uim_PAGE_INVALID;
        uim_NodeId node = uim_NODE_INVALID;
        uim_NodeDesc desc;
        uim_ComponentInstanceId inst = uim_COMPONENT_INSTANCE_INVALID;
        uim_ComponentInstanceId inst2 = uim_COMPONENT_INSTANCE_INVALID;
        uim_Value got;
        uim_Result rc;

        memset(&mcfg, 0, sizeof(mcfg));
        CHECK(uim_component_manager_create(&mcfg, &manager) == uim_OK);
        CHECK(uim_page_create(manager, "reg", &page) == uim_OK);
        memset(&desc, 0, sizeof(desc));
        desc.stable_key = "num";
        desc.page_id = page;
        CHECK(uim_node_create(manager, &desc, &node) == uim_OK);

        rc = uim_component_instance_attach_registered(manager, registry, node,
                                                    uim_COMPONENT_NUMERIC_FIELD, &inst);
        CHECK(rc == uim_OK);
        CHECK(inst != uim_COMPONENT_INSTANCE_INVALID);

        /* Defaults from the descriptor are materialized on attach. */
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_VALUE, &got) == uim_OK);
        CHECK(got.type == uim_VALUE_FLOAT64 && got.as.real == 0.0);
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_MIN, &got) == uim_OK);
        CHECK(got.as.real == 0.0);
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_MAX, &got) == uim_OK);
        CHECK(got.as.real == 100.0);
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_STEP, &got) == uim_OK);
        CHECK(got.as.real == 1.0);
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_PRECISION, &got) == uim_OK);
        CHECK(got.type == uim_VALUE_INT64 && got.as.integer == 2);

        /* Valid write: value 42 within [0, 100]. */
        CHECK(uim_component_instance_set_property_checked(manager, registry, inst,
                uim_PROPERTY_VALUE, uim_value_float(42.0)) == uim_OK);
        CHECK(uim_component_instance_get_property(manager, inst, uim_PROPERTY_VALUE, &got) == uim_OK);
        CHECK(got.as.real == 42.0);

        /* Reject: min > max. */
        CHECK(uim_component_instance_set_property_checked(manager, registry, inst,
                uim_PROPERTY_MIN, uim_value_float(120.0)) == uim_ERR_RANGE);
        /* Reject: non-positive step. */
        CHECK(uim_component_instance_set_property_checked(manager, registry, inst,
                uim_PROPERTY_STEP, uim_value_float(0.0)) == uim_ERR_RANGE);
        /* Reject: value above max. */
        CHECK(uim_component_instance_set_property_checked(manager, registry, inst,
                uim_PROPERTY_VALUE, uim_value_float(120.0)) == uim_ERR_RANGE);
        /* Reject: negative precision. */
        CHECK(uim_component_instance_set_property_checked(manager, registry, inst,
                uim_PROPERTY_PRECISION, uim_value_int(-1)) == uim_ERR_RANGE);

        /* Stepper attaches cleanly with its own defaults (precision 0). */
        CHECK(uim_component_instance_attach_registered(manager, registry, node,
                uim_COMPONENT_STEPPER, &inst2) == uim_OK);
        CHECK(uim_component_instance_get_property(manager, inst2, uim_PROPERTY_PRECISION, &got) == uim_OK);
        CHECK(got.as.integer == 0);

        uim_component_manager_destroy(manager);
    }

    if (failures == 0) printf("UIM component registry contract: ALL PASS (%zu types)\n",
                              expected_count);
    else printf("%d failures\n", failures);
    uim_component_registry_destroy(registry);
    return failures;
}
