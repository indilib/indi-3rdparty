/*
    ZWO EAF focuser: a new target replaces the one of a running move, the temperature compensation doesn't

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

// The driver is built with a fake EAF library. The fake focuser reacts to commands during a move as measured on a real EAF:
//  - It moves 500 steps per second.
//  - It refuses a new target while it moves, with EAF_ERROR_MOVING, and completes the move.
//  - After EAFStop() it moves 20 steps on. A target 0.1 s after the stop is accepted but dropped, one 0.2 s after it works.

#include "asi_focuser.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>
#include <unistd.h>

using Clock = std::chrono::steady_clock;

namespace
{
constexpr double SPEED = 500;
constexpr double BRAKING_STEPS = 20;
constexpr double BRAKING_TIME = 0.15;
constexpr int START = 5000;

double origin = START, target = START;
float temperature = 10;
Clock::time_point moveStart, stopTime;

double since(Clock::time_point t)
{
    return std::chrono::duration<double>(Clock::now() - t).count();
}

double position()
{
    const double way = target - origin, done = SPEED * since(moveStart);
    return done >= std::abs(way) ? target : origin + std::copysign(done, way);
}

bool moving()
{
    return position() != target;
}
}

extern "C"
{
    int EAFGetNum()
    {
        return 0;
    }
    EAF_ERROR_CODE EAFGetID(int, int *)
    {
        return EAF_ERROR_INVALID_INDEX;
    }
    EAF_ERROR_CODE EAFOpen(int)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFClose(int)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetProperty(int, EAF_INFO *)
    {
        return EAF_ERROR_INVALID_ID;
    }
    EAF_ERROR_CODE EAFGetSerialNumber(int, EAF_SN *)
    {
        return EAF_ERROR_NOT_SUPPORTED;
    }
    EAF_ERROR_CODE EAFMove(int, int step)
    {
        if (since(stopTime) < BRAKING_TIME)
            return EAF_SUCCESS;
        if (moving())
            return EAF_ERROR_MOVING;
        origin = position();
        target = step;
        moveStart = Clock::now();
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFStop(int)
    {
        if (moving())
        {
            const double now = position();
            target = now + std::copysign(BRAKING_STEPS, target - origin);
            origin = now;
            moveStart = stopTime = Clock::now();
        }
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFIsMoving(int, bool *value, bool *handControl)
    {
        *value = moving();
        *handControl = false;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetPosition(int, int *step)
    {
        *step = static_cast<int>(position());
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFResetPostion(int, int)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetTemp(int, float *value)
    {
        *value = temperature;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFSetBeep(int, bool)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetBeep(int, bool *value)
    {
        *value = false;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFSetMaxStep(int, int)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetMaxStep(int, int *value)
    {
        *value = 10000;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFStepRange(int, int *value)
    {
        *value = 10000;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFSetReverse(int, bool)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetReverse(int, bool *value)
    {
        *value = false;
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFSetBacklash(int, int)
    {
        return EAF_SUCCESS;
    }
    EAF_ERROR_CODE EAFGetBacklash(int, int *value)
    {
        *value = 0;
        return EAF_SUCCESS;
    }
    char *EAFGetSDKVersion()
    {
        static char version[] = "fake";
        return version;
    }
    EAF_ERROR_CODE EAFGetFirmwareVersion(int, unsigned char *major, unsigned char *minor, unsigned char *build)
    {
        *major = *minor = *build = 1;
        return EAF_SUCCESS;
    }
}

// Without an event loop, the test runs the driver's timer
class TestFocuser : public ASIEAF
{
    public:
        using ASIEAF::ASIEAF;

        void poll(int times)
        {
            for (int i = 0; i < times; i++)
            {
                TimerHit();
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
};

static int failures = 0;

static void check(bool condition, const char *scenario, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << scenario << ": " << what << ", position " << position() << "\n";
        failures++;
    }
}

static void sleepSeconds(double seconds)
{
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

// What a client does
static void setSwitch(TestFocuser &focuser, const char *property, const char *element)
{
    ISState on = ISS_ON;
    char *names[] = { const_cast<char *>(element) };
    focuser.ISNewSwitch(focuser.getDeviceName(), property, &on, names, 1);
}

static void moveTo(TestFocuser &focuser, double value)
{
    char name[] = "FOCUS_ABSOLUTE_POSITION";
    char *names[] = { name };
    focuser.ISNewNumber(focuser.getDeviceName(), "ABS_FOCUS_POSITION", &value, names, 1);
}

static void testRetarget(TestFocuser &focuser, const char *scenario, bool abort, int newTarget)
{
    origin = target = START;
    moveTo(focuser, START + 1000);
    sleepSeconds(0.3);
    check(moving(), scenario, "the first move doesn't run");
    if (abort)
        setSwitch(focuser, "FOCUS_ABORT_MOTION", "ABORT");
    moveTo(focuser, newTarget);
    check(focuser.getNumber("ABS_FOCUS_POSITION").getState() == IPS_BUSY, scenario, "the focuser isn't busy");
    focuser.poll(2);
    check(moving(), scenario, "the second move doesn't run");
    check(focuser.getNumber("ABS_FOCUS_POSITION").getState() == IPS_BUSY, scenario, "the end is reported too early");
    focuser.poll(20);
    check(position() == newTarget, scenario, "the focuser isn't at the new target");
    check(focuser.getNumber("ABS_FOCUS_POSITION").getState() == IPS_OK, scenario, "the end isn't reported");
}

// The temperature compensation waits for the end of a move
static void testCompensation(TestFocuser &focuser, const char *scenario, bool refuseTarget)
{
    origin = target = START;
    double values[] = { 10, 1, 1 };
    char steps[] = "STEPS", hysteresis[] = "HYSTERESIS", samples[] = "SAMPLES";
    char *names[] = { steps, hysteresis, samples };
    focuser.ISNewNumber(focuser.getDeviceName(), "TEMP_COMPENSATION", values, names, 3);
    setSwitch(focuser, "TEMPC_SWITCH", "ON");
    focuser.poll(4);

    moveTo(focuser, START + 500);
    if (refuseTarget)
        moveTo(focuser, 20000);
    temperature -= 2;
    focuser.poll(10);
    check(moving() && target == START + 500, scenario, "the target is replaced");
    focuser.poll(20);
    check(position() == START + 480, scenario, "the focuser isn't at the compensated target");
    check(focuser.getNumber("ABS_FOCUS_POSITION").getState() == IPS_OK, scenario, "the end isn't reported");
    setSwitch(focuser, "TEMPC_SWITCH", "OFF");
}

int main()
{
    // Keep away from the user's configuration
    char config[] = "/tmp/test_focuser_retarget_XXXXXX";
    const int fd = mkstemp(config);
    if (fd < 0)
        return EXIT_FAILURE;
    close(fd);
    setenv("INDICONFIG", config, 1);

    EAF_INFO info {};
    info.MaxStep = 10000;
    TestFocuser focuser(info, "ZWO EAF", "");
    focuser.ISGetProperties(nullptr);
    setSwitch(focuser, "CONNECTION", "CONNECT");
    check(focuser.isConnected(), "connect", "not connected");

    testRetarget(focuser, "farther target during a move", false, START + 400);
    testRetarget(focuser, "target behind during a move", false, START - 100);
    testRetarget(focuser, "new target right after an abort", true, START - 100);
    testCompensation(focuser, "temperature change during a move", false);
    testCompensation(focuser, "temperature change after a target out of range during a move", true);

    unlink(config);
    if (failures == 0)
        std::cerr << "All tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
