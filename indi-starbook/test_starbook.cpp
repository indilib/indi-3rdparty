//
// Created by not7cd on 09/12/18.
//

#include <gtest/gtest.h>
#include "indi_starbook.h"
#include "starbook_types.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

TEST(StarbookDriver, cmd_res) {
    starbook::CommandResponse res1("OK");
    ASSERT_EQ(res1.status, starbook::OK);
    std::cerr << res1.status << " " << res1.raw;

    starbook::CommandResponse res2("ERROR");
    ASSERT_EQ(res2.status, starbook::ERROR_UNKNOWN);

    starbook::CommandResponse res3("OK    ");
    ASSERT_EQ(res3.status, starbook::OK);
    std::cerr << res3.status << " " << res3.raw;

    starbook::CommandResponse res4("    OK");
    ASSERT_EQ(res4.status, starbook::OK);
    std::cerr << res4.status << " " << res4.raw;
}

TEST(StarbookDriver, time) {
    std::ostringstream result;

    result << starbook::DateTime(2018, 10, 5, 12, 30, 4.4);
    ASSERT_EQ(result.str(), "2018+10+05+12+30+04");

    result.str("");
    result.clear();

    result << starbook::DateTime(2000, 1, 1, 1, 1, 0.);
    ASSERT_EQ(result.str(), "2000+01+01+01+01+00");

    result.str("");
    result.clear();

    result << starbook::DateTime(2345, 12, 29, 23, 59, 59.99);
    ASSERT_EQ(result.str(), "2345+12+29+23+59+59");
}


// A Starbook on 127.0.0.1. The replies have the form the driver parses; they are not from a recording.
class FakeStarbook
{
    public:
        std::atomic<int> dec{10};
        std::atomic<int> homeCommands{0};

        FakeStarbook()
        {
            listener = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            socklen_t length = sizeof(address);
            bind(listener, reinterpret_cast<sockaddr *>(&address), length);
            listen(listener, 8);
            getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length);
            port = ntohs(address.sin_port);
            server = std::thread([this]()
            {
                int client;
                while ((client = accept(listener, nullptr, nullptr)) >= 0)
                {
                    serve(client);
                    close(client);
                }
            });
        }

        ~FakeStarbook()
        {
            shutdown(listener, SHUT_RDWR);
            server.join();
            close(listener);
        }

        int port{0};

    private:
        void serve(int client)
        {
            std::string request;
            char chunk[1024];
            ssize_t n;
            while (request.find("\r\n\r\n") == std::string::npos && (n = read(client, chunk, sizeof(chunk))) > 0)
                request.append(chunk, n);

            std::string reply = "OK";
            if (request.find("/GETSTATUS") != std::string::npos)
                reply = "RA=05+00.0&DEC=" + std::to_string(dec) + "+00&GOTO=0&STATE=SCOPE";
            else if (request.find("/VERSION") != std::string::npos)
                reply = "VERSION=2.7B49";
            else if (request.find("HOME") != std::string::npos)
                homeCommands++;
            reply = "<!--" + reply + "-->";
            reply = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " + std::to_string(reply.size()) + "\r\n\r\n" + reply;
            if (write(client, reply.data(), reply.size()) < 0)
                perror("write");
        }

        int listener{-1};
        std::thread server;
};

class StarbookUnderTest : public StarbookDriver
{
    public:
        StarbookUnderTest()
        {
            ISGetProperties(nullptr);
        }

        bool connectTo(int port)
        {
            std::string host = "127.0.0.1", portText = std::to_string(port);
            char *texts[] = {&host[0], &portText[0]};
            char *names[] = {const_cast<char *>("ADDRESS"), const_cast<char *>("PORT")};
            ISNewText(getDeviceName(), "DEVICE_ADDRESS", texts, names, 2);
            sendSwitch("CONNECTION", "CONNECT");
            return isConnected();
        }

        void sendSwitch(const char *property, const char *element)
        {
            ISState states[] = {ISS_ON};
            char *names[] = {const_cast<char *>(element)};
            ISNewSwitch(getDeviceName(), property, states, names, 1);
        }

        std::string pollPark()
        {
            ReadScopeStatus();
            const auto on = ParkSP.findOnSwitch();
            return std::string(on ? on->getName() : "none") + "/" + ParkSP.getStateAsString();
        }
};

// Domes and roofs may close as soon as the mount is reported as parked. The driver reported it right after the command.
TEST(StarbookPark, isParkedOnlyWhenTheMountHasStopped)
{
    using Clock = std::chrono::steady_clock;
    FakeStarbook mount;
    StarbookUnderTest driver;
    ASSERT_TRUE(driver.connectTo(mount.port));

    driver.sendSwitch("TELESCOPE_PARK", "PARK");
    // Under way for longer than the time the mount has to stand still.
    for (int i = 0; i < 28; i++)
    {
        mount.dec += 2;
        ASSERT_EQ(driver.pollPark(), "PARK/Busy");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    const auto deadline = Clock::now() + std::chrono::seconds(15);
    while (driver.pollPark() != "PARK/Ok" && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(driver.pollPark(), "PARK/Ok");
    EXPECT_EQ(mount.homeCommands, 1);

    driver.sendSwitch("TELESCOPE_PARK", "UNPARK");
    EXPECT_EQ(driver.pollPark().substr(0, 6), "UNPARK");
    EXPECT_FALSE(driver.isParked());
}

int main(int argc, char **argv)
{
    // Never read or write the user's real ~/.indi.
    char home[] = "/tmp/test_starbook_XXXXXX";
    if (mkdtemp(home) == nullptr)
        return 1;
    setenv("HOME", home, 1);
    setenv("INDICONFIG", (std::string(home) + "/config.xml").c_str(), 1);
    ::testing::InitGoogleTest(&argc, argv);
    const int rc = RUN_ALL_TESTS();
    const std::string cleanup = "rm -rf '" + std::string(home) + "'";
    return system(cleanup.c_str()) == 0 ? rc : 1;
}
