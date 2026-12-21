/*
    ASI Camera cooler power reporting test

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

// Regression test: the temperature timer used to send CCD_COOLER_POWER to
// clients every second, even when neither its value nor its state changed.

#include "asi_cooler_power.h"

#include <cstdlib>
#include <iostream>

using namespace ASICoolerPower;

static int failures = 0;

static void check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << "\n";
        failures++;
    }
}

int main()
{
    // Reported state
    check(stateFor(true, 0) == IPS_IDLE, "zero power is idle");
    check(stateFor(true, 1) == IPS_BUSY, "nonzero power is busy");
    check(stateFor(true, 100) == IPS_BUSY, "full power is busy");
    check(stateFor(false, 0) == IPS_ALERT, "failed read is alert");
    check(stateFor(false, 50) == IPS_ALERT, "failed read is alert whatever the value");

    // Unchanged readings are not sent
    check(!shouldPublish(0, IPS_IDLE, 0, IPS_IDLE), "repeated zero power is not sent");
    check(!shouldPublish(42, IPS_BUSY, 42, IPS_BUSY), "repeated nonzero power is not sent");
    check(!shouldPublish(42, IPS_ALERT, 42, IPS_ALERT), "repeated failed read is not sent");

    // Changes are sent
    check(shouldPublish(0, IPS_IDLE, 1, IPS_BUSY), "cooler starting is sent");
    check(shouldPublish(42, IPS_BUSY, 0, IPS_IDLE), "cooler stopping is sent");
    check(shouldPublish(42, IPS_BUSY, 43, IPS_BUSY), "one percent change is sent");
    check(shouldPublish(42, IPS_BUSY, 42, IPS_ALERT), "first failed read is sent");
    check(shouldPublish(42, IPS_ALERT, 42, IPS_BUSY), "recovery with the same value is sent");
    check(shouldPublish(0, IPS_ALERT, 0, IPS_IDLE), "recovery at zero power is sent");

    if (failures)
        return EXIT_FAILURE;

    std::cout << "All cooler power tests passed\n";
    return EXIT_SUCCESS;
}
