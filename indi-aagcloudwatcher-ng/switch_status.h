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

#pragma once

namespace AAG
{

/**
 * Status of the internal switch (relay), as CloudWatcherController::getSwitchStatus()
 * stores it: 1 if open, 0 if closed.
 */
static constexpr int SWITCH_OPEN   = 1;
static constexpr int SWITCH_CLOSED = 0;

/**
 * Read the switch status from the answer to F!. Lunatico, "RS232 Communication protocol
 * for AAG_CloudWatcher" (docs/Rs232_Comms_v100.pdf, pp. 2-3): F! answers "!X" when the
 * switch is open and "!Y" when it is closed; G! (set open) answers "!X", H! (set closed) "!Y".
 * @param answer the character after '!' in the answer
 * @param switchStatus set to SWITCH_OPEN or SWITCH_CLOSED, left unchanged otherwise
 * @return false if the answer is neither 'X' nor 'Y'
 */
inline bool switchStatusFromAnswer(char answer, int &switchStatus)
{
    if (answer == 'X')
    {
        switchStatus = SWITCH_OPEN;
        return true;
    }

    if (answer == 'Y')
    {
        switchStatus = SWITCH_CLOSED;
        return true;
    }

    return false;
}

/**
 * Whether deviceSwitch shows "open" On (and "close" Off) for a switch status.
 */
inline bool isSwitchShownOpen(int switchStatus)
{
    return switchStatus == SWITCH_OPEN;
}

} // namespace AAG
