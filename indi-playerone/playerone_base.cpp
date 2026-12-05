/*
    PlayerOne CCD Driver (Based on ASI CCD Driver)

    Copyright (C) 2015 Jasem Mutlaq (mutlaqja@ikarustech.com)
    Copyright (C) 2018 Leonard Bottleman (leonard@whiteweasel.net)
    Copyright (C) 2021 Pawel Soja (kernel32.pl@gmail.com)
    Copyright (C) 2021 Hiroshi Saito (hiro3110g@gmail.com)
    Copyright (C) 2023 Jarno Paananen (jarno.paananen@gmail.com)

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

#include "playerone_base.h"
#include "playerone_helpers.h"

#include "config.h"

#include <stream/streammanager.h>
#include <indielapsedtimer.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>
#include <vector>
#include <map>
#include <unistd.h>
#include <thread>
#include <chrono>

#define MAX_EXP_RETRIES         3
#define VERBOSE_EXPOSURE        3
#define TEMP_TIMER_MS           1000 /* Temperature polling time (ms) */
#define TEMP_THRESHOLD          .25  /* Differential temperature threshold (C)*/
#define GUIDE_STOP_RETRY_MS     1000
#define EXPOSURE_TIMEOUT_MARGIN_MS 30000
#define WORKER_STOP_TIMEOUT_MS  10000

#define CONTROL_TAB "Controls"

static bool warn_roi_height = true;
static bool warn_roi_width = true;
static thread_local POABase *streamingWorker = nullptr;

namespace
{
class StreamingWorkerScope
{
    public:
        explicit StreamingWorkerScope(POABase *camera) : mPrevious(streamingWorker)
        {
            streamingWorker = camera;
        }
        ~StreamingWorkerScope()
        {
            streamingWorker = mPrevious;
        }
    private:
        POABase *mPrevious;
};
}

const char *POABase::getBayerString() const
{
    return Helpers::toString(mCameraInfo.bayerPattern);
}

void POABase::workerStreamVideo(const std::atomic_bool &isAbortToQuit)
{
    StreamingWorkerScope workerScope(this);
    if (isAbortToQuit)
        return;
    double lastExposure = mStreamExposureS.load(std::memory_order_relaxed);
    POAErrors ret = POAStartExposure(mCameraInfo.cameraID, POA_FALSE); // start video exposure
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to start video capture (%s).", Helpers::toString(ret));
        Streamer->setStream(false);
        return;
    }

    uint8_t *targetFrame = PrimaryCCD.getFrameBuffer();
    uint32_t totalBytes  = PrimaryCCD.getFrameBufferSize();
    constexpr int minimumReadWaitMs = 5000;
    constexpr uint32_t maxConsecutiveReadFailures = 3;
    auto getReadWaitMs = [minimumReadWaitMs](double exposure)
    {
        return std::max(minimumReadWaitMs, static_cast<int>((exposure * 1000.0) + 500));
    };
    int waitMS = getReadWaitMs(lastExposure);
    double currentExposure;

    if (targetFrame == nullptr || totalBytes == 0)
    {
        LOGF_ERROR("Invalid video frame buffer: address=%p, size=%u.", targetFrame, totalBytes);
        ret = POAStopExposure(mCameraInfo.cameraID);
        mStreamStopResult = ret;
        if (ret != POA_OK)
            LOGF_ERROR("Failed to stop video capture (%s).", Helpers::toString(ret));
        Streamer->setStream(false);
        return;
    }

    const auto streamStartTime = std::chrono::steady_clock::now();
    auto lastFrameTime = streamStartTime;
    uint64_t frameAttempts = 0;
    uint64_t framesReceived = 0;
    uint32_t consecutiveReadFailures = 0;
    bool streamFailed = false;
    while (!isAbortToQuit)
    {
        ++frameAttempts;
        const auto readStartTime = std::chrono::steady_clock::now();
        ret = POAGetImageData(mCameraInfo.cameraID, targetFrame, totalBytes, waitMS);
        const auto readEndTime = std::chrono::steady_clock::now();
        const double readDuration = std::chrono::duration<double>(readEndTime - readStartTime).count();
        if (ret != POA_OK)
        {
            if (isAbortToQuit)
                break;

            const bool mayBeTransient = ret == POA_ERROR_TIMEOUT || ret == POA_ERROR_OPERATION_FAILED;
            const bool waitedForTimeout = readDuration >= (waitMS * 0.9 / 1000.0);
            POACameraState cameraState = STATE_CLOSED;
            const POAErrors stateRet = POAGetCameraState(mCameraInfo.cameraID, &cameraState);

            if (!mayBeTransient || !waitedForTimeout || stateRet != POA_OK ||
                    cameraState != STATE_EXPOSING)
            {
                const double elapsed = std::chrono::duration<double>(readEndTime - streamStartTime).count();
                int droppedImages = -1;
                const POAErrors droppedRet = POAGetDroppedImagesCount(mCameraInfo.cameraID, &droppedImages);
                LOGF_ERROR("Failed to read video data (%s): attempt=%llu, elapsed=%.3fs, "
                           "read=%.3fs, format=%s, exposure=%.6fs, wait=%dms, buffer=%u bytes, "
                           "camera_state=%d (query=%s), dropped_images=%d (query=%s).",
                           Helpers::toString(ret), static_cast<unsigned long long>(frameAttempts),
                           elapsed, readDuration, Helpers::toString(mCurrentVideoFormat), lastExposure, waitMS,
                           totalBytes, static_cast<int>(cameraState), Helpers::toString(stateRet),
                           droppedImages, Helpers::toString(droppedRet));
                streamFailed = true;
                break;
            }

            ++consecutiveReadFailures;
            int droppedImages = -1;
            const POAErrors droppedRet = POAGetDroppedImagesCount(mCameraInfo.cameraID, &droppedImages);
            LOGF_WARN("Video frame read delayed (%s): attempt=%llu, read=%.3fs, consecutive=%u/%u, "
                      "format=%s, exposure=%.6fs, wait=%dms, dropped_images=%d (query=%s).",
                      Helpers::toString(ret), static_cast<unsigned long long>(frameAttempts),
                      readDuration, consecutiveReadFailures, maxConsecutiveReadFailures,
                      Helpers::toString(mCurrentVideoFormat), lastExposure, waitMS,
                      droppedImages, Helpers::toString(droppedRet));
            if (consecutiveReadFailures >= maxConsecutiveReadFailures)
            {
                LOGF_ERROR("Stopping video stream after %u consecutive frame read failures.",
                           consecutiveReadFailures);
                streamFailed = true;
                break;
            }

            std::unique_lock<std::mutex> waitLock(mExposureMutex);
            mExposureWakeup.wait_for(waitLock, std::chrono::milliseconds(100), [&isAbortToQuit]()
            {
                return isAbortToQuit.load();
            });
            continue;
        }

        consecutiveReadFailures = 0;
        const auto now = std::chrono::steady_clock::now();
        ++framesReceived;
        if (framesReceived == 1)
            LOGF_DEBUG("First video frame received after %.3fs (read=%.3fs, exposure=%.6fs, wait=%dms, buffer=%u bytes).",
                       std::chrono::duration<double>(now - streamStartTime).count(), readDuration,
                       lastExposure, waitMS, totalBytes);
        else if (framesReceived <= 10 || framesReceived % 100 == 0)
            LOGF_DEBUG("Video frame #%llu received, interval %.3fs, read=%.3fs (exposure=%.6fs).",
                       static_cast<unsigned long long>(framesReceived),
                       std::chrono::duration<double>(now - lastFrameTime).count(),
                       readDuration, lastExposure);
        lastFrameTime = now;

        currentExposure = mStreamExposureS.load(std::memory_order_relaxed);
        if (currentExposure != lastExposure)
        {
            const double expoS = static_cast<double>(currentExposure * 0.95);
            ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_EXP, expoS, POA_FALSE);
            if (ret != POA_OK)
            {
                LOGF_ERROR("Failed to update exposure (%s).", Helpers::toString(ret));
            }
            else
            {
                LOGF_INFO("Streaming exposure updated: %.5f", currentExposure);
                waitMS = getReadWaitMs(currentExposure);
                lastExposure = currentExposure;
            }
        }

        if (mCurrentVideoFormat == POA_RGB24)
            for (uint32_t i = 0; i < totalBytes; i += 3)
                std::swap(targetFrame[i], targetFrame[i + 2]);

        Streamer->newFrame(targetFrame, totalBytes);
    }

    // stop video capture
    ret = POAStopExposure(mCameraInfo.cameraID);
    mStreamStopResult = ret;
    if (ret != POA_OK)
        LOGF_ERROR("Failed to stop video capture (%s).", Helpers::toString(ret));
    if (streamFailed)
        Streamer->setStream(false);
}

