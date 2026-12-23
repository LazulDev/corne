/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

/* From 100% to 0%, percentage points between one voltage and the next. */
#define LIPO_CURVE_STEP 5

/*
 * Millivolts of a LiPo cell at rest, from 100% to 0%.
 * Source: https://hobbygraderc.com/lipo-voltage-chart/
 */
static const uint16_t lipo_curve_mv[] = {
    4200, 4150, 4110, 4080, 4020, 3980, 3950, 3910, 3870, 3850, 3840,
    3820, 3800, 3790, 3770, 3750, 3730, 3710, 3690, 3610, 3270,
};

#define LIPO_CURVE_LAST (sizeof(lipo_curve_mv) / sizeof(lipo_curve_mv[0]) - 1)

static inline uint8_t lipo_mv_to_pct(int32_t mv) {
    if (mv >= lipo_curve_mv[0]) {
        return 100;
    }

    for (int i = 1; i <= LIPO_CURVE_LAST; i++) {
        if (mv >= lipo_curve_mv[i]) {
            // Straight line between the two nearest points, rounded.
            const int32_t span = lipo_curve_mv[i - 1] - lipo_curve_mv[i];
            const int32_t above = mv - lipo_curve_mv[i];

            return (LIPO_CURVE_LAST - i) * LIPO_CURVE_STEP +
                   (above * LIPO_CURVE_STEP + span / 2) / span;
        }
    }

    return 0;
}
