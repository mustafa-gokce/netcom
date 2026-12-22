#include "../tests/TestSupport.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <thread>

#include <catch2/catch_all.hpp>

#include <zmq.h>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"

namespace netcom::TestSupport {

namespace {

/*
 * Counter that makes the in-process endpoints of the tests unique.
 */
std::atomic<uint64_t> endpointCounter(0);

} // namespace

bool waitFor(const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + Settings::TEST_WAIT_TIMEOUT_MSEC;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

bool waitFor(MockClock::MockClock &mockClock,
             const std::chrono::milliseconds step,
             const std::function<bool()> &condition)
{
    // step must move the clock forward
    if (step <= std::chrono::milliseconds::zero()) {
        return condition();
    }

    // move the clock until the condition holds or the timeout passes in clock time
    std::chrono::milliseconds waitedTime = std::chrono::milliseconds::zero();
    while (!condition()) {
        // do not move the clock beyond the timeout
        if (waitedTime >= Settings::TEST_WAIT_TIMEOUT_MSEC) {
            return false;
        }

        // move the clock by one step
        mockClock.advanceTime(step);
        waitedTime += step;
    }

    // condition held successfully
    return true;
}

std::string getUniqueInprocEndpoint(const std::string_view feature)
{
    // expose the endpoint of the feature with the next counter value
    const uint64_t endpointNumber = ++endpointCounter;
    return Endpoint::getInprocEndpoint(std::string(feature) + "-" + std::to_string(endpointNumber));
}

std::string getWildcardEndpoint()
{
    // expose the wildcard endpoint of the loopback address
    return Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS);
}

bool getIntegerOption(void *socket, const int option, int &value)
{
    // read the option with the size of an integer
    size_t valueSize = sizeof(value);
    return zmq_getsockopt(socket, option, &value, &valueSize) == 0;
}

bool setIntegerOption(void *socket, const int option, const int value)
{
    // write the option with the size of an integer
    return zmq_setsockopt(socket, option, &value, sizeof(value)) == 0;
}

bool waitForEvent(zmq::socket_t &monitorSocket, const Definitions::SocketEventType socketEventType)
{
    // read every event until one of the type arrived
    return waitFor([&monitorSocket, socketEventType]() {
        std::vector<zmq::message_t> frames(2);
        while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(monitorSocket.recv(frames.at(1)).has_value());
            MonitorHandler::SocketEvent socketEvent;
            REQUIRE(Monitor::readSocketEvent(frames, socketEvent));
            if (socketEvent.socketEventType == socketEventType) {
                return true;
            }
        }
        return false;
    });
}

bool sendUntilReceived(zmq::socket_t &publisher,
                       zmq::socket_t &subscriber,
                       const std::string &payload)
{
    // every round sends once and reads what waits
    return waitFor([&publisher, &subscriber, &payload]() {
        REQUIRE(publisher.send(zmq::buffer(payload), zmq::send_flags::dontwait).has_value());
        bool received = false;
        zmq::message_t message;
        while (subscriber.recv(message, zmq::recv_flags::dontwait).has_value()) {
            received = received || message.to_string() == payload;
        }
        return received;
    });
}

std::string getHexText(const std::vector<uint8_t> &bytes)
{
    // expose the bytes as digits separated by spaces
    return Utils::getHexText(bytes.data(), bytes.size());
}

std::string getHexText(const std::string_view bytes)
{
    // expose the bytes of the string as those of a vector
    return getHexText(std::vector<uint8_t>(bytes.cbegin(), bytes.cend()));
}

bool isSanitizerOn()
{
    // GCC and recent Clang define the macros, older Clang answers through __has_feature
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    return true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

std::vector<uint8_t> readTestDataFile(const std::string_view relativePath)
{
    // the copy beside the test executable comes first, the source tree next to this file second
    const std::string sourcePath = __FILE__;
    const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
    const std::vector<std::string> paths = {"tests/test_data/" + std::string(relativePath),
                                            sourceDirectory + "test_data/"
                                                + std::string(relativePath)};

    // read the first file that opens, a missing file leaves the bytes empty
    std::vector<uint8_t> content;
    [[maybe_unused]] const bool found
        = std::any_of(paths.cbegin(), paths.cend(), [&content](const std::string &path) {
              std::ifstream file(path, std::ios::in | std::ios::binary);
              if (!file.is_open()) {
                  return false;
              }
              content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
              return true;
          });
    return content;
}

} // namespace netcom::TestSupport