void POABase::workerBlinkExposure(const std::atomic_bool &isAbortToQuit, int blinks, float duration)
{
    if (blinks <= 0)
        return;

    POAErrors ret;
    double expoS = static_cast<double>(duration);

    LOGF_DEBUG("Blinking %ld time(s) before exposure.", blinks);

    ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_EXP, expoS, POA_FALSE);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to set blink exposure to %.6fs (%s).", expoS, Helpers::toString(ret));
        return;
    }

    do
    {
        // start single shot exposure
        ret = POAStartExposure(mCameraInfo.cameraID, POA_TRUE);
        if (ret != POA_OK)
        {
            LOGF_ERROR("Failed to start blink exposure (%s).", Helpers::toString(ret));
            break;
        }

        POACameraState status;
        do
        {
            if (isAbortToQuit)
                return;

            std::unique_lock<std::mutex> stateLock(mExposureMutex);
            mExposureWakeup.wait_for(stateLock, std::chrono::milliseconds(100), [&isAbortToQuit](){ return isAbortToQuit.load(); });

            ret = POAGetCameraState(mCameraInfo.cameraID, &status);
        }
        while (ret == POA_OK && status == STATE_EXPOSING);

        POABool isReady = POA_FALSE;
        ret = POAImageReady(mCameraInfo.cameraID, &isReady);

        if (!isReady)
        {
            LOGF_ERROR("Blink exposure failed, status %d (%s).", status, Helpers::toString(ret));
            LOGF_ERROR("Blink exposure failed (%s).", Helpers::toString(ret));
            break;
        }
    }
    while (--blinks > 0);

    if (blinks > 0)
        LOGF_WARN("%ld blink exposure(s) NOT done.", blinks);
}

void POABase::workerExposure(const std::atomic_bool &isAbortToQuit, float duration, uint64_t generation)
{
    POAErrors ret;
    const auto shouldStop = [&isAbortToQuit]()
    {
        return isAbortToQuit.load();
    };

    workerBlinkExposure(
        isAbortToQuit,
        BlinkNP[BLINK_COUNT   ].getValue(),
        BlinkNP[BLINK_DURATION].getValue()
    );

    if (isAbortToQuit)
        return;

    PrimaryCCD.setExposureDuration(duration);

    LOGF_INFO("StartExposure->setexp : %.3fs", duration);
    ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_EXP, static_cast<double>(duration), POA_FALSE);
    if(ret != POA_OK)
    {
        LOGF_ERROR("Failed to set exposure duration (%s)", Helpers::toString(ret));
        mFailedExposureGeneration.store(generation);
        return;
    }

    // Try exposure for MAX_EXP_RETRIES times
    for (int i = 0; i < MAX_EXP_RETRIES; i++)
    {
        if (isAbortToQuit)
            return;
        ret = POAStartExposure(mCameraInfo.cameraID, POA_TRUE); // one shot exposure

        if (ret == POA_OK)
            break;

        LOGF_WARN("Failed to start exposure, next try (%d)/%d", i, MAX_EXP_RETRIES);
        std::unique_lock<std::mutex> retryLock(mExposureMutex);
        mExposureWakeup.wait_for(retryLock, std::chrono::milliseconds(100), shouldStop);
        if (isAbortToQuit)
            return;
    }

    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to start exposure after %d try", MAX_EXP_RETRIES);
        mFailedExposureGeneration.store(generation);
        return;
    }

    INDI::ElapsedTimer exposureTimer;

    if (duration > VERBOSE_EXPOSURE)
        LOGF_INFO("Taking a %g seconds frame...", duration);

    if (!waitForImageReady(isAbortToQuit, duration, exposureTimer, generation))
        return;

    PrimaryCCD.setExposureLeft(0.0);
    if (PrimaryCCD.getExposureDuration() > VERBOSE_EXPOSURE)
        LOG_INFO("Exposure done, downloading image...");

    if (grabImage(duration, isAbortToQuit) != 0 && !isAbortToQuit)
        mFailedExposureGeneration.store(generation);
}

bool POABase::waitForImageReady(const std::atomic_bool &isAbortToQuit, float duration,
                                INDI::ElapsedTimer &exposureTimer, uint64_t generation)
{
    const auto shouldStop = [&isAbortToQuit]()
    {
        return isAbortToQuit.load();
    };
    const auto longDelay   = std::chrono::milliseconds(1000);
    const auto mediumDelay = std::chrono::milliseconds(100);
    const auto shortDelay  = std::chrono::milliseconds(1);

    float timeLeft;

    std::unique_lock<std::mutex> lock(mExposureMutex);

    POABool isReady = POA_FALSE;
    while (!isAbortToQuit)
    {
        isReady = POA_FALSE;
        const POAErrors ret = POAImageReady(mCameraInfo.cameraID, &isReady);
        if (isAbortToQuit)
            return false;
        if (ret != POA_OK || exposureTimedOut(duration, exposureTimer.elapsed()))
        {
            if (ret != POA_OK)
                LOGF_ERROR("Failed to check image readiness (%s).", Helpers::toString(ret));
            else
                LOG_ERROR("Timed out waiting for the exposed image.");
            const POAErrors stopResult = POAStopExposure(mCameraInfo.cameraID);
            if (stopResult != POA_OK)
                LOGF_ERROR("Failed to stop exposure (%s).", Helpers::toString(stopResult));
            mFailedExposureGeneration.store(generation);
            return false;
        }
        if (ret == POA_OK && isReady == POA_TRUE)
            break;

        timeLeft = std::max(duration - exposureTimer.elapsed() / 1000.0, 0.0);
        if (timeLeft > 0)
            PrimaryCCD.setExposureLeft(timeLeft);

        if (timeLeft > 1.1)
            mExposureWakeup.wait_for(lock, longDelay, shouldStop);
        else if (timeLeft > 0.2)
            mExposureWakeup.wait_for(lock, mediumDelay, shouldStop);
        else
            mExposureWakeup.wait_for(lock, shortDelay, shouldStop);
    }

    return !isAbortToQuit;
}

void POABase::publishExposureFailure()
{
    const uint64_t generation = mFailedExposureGeneration.exchange(0);
    if (generation != 0 && generation == mExposureGeneration.load())
        PrimaryCCD.setExposureFailed();
}

bool POABase::exposureTimedOut(float duration, int64_t elapsedMs)
{
    return elapsedMs >= static_cast<double>(duration) * 1000.0 + EXPOSURE_TIMEOUT_MARGIN_MS;
}

///////////////////////////////////////////////////////////////////////
/// Generic constructor
///////////////////////////////////////////////////////////////////////
POABase::POABase()
{
    setVersion(PLAYERONE_VERSION_MAJOR, PLAYERONE_VERSION_MINOR);
    mGuideWE.timer.setSingleShot(true);
    mGuideNS.timer.setSingleShot(true);
}

POABase::~POABase()
{
    if (isConnected())
    {
        if (!Disconnect())
        {
            LOG_ERROR("Completing camera shutdown before destroying the device.");
            while (!stopWorker(std::chrono::milliseconds(WORKER_STOP_TIMEOUT_MS)))
                LOG_ERROR("Camera worker is still running; device destruction remains blocked.");
            if (!Disconnect())
            {
                LOG_ERROR("Unable to stop streaming during device destruction; closing the camera.");
                mTimerTemperature.stop();
                if (!isSimulation())
                {
                    const POAErrors ret = POACloseCamera(mCameraInfo.cameraID);
                    if (ret != POA_OK)
                        LOGF_ERROR("Failed to close camera (%s).", Helpers::toString(ret));
                }
            }
        }
    }
}

const char *POABase::getDefaultName()
{
    return "PlayerOne CCD";
}

void POABase::ISGetProperties(const char *dev)
{
    INDI::CCD::ISGetProperties(dev);
}

