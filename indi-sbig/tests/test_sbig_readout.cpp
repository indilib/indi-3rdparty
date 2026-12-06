/*
    Tests for the SBIG CCD readout path against a fake libsbig

    Copyright (C) 2026 Jasem Mutlaq (mutlaqja AT ikarustech DOT com)

    This library is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published
    by the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.

    This library is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
    or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
    License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this library; if not, write to the Free Software Foundation,
    Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301 USA
*/

#include "sbig_ccd.h"

#include <gtest/gtest.h>

#include <cstring>
#include <vector>

/*
 * Fake libsbig. The failure injected here is the one recorded on an ST-8300 whose
 * FPGA file was missing (December 2026): every CC_READOUT_LINE failed with
 * CE_TX_TIMEOUT, after which the old driver kept reading all remaining rows and
 * reported the exposure as complete.
 */
namespace
{

struct FakeCamera
{
    int startReadoutCalls = 0;
    int readoutLineCalls  = 0;
    int endReadoutCalls   = 0;
    int failReadoutLineAt = -1;   // index of the CC_READOUT_LINE call that fails, -1 for none
};

// Constant-initialized: the driver's static loader already calls libsbig during static initialization.
FakeCamera fake;

}

extern "C" short SBIGUnivDrvCommand(short command, void *params, void *results)
{
    switch (command)
    {
        case CC_GET_DRIVER_HANDLE:
            static_cast<GetDriverHandleResults *>(results)->handle = 1;
            return CE_NO_ERROR;

        case CC_GET_CCD_INFO:
        {
            auto *info = static_cast<GetCCDInfoResults0 *>(results);
            memset(info, 0, sizeof(*info));
            info->readoutModes = 10;  // as reported by the ST-8300: 9 binning modes
            return CE_NO_ERROR;
        }

        case CC_START_READOUT:
            fake.startReadoutCalls++;
            return CE_NO_ERROR;

        case CC_READOUT_LINE:
        {
            const int call = fake.readoutLineCalls++;
            if (call == fake.failReadoutLineAt)
                return CE_TX_TIMEOUT;
            auto *line = static_cast<ReadoutLineParams *>(params);
            auto *row  = static_cast<unsigned short *>(results);
            for (int i = 0; i < line->pixelLength; i++)
                row[i] = static_cast<unsigned short>(call + 1);
            return CE_NO_ERROR;
        }

        case CC_END_READOUT:
            fake.endReadoutCalls++;
            return CE_NO_ERROR;

        default:
            return CE_NO_ERROR;
    }
}

class SBIGCCDTest : public ::testing::Test
{
    protected:
        void SetUp() override
        {
            fake = FakeCamera();
        }

        static int readout(SBIGCCD &camera, unsigned short width, unsigned short height,
                           std::vector<unsigned short> &buffer, int *rowsRead)
        {
            return camera.readoutCCD(0, 0, width, height, buffer.data(), &camera.PrimaryCCD, rowsRead);
        }

        static bool grab(SBIGCCD &camera, uint32_t width, uint32_t height)
        {
            camera.PrimaryCCD.setBin(1, 1);
            camera.PrimaryCCD.setFrame(0, 0, width, height);
            camera.PrimaryCCD.setFrameBufferSize(width * height * sizeof(unsigned short));
            return camera.grabImage(&camera.PrimaryCCD);
        }
};

TEST_F(SBIGCCDTest, ReadoutReadsEveryRow)
{
    SBIGCCD camera;
    std::vector<unsigned short> buffer(8 * 5, 0);
    int rowsRead = -1;

    EXPECT_EQ(readout(camera, 8, 5, buffer, &rowsRead), CE_NO_ERROR);
    EXPECT_EQ(rowsRead, 5);
    EXPECT_EQ(fake.readoutLineCalls, 5);
    EXPECT_EQ(fake.endReadoutCalls, 1);
    EXPECT_EQ(buffer[0], 1);
    EXPECT_EQ(buffer[8 * 4], 5);
}

TEST_F(SBIGCCDTest, ReadoutStopsAtTheFirstFailedRowAndReportsIt)
{
    SBIGCCD camera;
    std::vector<unsigned short> buffer(8 * 5, 0);
    int rowsRead = -1;
    fake.failReadoutLineAt = 2;

    EXPECT_EQ(readout(camera, 8, 5, buffer, &rowsRead), CE_TX_TIMEOUT);
    EXPECT_EQ(rowsRead, 2);
    // No further row reads after the failure: each one costs a 10 s USB timeout on a real camera.
    EXPECT_EQ(fake.readoutLineCalls, 3);
    // The readout is still ended, so the camera leaves readout mode.
    EXPECT_EQ(fake.endReadoutCalls, 1);
}

TEST_F(SBIGCCDTest, ExposureFailsWithoutRetryOnceRowsWereRead)
{
    SBIGCCD camera;
    fake.failReadoutLineAt = 1;

    EXPECT_FALSE(grab(camera, 8, 5));
    EXPECT_EQ(fake.startReadoutCalls, 1);
    EXPECT_EQ(fake.readoutLineCalls, 2);
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
