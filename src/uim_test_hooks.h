#ifndef UIM_TEST_HOOKS_H
#define UIM_TEST_HOOKS_H
/* Private test-only hooks. NOT part of the public UIM contract and never
 * installed into include/. Only standalone UIM tests may include this header
 * (e.g. #include "../src/uim_test_hooks.h"). Production code must not call
 * these. */

#include "uim_component_registry.h"
#include "uim_types.h"

/* Allocation-failure injection for manager/document heap allocations
 * (including transactional snapshot/restore). fail_after < 0 disables; when
 * >= 0, the fail_after-th subsequent allocation returns NOMEM, and the counter
 * resets on re-arm. 分配失败注入覆盖普通分配与快照/恢复分配。 */
void uim_test_alloc_fail_after(int fail_after);

/* Install a borrowed descriptor override resolved by builtin_desc. Pass NULL
 * to clear. Production code must not call this. */
uim_Result uim_component_registry_set_test_descriptor(const uim_ComponentTypeDesc *desc);

#endif /* UIM_TEST_HOOKS_H */