bool POABase::initProperties()
{
    INDI::CCD::initProperties();

    // Add Debug Control.
    addDebugControl();

    CoolerSP[0].fill("COOLER_ON",  "ON",  ISS_OFF);
    CoolerSP[1].fill("COOLER_OFF", "OFF", ISS_ON);
    CoolerSP.fill(getDeviceName(), "CCD_COOLER", "Cooler", MAIN_CONTROL_TAB, IP_WO, ISR_1OFMANY, 0, IPS_IDLE);

    CoolerNP[0].fill("CCD_COOLER_VALUE", "Cooling Power (%)", "%+06.2f", 0., 1., .2, 0.0);
    CoolerNP.fill(getDeviceName(), "CCD_COOLER_POWER", "Cooling Power", MAIN_CONTROL_TAB, IP_RO, 60, IPS_IDLE);

    ControlNP.fill(getDeviceName(), "CCD_CONTROLS",      "Controls", CONTROL_TAB, IP_RW, 60, IPS_IDLE);
    ControlSP.fill(getDeviceName(), "CCD_CONTROLS_MODE", "Set Auto", CONTROL_TAB, IP_RW, ISR_NOFMANY, 60, IPS_IDLE);

    FlipSP[FLIP_HORIZONTAL].fill("FLIP_HORIZONTAL", "Horizontal", ISS_OFF);
    FlipSP[FLIP_VERTICAL].fill("FLIP_VERTICAL", "Vertical", ISS_OFF);
    FlipSP.fill(getDeviceName(), "FLIP", "Flip", CONTROL_TAB, IP_RW, ISR_NOFMANY, 60, IPS_IDLE);

    VideoFormatSP.fill(getDeviceName(), "CCD_VIDEO_FORMAT", "Format", CONTROL_TAB, IP_RW, ISR_1OFMANY, 60, IPS_IDLE);

    BlinkNP[BLINK_COUNT   ].fill("BLINK_COUNT",    "Blinks before exposure", "%2.0f", 0, 100, 1.000, 0);
    BlinkNP[BLINK_DURATION].fill("BLINK_DURATION", "Blink duration",         "%2.3f", 0,  60, 0.001, 0);
    BlinkNP.fill(getDeviceName(), "BLINK", "Blink", CONTROL_TAB, IP_RW, 60, IPS_IDLE);

    BayerTP[2].setText(getBayerString());

    ADCDepthNP[0].fill("BITS", "Bits", "%2.0f", 0, 32, 1, mCameraInfo.bitDepth);
    ADCDepthNP.fill(getDeviceName(), "ADC_DEPTH", "ADC Depth", IMAGE_INFO_TAB, IP_RO, 60, IPS_IDLE);

    SDKVersionSP[0].fill("VERSION", "Version", POAGetSDKVersion());
    SDKVersionSP.fill(getDeviceName(), "SDK", "SDK", INFO_TAB, IP_RO, 60, IPS_IDLE);

    SerialNumberTP[0].fill("SN#", "SN#", mSerialNumber);
    SerialNumberTP.fill(getDeviceName(), "Serial Number", "Serial Number", INFO_TAB, IP_RO, 60, IPS_IDLE);

    NicknameTP[0].fill("nickname", "nickname", mNickname);
    NicknameTP.fill(getDeviceName(), "NICKNAME", "Nickname", INFO_TAB, IP_RW, 60, IPS_IDLE);

    int maxBin = 1;

    for (const auto &supportedBin : mCameraInfo.bins)
    {
        if (supportedBin != 0)
            maxBin = supportedBin;
        else
            break;
    }

    PrimaryCCD.setMinMaxStep("CCD_EXPOSURE", "CCD_EXPOSURE_VALUE", 0, 3600, 1, false);
    PrimaryCCD.setMinMaxStep("CCD_BINNING", "HOR_BIN", 1, maxBin, 1, false);
    PrimaryCCD.setMinMaxStep("CCD_BINNING", "VER_BIN", 1, maxBin, 1, false);

    uint32_t cap = 0;

    if (maxBin > 1)
        cap |= CCD_CAN_BIN;

    if (mCameraInfo.isHasCooler)
        cap |= CCD_HAS_COOLER;

    //if (mCameraInfo.MechanicalShutter)
    //    cap |= CCD_HAS_SHUTTER;

    if (mCameraInfo.isHasST4Port)
        cap |= CCD_HAS_ST4_PORT;

    if (mCameraInfo.isColorCamera)
        cap |= CCD_HAS_BAYER;

    cap |= CCD_CAN_ABORT;
    cap |= CCD_CAN_SUBFRAME;
    cap |= CCD_HAS_STREAMING;

    SetCCDCapability(cap);

    addAuxControls();

    return true;
}

bool POABase::updateProperties()
{
    INDI::CCD::updateProperties();

    if (isConnected())
    {
        // Let's get parameters now from CCD
        setupParams();

        if (HasCooler())
        {
            defineProperty(CoolerNP);
            loadConfig(true, CoolerNP.getName());
            POABool coolerEnabled = POA_FALSE;
            const POAErrors coolerResult = Helpers::GetConfig(mCameraInfo.cameraID, POA_COOLER, coolerEnabled);
            if (coolerResult == POA_OK)
            {
                CoolerSP[0].setState(coolerEnabled == POA_TRUE ? ISS_ON : ISS_OFF);
                CoolerSP[1].setState(coolerEnabled == POA_TRUE ? ISS_OFF : ISS_ON);
                CoolerSP.setState(coolerEnabled == POA_TRUE ? IPS_BUSY : IPS_IDLE);
            }
            else
            {
                LOGF_ERROR("Failed to read cooler state (%s).", Helpers::toString(coolerResult));
                CoolerSP.setState(IPS_ALERT);
            }
            defineProperty(CoolerSP);
            loadConfig(true, CoolerSP.getName());
        }
        // Even if there is no cooler, we define temperature property as READ ONLY
        else
        {
            TemperatureNP.setPermission(IP_RO);
            defineProperty(TemperatureNP);
        }

        if (!ControlNP.isEmpty())
        {
            defineProperty(ControlNP);
            loadConfig(true, ControlNP.getName());
        }

        if (!ControlSP.isEmpty())
        {
            defineProperty(ControlSP);
            loadConfig(true, ControlSP.getName());
        }

        if (hasFlipControl())
        {
            defineProperty(FlipSP);
            loadConfig(true, FlipSP.getName());
        }

        if (!VideoFormatSP.isEmpty())
        {
            defineProperty(VideoFormatSP);

            // Try to set 16bit RAW by default.
            // It can get be overwritten by config value.
            // If config fails, we try to set 16 if exists.
            if (loadConfig(true, VideoFormatSP.getName()) == false)
            {
                for (size_t i = 0; i < VideoFormatSP.size(); i++)
                {
                    CaptureFormatSP[i].setState(ISS_OFF);
                    if (mCameraInfo.imgFormats[i] == POA_RAW16)
                    {
                        setVideoFormat(i);
                        CaptureFormatSP[i].setState(ISS_ON);
                        break;
                    }
                }
                CaptureFormatSP.apply();
            }
        }

        defineProperty(BlinkNP);
        defineProperty(ADCDepthNP);
        defineProperty(SDKVersionSP);
        if (!mSerialNumber.empty())
        {
            defineProperty(SerialNumberTP);
            defineProperty(NicknameTP);
        }
        if (!SensorModeSP.isEmpty())
            defineProperty(SensorModeSP);
    }
    else
    {
        if (HasCooler())
        {
            deleteProperty(CoolerNP);
            deleteProperty(CoolerSP);
        }
        else
            deleteProperty(TemperatureNP);

        if (!ControlNP.isEmpty())
            deleteProperty(ControlNP);

        if (!ControlSP.isEmpty())
            deleteProperty(ControlSP);

        if (hasFlipControl())
            deleteProperty(FlipSP);

        if (!VideoFormatSP.isEmpty())
            deleteProperty(VideoFormatSP);

        deleteProperty(BlinkNP);
        deleteProperty(SDKVersionSP);
        if (!mSerialNumber.empty())
        {
            deleteProperty(SerialNumberTP);
            deleteProperty(NicknameTP);
        }
        deleteProperty(ADCDepthNP);

        if (!SensorModeSP.isEmpty())
            deleteProperty(SensorModeSP);
    }

    return true;
}

bool POABase::Connect()
{
    LOGF_DEBUG("Attempting to open %s...", mCameraName.c_str());

    POAErrors ret = POA_OK;

    if (isSimulation() == false)
        ret = POAOpenCamera(mCameraInfo.cameraID);

    if (ret != POA_OK)
    {
        LOGF_ERROR("Error connecting to the CCD (%s).", Helpers::toString(ret));
        return false;
    }

    if (isSimulation() == false)
        ret = POAInitCamera(mCameraInfo.cameraID);

    if (ret != POA_OK)
    {
        LOGF_ERROR("Error Initializing the CCD (%s).", Helpers::toString(ret));
        return false;
    }

    mTimerTemperature.callOnTimeout(std::bind(&POABase::temperatureTimerTimeout, this));
    mTimerTemperature.start(TEMP_TIMER_MS);

    LOG_INFO("Setting intital bandwidth to AUTO on connection.");
    long bandwidth = 40;
    if ((ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_USB_BANDWIDTH_LIMIT, bandwidth, POA_FALSE)) != POA_OK)
    {
        LOGF_ERROR("Failed to set initial bandwidth (%s).", Helpers::toString(ret));
    }
    /* Success! */
    LOG_INFO("CCD is online. Retrieving basic data.");

    return true;
}

bool POABase::Disconnect()
{
    LOGF_DEBUG("Closing %s...", mCameraName.c_str());
    ++mExposureGeneration;

    const bool guideNSStopped = stopGuidePulse(mGuideNS, false);
    const bool guideWEStopped = stopGuidePulse(mGuideWE, false);
    if (!guideNSStopped || !guideWEStopped)
        LOG_ERROR("Could not stop ST4 guiding before disconnecting. Check the mount's guide inputs.");
    if (!stopWorker(std::chrono::milliseconds(WORKER_STOP_TIMEOUT_MS)))
        return false;
    if (!Streamer->setStream(false))
    {
        LOG_ERROR("Failed to stop streaming; camera remains open.");
        return false;
    }
    mTimerTemperature.stop();

    if (isSimulation() == false)
    {
        POAStopExposure(mCameraInfo.cameraID);
        POACloseCamera(mCameraInfo.cameraID);
    }

    LOG_INFO("Camera is offline.");

    setConnected(false, IPS_IDLE);
    return true;
}

