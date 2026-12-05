/*
    PlayerOne camera driver unit tests

    Copyright (C) 2026 The INDI contributors

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.
*/

#include "playerone_base.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
constexpr int cameraID = 42;
struct GuideCommand
{
    POAConfig direction;
    POABool value;
};
std::vector<GuideCommand> guideCommands;
std::vector<size_t> failedCommands;
int imageWidth = 64;
int imageHeight = 48;
int imageBin = 1;
POAImgFormat imageFormat = POA_RAW8;

[[noreturn]] void unexpected(const char *function)
{
    std::fprintf(stderr, "Unexpected fake SDK call: %s\n", function);
    std::abort();
}

class TestCamera : public POABase
{
    public:
        using POABase::ISNewNumber;
        using POABase::ISNewSwitch;

        TestCamera()
        {
            mCameraInfo = {};
            mCameraInfo.cameraID = cameraID;
            mCameraInfo.maxWidth = imageWidth;
            mCameraInfo.maxHeight = imageHeight;
            mCameraInfo.bitDepth = 8;
            mCameraInfo.pixelSize = 3.0;
            mCameraInfo.isHasST4Port = POA_TRUE;
            mCameraInfo.bins[0] = 1;
            mCameraInfo.imgFormats[0] = POA_RAW8;
            mCameraInfo.imgFormats[1] = POA_END;
            mCameraName = "Test PlayerOne Camera";
            setDeviceName(mCameraName.c_str());
        }

        void finishNorthSouth()
        {
            assert(mGuideNS.timer.isActive());
            mGuideNS.timer.stop();
            mGuideNS.timer.timeout();
        }

        void finishWestEast()
        {
            assert(mGuideWE.timer.isActive());
            mGuideWE.timer.stop();
            mGuideWE.timer.timeout();
        }

        int guideInterval(bool northSouth) const
        {
            return northSouth ? mGuideNS.timer.interval() : mGuideWE.timer.interval();
        }
};

void connection(TestCamera &camera, bool connect)
{
    char connectName[] = "CONNECT";
    char disconnectName[] = "DISCONNECT";
    char *names[] = { connect ? connectName : disconnectName };
    ISState values[] = { ISS_ON };
    camera.ISNewSwitch(camera.getDeviceName(), "CONNECTION", values, names, 1);
}

void guide(TestCamera &camera, bool northSouth, bool first, IPState expected = IPS_BUSY)
{
    char north[] = "TIMED_GUIDE_N";
    char south[] = "TIMED_GUIDE_S";
    char west[] = "TIMED_GUIDE_W";
    char east[] = "TIMED_GUIDE_E";
    char *names[] = { northSouth ? north : west, northSouth ? south : east };
    double values[] = { first ? 100.0 : 0.0, first ? 0.0 : 100.0 };
    const char *property = northSouth ? "TELESCOPE_TIMED_GUIDE_NS" : "TELESCOPE_TIMED_GUIDE_WE";
    assert(camera.ISNewNumber(camera.getDeviceName(), property, values, names, 2));
    assert(camera.getNumber(property).getState() == expected);
    if (expected == IPS_BUSY)
        assert(camera.guideInterval(northSouth) == 100);
}

void checkCommand(size_t index, POAConfig direction, POABool value)
{
    assert(index < guideCommands.size());
    assert(guideCommands[index].direction == direction);
    assert(guideCommands[index].value == value);
}

