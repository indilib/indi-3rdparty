// SPDX-License-Identifier: LGPL-2.1-or-later
#include "qhy_cooling_power.h"

#include <cstdlib>
#include <iostream>
#include <limits>

int main()
{
    constexpr double threshold = 0.05;
    // Each of the three consecutive zero-power observations in the Boresight
    // cooler-shutdown sequence must be visible to the client.
    for (int sample = 0; sample < 3; ++sample)
    {
        if (!shouldPublishCoolingPower(0, 0, threshold, false))
        {
            std::cerr << "Repeated zero-power sample was suppressed\n";
            return EXIT_FAILURE;
        }
    }
    if (!shouldPublishCoolingPower(0, 10, threshold, false) ||
            !shouldPublishCoolingPower(128, 0, threshold, false))
    {
        std::cerr << "Cooling-power transition was suppressed\n";
        return EXIT_FAILURE;
    }
    // The previous value is a percentage, even though the SDK returns PWM.
    const double previousPercent = 128.0 / 255.0 * 100;
    if (shouldPublishCoolingPower(128, previousPercent, threshold, false) ||
            shouldPublishCoolingPower(255, 100, threshold, false) ||
            !shouldPublishCoolingPower(129, previousPercent, threshold, false) ||
            !shouldPublishCoolingPower(100, 100, threshold, false))
    {
        std::cerr << "PWM was compared with the previous percentage without conversion\n";
        return EXIT_FAILURE;
    }
    if (isValidCoolingPower(256) || isValidCoolingPower(-1) ||
            isValidCoolingPower(std::numeric_limits<double>::quiet_NaN()) ||
            !shouldPublishCoolingPower(256, previousPercent, threshold, false) ||
            !shouldPublishCoolingPower(128, previousPercent, threshold, true))
    {
        std::cerr << "Cooling-power error or recovery was suppressed\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