void POABase::setupParams()
{
    int piNumberOfControls = 0;
    POAErrors ret = POAGetConfigsCount(mCameraInfo.cameraID, &piNumberOfControls);

    if (ret != POA_OK)
        LOGF_ERROR("Failed to get number of controls (%s).", Helpers::toString(ret));

    createControls(piNumberOfControls);

    if (HasCooler())
    {
        POAConfigAttributes pCtrlCaps;
        ret = POAGetConfigAttributes(mCameraInfo.cameraID, POA_TARGET_TEMP, &pCtrlCaps);
        if (ret == POA_OK)
        {
            CoolerNP[0].setMinMax(pCtrlCaps.minValue.intValue, pCtrlCaps.maxValue.intValue);
            CoolerNP[0].setValue(pCtrlCaps.defaultValue.intValue);
        }
    }

    int modeCount = 0;
    if (POA_OK == POAGetSensorModeCount(mCameraInfo.cameraID, &modeCount) && modeCount > 0)
    {
        SensorModeSP.resize(modeCount);
        char propertyName[16] = {0};
        for (int i = 0; i < modeCount; ++i)
        {
            POASensorModeInfo info;
            POAGetSensorModeInfo(mCameraInfo.cameraID, i, &info);
            snprintf(propertyName, sizeof(propertyName) - 1, "MODE_%d", i);
            SensorModeSP[i].fill(propertyName, info.name, ISS_OFF);
        }
        SensorModeSP.fill(getDeviceName(), "SENSOR_MODE", "Sensor Mode", CONTROL_TAB, IP_RW, ISR_1OFMANY, 60, IPS_IDLE);

        int mode;
        if (POA_OK == POAGetSensorMode(mCameraInfo.cameraID, &mode) && mode >= 0 && mode < modeCount - 1)
        {
            SensorModeSP[mode].setState(ISS_ON);
            SensorModeSP.setState(IPS_OK);
        }
    }

    // Set minimum POA_USB_BANDWIDTH_LIMIT on ARM
#ifdef LOW_USB_BANDWIDTH
    for (int j = 0; j < piNumberOfControls; j++)
    {
        POAConfigAttributes pCtrlCaps;
        POAGetConfigAttributes(mCameraInfo.cameraID, j, &pCtrlCaps);

        if (pCtrlCaps.configID == POA_USB_BANDWIDTH_LIMIT)
        {
            LOGF_DEBUG("setupParams->set USB %d", pCtrlCaps.minValue.intValue);

            long bandwidth = pCtrlCaps.minValue.intValue;
            Helpers::SetConfig(mCameraInfo.cameraID, POA_USB_BANDWIDTH_LIMIT, bandwidth, POA_FALSE);
            break;
        }
    }
#endif

    // Get Image Format
    int w = 0, h = 0, bin = 0;
    POAImgFormat imgType;

    ret = POAGetROIFormat(mCameraInfo.cameraID, &w, &h, &bin, &imgType);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to get ROI format (%s).", Helpers::toString(ret));
    }

    LOGF_DEBUG("CCD ID: %d Width: %d Height: %d Binning: %dx%d Image Type: %d",
               mCameraInfo.cameraID, w, h, bin, bin, imgType);

    // Get video format and bit depth
    int bit_depth = 8;

    switch (imgType)
    {
        case POA_RAW16:
            bit_depth = 16;
            break;

        default:
            break;
    }

    VideoFormatSP.resize(0);
    for (const auto &videoFormat : mCameraInfo.imgFormats)
    {
        if (videoFormat == POA_END)
            break;

        INDI::WidgetSwitch node;
        node.fill(
            Helpers::toString(videoFormat),
            Helpers::toPrettyString(videoFormat),
            videoFormat == imgType ? ISS_ON : ISS_OFF
        );

        node.setAux(const_cast<POAImgFormat*>(&videoFormat));
        VideoFormatSP.push(std::move(node));
        CaptureFormat format = {Helpers::toString(videoFormat),
                                Helpers::toPrettyString(videoFormat),
                                static_cast<uint8_t>((videoFormat == POA_RAW16) ? 16 : 8),
                                videoFormat == imgType
                               };
        addCaptureFormat(format);
    }

    auto x_pixel_size = mCameraInfo.pixelSize;
    auto y_pixel_size = mCameraInfo.pixelSize;

    auto maxWidth = mCameraInfo.maxWidth;
    auto maxHeight = mCameraInfo.maxHeight;

#if 0
    // JM 2019-04-22
    // We need to restrict width to width % 8 = 0
    // and height to height % 2 = 0;
    // Check this thread for discussion:
    // https://www.indilib.org/forum/ccds-dslrs/4956-indi-asi-driver-bug-causes-false-binned-images.html
    int maxBin = 1;
    for (int i = 0; i < 16; i++)
    {
        if (mCameraInfo.SupportedBins[i] != 0)
            maxBin = mCameraInfo.SupportedBins[i];
        else
            break;
    }

    maxWidth  = ((maxWidth / maxBin) - ((maxWidth / maxBin) % 8)) * maxBin;
    maxHeight = ((maxHeight / maxBin) - ((maxHeight / maxBin) % 2)) * maxBin;
#endif

    SetCCDParams(maxWidth, maxHeight, bit_depth, x_pixel_size, y_pixel_size);

    // Let's calculate required buffer
    int nbuf = PrimaryCCD.getXRes() * PrimaryCCD.getYRes() * PrimaryCCD.getBPP() / 8;
    PrimaryCCD.setFrameBufferSize(nbuf);

    long temp = 0;

    ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_TEMPERATURE, temp);
    if (ret != POA_OK)
        LOGF_DEBUG("Failed to get temperature (%s).", Helpers::toString(ret));

    TemperatureNP[0].setValue(temp);
    TemperatureNP.apply();
    LOGF_INFO("The CCD Temperature is %.3f.", TemperatureNP[0].getValue());

    // stop video capture
    ret = POAStopExposure(mCameraInfo.cameraID);
    if (ret != POA_OK)
        LOGF_ERROR("Failed to stop video capture (%s).", Helpers::toString(ret));

    LOGF_DEBUG("setupParams POASetROIFormat (%dx%d,  bin %d, type %d)", maxWidth, maxHeight, 1, imgType);
    POASetROIFormat(mCameraInfo.cameraID, maxWidth, maxHeight, 1, imgType);

    updateRecorderFormat();
    Streamer->setSize(maxWidth, maxHeight);
}

bool POABase::ISNewNumber(const char *dev, const char *name, double values[], char *names[], int n)
{
    POAErrors ret = POA_OK;

    if (dev != nullptr && !strcmp(dev, getDeviceName()))
    {
        if (isConfigLoading() && TemperatureNP.isNameMatch(name))
        {
            LOG_WARN("Ignoring saved temperature setting to avoid changing cooler power on configuration load.");
            return true;
        }

        if (ControlNP.isNameMatch(name))
        {
            std::vector<double> oldValues;
            for (const auto &num : ControlNP)
                oldValues.push_back(num.getValue());

            if (ControlNP.update(values, names, n) == false)
            {
                ControlNP.setState(IPS_ALERT);
                ControlNP.apply();
                return true;
            }

            for (size_t i = 0; i < ControlNP.size(); i++)
            {
                auto numCtrlCap = static_cast<POAConfigAttributes *>(ControlNP[i].getAux());

                if (isConfigLoading() && (numCtrlCap->configID == POA_HEATER_POWER ||
                                          numCtrlCap->configID == POA_FAN_POWER))
                {
                    if (ControlNP[i].getValue() != oldValues[i])
                        LOGF_WARN("Ignoring saved %s setting to avoid changing power on configuration load.",
                                  ControlNP[i].getName());
                    ControlNP[i].setValue(oldValues[i]);
                    continue;
                }

                if (std::abs(ControlNP[i].getValue() - oldValues[i]) < 0.01)
                    continue;

                LOGF_DEBUG("Setting %s=%.2f...", ControlNP[i].getLabel(), ControlNP[i].getValue());

                ret = Helpers::SetConfigAsDouble(mCameraInfo.cameraID, numCtrlCap->configID, ControlNP[i].getValue(), POA_FALSE);

                if (ret != POA_OK)
                {
                    LOGF_ERROR("Failed to set %s=%g (%s).", ControlNP[i].getName(), ControlNP[i].getValue(), Helpers::toString(ret));
                    for (size_t i = 0; i < ControlNP.size(); i++)
                        ControlNP[i].setValue(oldValues[i]);
                    ControlNP.setState(IPS_ALERT);
                    ControlNP.apply();
                    return false;
                }

                // If it was set to numCtrlCap->isSupportAuto value to turn it off
                if (numCtrlCap->isSupportAuto)
                {
                    auto sw = ControlSP.find_if([&numCtrlCap](const INDI::WidgetSwitch & it) -> bool
                    {
                        return static_cast<const POAConfigAttributes *>(it.getAux())->configID == numCtrlCap->configID;
                    });

                    if (sw != ControlSP.end())
                        sw->setState(ISS_OFF);

                    ControlSP.apply();
                }
            }

            ControlNP.setState(IPS_OK);
            ControlNP.apply();
            saveConfig(true, ControlNP.getName());
            return true;
        }

        if (BlinkNP.isNameMatch(name))
        {
            BlinkNP.setState(BlinkNP.update(values, names, n) ? IPS_OK : IPS_ALERT);
            BlinkNP.apply();
            saveConfig(true, BlinkNP.getName());
            return true;
        }
    }

    // Apply STREAMING_EXPOSURE (and everything else) in the base class first,
    // then publish the new target exposure for the streaming worker thread.
    const bool result = INDI::CCD::ISNewNumber(dev, name, values, names, n);

    if (Streamer && dev != nullptr && !strcmp(dev, getDeviceName()) &&
            name != nullptr && !strcmp(name, "STREAMING_EXPOSURE"))
        mStreamExposureS.store(Streamer->getTargetExposure(), std::memory_order_relaxed);

    return result;
}

