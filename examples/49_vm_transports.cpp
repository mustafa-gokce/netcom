#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Capability.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"

/*
 * Wait up to the timeout for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(std::chrono::milliseconds timeout,
                             const std::function<bool()> &condition);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Get the count of round trips of a REQ and a REP that came back within the timeout.
 */
[[nodiscard]] size_t getRoundTripCount(zmq::socket_t &client,
                                       zmq::socket_t &server,
                                       size_t requestCount);

/*
 * Bind vmci on every context, connect the local host, check the options and count the round trips.
 */
void runVmci(zmq::context_t &context, uint32_t port, size_t &mismatchCount);

/*
 * Bind a TIPC service range, connect it with and without the domain of every node, or print a skip line.
 */
void runTipc(zmq::context_t &context, uint32_t serviceType, size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockVmPlan
{
    // counts, sizes and timing of the VM transports example
    static constexpr std::string_view monitorEndpoint
        = "inproc://vm.transports.monitor"; // client monitor
    static constexpr size_t roundTripCount = 4;
    static constexpr uint64_t vmciBufferSize = 262144;
    static constexpr int vmciConnectTimeout = 500;
    static constexpr std::chrono::milliseconds replyTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds eventTimeout = std::chrono::milliseconds(3000);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_49_vm_transports", "");
    commandLine.addFlag("--vmci", "run the vmci steps only");
    commandLine.addFlag("--tipc", "run the tipc steps only, a skip line without the tipc module");
    commandLine.addNumberOption("--port",
                                "PORT",
                                "vmci port and TIPC service type",
                                Settings::VM_TRANSPORT_PORT,
                                Definitions::TIPC_RESERVED_TYPE_COUNT + 1,
                                65535);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const bool runBoth = !commandLine.getFlag("--vmci") && !commandLine.getFlag("--tipc");
    const uint32_t port = static_cast<uint32_t>(commandLine.getNumber("--port"));

    // the capabilities of the build
    size_t mismatchCount = 0;
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));
    Utils::printLine(Capability::getTransportText(capabilityReport));
    zmq::context_t context(Settings::IO_THREAD_COUNT);

    // vmci needs the VMCI test build
    if (runBoth || commandLine.getFlag("--vmci")) {
        printCheck("zmq_has(\"vmci\") is 1 in this build",
                   capabilityReport.vmciAvailable,
                   mismatchCount);
        if (capabilityReport.vmciAvailable) {
            runVmci(context, port, mismatchCount);
        }
    }

    // tipc needs linux/tipc.h on the build host and the module on the running host
    if (runBoth || commandLine.getFlag("--tipc")) {
        if (capabilityReport.tipcAvailable) {
            runTipc(context, port, mismatchCount);
        } else {
            Utils::printLine("skip tipc: this build of libzmq has no tipc");
        }
    }

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool waitUntil(const std::chrono::milliseconds timeout, const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + timeout;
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

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

size_t getRoundTripCount(zmq::socket_t &client, zmq::socket_t &server, const size_t requestCount)
{
    // a client without a server keeps its request queued until the timeout
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockVmPlan::replyTimeout.count()));
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockVmPlan::replyTimeout.count()));
    size_t replyCount = 0;
    for (size_t index = 0; index < requestCount; ++index) {
        zmq::message_t message;
        client.send(zmq::str_buffer("ping"));
        if (!server.recv(message).has_value()) {
            return replyCount;
        }
        server.send(zmq::str_buffer("pong"));
        if (client.recv(message).has_value()) {
            ++replyCount;
        }
    }
    return replyCount;
}

