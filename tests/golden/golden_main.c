/* uim_golden_tests: one CI target for the four golden families
 * (document / layout / paint / interaction). Placeholder replaced by layout package. */
#include "golden_helpers.h"
#include <stdio.h>
int main(void) {
    int failures = 0;
    failures += golden_document_run() != 0;
    failures += golden_layout_run() != 0;
    failures += golden_paint_run() != 0;
    failures += golden_interaction_run() != 0;
    if (failures) fprintf(stderr, "golden failures: %d\n", failures);
    return failures ? 1 : 0;
}