bool POABase::ISNewSwitch(const char *dev, const char *name, ISState *states, char *names[], int n)
{
    if (dev != nullptr && !strcmp(dev, getDeviceName()))
    {
        if (ControlSP.isNameMatch(name))
        {
            std::vector<ISState> oldStates;
            for (const auto &sw : ControlSP)
                oldStates.push_back(sw.getState());
            if (ControlSP.update(states, names, n) == false)
            {
                ControlSP.setState(IPS_ALERT);
                ControlSP.apply();
                return true;
            }

            for (size_t i = 0; i < ControlSP.size(); ++i)
            {
                auto &sw = ControlSP[i];
                auto swCtrlCap  = static_cast<POAConfigAttributes *>(sw.getAux());
                if (isConfigLoading() && (swCtrlCap->configID == POA_HEATER_POWER ||
                                          swCtrlCap->configID == POA_FAN_POWER))
                {
                    if (sw.getState() != oldStates[i])
                        LOGF_WARN("Ignoring saved %s auto setting to avoid changing power on configuration load.",
                                  sw.getName());
                    sw.setState(oldStates[i]);
                    continue;
                }
                POABool swAuto = (sw.getState() == ISS_ON) ? POA_TRUE : POA_FALSE;

                for (auto &num : ControlNP)
                {
                    auto numCtrlCap = static_cast<POAConfigAttributes *>(num.aux0);

                    if (swCtrlCap->configID != numCtrlCap->configID)
                        continue;

                    LOGF_DEBUG("Setting %s=%.2f...", num.label, num.value);

                    POAErrors ret = Helpers::SetConfigAsDouble(mCameraInfo.cameraID, numCtrlCap->configID, num.value, swAuto);
                    if (ret != POA_OK)
                    {
                        LOGF_ERROR("Failed to set %s=%g (%s).", num.name, num.value, Helpers::toString(ret));
                        ControlNP.setState(IPS_ALERT);
                        ControlSP.setState(IPS_ALERT);
                        ControlNP.apply();
                        ControlSP.apply();
                        return false;
                    }
                    numCtrlCap->isSupportAuto = swAuto;
                    break;
                }
            }

            ControlSP.setState(IPS_OK);
            ControlSP.apply();
            return true;
        }

        if (FlipSP.isNameMatch(name))
        {
            if (FlipSP.update(states, names, n) == false)
            {
                FlipSP.setState(IPS_ALERT);
                FlipSP.apply();
                return true;
            }

            POAConfig flip = POA_FLIP_NONE;
            if (FlipSP[FLIP_HORIZONTAL].getState() == ISS_ON)
            {
                if (FlipSP[FLIP_VERTICAL].getState() == ISS_ON)
                    flip = POA_FLIP_BOTH;
                else
                    flip = POA_FLIP_HORI;
            }
            else
            {
                if (FlipSP[FLIP_VERTICAL].getState() == ISS_ON)
                    flip = POA_FLIP_VERT;
            }

            POABool value = POA_TRUE; // value will be ignored by SetConfig()
            POAErrors ret = Helpers::SetConfig(mCameraInfo.cameraID, flip, value, POA_FALSE);
            if (ret != POA_OK)
            {
                LOGF_ERROR("Failed to set POA_FLIP=%d (%s).", flip, Helpers::toString(ret));
                FlipSP.setState(IPS_ALERT);
                FlipSP.apply();
                return false;
            }

            // Compensate bayer pattern (effective for RAW data format)
            char bayer[5];
            POABayerCompensationByFlip(flip, bayer, sizeof(bayer));
            BayerTP[2].setText(bayer);

            FlipSP.setState(IPS_OK);
            FlipSP.apply();
            return true;
        }

        /* Cooler */
        if (CoolerSP.isNameMatch(name))
        {
            if (isConfigLoading())
            {
                LOG_WARN("Ignoring saved cooler setting to avoid changing power on configuration load.");
                CoolerSP.apply();
                return true;
            }
            if (!CoolerSP.update(states, names, n))
            {
                CoolerSP.setState(IPS_ALERT);
                CoolerSP.apply();
                return true;
            }

            activateCooler(CoolerSP[0].getState() == ISS_ON);

            return true;
        }

        if (VideoFormatSP.isNameMatch(name))
        {
            if (Streamer->isBusy())
            {
                LOG_ERROR("Cannot change format while streaming/recording.");
                VideoFormatSP.setState(IPS_ALERT);
                VideoFormatSP.apply();
                return true;
            }

            const char *targetFormat = IUFindOnSwitchName(states, names, n);
            int targetIndex = VideoFormatSP.findWidgetIndexByName(targetFormat);

            if (targetIndex == -1)
            {
                LOGF_ERROR("Unable to locate format %s.", targetFormat);
                VideoFormatSP.setState(IPS_ALERT);
                VideoFormatSP.apply();
                return true;
            }

            auto  result = setVideoFormat(targetIndex);
            if (result)
            {
                VideoFormatSP.reset();
                VideoFormatSP[targetIndex].setState(ISS_ON);
                VideoFormatSP.setState(IPS_OK);
                VideoFormatSP.apply();
            }
            return true;
        }

        if (SensorModeSP.isNameMatch(name))
        {
            if (SensorModeSP.update(states, names, n) == false)
            {
                SensorModeSP.setState(IPS_ALERT);
                SensorModeSP.apply();
                return true;
            }

            int mode = SensorModeSP.findOnSwitchIndex();
            SensorModeSP.setState(POASetSensorMode(mCameraInfo.cameraID, mode) == POA_OK ? IPS_OK : IPS_ALERT);
            SensorModeSP.apply();
            saveConfig(SensorModeSP);
            return true;
        }
    }

    return INDI::CCD::ISNewSwitch(dev, name, states, names, n);
}

bool POABase::setVideoFormat(uint8_t index)
{
    if (index == VideoFormatSP.findOnSwitchIndex())
        return true;

    VideoFormatSP.reset();
    VideoFormatSP[index].setState(ISS_ON);

    switch (getImageType())
    {
        case POA_RAW16:
            PrimaryCCD.setBPP(16);
            break;

        default:
            PrimaryCCD.setBPP(8);
            break;
    }

    // When changing video format, reset frame
    UpdateCCDFrame(0, 0, PrimaryCCD.getXRes(), PrimaryCCD.getYRes());

    updateRecorderFormat();

    VideoFormatSP.setState(IPS_OK);
    VideoFormatSP.apply();
    return true;
}

int POABase::SetTemperature(double temperature)
{
    // If there difference, for example, is less than 0.1 degrees, let's immediately return OK.
    // #PS: how will it warm up?
    if (std::abs(temperature - mCurrentTemperature) < TEMP_THRESHOLD)
        return 1;

    if (activateCooler(true) == false)
    {
        LOG_ERROR("Failed to activate cooler.");
        return -1;
    }

    POAErrors ret;
    long temp = static_cast<long>(std::round(temperature));

    ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_TARGET_TEMP, temp, POA_TRUE);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to set temperature (%s).", Helpers::toString(ret));
        return -1;
    }

    // Otherwise, we set the temperature request and we update the status in TimerHit() function.
    mTargetTemperature = temperature;
    LOGF_INFO("Setting temperature to %.2f C.", temperature);
    return 0;
}

bool POABase::activateCooler(bool enable)
{
    POABool value = enable ? POA_TRUE : POA_FALSE;
    POABool current = POA_FALSE;
    POAErrors ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_COOLER, current);
    if (ret == POA_OK && current != value)
        ret = Helpers::SetConfig(mCameraInfo.cameraID, POA_COOLER, value, POA_FALSE);
    if (ret != POA_OK)
    {
        CoolerSP.setState(IPS_ALERT);
        LOGF_ERROR("Failed to activate cooler (%s).", Helpers::toString(ret));
    }
    else
    {
        CoolerSP[0].setState(enable ? ISS_ON  : ISS_OFF);
        CoolerSP[1].setState(enable ? ISS_OFF : ISS_ON);
        CoolerSP.setState(enable ? IPS_BUSY : IPS_IDLE);
    }
    CoolerSP.apply();

    return (ret == POA_OK);
}

bool POABase::StartExposure(float duration)
{
    if (mWorkerStopPending)
    {
        LOG_ERROR("Cannot start exposure while the previous camera worker is stopping.");
        return false;
    }
    mExposureRetry = 0;
    const uint64_t generation = ++mExposureGeneration;
    mWorker.start(std::bind(&POABase::workerExposure, this, std::placeholders::_1, duration, generation));
    return true;
}

bool POABase::AbortExposure()
{
    LOG_DEBUG("Aborting exposure...");

    ++mExposureGeneration;
    if (!stopWorker(std::chrono::milliseconds(WORKER_STOP_TIMEOUT_MS)))
        return false;

    const POAErrors ret = POAStopExposure(mCameraInfo.cameraID);
    if (ret != POA_OK)
        LOGF_ERROR("Failed to stop exposure (%s).", Helpers::toString(ret));
    return ret == POA_OK;
}

