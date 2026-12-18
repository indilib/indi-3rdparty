// SPDX-License-Identifier: LGPL-2.1-or-later
#include "qhy_cooling_power.h"

#include <cstdlib>
#include <iostream>
#include <limits>

int main()
{
    constexpr double threshold = 0.05;
    // The previous value is a percentage, even though the SDK returns PWM.
    const double previousPercent = 128.0 / 255.0 * 100;
    if (shouldPublishCoolingPower(0, 0, threshold, false) ||
            shouldPublishCoolingPower(128, previousPercent, threshold, false) ||
            shouldPublishCoolingPower(255, 100, threshold, false))
    {
        std::cerr << "Unchanged cooling power was published\n";
        return EXIT_FAILURE;
    }
    if (!shouldPublishCoolingPower(128, 0, threshold, false) ||
            !shouldPublishCoolingPower(0, previousPercent, threshold, false) ||
            !shouldPublishCoolingPower(1, 0, threshold, false) ||
            !shouldPublishCoolingPower(129, previousPercent, threshold, false) ||
            !shouldPublishCoolingPower(100, 100, threshold, false))
    {
        std::cerr << "Cooling-power transition was suppressed\n";
        return EXIT_FAILURE;
    }
    const double invalidSamples[] = {256, -1, std::numeric_limits<double>::quiet_NaN(),
                                     std::numeric_limits<double>::infinity()
                                    };
    for (double rawPower : invalidSamples)
    {
        if (isValidCoolingPower(rawPower) ||
                !shouldPublishCoolingPower(rawPower, previousPercent, threshold, false) ||
                shouldPublishCoolingPower(rawPower, previousPercent, threshold, true))
        {
            std::cerr << "Cooling-power alert was suppressed or repeated\n";
            return EXIT_FAILURE;
        }
    }
    if (!shouldPublishCoolingPower(128, previousPercent, threshold, true) ||
            !shouldPublishCoolingPower(0, 0, threshold, true))
    {
        std::cerr << "Cooling-power alert recovery was suppressed\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