void runVmci(zmq::context_t &context, const uint32_t port, size_t &mismatchCount)
{
    using namespace netcom;

    // the REP binds every context, the REQ connects context id 1, the local host
    zmq::socket_t server(context, zmq::socket_type::rep);
    zmq::socket_t client(context, zmq::socket_type::req);
    server.set(zmq::sockopt::linger, 0);
    client.set(zmq::sockopt::linger, 0);
    const std::string bindEndpoint = Endpoint::getVmciEndpoint(Definitions::VMCI_ANY_CONTEXT_ID,
                                                               port);
    if (zmq_bind(server.handle(), bindEndpoint.c_str()) != 0) {
        const int bindError = zmq_errno();

        // the VMware header finds the family with a datagram socket, vsock_loopback has no datagrams
        if (bindError == EAFNOSUPPORT) {
            Utils::printLine("skip vmci: bind " + bindEndpoint + " failed with errno "
                             + std::to_string(bindError) + " " + zmq_strerror(bindError)
                             + ", the kernel needs a datagram vsock transport such as"
                             + " vmw_vsock_vmci_transport");
            return;
        }
        printCheck("bind " + bindEndpoint + " failed with errno " + std::to_string(bindError) + " "
                       + zmq_strerror(bindError),
                   false,
                   mismatchCount);
        return;
    }
    printCheck("bind " + bindEndpoint + ", last_endpoint " + server.get(zmq::sockopt::last_endpoint),
               server.get(zmq::sockopt::last_endpoint) == bindEndpoint,
               mismatchCount);

    // the four options are set before the connect, a buffer size is a 64 bit number
    const int smallSize = static_cast<int>(MockVmPlan::vmciBufferSize);
    printCheck("ZMQ_VMCI_BUFFER_SIZE takes a uint64_t and refuses an int with EINVAL",
               zmq_setsockopt(client.handle(),
                              ZMQ_VMCI_BUFFER_SIZE,
                              &MockVmPlan::vmciBufferSize,
                              sizeof(MockVmPlan::vmciBufferSize))
                       == 0
                   && zmq_setsockopt(client.handle(),
                                     ZMQ_VMCI_BUFFER_SIZE,
                                     &smallSize,
                                     sizeof(smallSize))
                          == -1
                   && zmq_errno() == EINVAL,
               mismatchCount);
    printCheck("ZMQ_VMCI_BUFFER_MIN_SIZE, _MAX_SIZE and ZMQ_VMCI_CONNECT_TIMEOUT were set",
               zmq_setsockopt(client.handle(),
                              ZMQ_VMCI_BUFFER_MIN_SIZE,
                              &MockVmPlan::vmciBufferSize,
                              sizeof(MockVmPlan::vmciBufferSize))
                       == 0
                   && zmq_setsockopt(client.handle(),
                                     ZMQ_VMCI_BUFFER_MAX_SIZE,
                                     &MockVmPlan::vmciBufferSize,
                                     sizeof(MockVmPlan::vmciBufferSize))
                          == 0
                   && zmq_setsockopt(client.handle(),
                                     ZMQ_VMCI_CONNECT_TIMEOUT,
                                     &MockVmPlan::vmciConnectTimeout,
                                     sizeof(MockVmPlan::vmciConnectTimeout))
                          == 0,
               mismatchCount);
    uint64_t bufferSize = 0;
    size_t bufferSizeLength = sizeof(bufferSize);
    printCheck(
        "reading ZMQ_VMCI_BUFFER_SIZE back fails with EINVAL, the VMCI options are write-only",
        zmq_getsockopt(client.handle(), ZMQ_VMCI_BUFFER_SIZE, &bufferSize, &bufferSizeLength) == -1
            && zmq_errno() == EINVAL,
        mismatchCount);

    // requests over vsock, the messages carry no Peer-Address
    const std::string endpoint = Endpoint::getVmciEndpoint(Definitions::VMCI_LOCAL_CONTEXT_ID, port);
    client.connect(endpoint);
    const size_t replyCount = getRoundTripCount(client, server, MockVmPlan::roundTripCount);
    Utils::printLine("round trip over " + endpoint + " (" + std::to_string(replyCount) + ")");
    printCheck("every request over vmci got its reply",
               replyCount == MockVmPlan::roundTripCount,
               mismatchCount);
}

void runTipc(zmq::context_t &context, const uint32_t serviceType, size_t &mismatchCount)
{
    using namespace netcom;

    // the server binds a service range, the kernel needs the tipc module for AF_TIPC
    zmq::socket_t server(context, zmq::socket_type::rep);
    server.set(zmq::sockopt::linger, 0);
    const std::string bindEndpoint = Endpoint::getTipcEndpoint(serviceType, 0, 0);
    if (zmq_bind(server.handle(), bindEndpoint.c_str()) != 0) {
        const int bindError = zmq_errno();
        if (bindError == EAFNOSUPPORT) {
            Utils::printLine("skip tipc: bind " + bindEndpoint + " failed with errno "
                             + std::to_string(bindError) + " " + zmq_strerror(bindError)
                             + ", load the module with: sudo modprobe tipc");
            return;
        }
        printCheck("bind " + bindEndpoint + " failed with errno " + std::to_string(bindError),
                   false,
                   mismatchCount);
        return;
    }
    const std::string lastEndpoint = server.get(zmq::sockopt::last_endpoint);
    printCheck("bind " + bindEndpoint + ", last_endpoint names the port id: " + lastEndpoint,
               lastEndpoint.rfind(std::string(Definitions::TIPC_ENDPOINT_PREFIX) + "<", 0) == 0,
               mismatchCount);

    // a client without a domain looks in 1.0.0 and retries
    zmq::socket_t lostClient(context, zmq::socket_type::req);
    lostClient.set(zmq::sockopt::linger, 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    const bool monitorStarted = zmq_socket_monitor(lostClient.handle(),
                                                   std::string(MockVmPlan::monitorEndpoint).c_str(),
                                                   ZMQ_EVENT_CONNECT_RETRIED)
                                == 0;
    monitorSocket.connect(std::string(MockVmPlan::monitorEndpoint));
    const std::string lostEndpoint = std::string(Definitions::TIPC_ENDPOINT_PREFIX) + "{"
                                     + std::to_string(serviceType) + ",0}";
    lostClient.connect(lostEndpoint);
    const bool retried = waitUntil(MockVmPlan::eventTimeout, [&monitorSocket]() {
        std::vector<zmq::message_t> frames(2);
        if (!monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
            return false;
        }
        MonitorHandler::SocketEvent socketEvent;
        return monitorSocket.recv(frames.at(1)).has_value()
               && Monitor::readSocketEvent(frames, socketEvent)
               && socketEvent.socketEventType == Definitions::SocketEventType::CONNECT_RETRIED;
    });
    printCheck("the client of " + lostEndpoint + " found no server in the domain 1.0.0 and retried",
               monitorStarted && retried,
               mismatchCount);
    zmq_socket_monitor(lostClient.handle(), nullptr, 0);

    // the domain 0.0.0 looks on every node
    zmq::socket_t client(context, zmq::socket_type::req);
    client.set(zmq::sockopt::linger, 0);
    const std::string endpoint = Endpoint::getTipcEndpoint(serviceType, 0);
    client.connect(endpoint);
    const size_t replyCount = getRoundTripCount(client, server, MockVmPlan::roundTripCount);
    Utils::printLine("round trip over " + endpoint + " (" + std::to_string(replyCount) + ")");
    printCheck("every request over tipc got its reply",
               replyCount == MockVmPlan::roundTripCount,
               mismatchCount);
}