bool POABase::StartStreaming()
{
    if (mWorkerStopPending)
    {
        LOG_ERROR("Cannot start streaming while the previous camera worker is stopping.");
        return false;
    }
#if 0
    POAImgFormat type = getImageType();

    if (type != POA_MONO8 && type != POA_RGB24)
    {
        VideoFormatSP.reset();
        auto vf = VideoFormatSP.findWidgetByName("POA_MONO8");
        if (vf == nullptr)
            vf = VideoFormatSP.findWidgetByName("POA_RAW8");

        if (vf != nullptr)
        {
            LOGF_DEBUG("Switching to %s video format", vf->getLabel());
            PrimaryCCD.setBPP(8);
            UpdateCCDFrame(PrimaryCCD.getSubX(), PrimaryCCD.getSubY(), PrimaryCCD.getSubW(), PrimaryCCD.getSubH());
            vf->setState(ISS_ON);
            VideoFormatSP.apply();
        }
        else
        {
            LOG_ERROR("No 8 bit video format found, cannot start stream");
            return false;
        }
    }
#endif

    const int cameraID = mCameraInfo.cameraID;
    POAErrors ret;
    POACameraState cameraState;

    ret = POAGetCameraState(cameraID, &cameraState);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to get camera state before streaming (%s).", Helpers::toString(ret));
        return false;
    }

    if (cameraState == STATE_EXPOSING)
    {
        ret = POAStopExposure(cameraID);
        if (ret != POA_OK)
        {
            LOGF_ERROR("Failed to stop previous exposure before streaming (%s).", Helpers::toString(ret));
            return false;
        }

        constexpr int stateCheckIntervalMs = 10;
        constexpr int stateCheckAttempts = 100;
        for (int attempt = 0; attempt < stateCheckAttempts; ++attempt)
        {
            ret = POAGetCameraState(cameraID, &cameraState);
            if (ret != POA_OK)
            {
                LOGF_ERROR("Failed to check camera state after stopping exposure (%s).", Helpers::toString(ret));
                return false;
            }

            if (cameraState != STATE_EXPOSING)
                break;

            std::this_thread::sleep_for(std::chrono::milliseconds(stateCheckIntervalMs));
        }

        if (cameraState == STATE_EXPOSING)
        {
            LOG_ERROR("Camera is still exposing after stopping the previous exposure; cannot start streaming.");
            return false;
        }
    }

    if (cameraState != STATE_OPENED)
    {
        LOGF_ERROR("Camera is not ready for streaming (state %d).", static_cast<int>(cameraState));
        return false;
    }

    const uint32_t binX = PrimaryCCD.getBinX();
    const uint32_t binY = PrimaryCCD.getBinY();
    if (binX == 0 || binX != binY)
    {
        LOGF_ERROR("Unsupported binning for streaming: %ux%u.", binX, binY);
        return false;
    }

    const POAImgFormat imageType = getImageType();
    if (imageType == POA_END)
    {
        LOG_ERROR("No valid video format selected; cannot start streaming.");
        return false;
    }

    if (!UpdateCCDFrame(PrimaryCCD.getSubX(), PrimaryCCD.getSubY(),
                        PrimaryCCD.getSubW(), PrimaryCCD.getSubH()))
    {
        LOG_ERROR("Failed to apply the current frame settings before streaming.");
        return false;
    }

    updateRecorderFormat();

    int roiWidth = 0;
    int roiHeight = 0;
    int roiBin = 0;
    int startX = 0;
    int startY = 0;
    POAImgFormat roiFormat = POA_END;
    ret = POAGetROIFormat(cameraID, &roiWidth, &roiHeight, &roiBin, &roiFormat);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to verify streaming ROI format (%s).", Helpers::toString(ret));
        return false;
    }

    ret = POAGetImageStartPos(cameraID, &startX, &startY);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to verify streaming ROI start position (%s).", Helpers::toString(ret));
        return false;
    }

    const uint32_t expectedWidth = PrimaryCCD.getSubW() / binX;
    const uint32_t expectedHeight = PrimaryCCD.getSubH() / binY;
    const uint32_t expectedStartX = PrimaryCCD.getSubX() / binX;
    const uint32_t expectedStartY = PrimaryCCD.getSubY() / binY;
    if (roiWidth != static_cast<int>(expectedWidth) ||
            roiHeight != static_cast<int>(expectedHeight) ||
            roiBin != static_cast<int>(binX) ||
            roiFormat != imageType ||
            startX != static_cast<int>(expectedStartX) ||
            startY != static_cast<int>(expectedStartY))
    {
        LOGF_ERROR("Streaming ROI mismatch: SDK %dx%d bin %d format %d start %d,%d; "
                   "requested %ux%u bin %u format %d start %u,%u.",
                   roiWidth, roiHeight, roiBin, static_cast<int>(roiFormat), startX, startY,
                   expectedWidth, expectedHeight, binX, static_cast<int>(imageType),
                   expectedStartX, expectedStartY);
        return false;
    }

    uint32_t bytesPerPixel;
    switch (imageType)
    {
        case POA_RAW8:
        case POA_MONO8:
            bytesPerPixel = 1;
            break;
        case POA_RAW16:
            bytesPerPixel = 2;
            break;
        case POA_RGB24:
            bytesPerPixel = 3;
            break;
        default:
            LOGF_ERROR("Unsupported video format %d.", static_cast<int>(imageType));
            return false;
    }

    const uint64_t requiredBytes = static_cast<uint64_t>(roiWidth) * roiHeight * bytesPerPixel;
    const uint32_t bufferBytes = PrimaryCCD.getFrameBufferSize();
    if (PrimaryCCD.getFrameBuffer() == nullptr || bufferBytes < requiredBytes)
    {
        LOGF_ERROR("Insufficient streaming frame buffer: address=%p, size=%u, required=%llu.",
                   PrimaryCCD.getFrameBuffer(), bufferBytes,
                   static_cast<unsigned long long>(requiredBytes));
        return false;
    }

    const double targetExposure = Streamer->getTargetExposure();
    if (!std::isfinite(targetExposure) || targetExposure <= 0)
    {
        LOGF_ERROR("Invalid streaming target exposure: %.6f s.", targetExposure);
        return false;
    }

    ret = Helpers::SetConfig(cameraID, POA_EXP, targetExposure * 0.95, POA_FALSE);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to set exposure before streaming (%s).", Helpers::toString(ret));
        return false;
    }

    LOGF_DEBUG("Streaming preflight passed: ROI %dx%d, bin %d, format %d, start %d,%d, "
               "buffer %u/%llu bytes, exposure %.6f s.",
               roiWidth, roiHeight, roiBin, static_cast<int>(roiFormat), startX, startY,
               bufferBytes, static_cast<unsigned long long>(requiredBytes), targetExposure);

    // Seed the worker's exposure snapshot in case STREAMING_EXPOSURE was never set by the client.
    mStreamExposureS.store(targetExposure, std::memory_order_relaxed);
    mStreamStopResult = POA_OK;
    mWorker.start(std::bind(&POABase::workerStreamVideo, this, std::placeholders::_1));
    return true;
}

bool POABase::StopStreaming()
{
    if (streamingWorker == this)
    {
        mWorker.quit();
        mExposureWakeup.notify_all();
        return mStreamStopResult == POA_OK;
    }

    if (!stopWorker(std::chrono::milliseconds(WORKER_STOP_TIMEOUT_MS)))
        return false;

    if (mStreamStopResult != POA_OK)
    {
        const POAErrors ret = POAStopExposure(mCameraInfo.cameraID);
        mStreamStopResult = ret;
        if (ret != POA_OK)
            LOGF_ERROR("Failed to stop video capture (%s).", Helpers::toString(ret));
    }
    return mStreamStopResult == POA_OK;
}

bool POABase::stopWorker(std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do
    {
        mWorker.quit();
        mExposureWakeup.notify_all();
        // A no-op can start only after the previous function has returned.
        if (mWorker.tryStart([](const std::atomic_bool &) {}))
        {
            mWorkerStopPending = false;
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    while (std::chrono::steady_clock::now() < deadline);

    mWorkerStopPending = true;
    LOG_ERROR("Camera worker did not stop in time; camera remains open.");
    return false;
}

bool POABase::UpdateCCDFrame(int x, int y, int w, int h)
{
    uint32_t binX = PrimaryCCD.getBinX();
    uint32_t binY = PrimaryCCD.getBinY();
    uint32_t subX = x / binX;
    uint32_t subY = y / binY;
    uint32_t subW = w / binX;
    uint32_t subH = h / binY;

    if (subW > static_cast<uint32_t>(PrimaryCCD.getXRes() / binX))
    {
        LOGF_INFO("Invalid width request %d", w);
        return false;
    }

    if (subH > static_cast<uint32_t>(PrimaryCCD.getYRes() / binY))
    {
        LOGF_INFO("Invalid height request %d", h);
        return false;
    }

    // PlayerOne rules are this: width%4 = 0, height%2 = 0
    // if this condition is not met, we set it internally to slightly smaller values

    if (warn_roi_width && subW % 4 > 0)
    {
        LOGF_INFO("Incompatible frame width %dpx. Reducing by %dpx.", subW, subW % 4);
        warn_roi_width = false;
    }

    if (warn_roi_height && subH % 2 > 0)
    {
        LOGF_INFO("Incompatible frame height %dpx. Reducing by %dpx.", subH, subH % 2);
        warn_roi_height = false;
    }

    subW -= subW % 4;
    subH -= subH % 2;

    LOGF_DEBUG("Frame ROI x:%d y:%d w:%d h:%d", subX, subY, subW, subH);

    POAErrors ret;

    ret = POASetROIFormat(mCameraInfo.cameraID, subW, subH, binX, getImageType());
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to set ROI (%s).", Helpers::toString(ret));
        return false;
    }

    ret = POASetImageStartPos(mCameraInfo.cameraID, subX, subY);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to set start position (%s).", Helpers::toString(ret));
        return false;
    }

    // Set UNBINNED coords
    //PrimaryCCD.setFrame(x, y, w, h);
    PrimaryCCD.setFrame(subX * binX, subY * binY, subW * binX, subH * binY);

    // Total bytes required for image buffer
    uint32_t nbuf = (subW * subH * static_cast<uint32_t>(PrimaryCCD.getBPP()) / 8) * ((getImageType() == POA_RGB24) ? 3 :
                    1);

    LOGF_DEBUG("Setting frame buffer size to %d bytes.", nbuf);
    PrimaryCCD.setFrameBufferSize(nbuf);

    // Always set BINNED size
    Streamer->setSize(subW, subH);

    return true;
}

