#ifndef UIM_GOLDEN_HELPERS_H
#define UIM_GOLDEN_HELPERS_H
/* Golden family runners: each family returns 0 on pass, non-zero on failure. */
int golden_document_run(void);
int golden_layout_run(void);
int golden_paint_run(void);
int golden_interaction_run(void);
#endif
