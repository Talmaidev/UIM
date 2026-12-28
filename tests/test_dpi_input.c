/* DPI input integration contract (DEC-DPI-ROW-SAMPLE): after the multiplier is
 * committed, relative motion goes through uim_game_dpi_delta / InputScale
 * sensitivity; absolute points are divided by dpi_scale exactly once and never
 * multiplied by sensitivity. Multi-stage 125% / 150% checks.
 *
 * DPI 输入集成契约：提交 multiplier 后，相对位移经 uim_game_dpi_delta /
 * InputScale.sensitivity 缩放；绝对点位只除一次 dpi_scale，不乘 sensitivity。125%/150% 多档验证。
 */
#include "uim_input_scale.h"
#include "uim_game_dpi.h"

#include <math.h>
#include <stdio.h>

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %d: %s\n", __LINE__, #cond); failures++; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps) do { \
    double a_ = (double)(actual), e_ = (double)(expected); \
    if (fabs(a_ - e_) > (double)(eps)) { \
        printf("FAIL %d: %s = %.6f, expected %.6f\n", __LINE__, #actual, a_, e_); \
        failures++; \
    } \
} while (0)

int main(void) {
    uim_InputScale scale;
    uim_GameDpi game;
    float x = 0.0f, y = 0.0f;
    float dx = 0.0f, dy = 0.0f;

    /* ---- 125%: 125 physical px == 100 logical; sensitivity 1.0 -------------- */
    CHECK(uim_input_scale_init(&scale, 1.25f, 1.0f) == uim_OK);
    CHECK(uim_input_scale_point(&scale, 125.0f, 50.0f, &x, &y) == uim_OK);
    CHECK_NEAR(x, 100.0f, 1e-5f);
    CHECK_NEAR(y, 40.0f, 1e-5f);
    CHECK(uim_input_scale_point_inverse(&scale, 100.0f, 40.0f, &x, &y) == uim_OK);
    CHECK_NEAR(x, 125.0f, 1e-5f);
    CHECK_NEAR(y, 50.0f, 1e-5f);
    CHECK(uim_input_scale_delta(&scale, 12.5f, -5.0f, &dx, &dy) == uim_OK);
    CHECK_NEAR(dx, 10.0f, 1e-5f);
    CHECK_NEAR(dy, -4.0f, 1e-5f);

    /* ---- 150%: absolute point divides once; sensitivity is delta-only -------- */
    CHECK(uim_input_scale_set_dpi_scale(&scale, 1.5f) == uim_OK);
    CHECK(uim_input_scale_set_sensitivity(&scale, 2.0f) == uim_OK);
    /* Hit point must NOT take the 2.0 sensitivity: 150 / 1.5 = 100, not 50. */
    CHECK(uim_input_scale_point(&scale, 150.0f, 75.0f, &x, &y) == uim_OK);
    CHECK_NEAR(x, 100.0f, 1e-5f);
    CHECK_NEAR(y, 50.0f, 1e-5f);
    /* Delta: raw / dpi * sensitivity = 15 / 1.5 * 2 = 20. */
    CHECK(uim_input_scale_delta(&scale, 15.0f, -6.0f, &dx, &dy) == uim_OK);
    CHECK_NEAR(dx, 20.0f, 1e-3f);
    CHECK_NEAR(dy, -8.0f, 1e-3f);

    /* ---- uim_game_dpi: multiplier is the sensitivity gain; dpi=1 upstream -- */
    CHECK(uim_game_dpi_init(&game, 96.0f) == uim_OK);
    CHECK_NEAR(uim_game_dpi_effective(&game), 96.0f, 1e-5f);
    CHECK(uim_game_dpi_set_multiplier(&game, 2.0f) == uim_OK);
    CHECK_NEAR(uim_game_dpi_effective(&game), 192.0f, 1e-5f);
    CHECK(uim_game_dpi_delta(&game, 10.0f, -4.0f, &dx, &dy) == uim_OK);
    CHECK_NEAR(dx, 20.0f, 1e-5f);   /* 10 * 2.0 sensitivity gain */
    CHECK_NEAR(dy, -8.0f, 1e-5f);

    /* ---- Guards: reject non-positive / non-finite ---------------------------- */
    CHECK(uim_input_scale_set_dpi_scale(&scale, 0.0f) == uim_ERR_ARGUMENT);
    CHECK(uim_game_dpi_init(&game, 0.0f) == uim_ERR_ARGUMENT);

    if (failures == 0) printf("UIM DPI input contract: ALL PASS\n");
    else printf("%d failures\n", failures);
    return failures;
}
