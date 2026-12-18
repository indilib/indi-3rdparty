// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <cmath>

inline bool isValidCoolingPower(double rawPower)
{
    return std::isfinite(rawPower) && rawPower >= 0 && rawPower <= 255;
}

inline double toCoolingPowerPercent(double rawPower)
{
    return rawPower / 255.0 * 100;
}

// Compare percentages and publish fresh zero, alert, and recovery samples.
inline bool shouldPublishCoolingPower(double rawPower, double previousPercent, double threshold, bool previousAlert)
{
    return !isValidCoolingPower(rawPower) || previousAlert || rawPower == 0 ||
           (rawPower > 0 && previousPercent == 0) ||
           std::abs(toCoolingPowerPercent(rawPower) - previousPercent) > threshold;
}
