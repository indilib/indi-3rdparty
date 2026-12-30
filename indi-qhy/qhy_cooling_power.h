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

// Publish only on change: a new percentage, entering the alert state, or recovering from it.
inline bool shouldPublishCoolingPower(double rawPower, double previousPercent, double threshold, bool previousAlert)
{
    if (!isValidCoolingPower(rawPower))
        return !previousAlert;

    return previousAlert || std::abs(toCoolingPowerPercent(rawPower) - previousPercent) > threshold;
}