bool POABase::UpdateCCDBin(int binx, int biny)
{
    INDI_UNUSED(biny);

    PrimaryCCD.setBin(binx, binx);

    return UpdateCCDFrame(PrimaryCCD.getSubX(), PrimaryCCD.getSubY(), PrimaryCCD.getSubW(), PrimaryCCD.getSubH());
}

/* Downloads the image from the CCD.
 N.B. No processing is done on the image */
int POABase::grabImage(float duration, const std::atomic_bool &isAbortToQuit)
{
    POAErrors ret;

    POAImgFormat type = getImageType();

    std::unique_lock<std::mutex> guard(ccdBufferLock);
    uint8_t *image = PrimaryCCD.getFrameBuffer();
    uint8_t *buffer = image;
    std::unique_ptr<uint8_t[]> bufferOwner;

    uint16_t subW = PrimaryCCD.getSubW() / PrimaryCCD.getBinX();
    uint16_t subH = PrimaryCCD.getSubH() / PrimaryCCD.getBinY();
    int nChannels = (type == POA_RGB24) ? 3 : 1;
    size_t nTotalBytes = subW * subH * nChannels * (PrimaryCCD.getBPP() / 8);

    if (type == POA_RGB24)
    {
        bufferOwner.reset(new (std::nothrow) uint8_t[nTotalBytes]);
        buffer = bufferOwner.get();
        if (buffer == nullptr)
        {
            LOGF_ERROR("%s: malloc failed (RGB 24).", getDeviceName());
            return -1;
        }
    }

    double expoS = 0.0;

    ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_EXP, expoS);
    if(ret != POA_OK || expoS < 0.0)
    {
        LOGF_ERROR("Failed to get exposure (%s).", Helpers::toString(ret));
        return -1;
    }

    int waitMs = static_cast<int>(expoS * 1000 + 500);
    ret = POAGetImageData(mCameraInfo.cameraID, buffer, nTotalBytes, waitMs);
    if (ret != POA_OK)
    {
        LOGF_ERROR(
            "Failed to get data after exposure (%dx%d #%d channels) (%s).",
            subW, subH, nChannels, Helpers::toString(ret)
        );
        return -1;
    }

    if (isAbortToQuit)
        return -1;

    if (type == POA_RGB24)
    {
        uint8_t *dstR = image;
        uint8_t *dstG = image + subW * subH;
        uint8_t *dstB = image + subW * subH * 2;

        const uint8_t *src = buffer;
        const uint8_t *end = buffer + subW * subH * 3;

        while (src != end)
        {
            *dstB++ = *src++;
            *dstG++ = *src++;
            *dstR++ = *src++;
        }

    }
    guard.unlock();

    PrimaryCCD.setNAxis(type == POA_RGB24 ? 3 : 2);

    // If mono camera or we're sending Luma or RGB, turn off bayering
    if (mCameraInfo.isColorCamera == POA_FALSE || type == POA_MONO8 || type == POA_RGB24 || isMonoBinActive())
        SetCCDCapability(GetCCDCapability() & ~CCD_HAS_BAYER);
    else
        SetCCDCapability(GetCCDCapability() | CCD_HAS_BAYER);

    if (duration > VERBOSE_EXPOSURE)
        LOG_INFO("Download complete.");

    if (isAbortToQuit)
        return -1;

    ExposureComplete(&PrimaryCCD);
    return 0;
}

bool POABase::isMonoBinActive()
{
    long monoBin = 0;

#if 1   // MONO_BIN has supported since SDK v3.4.0
    POABool value;
    POAErrors ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_MONO_BIN, value);
    if (ret != POA_OK)
    {
        if (ret != POA_ERROR_INVALID_CONFIG)
            LOGF_ERROR("Failed to get mono bin information (%s).", Helpers::toString(ret));

        return false;
    }
    monoBin = (value == POA_TRUE);
#endif

    if (monoBin == 0)
        return false;

    int width = 0, height = 0, bin = 1;
    POAImgFormat imgType = POA_RAW8;
    ret = POAGetROIFormat(mCameraInfo.cameraID, &width, &height, &bin, &imgType);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to get ROI format (%s).", Helpers::toString(ret));
        return false;
    }

    return (imgType == POA_RAW8 || imgType == POA_RAW16) && bin > 1;
}

bool POABase::hasFlipControl()
{
    if (find_if(begin(mControlCaps), end(mControlCaps), [](POAConfigAttributes cap)
    {
        return cap.configID == POA_FLIP_BOTH;
    }) == end(mControlCaps))
        return false;
    else
        return true;
}

/* The timer call back is used for temperature monitoring */
void POABase::temperatureTimerTimeout()
{
    publishExposureFailure();
    POAErrors ret;

    double value = 0.0;
    IPState newState = TemperatureNP.getState();

    ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_TEMPERATURE, value);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to get temperature (%s).", Helpers::toString(ret));
        newState = IPS_ALERT;
    }
    else
    {
        mCurrentTemperature = value;
        // If cooling is active, show goal status
        //        if (CoolerSP[0].getState() == ISS_ON)
        //        {
        //            newState = std::abs(mCurrentTemperature - mTargetTemperature) <= TEMP_THRESHOLD
        //                       ? IPS_OK
        //                       : IPS_BUSY;
        //        }
    }

    // Update if there is a change
    if (std::abs(mCurrentTemperature - TemperatureNP[0].getValue()) > 0.05 ||
            TemperatureNP.getState() != newState)
    {
        TemperatureNP.setState(newState);
        TemperatureNP[0].setValue(mCurrentTemperature);
        TemperatureNP.apply();
    }

    if (HasCooler())
    {
        long power;
        ret = Helpers::GetConfig(mCameraInfo.cameraID, POA_COOLER_POWER, power);
        value = static_cast<double>(power);
        if (ret != POA_OK)
        {
            LOGF_ERROR("Failed to get perc power information (%s).", Helpers::toString(ret));
            CoolerNP.setState(IPS_ALERT);
        }
        else
        {
            CoolerNP[0].setValue(value);
            CoolerNP.setState(value > 0 ? IPS_BUSY : IPS_IDLE);
        }
        CoolerNP.apply();
    }
}

IPState POABase::guidePulse(GuideAxis &axis, uint32_t ms, POAConfig dir)
{
    if (ms == 0)
        return stopGuidePulse(axis) ? IPS_OK : IPS_ALERT;

    if (axis.direction && *axis.direction == dir && !axis.stopping)
    {
        axis.timer.start(ms);
        return IPS_BUSY;
    }

    if (!stopGuidePulse(axis))
        return IPS_ALERT;

    axis.direction = dir;
    axis.timer.callOnTimeout([this, &axis, dir]
    {
        if (stopGuidePulse(axis))
            GuideComplete(dir == POA_GUIDE_NORTH || dir == POA_GUIDE_SOUTH ? AXIS_DE : AXIS_RA);
    });

    const POAErrors ret = POAPulseGuideOn(mCameraInfo.cameraID, dir);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to start %s guide (%s).", Helpers::toString(dir), Helpers::toString(ret));
        stopGuidePulse(axis);
        return IPS_ALERT;
    }

    LOGF_DEBUG("Starting %s guide for %u ms.", Helpers::toString(dir), ms);
    axis.timer.start(ms);
    return IPS_BUSY;
}


bool POABase::stopGuidePulse(GuideAxis &axis, bool retry)
{
    axis.timer.stop();
    if (!axis.direction)
        return true;

    const POAConfig dir = *axis.direction;
    const POAErrors ret = POAPulseGuideOff(mCameraInfo.cameraID, dir);
    if (ret != POA_OK)
    {
        LOGF_ERROR("Failed to stop %s guide (%s).", Helpers::toString(dir), Helpers::toString(ret));
        axis.stopping = true;
        auto property = getNumber((dir == POA_GUIDE_NORTH || dir == POA_GUIDE_SOUTH) ?
                                  "TELESCOPE_TIMED_GUIDE_NS" : "TELESCOPE_TIMED_GUIDE_WE");
        property.setState(IPS_ALERT);
        property.apply();
        if (retry)
        {
            LOGF_WARN("Retrying %s guide stop.", Helpers::toString(dir));
            axis.timer.start(GUIDE_STOP_RETRY_MS);
        }
        return false;
    }

    LOGF_DEBUG("Stopped %s guide.", Helpers::toString(dir));
    axis.direction.reset();
    axis.stopping = false;
    return true;
}

IPState POABase::GuideNorth(uint32_t ms)
{
    return guidePulse(mGuideNS, ms, POA_GUIDE_NORTH);
}

IPState POABase::GuideSouth(uint32_t ms)
{
    return guidePulse(mGuideNS, ms, POA_GUIDE_SOUTH);
}

IPState POABase::GuideEast(uint32_t ms)
{
    return guidePulse(mGuideWE, ms, POA_GUIDE_EAST);
}

IPState POABase::GuideWest(uint32_t ms)
{
    return guidePulse(mGuideWE, ms, POA_GUIDE_WEST);
}