void regression(TestCamera &camera, const std::string &scenario)
{
    if (scenario == "reverse")
    {
        guide(camera, true, true);
        guide(camera, true, false);
        assert(guideCommands.size() == 3);
        checkCommand(0, POA_GUIDE_NORTH, POA_TRUE);
        checkCommand(1, POA_GUIDE_NORTH, POA_FALSE);
        checkCommand(2, POA_GUIDE_SOUTH, POA_TRUE);
        camera.finishNorthSouth();
        checkCommand(3, POA_GUIDE_SOUTH, POA_FALSE);
    }
    else if (scenario == "repeat")
    {
        guide(camera, false, true);
        guide(camera, false, true);
        assert(guideCommands.size() == 1);
        camera.finishWestEast();
        assert(guideCommands.size() == 2);
        checkCommand(1, POA_GUIDE_WEST, POA_FALSE);
    }
    else if (scenario == "start-failure")
    {
        failedCommands = {0};
        guide(camera, true, true, IPS_ALERT);
        assert(guideCommands.size() == 2);
        checkCommand(0, POA_GUIDE_NORTH, POA_TRUE);
        checkCommand(1, POA_GUIDE_NORTH, POA_FALSE);
        guide(camera, true, true);
        camera.finishNorthSouth();
    }
    else if (scenario == "stop-failure")
    {
        failedCommands = {2, 3};
        guide(camera, true, true);
        guide(camera, false, false);
        camera.finishNorthSouth();
        assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_NS").getState() == IPS_ALERT);
        assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_WE").getState() == IPS_BUSY);
        assert(camera.guideInterval(true) == 1000);
        assert(guideCommands.size() == 3);
        camera.finishNorthSouth();
        assert(guideCommands.size() == 4);
        checkCommand(3, POA_GUIDE_NORTH, POA_FALSE);
        assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_NS").getState() == IPS_ALERT);
        camera.finishNorthSouth();
        assert(guideCommands.size() == 5);
        checkCommand(4, POA_GUIDE_NORTH, POA_FALSE);
        assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_NS").getState() == IPS_IDLE);
        camera.finishWestEast();
        checkCommand(5, POA_GUIDE_EAST, POA_FALSE);
    }
    else if (scenario == "reverse-stop-failure")
    {
        failedCommands = {1};
        guide(camera, true, true);
        guide(camera, true, false, IPS_ALERT);
        assert(guideCommands.size() == 2);
        checkCommand(1, POA_GUIDE_NORTH, POA_FALSE);
        camera.finishNorthSouth();
        assert(guideCommands.size() == 3);
        checkCommand(2, POA_GUIDE_NORTH, POA_FALSE);
        guide(camera, true, false);
        checkCommand(3, POA_GUIDE_SOUTH, POA_TRUE);
        camera.finishNorthSouth();
    }
    else if (scenario == "start-and-stop-failure")
    {
        failedCommands = {0, 1};
        guide(camera, false, false, IPS_ALERT);
        assert(guideCommands.size() == 2);
        checkCommand(1, POA_GUIDE_EAST, POA_FALSE);
        camera.finishWestEast();
        assert(guideCommands.size() == 3);
        checkCommand(2, POA_GUIDE_EAST, POA_FALSE);
        assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_WE").getState() == IPS_IDLE);
    }
    else if (scenario == "disconnect-stop-failure")
    {
        failedCommands = {2};
        guide(camera, true, true);
        guide(camera, false, false);
        connection(camera, false);
        assert(!camera.isConnected());
        assert(guideCommands.size() == 4);
        checkCommand(2, POA_GUIDE_NORTH, POA_FALSE);
        checkCommand(3, POA_GUIDE_EAST, POA_FALSE);

        connection(camera, true);
        assert(camera.isConnected());
        guide(camera, true, true);
        assert(guideCommands.size() == 6);
        checkCommand(4, POA_GUIDE_NORTH, POA_FALSE);
        checkCommand(5, POA_GUIDE_NORTH, POA_TRUE);
        camera.finishNorthSouth();
    }
    else
        std::abort();
}
}

