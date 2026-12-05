/*
    PlayerOne camera driver unit tests

    Copyright (C) 2026 The INDI contributors

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.
*/

#include "playerone_base.h"
#include <indielapsedtimer.h>
#include <stream/streammanager.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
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
std::atomic_bool *abortOnExposureStart = nullptr;
std::atomic_bool *abortOnExposureSetting = nullptr;
std::atomic_bool *abortOnImageRead = nullptr;
int exposureStarts = 0;
int exposureSettings = 0;
int exposureStops = 0;
int completedExposures = 0;
std::string exposureScenario;
bool configScenario = false;
POABool coolerState = POA_FALSE;
std::vector<POAConfig> controlWrites;
std::mutex workerMutex;
std::condition_variable workerCondition;
bool workerStarted = false;
bool workerRunning = false;
bool workerAborted = false;
bool releaseWorker = false;
bool stopWhileWorkerRunning = false;
bool closeWhileWorkerRunning = false;
bool streamReadStarted = false;
bool releaseStreamRead = false;
int streamStops = 0;

bool isStreamScenario()
{
    return exposureScenario == "stream-failure" || exposureScenario == "stream-stop-failure";
}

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
        using POABase::loadConfig;

        bool ExposureComplete(INDI::CCDChip *chip) override
        {
            if (exposureScenario == "abort-read" || exposureScenario == "exposure-success")
            {
                std::lock_guard<std::mutex> lock(workerMutex);
                ++completedExposures;
                workerCondition.notify_all();
                return true;
            }
            return INDI::CCD::ExposureComplete(chip);
        }

        TestCamera()
        {
            mCameraInfo = {};
            mCameraInfo.cameraID = cameraID;
            mCameraInfo.maxWidth = imageWidth;
            mCameraInfo.maxHeight = imageHeight;
            mCameraInfo.bitDepth = 8;
            mCameraInfo.pixelSize = 3.0;
            mCameraInfo.isHasST4Port = POA_TRUE;
            mCameraInfo.isHasCooler = configScenario ? POA_TRUE : POA_FALSE;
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

        void runAbortedBlink()
        {
            std::atomic_bool abort {false};
            BlinkNP[BLINK_COUNT].setValue(1);
            BlinkNP[BLINK_DURATION].setValue(0.1);
            abortOnExposureStart = &abort;
            workerExposure(abort, 1.0, ++mExposureGeneration);
            abortOnExposureStart = nullptr;
        }

        void runAbortedExposureSetup()
        {
            std::atomic_bool abort {false};
            exposureScenario = "abort-setup";
            abortOnExposureSetting = &abort;
            workerExposure(abort, 1.0, ++mExposureGeneration);
            abortOnExposureSetting = nullptr;
            assert(exposureStarts == 0);
        }

        void runAbortedImageRead()
        {
            std::atomic_bool abort {false};
            exposureScenario = "abort-read";
            abortOnImageRead = &abort;
            workerExposure(abort, 0.01, ++mExposureGeneration);
            abortOnImageRead = nullptr;
            assert(completedExposures == 0);
        }

        void runFailedExposure(const std::string &scenario)
        {
            std::atomic_bool abort {false};
            exposureScenario = scenario;
            auto exposure = getNumber("CCD_EXPOSURE");
            exposure.setState(IPS_BUSY);
            const int stopsBefore = exposureStops;
            workerExposure(abort, 0.01, ++mExposureGeneration);
            assert(exposure.getState() == IPS_BUSY);
            mTimerTemperature.timeout();
            assert(exposure.getState() == IPS_ALERT);
            assert(exposureStops == stopsBefore + (scenario == "exposure-ready-failure" ? 1 : 0));
        }

        void checkExposureTimeout()
        {
            assert(!exposureTimedOut(0.0, 29999));
            assert(exposureTimedOut(0.0, 30000));
            assert(!exposureTimedOut(10.0, 39999));
            assert(exposureTimedOut(10.0, 40000));
            std::atomic_bool abort {false};
            exposureScenario = "exposure-timeout";
            auto exposure = getNumber("CCD_EXPOSURE");
            exposure.setState(IPS_BUSY);
            INDI::ElapsedTimer timer;
            timer.nsecsRewind(-40000000000LL);
            const int stopsBefore = exposureStops;
            assert(!waitForImageReady(abort, 10.0, timer, ++mExposureGeneration));
            assert(exposureStops == stopsBefore + 1);
            mTimerTemperature.timeout();
            assert(exposure.getState() == IPS_ALERT);
        }

        void checkStaleExposureFailure()
        {
            std::atomic_bool abort {false};
            exposureScenario = "exposure-setting-failure";
            auto exposure = getNumber("CCD_EXPOSURE");
            exposure.setState(IPS_BUSY);
            workerExposure(abort, 0.01, ++mExposureGeneration);
            ++mExposureGeneration;
            publishExposureFailure();
            assert(exposure.getState() == IPS_BUSY);
        }

        void startBlockedWorker()
        {
            mWorker.start([](const std::atomic_bool & abort)
            {
                std::unique_lock<std::mutex> lock(workerMutex);
                workerRunning = true;
                workerStarted = true;
                workerCondition.notify_all();
                while (!abort)
                    workerCondition.wait_for(lock, std::chrono::milliseconds(1));
                workerAborted = true;
                workerCondition.notify_all();
                workerCondition.wait(lock, [] { return releaseWorker; });
                workerRunning = false;
                workerCondition.notify_all();
            });
            std::unique_lock<std::mutex> lock(workerMutex);
            assert(workerCondition.wait_for(lock, std::chrono::seconds(2), [] { return workerStarted; }));
        }

        void checkWorkerTimeout()
        {
            startBlockedWorker();
            assert(!stopWorker(std::chrono::milliseconds(20)));
            assert(!StartExposure(1));
            {
                std::lock_guard<std::mutex> lock(workerMutex);
                releaseWorker = true;
                workerCondition.notify_all();
            }
            assert(stopWorker(std::chrono::seconds(2)));
        }

        void checkStreamFailure(bool stopFails)
        {
            exposureScenario = stopFails ? "stream-stop-failure" : "stream-failure";
            assert(Streamer->setStream(true));
            {
                std::unique_lock<std::mutex> lock(workerMutex);
                assert(workerCondition.wait_for(lock, std::chrono::seconds(2), [] { return streamReadStarted; }));
                releaseStreamRead = true;
                workerCondition.notify_all();
                assert(workerCondition.wait_for(lock, std::chrono::seconds(2), [] { return streamStops > 0; }));
            }
            assert(stopWorker(std::chrono::seconds(2)));
            if (stopFails)
            {
                assert(Streamer->isStreaming());
                assert(Streamer->setStream(false));
                assert(streamStops == 2);
            }
            else
                assert(streamStops == 1);
            assert(!Streamer->isStreaming());
        }

        void checkSuccessfulExposure()
        {
            exposureScenario = "exposure-success";
            char element[] = "CCD_EXPOSURE_VALUE";
            char *names[] = {element};
            double values[] = {0.1};
            assert(ISNewNumber(getDeviceName(), "CCD_EXPOSURE", values, names, 1));
            std::unique_lock<std::mutex> lock(workerMutex);
            assert(workerCondition.wait_for(lock, std::chrono::seconds(2), [] { return completedExposures == 1; }));
            assert(exposureStarts == 1);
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
    else if (scenario == "blink-abort")
    {
        camera.runAbortedBlink();
        assert(exposureStarts == 1);
        assert(exposureSettings == 1);
    }
    else if (scenario == "exposure-setup-abort")
        camera.runAbortedExposureSetup();
    else if (scenario == "exposure-read-abort")
        camera.runAbortedImageRead();
    else if (scenario == "exposure-success")
        camera.checkSuccessfulExposure();
    else if (scenario == "exposure-setting-failure" || scenario == "exposure-start-failure" ||
             scenario == "exposure-ready-failure" || scenario == "exposure-read-failure")
    {
        camera.runFailedExposure(scenario);
    }
    else if (scenario == "exposure-timeout")
        camera.checkExposureTimeout();
    else if (scenario == "exposure-stale-failure")
        camera.checkStaleExposureFailure();
    else if (scenario == "worker-timeout")
        camera.checkWorkerTimeout();
    else if (scenario == "worker-disconnect" || scenario == "worker-abort")
    {
        camera.startBlockedWorker();
        bool stopped = false;
        const bool disconnect = scenario == "worker-disconnect";
        std::thread stopThread([&camera, &stopped, disconnect]
        {
            stopped = disconnect ? camera.Disconnect() : camera.AbortExposure();
        });
        {
            std::unique_lock<std::mutex> lock(workerMutex);
            const bool observedAbort = workerCondition.wait_for(lock, std::chrono::seconds(2), []
            {
                return workerAborted;
            });
            if (observedAbort)
                workerCondition.wait_for(lock, std::chrono::milliseconds(100), []
            {
                return closeWhileWorkerRunning || stopWhileWorkerRunning;
            });
            releaseWorker = true;
            workerCondition.notify_all();
            assert(observedAbort);
        }
        stopThread.join();
        assert(stopped);
        assert(!stopWhileWorkerRunning);
        assert(!closeWhileWorkerRunning);
    }
    else if (scenario == "worker-stream-failure")
        camera.checkStreamFailure(false);
    else if (scenario == "worker-stream-stop-failure")
        camera.checkStreamFailure(true);
    else if (scenario == "power-config" || scenario == "power-config-on")
    {
        for (const auto config : controlWrites)
            assert(config != POA_COOLER && config != POA_HEATER_POWER && config != POA_FAN_POWER &&
                   config != POA_TARGET_TEMP);
        assert(camera.loadConfig(true));
        for (const auto config : controlWrites)
            assert(config != POA_COOLER && config != POA_HEATER_POWER && config != POA_FAN_POWER &&
                   config != POA_TARGET_TEMP);
        auto controls = camera.getNumber("CCD_CONTROLS");
        assert(controls.findWidgetByName("Gain")->getValue() == 20);
        assert(controls.findWidgetByName("HeaterPower")->getValue() == 0);
        assert(controls.findWidgetByName("FanPower")->getValue() == 0);
        auto autoControls = camera.getSwitch("CCD_CONTROLS_MODE");
        assert(autoControls.findWidgetByName("AUTO_HeaterPower")->getState() == ISS_OFF);
        auto cooler = camera.getSwitch("CCD_COOLER");
        assert(cooler.findWidgetByName("COOLER_ON")->getState() == (coolerState == POA_TRUE ? ISS_ON : ISS_OFF));
        bool gainRestored = false;
        for (const auto config : controlWrites)
            gainRestored = gainRestored || config == POA_GAIN;
        assert(gainRestored);

        char on[] = "COOLER_ON";
        char off[] = "COOLER_OFF";
        char *unchanged[] = {coolerState == POA_TRUE ? on : off};
        ISState values[] = {ISS_ON};
        const size_t writesBefore = controlWrites.size();
        assert(camera.ISNewSwitch(camera.getDeviceName(), "CCD_COOLER", values, unchanged, 1));
        assert(controlWrites.size() == writesBefore);
        char *changed[] = {coolerState == POA_TRUE ? off : on};
        assert(camera.ISNewSwitch(camera.getDeviceName(), "CCD_COOLER", values, changed, 1));
        assert(controlWrites.size() == writesBefore + 1);
        assert(controlWrites.back() == POA_COOLER);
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
        std::lock_guard<std::mutex> lock(workerMutex);
        closeWhileWorkerRunning = closeWhileWorkerRunning || workerRunning;
        workerCondition.notify_all();
        return POA_OK;
    }
    POAErrors POAStopExposure(int id)
    {
        assert(id == cameraID);
        ++exposureStops;
        std::lock_guard<std::mutex> lock(workerMutex);
        stopWhileWorkerRunning = stopWhileWorkerRunning || workerRunning;
        workerCondition.notify_all();
        if (isStreamScenario())
        {
            ++streamStops;
            workerCondition.notify_all();
            if (exposureScenario == "stream-stop-failure" && streamStops == 1)
                return POA_ERROR_OPERATION_FAILED;
        }
        return POA_OK;
    }
    const char *POAGetSDKVersion()
    {
        return "fake";
    }
    POAErrors POAGetConfigsCount(int id, int *count)
    {
        assert(id == cameraID);
        *count = configScenario ? 3 : 0;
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
            case POA_GAIN:
            case POA_HEATER_POWER:
            case POA_FAN_POWER:
            case POA_TARGET_TEMP:
                *type = VAL_INT;
                return POA_OK;
            case POA_TEMPERATURE:
            case POA_EXP:
                *type = VAL_FLOAT;
                return POA_OK;
            case POA_GUIDE_NORTH:
            case POA_GUIDE_SOUTH:
            case POA_GUIDE_WEST:
            case POA_GUIDE_EAST:
            case POA_COOLER:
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
        if (config == POA_EXP)
        {
            ++exposureSettings;
            if (abortOnExposureSetting)
                *abortOnExposureSetting = true;
            if (exposureScenario == "exposure-setting-failure")
                return POA_ERROR_OPERATION_FAILED;
            return POA_OK;
        }
        if (config == POA_USB_BANDWIDTH_LIMIT)
            return POA_OK;
        if (configScenario && (config == POA_COOLER || config == POA_HEATER_POWER ||
                               config == POA_FAN_POWER || config == POA_GAIN || config == POA_TARGET_TEMP))
        {
            controlWrites.push_back(config);
            if (config == POA_COOLER)
                coolerState = value.boolValue;
            return POA_OK;
        }
        assert(config == POA_GUIDE_NORTH || config == POA_GUIDE_SOUTH ||
               config == POA_GUIDE_WEST || config == POA_GUIDE_EAST);
        const size_t index = guideCommands.size();
        guideCommands.push_back({config, value.boolValue});
        for (const auto failed : failedCommands)
            if (index == failed)
                return POA_ERROR_OPERATION_FAILED;
        return POA_OK;
    }

    POAErrors POAGetConfig(int id, POAConfig config, POAConfigValue *value, POABool *isAuto)
    {
        if (id == cameraID && config == POA_TEMPERATURE)
        {
            value->floatValue = 20.0;
            *isAuto = POA_FALSE;
            return POA_OK;
        }
        if (configScenario && id == cameraID)
        {
            *isAuto = POA_FALSE;
            if (config == POA_COOLER)
                value->boolValue = coolerState;
            else if (config == POA_GAIN)
                value->intValue = 10;
            else if (config == POA_HEATER_POWER || config == POA_FAN_POWER)
                value->intValue = 0;
            else
                return POA_ERROR_INVALID_CONFIG;
            return POA_OK;
        }
        if ((exposureScenario == "exposure-read-failure" || exposureScenario == "abort-read" ||
                exposureScenario == "exposure-success") &&
                id == cameraID && config == POA_EXP)
        {
            value->floatValue = 0.01;
            *isAuto = POA_FALSE;
            return POA_OK;
        }
        unexpected(__func__);
    }
    POAErrors POAGetConfigAttributes(int id, int index, POAConfigAttributes *attributes)
    {
        assert(id == cameraID);
        if (configScenario)
        {
            if (index < 0 || index >= 3)
                return POA_ERROR_INVALID_INDEX;
            *attributes = {};
            attributes->isWritable = POA_TRUE;
            attributes->isReadable = POA_TRUE;
            attributes->isSupportAuto = index == 1 ? POA_TRUE : POA_FALSE;
            attributes->valueType = VAL_INT;
            attributes->minValue.intValue = 0;
            attributes->maxValue.intValue = 100;
            const POAConfig configs[] = {POA_GAIN, POA_HEATER_POWER, POA_FAN_POWER};
            const char *names[] = {"Gain", "HeaterPower", "FanPower"};
            attributes->configID = configs[index];
            std::snprintf(attributes->szConfName, sizeof(attributes->szConfName), "%s", names[index]);
            return POA_OK;
        }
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
    POAErrors POAGetCameraState(int id, POACameraState *state)
    {
        if (isStreamScenario() && id == cameraID)
        {
            *state = STATE_OPENED;
            return POA_OK;
        }
        unexpected(__func__);
    }
    POAErrors POAGetDroppedImagesCount(int id, int *count)
    {
        if (isStreamScenario() && id == cameraID)
        {
            *count = 0;
            return POA_OK;
        }
        unexpected(__func__);
    }
    POAErrors POAGetImageStartPos(int id, int *x, int *y)
    {
        if (isStreamScenario() && id == cameraID)
        {
            *x = 0;
            *y = 0;
            return POA_OK;
        }
        unexpected(__func__);
    }
    POAErrors POASetImageStartPos(int id, int x, int y)
    {
        if (isStreamScenario() && id == cameraID && x == 0 && y == 0)
            return POA_OK;
        unexpected(__func__);
    }
    POAErrors POAStartExposure(int id, POABool single)
    {
        assert(id == cameraID);
        if (isStreamScenario())
        {
            assert(single == POA_FALSE);
            return POA_OK;
        }
        assert(single == POA_TRUE);
        ++exposureStarts;
        if (abortOnExposureStart)
            *abortOnExposureStart = true;
        else if (exposureScenario == "exposure-start-failure")
            return POA_ERROR_OPERATION_FAILED;
        else
            assert(!exposureScenario.empty());
        return POA_OK;
    }
    POAErrors POAImageReady(int id, POABool *ready)
    {
        assert(id == cameraID);
        if (exposureScenario == "exposure-ready-failure")
            return POA_ERROR_DEVICE_NOT_FOUND;
        if (exposureScenario == "exposure-read-failure" || exposureScenario == "abort-read" ||
                exposureScenario == "exposure-success")
        {
            *ready = POA_TRUE;
            return POA_OK;
        }
        if (exposureScenario == "exposure-timeout")
        {
            *ready = POA_FALSE;
            return POA_OK;
        }
        unexpected(__func__);
    }
    POAErrors POAGetImageData(int id, unsigned char *buffer, long size, int)
    {
        assert(id == cameraID);
        if (isStreamScenario())
        {
            std::unique_lock<std::mutex> lock(workerMutex);
            streamReadStarted = true;
            workerCondition.notify_all();
            workerCondition.wait(lock, [] { return releaseStreamRead; });
            return POA_ERROR_OPERATION_FAILED;
        }
        if (exposureScenario == "abort-read")
        {
            assert(abortOnImageRead != nullptr);
            *abortOnImageRead = true;
            return POA_OK;
        }
        if (exposureScenario == "exposure-success")
        {
            assert(buffer != nullptr);
            assert(size > 0);
            std::memset(buffer, 42, static_cast<size_t>(size));
            return POA_OK;
        }
        if (exposureScenario == "exposure-read-failure")
            return POA_ERROR_OPERATION_FAILED;
        unexpected(__func__);
    }
}

int main(int argc, char **argv)
{
    configScenario = argc == 2 && (std::string(argv[1]) == "power-config" ||
                                   std::string(argv[1]) == "power-config-on");
    coolerState = argc == 2 && std::string(argv[1]) == "power-config-on" ? POA_TRUE : POA_FALSE;
    char home[] = "/tmp/playerone-camera-test-XXXXXX";
    assert(mkdtemp(home) != nullptr);
    std::fprintf(stderr, "Test HOME: %s\n", home);
    const std::string config = std::string(home) + "/config.xml";
    const std::string indiDir = std::string(home) + "/.indi";
    assert(mkdir(indiDir.c_str(), 0700) == 0);
    assert(setenv("HOME", home, 1) == 0);
    assert(setenv("INDICONFIG", config.c_str(), 1) == 0);
    if (configScenario)
    {
        FILE *fp = std::fopen(config.c_str(), "w");
        assert(fp != nullptr);
        std::fprintf(fp, "<INDIDriver>\n"
                         "<newSwitchVector device='Test PlayerOne Camera' name='CCD_COOLER'>"
                         "<oneSwitch name='COOLER_ON'>%s</oneSwitch><oneSwitch name='COOLER_OFF'>%s</oneSwitch>"
                         "</newSwitchVector>\n"
                         "<newNumberVector device='Test PlayerOne Camera' name='CCD_CONTROLS'>"
                         "<oneNumber name='Gain'>20</oneNumber><oneNumber name='HeaterPower'>50</oneNumber>"
                         "<oneNumber name='FanPower'>60</oneNumber></newNumberVector>\n"
                         "<newSwitchVector device='Test PlayerOne Camera' name='CCD_CONTROLS_MODE'>"
                         "<oneSwitch name='AUTO_HeaterPower'>On</oneSwitch></newSwitchVector>\n"
                         "<newNumberVector device='Test PlayerOne Camera' name='CCD_TEMPERATURE'>"
                         "<oneNumber name='CCD_TEMPERATURE_VALUE'>-10</oneNumber></newNumberVector>\n"
                         "</INDIDriver>\n", coolerState == POA_TRUE ? "Off" : "On",
                     coolerState == POA_TRUE ? "On" : "Off");
        assert(std::fclose(fp) == 0);
    }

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
    if (configScenario)
        std::remove((config + ".default").c_str());
    assert(rmdir(indiDir.c_str()) == 0);
    assert(rmdir(home) == 0);
    return 0;
}