void POABase::createControls(int piNumberOfControls)
{
    ControlNP.resize(0);
    ControlSP.resize(0);

    try
    {
        mControlCaps.resize(piNumberOfControls);
        ControlNP.reserve(piNumberOfControls);
        ControlSP.reserve(piNumberOfControls);
    }
    catch(const std::bad_alloc &)
    {
        IDLog("Failed to allocate memory.");
        return;
    }

    int i = 0;
    for(auto &cap : mControlCaps)
    {
        POAErrors ret = POAGetConfigAttributes(mCameraInfo.cameraID, i++, &cap);
        if (ret != POA_OK)
        {
            LOGF_ERROR("Failed to get control information (%s).", Helpers::toString(ret));
            return;
        }

        LOGF_DEBUG("Control #%d: name (%s), Descp (%s), Min (%ld), Max (%ld), Default Value (%ld), isSupportAuto (%s), "
                   "isWritable (%s) ",
                   i, cap.szConfName, cap.szDescription, cap.minValue.intValue, cap.maxValue.intValue,
                   cap.defaultValue.intValue, cap.isSupportAuto ? "True" : "False",
                   cap.isWritable ? "True" : "False");

        if (cap.isWritable == POA_FALSE || cap.configID == POA_TARGET_TEMP || cap.configID == POA_COOLER ||
                cap.configID == POA_GUIDE_NORTH || cap.configID == POA_GUIDE_SOUTH ||
                cap.configID == POA_GUIDE_EAST || cap.configID == POA_GUIDE_WEST ||
                cap.configID == POA_FLIP_NONE || cap.configID == POA_FLIP_HORI ||
                cap.configID == POA_FLIP_VERT || cap.configID == POA_FLIP_BOTH)
            continue;

        // Update Min/Max exposure as supported by the camera
        if (cap.configID == POA_EXPOSURE)
            continue;

        if (cap.configID == POA_EXP)
        {
            double minExp = cap.minValue.floatValue;
            double maxExp = cap.maxValue.floatValue;
            PrimaryCCD.setMinMaxStep("CCD_EXPOSURE", "CCD_EXPOSURE_VALUE", minExp, maxExp, 1);
            continue;
        }

        if (cap.configID == POA_USB_BANDWIDTH_LIMIT)
        {
            long value = cap.minValue.intValue;

#ifndef LOW_USB_BANDWIDTH
            if (!mCameraInfo.isUSB3Speed)
                value = 0.8 * cap.maxValue.intValue;
#endif

            LOGF_DEBUG("createControls->set USB %d", value);

            Helpers::SetConfig(mCameraInfo.cameraID, cap.configID, value, POA_FALSE);
        }

        POABool isAuto = POA_FALSE;
        double curVal = 0;

        Helpers::GetConfigAsDouble(mCameraInfo.cameraID, cap.configID, curVal, &isAuto);
        const double minVal = Helpers::ConfigValueToDouble(cap.valueType, cap.minValue);
        const double maxVal = Helpers::ConfigValueToDouble(cap.valueType, cap.maxValue);

        if (cap.isWritable)
        {
            LOGF_DEBUG("Adding above control as writable control number %d.", ControlNP.size());

            // JM 2018-07-04: If Max-Min == 1 then it's boolean value
            // So no need to set a custom step value.
            double step = 1;
            if (maxVal - minVal > 1)
                step = (maxVal - minVal) / 100.0;

            INDI::WidgetNumber node;
            node.fill(cap.szConfName, cap.szConfName, "%g", minVal, maxVal, step, curVal);
            node.setAux(&cap);
            ControlNP.push(std::move(node));
        }

        if (cap.isSupportAuto)
        {
            LOGF_DEBUG("Adding above control as auto control number %d.", ControlSP.size());

            char autoName[MAXINDINAME];
            snprintf(autoName, MAXINDINAME, "AUTO_%s", cap.szConfName);

            INDI::WidgetSwitch node;
            node.fill(autoName, cap.szConfName, isAuto == POA_TRUE ? ISS_ON : ISS_OFF);
            node.setAux(&cap);
            ControlSP.push(std::move(node));
        }
    }

    // Resize the buffers to free up unused space
    ControlNP.shrink_to_fit();
    ControlSP.shrink_to_fit();
}

POAImgFormat POABase::getImageType() const
{
    auto sp = VideoFormatSP.findOnSwitch();
    return sp != nullptr ? *static_cast<POAImgFormat *>(sp->getAux()) : POA_END;
}

void POABase::updateControls()
{
    for (auto &num : ControlNP)
    {
        auto numCtrlCap = static_cast<POAConfigAttributes *>(num.getAux());
        double value    = 0;
        POABool isAuto = POA_FALSE;

        if (Helpers::GetConfigAsDouble(mCameraInfo.cameraID, numCtrlCap->configID, value, &isAuto) == POA_OK)
            num.setValue(value);

        auto sw = ControlSP.find_if([&numCtrlCap](const INDI::WidgetSwitch & it) -> bool
        {
            return static_cast<const POAConfigAttributes *>(it.getAux())->configID == numCtrlCap->configID;
        });

        if (sw != ControlSP.end())
            sw->setState(isAuto == POA_TRUE ? ISS_ON : ISS_OFF);
    }

    ControlNP.apply();
    ControlSP.apply();
}

void POABase::updateRecorderFormat()
{
    mCurrentVideoFormat = getImageType();
    if (mCurrentVideoFormat == POA_END)
        return;

    Streamer->setPixelFormat(
        Helpers::pixelFormat(
            mCurrentVideoFormat,
            mCameraInfo.bayerPattern,
            mCameraInfo.isColorCamera
        ),
        mCurrentVideoFormat == POA_RAW16 ? 16 : 8
    );
}

void POABase::addFITSKeywords(INDI::CCDChip *targetChip, std::vector<INDI::FITSRecord> &fitsKeywords)
{
    INDI::CCD::addFITSKeywords(targetChip, fitsKeywords);

    // e-/ADU
    auto np = ControlNP.findWidgetByName("Gain");
    if (np)
        fitsKeywords.push_back({"GAIN", np->value, 3, "Gain"});

    np = ControlNP.findWidgetByName("Offset");
    if (np)
        fitsKeywords.push_back({"OFFSET", np->value, 3, "Offset"});
}

bool POABase::saveConfigItems(FILE *fp)
{
    INDI::CCD::saveConfigItems(fp);

    if (HasCooler())
        CoolerSP.save(fp);

    if (!ControlNP.isEmpty())
        ControlNP.save(fp);

    if (!ControlSP.isEmpty())
        ControlSP.save(fp);

    if (hasFlipControl())
        FlipSP.save(fp);

    if (!VideoFormatSP.isEmpty())
        VideoFormatSP.save(fp);

    if (!SensorModeSP.isEmpty())
        SensorModeSP.save(fp);

    BlinkNP.save(fp);

    return true;
}

bool POABase::SetCaptureFormat(uint8_t index)
{
    return setVideoFormat(index);
}

POAErrors POABase::POASetROIFormat(int cameraID, int width, int height, int bin, POAImgFormat imgType)
{
    POAErrors ret;

    // ImageBin should be set first
    if ((ret = POASetImageBin(cameraID, bin)) != POA_OK)
        return ret;
    // then, ImageSize can be set
    if ((ret = POASetImageSize(cameraID, width, height)) != POA_OK)
        return ret;
    if ((ret = POASetImageFormat(cameraID, imgType)) != POA_OK)
        return ret;

    return POA_OK;
}

POAErrors POABase::POAGetROIFormat(int cameraID, int *width, int *height, int *bin, POAImgFormat *imgType)
{
    POAErrors ret;

    if ((ret = POAGetImageSize(cameraID, width, height)) != POA_OK)
        return ret;
    if ((ret = POAGetImageBin(cameraID, bin)) != POA_OK)
        return ret;
    if ((ret = POAGetImageFormat(cameraID, imgType)) != POA_OK)
        return ret;

    return POA_OK;
}

POAErrors POABase::POAPulseGuideOn(int cameraID, POAConfig dir)
{
    return Helpers::SetConfig(cameraID, dir, POA_TRUE, POA_FALSE); // start to guide
}

POAErrors POABase::POAPulseGuideOff(int cameraID, POAConfig dir)
{
    return Helpers::SetConfig(cameraID, dir, POA_FALSE, POA_FALSE); // stop to guide
}

// Compensate bayer pttern by flip (effective for RAW data format)
POAErrors POABase::POABayerCompensationByFlip(POAConfig flip, char *dest, size_t destSize)
{
    const char *src = getBayerString();

    if (destSize < 5)
        return POA_ERROR_OUT_OF_LIMIT;

    switch (flip)
    {
        case POA_FLIP_NONE:
            snprintf(dest, destSize, "%c%c%c%c", src[0], src[1], src[2], src[3]);
            break;
        case POA_FLIP_HORI:
            snprintf(dest, destSize, "%c%c%c%c", src[1], src[0], src[3], src[2]);
            break;
        case POA_FLIP_VERT:
            snprintf(dest, destSize, "%c%c%c%c", src[2], src[3], src[0], src[1]);
            break;
        case POA_FLIP_BOTH:
            snprintf(dest, destSize, "%c%c%c%c", src[3], src[2], src[1], src[0]);
            break;
        default:
            return POA_ERROR_INVALID_ARGU;
    }

    return POA_OK;
}