// Config value types and ROI functions follow PlayerOneCamera.h.
extern "C"
{
    POAErrors POAOpenCamera(int id)
    {
        assert(id == cameraID);
        return POA_OK;
    }
    POAErrors POAInitCamera(int id)
    {
        assert(id == cameraID);
        return POA_OK;
    }
    POAErrors POACloseCamera(int id)
    {
        assert(id == cameraID);
        return POA_OK;
    }
    POAErrors POAStopExposure(int id)
    {
        assert(id == cameraID);
        return POA_OK;
    }
    const char *POAGetSDKVersion()
    {
        return "fake";
    }
    POAErrors POAGetConfigsCount(int id, int *count)
    {
        assert(id == cameraID);
        *count = 0;
        return POA_OK;
    }
    POAErrors POAGetSensorModeCount(int id, int *count)
    {
        assert(id == cameraID);
        *count = 0;
        return POA_OK;
    }
    POAErrors POAGetImageSize(int id, int *width, int *height)
    {
        assert(id == cameraID);
        *width = imageWidth;
        *height = imageHeight;
        return POA_OK;
    }
    POAErrors POAGetImageBin(int id, int *bin)
    {
        assert(id == cameraID);
        *bin = imageBin;
        return POA_OK;
    }
    POAErrors POAGetImageFormat(int id, POAImgFormat *format)
    {
        assert(id == cameraID);
        *format = imageFormat;
        return POA_OK;
    }
    POAErrors POASetImageSize(int id, int width, int height)
    {
        assert(id == cameraID);
        imageWidth = width;
        imageHeight = height;
        return POA_OK;
    }
    POAErrors POASetImageBin(int id, int bin)
    {
        assert(id == cameraID);
        imageBin = bin;
        return POA_OK;
    }
    POAErrors POASetImageFormat(int id, POAImgFormat format)
    {
        assert(id == cameraID);
        imageFormat = format;
        return POA_OK;
    }
    POAErrors POAGetConfigValueType(POAConfig config, POAValueType *type)
    {
        switch (config)
        {
            case POA_USB_BANDWIDTH_LIMIT:
                *type = VAL_INT;
                return POA_OK;
            case POA_TEMPERATURE:
                *type = VAL_FLOAT;
                return POA_OK;
            case POA_GUIDE_NORTH:
            case POA_GUIDE_SOUTH:
            case POA_GUIDE_WEST:
            case POA_GUIDE_EAST:
                *type = VAL_BOOL;
                return POA_OK;
            default:
                return POA_ERROR_INVALID_CONFIG;
        }
    }
    POAErrors POASetConfig(int id, POAConfig config, POAConfigValue value, POABool isAuto)
    {
        assert(id == cameraID);
        assert(isAuto == POA_FALSE);
        if (config == POA_USB_BANDWIDTH_LIMIT)
            return POA_OK;
        assert(config == POA_GUIDE_NORTH || config == POA_GUIDE_SOUTH ||
               config == POA_GUIDE_WEST || config == POA_GUIDE_EAST);
        const size_t index = guideCommands.size();
        guideCommands.push_back({config, value.boolValue});
        for (const auto failed : failedCommands)
            if (index == failed)
                return POA_ERROR_OPERATION_FAILED;
        return POA_OK;
    }

    POAErrors POAGetConfig(int, POAConfig, POAConfigValue *, POABool *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetConfigAttributes(int, int, POAConfigAttributes *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetSensorModeInfo(int, int, POASensorModeInfo *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetSensorMode(int, int *)
    {
        unexpected(__func__);
    }
    POAErrors POASetSensorMode(int, int)
    {
        unexpected(__func__);
    }
    POAErrors POAGetCameraState(int, POACameraState *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetDroppedImagesCount(int, int *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetImageStartPos(int, int *, int *)
    {
        unexpected(__func__);
    }
    POAErrors POASetImageStartPos(int, int, int)
    {
        unexpected(__func__);
    }
    POAErrors POAStartExposure(int, POABool)
    {
        unexpected(__func__);
    }
    POAErrors POAImageReady(int, POABool *)
    {
        unexpected(__func__);
    }
    POAErrors POAGetImageData(int, unsigned char *, long, int)
    {
        unexpected(__func__);
    }
}

int main(int argc, char **argv)
{
    char home[] = "/tmp/playerone-camera-test-XXXXXX";
    assert(mkdtemp(home) != nullptr);
    std::fprintf(stderr, "Test HOME: %s\n", home);
    const std::string config = std::string(home) + "/config.xml";
    const std::string indiDir = std::string(home) + "/.indi";
    assert(mkdir(indiDir.c_str(), 0700) == 0);
    assert(setenv("HOME", home, 1) == 0);
    assert(setenv("INDICONFIG", config.c_str(), 1) == 0);

    {
        TestCamera camera;
        camera.ISGetProperties(nullptr);
        connection(camera, true);
        assert(camera.isConnected());
        assert(guideCommands.empty());

        if (argc == 2)
        {
            regression(camera, argv[1]);
            connection(camera, false);
            assert(!camera.isConnected());
        }
        else
        {
            const POAConfig directions[] = {POA_GUIDE_NORTH, POA_GUIDE_SOUTH, POA_GUIDE_WEST, POA_GUIDE_EAST};
            for (size_t i = 0; i < 4; ++i)
            {
                const bool northSouth = i < 2;
                guide(camera, northSouth, i % 2 == 0);
                assert(guideCommands.size() == i * 2 + 1);
                checkCommand(i * 2, directions[i], POA_TRUE);
                if (northSouth)
                    camera.finishNorthSouth();
                else
                    camera.finishWestEast();
                assert(guideCommands.size() == i * 2 + 2);
                checkCommand(i * 2 + 1, directions[i], POA_FALSE);
                assert(camera.getNumber(northSouth ? "TELESCOPE_TIMED_GUIDE_NS" : "TELESCOPE_TIMED_GUIDE_WE").getState() == IPS_IDLE);
            }

            guide(camera, true, true);
            guide(camera, false, false);
            assert(guideCommands.size() == 10);
            checkCommand(8, POA_GUIDE_NORTH, POA_TRUE);
            checkCommand(9, POA_GUIDE_EAST, POA_TRUE);
            camera.finishNorthSouth();
            assert(camera.getNumber("TELESCOPE_TIMED_GUIDE_WE").getState() == IPS_BUSY);
            camera.finishWestEast();
            assert(guideCommands.size() == 12);
            checkCommand(10, POA_GUIDE_NORTH, POA_FALSE);
            checkCommand(11, POA_GUIDE_EAST, POA_FALSE);

            guide(camera, true, true);
            connection(camera, false);
            assert(!camera.isConnected());
            assert(guideCommands.size() == 14);
            checkCommand(12, POA_GUIDE_NORTH, POA_TRUE);
            checkCommand(13, POA_GUIDE_NORTH, POA_FALSE);
        }
    }

    std::remove(config.c_str());
    assert(rmdir(indiDir.c_str()) == 0);
    assert(rmdir(home) == 0);
    return 0;
}
