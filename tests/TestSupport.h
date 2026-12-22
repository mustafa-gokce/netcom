#ifndef NETCOM_TEST_SUPPORT_H
#define NETCOM_TEST_SUPPORT_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../tests/MockClock.h"

namespace netcom::TestSupport {

/*
 * Wait until the condition holds, a check that fails is repeated after a pause of at least one millisecond.
 * Get false when the condition still fails at the test wait timeout of Settings.
 */
[[nodiscard]] bool waitFor(const std::function<bool()> &condition);

/*
 * Move the mock clock by the step until the condition holds, up to the test wait timeout of Settings in clock time.
 * Get false when the condition still fails at the timeout.
 */
[[nodiscard]] bool waitFor(MockClock::MockClock &mockClock,
                           std::chrono::milliseconds step,
                           const std::function<bool()> &condition);

/*
 * Get an in-process endpoint that no other test of this process uses, named after the feature.
 */
[[nodiscard]] std::string getUniqueInprocEndpoint(std::string_view feature);

/*
 * Get the TCP endpoint of the loopback address with the wildcard port, so the system picks a free port on bind.
 */
[[nodiscard]] std::string getWildcardEndpoint();

/*
 * Get an integer option of a socket through the C API, as the tests of options that cppzmq does not wrap read it.
 * Get false when libzmq refuses the read, the error number stays in zmq_errno.
 */
[[nodiscard]] bool getIntegerOption(void *socket, int option, int &value);

/*
 * Set an integer option of a socket through the C API.
 * Get false when libzmq refuses the value, the error number stays in zmq_errno.
 */
[[nodiscard]] bool setIntegerOption(void *socket, int option, int value);

/*
 * Wait until an event of the type arrives on the PAIR socket of a monitor, the events before it are read and dropped.
 * Get false when none arrives within the test wait timeout of Settings.
 */
[[nodiscard]] bool waitForEvent(zmq::socket_t &monitorSocket,
                                Definitions::SocketEventType socketEventType);

/*
 * Publish the payload until the subscriber reads it, a multicast receiver joins its group in the background.
 * Get false when nothing arrives within the test wait timeout of Settings.
 */
[[nodiscard]] bool sendUntilReceived(zmq::socket_t &publisher,
                                     zmq::socket_t &subscriber,
                                     const std::string &payload);

/*
 * Get the bytes as hexadecimal digits, the readable side of an assertion on random bytes such as keys and nonces.
 * Catch2 3.7.1 prints every assertion of the suite and aborts in its line wrapping at catch_textflow.cpp:127.
 * It does so when it wraps an expansion at a byte 0xFF, which it takes for the end of a colour sequence.
 */
[[nodiscard]] std::string getHexText(const std::vector<uint8_t> &bytes);

/*
 * Get the bytes of a binary string as hexadecimal digits, as the bytes of a vector.
 */
[[nodiscard]] std::string getHexText(std::string_view bytes);

/*
 * Get whether the address or the thread sanitizer is on, both stop the process on a huge allocation.
 */
[[nodiscard]] bool isSanitizerOn();

/*
 * Read a file of tests/test_data by its path below that directory, beside the test executable or in the source tree.
 * Get empty bytes when the file is in neither place.
 */
[[nodiscard]] std::vector<uint8_t> readTestDataFile(std::string_view relativePath);

} // namespace netcom::TestSupport

#endif // NETCOM_TEST_SUPPORT_H
