/*
    SPDX-FileCopyrightText: 2026 Jasem Mutlaq <mutlaqja@ikarustech.com>
    SPDX-License-Identifier: GPL-2.0-or-later

    Replies of a Firmata board that are longer than the arrays they are stored in.

    The board is one end of a socket pair. The replies follow the Firmata protocol 2.x
    (https://github.com/firmata/protocol), the long ones have more data than the library has room for.

    pin_info, firmata_name and string_buffer follow each other in Firmata, so a write past the end of one of them
    shows up in the next one. That makes these tests fail in every build, not only with AddressSanitizer.
*/

#include <firmata.h>

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace
{

using Bytes = std::vector<uint8_t>;

const int PINS = 128;

Bytes sysex(uint8_t command, const Bytes &data)
{
    Bytes message {FIRMATA_START_SYSEX, command};
    message.insert(message.end(), data.begin(), data.end());
    message.push_back(FIRMATA_END_SYSEX);
    return message;
}

// Version 2.5, then the name with two 7-bit bytes for each character
Bytes firmwareReport(const std::string &name)
{
    Bytes data {2, 5};
    for (const char c : name)
    {
        data.push_back(c & 0x7F);
        data.push_back((c >> 7) & 1);
    }
    return sysex(FIRMATA_REPORT_FIRMWARE, data);
}

// Every pin is an input and an output with a resolution of 1 bit
Bytes capabilities(int pins)
{
    Bytes data;
    for (int i = 0; i < pins; i++)
        data.insert(data.end(), {FIRMATA_MODE_INPUT, 1, FIRMATA_MODE_OUTPUT, 1, 0x7F});
    return sysex(FIRMATA_CAPABILITY_RESPONSE, data);
}

Bytes analogMapping(int pins, uint8_t channel)
{
    return sysex(FIRMATA_ANALOG_MAPPING_RESPONSE, Bytes(pins, channel));
}

class FirmataReplies : public ::testing::Test
{
    protected:
        void SetUp() override
        {
            ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets), 0);
        }

        void TearDown() override
        {
            firmata.reset();
            close(sockets[0]);
            close(sockets[1]);
        }

        void reply(const Bytes &message)
        {
            ASSERT_EQ(write(sockets[1], message.data(), message.size()), static_cast<ssize_t>(message.size()));
        }

        // The reply is there before the driver asks for it, so the handshake does not wait
        void connect(const std::string &name)
        {
            reply(firmwareReport(name));
            firmata.reset(new Firmata(sockets[0]));
            // The driver clears it later, in initState()
            std::fill(std::begin(firmata->string_buffer), std::end(firmata->string_buffer), '#');
        }

        void receive(const Bytes &message)
        {
            reply(message);
            // OnIdle() reads up to 1024 bytes
            for (size_t i = 0; i <= message.size() / 1024; i++)
                firmata->OnIdle();
        }

        bool isStringBufferUntouched() const
        {
            return std::all_of(std::begin(firmata->string_buffer), std::end(firmata->string_buffer), [](char c)
            {
                return c == '#';
            });
        }

        int sockets[2] {-1, -1};
        std::unique_ptr<Firmata> firmata;
};

}

TEST_F(FirmataReplies, OrdinaryBoard)
{
    connect("StandardFirmata.ino");
    EXPECT_TRUE(firmata->portOpen);
    EXPECT_STREQ(firmata->firmata_name, "StandardFirmata.ino-2.5");

    receive(capabilities(20));
    EXPECT_EQ(firmata->pin_info[0].supported_modes, 3u);
    EXPECT_EQ(firmata->pin_info[19].supported_modes, 3u);
    EXPECT_EQ(firmata->pin_info[20].supported_modes, 0u);

    receive(analogMapping(20, 5));
    EXPECT_EQ(firmata->pin_info[19].analog_channel, 5);
    EXPECT_EQ(firmata->pin_info[20].analog_channel, 127);
}

TEST_F(FirmataReplies, LongestFirmwareName)
{
    // With "-2.5" and the final zero it fills firmata_name
    const std::string name(sizeof(Firmata::firmata_name) - 5, 'A');
    connect(name);
    EXPECT_EQ(std::string(firmata->firmata_name), name + "-2.5");
}

TEST_F(FirmataReplies, FirmwareNameTooLong)
{
    connect(std::string(1000, 'A'));
    EXPECT_TRUE(firmata->portOpen);
    EXPECT_EQ(std::string(firmata->firmata_name), std::string(sizeof(Firmata::firmata_name) - 5, 'A') + "-2.5");

    // The same report again is how the driver sees that the board is still there
    receive(firmwareReport(std::string(1000, 'A')));
    EXPECT_LE(firmata->secondsSinceVersionReply(), 5);
    EXPECT_TRUE(isStringBufferUntouched());
}

TEST_F(FirmataReplies, FirmwareNameTooLongWithZeros)
{
    // strlen() of this name is 1, but all of it is copied
    connect("A" + std::string(1000, '\0'));
    EXPECT_STREQ(firmata->firmata_name, "A");
}

TEST_F(FirmataReplies, CapabilitiesOfAllPins)
{
    connect("board");
    receive(capabilities(PINS));
    EXPECT_EQ(firmata->pin_info[PINS - 1].supported_modes, 3u);
    EXPECT_STREQ(firmata->firmata_name, "board-2.5");
}

TEST_F(FirmataReplies, CapabilitiesOfTooManyPins)
{
    for (const int pins : {PINS + 1, 600})
    {
        connect("board");
        const std::string before(firmata->firmata_name, sizeof(firmata->firmata_name));
        receive(capabilities(pins));
        EXPECT_EQ(firmata->pin_info[PINS - 1].supported_modes, 3u);
        EXPECT_EQ(std::string(firmata->firmata_name, sizeof(firmata->firmata_name)), before) << pins << " pins";
        EXPECT_TRUE(isStringBufferUntouched()) << pins << " pins";
    }
}

TEST_F(FirmataReplies, AnalogMappingOfAllPins)
{
    connect("board");
    receive(analogMapping(PINS, 5));
    EXPECT_EQ(firmata->pin_info[PINS - 1].analog_channel, 5);
    EXPECT_STREQ(firmata->firmata_name, "board-2.5");
}

TEST_F(FirmataReplies, AnalogMappingOfTooManyPins)
{
    for (const int pins : {PINS + 1, 4000})
    {
        connect("board");
        const std::string before(firmata->firmata_name, sizeof(firmata->firmata_name));
        receive(analogMapping(pins, 5));
        EXPECT_EQ(firmata->pin_info[PINS - 1].analog_channel, 5);
        EXPECT_EQ(std::string(firmata->firmata_name, sizeof(firmata->firmata_name)), before) << pins << " pins";
        EXPECT_TRUE(isStringBufferUntouched()) << pins << " pins";
    }
}

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
