/**
   This file is part of the AAG Cloud Watcher INDI Driver.

   Copyright (C) 2026 Vilen Sharifov (vilen.sharifov@gmail.com)

   AAG Cloud Watcher INDI Driver is free software : you can redistribute it
   and / or modify it under the terms of the GNU General Public License as
   published by the Free Software Foundation, either version 3 of the License,
   or (at your option) any later version.

   AAG Cloud Watcher INDI Driver is distributed in the hope that it will be
   useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with AAG Cloud Watcher INDI Driver.  If not, see
   < http : //www.gnu.org/licenses/>.
*/

#include <gtest/gtest.h>

#include "switch_status.h"

// Lunatico, "RS232 Communication protocol for AAG_CloudWatcher" (docs/Rs232_Comms_v100.pdf,
// pp. 2-3): F! answers "!X" when the switch is open and "!Y" when it is closed. A CloudWatcher
// (FW 5.89) answered "!X" right after G! (set open) and "!Y" after its own auto-shutdown had
// closed the switch (indilib/indi-3rdparty#1433).

TEST(SwitchStatus, AnswerXIsShownOpen)
{
    int status = -1;
    ASSERT_TRUE(AAG::switchStatusFromAnswer('X', status));
    EXPECT_EQ(status, AAG::SWITCH_OPEN);
    EXPECT_TRUE(AAG::isSwitchShownOpen(status));
}

TEST(SwitchStatus, AnswerYIsShownClosed)
{
    int status = -1;
    ASSERT_TRUE(AAG::switchStatusFromAnswer('Y', status));
    EXPECT_EQ(status, AAG::SWITCH_CLOSED);
    EXPECT_FALSE(AAG::isSwitchShownOpen(status));
}

TEST(SwitchStatus, OtherAnswersAreRejected)
{
    const char answers[] = {'x', 'y', 'Z', ' ', '\0'};
    for (char answer : answers)
    {
        int status = -1;
        EXPECT_FALSE(AAG::switchStatusFromAnswer(answer, status)) << int(answer);
        EXPECT_EQ(status, -1) << int(answer);
    }
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
