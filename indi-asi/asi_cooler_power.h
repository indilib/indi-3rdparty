/*
    ASI Camera cooler power reporting

    Copyright (C) 2026 Jasem Mutlaq (mutlaqja@ikarustech.com)

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

#pragma once

#include <indiapi.h>

namespace ASICoolerPower
{

// State of CCD_COOLER_POWER for a reading of ASI_COOLER_POWER_PERC.
inline IPState stateFor(bool readOk, long percent)
{
    if (!readOk)
        return IPS_ALERT;
    return percent > 0 ? IPS_BUSY : IPS_IDLE;
}

// Clients are sent CCD_COOLER_POWER only when its value or state changes.
inline bool shouldPublish(double previousPercent, IPState previousState, double newPercent, IPState newState)
{
    return newState != previousState || newPercent != previousPercent;
}

}
