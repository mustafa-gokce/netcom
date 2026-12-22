#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/Envelope.h"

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
 * Get the bytes of a room snapshot of a tick as the arena sends it: an envelope that holds a keyframe of two players.
 * Tick zero is a probe that only shows that a DISH is open.
 */
[[nodiscard]] std::vector<uint8_t> getSnapshotBytes(const netcom::Clock::Clock &clock,
                                                    uint64_t tick);

/*
 * Send one snapshot as a RADIO message of a group, a datagram above the cap never reaches zmq_send.
 * Get false when the datagram is refused.
 */
[[nodiscard]] bool sendSnapshot(zmq::socket_t &radio,
                                const std::string &group,
                                const std::vector<uint8_t> &payload);

/*
 * Read every datagram that waits in the DISHes and add it to the counts of its DISH.
 * A snapshot of the group counts with its tick, a probe of tick zero apart, a datagram of another group apart too.
 */
void readSnapshots(const std::vector<zmq::socket_t *> &dishes,
                   const std::string &group,
                   std::vector<size_t> &snapshotCounts,
                   std::vector<size_t> &otherGroupCounts,
                   std::vector<size_t> &probeCounts);

/*
 * Send a probe of the group every few milliseconds until every DISH has read one, or for one second.
 * The bind of udp:// returns before the I/O thread opens the socket, a datagram sent at once is lost.
 * Get false when a DISH got no probe.
 */
[[nodiscard]] bool waitForProbes(zmq::socket_t &radio,
                                 const std::vector<zmq::socket_t *> &dishes,
                                 const netcom::Clock::Clock &clock,
                                 const std::string &group,
                                 std::vector<size_t> &snapshotCounts,
                                 std::vector<size_t> &otherGroupCounts,
                                 std::vector<size_t> &probeCounts);

/*
 * Send the snapshots of the ticks from one to the count, a pause after each, and read until the DISHes stay quiet.
 * Get the count of the snapshots that the RADIO sent.
 */
[[nodiscard]] size_t sendAndCount(zmq::socket_t &radio,
                                  const std::vector<zmq::socket_t *> &dishes,
                                  const netcom::Clock::Clock &clock,
                                  const std::string &group,
                                  uint64_t snapshotCount,
                                  std::vector<size_t> &snapshotCounts,
                                  std::vector<size_t> &otherGroupCounts,
                                  std::vector<size_t> &probeCounts);

/*
 * Open a RADIO with the hops, the ToS and the loop and connect it to the endpoint.
 * Get false when libzmq refuses an option or the connect.
 */
[[nodiscard]] bool openRadio(zmq::socket_t &radio,
                             int hops,
                             int typeOfService,
                             bool multicastLoop,
                             const std::string &endpoint);

/*
 * Open a DISH, bind it to the endpoint and join the group, get false when libzmq refuses a step.
 */
[[nodiscard]] bool openDish(zmq::socket_t &dish,
                            const std::string &endpoint,
                            const std::string &group);

/*
 * Two DISH sockets of the sending host on one group: both get every snapshot, a leave stops one of them.
 */
[[nodiscard]] size_t runTwoDishes(zmq::context_t &context,
                                  const netcom::Clock::Clock &clock,
                                  const std::string &endpoint,
                                  uint64_t snapshotCount,
                                  int hops,
                                  int typeOfService);

/*
 * The multicast loop on and off with a DISH of the sending host.
 */
[[nodiscard]] size_t runLoopOff(zmq::context_t &context,
                                const netcom::Clock::Clock &clock,
                                const std::string &endpoint,
                                uint64_t snapshotCount,
                                int hops,
                                int typeOfService);

/*
 * Many snapshots to one DISH, the ones that the network drops stay lost.
 */
[[nodiscard]] size_t runLoss(zmq::context_t &context,
                             const netcom::Clock::Clock &clock,
                             const std::string &endpoint,
                             uint64_t snapshotCount,
                             int hops,
                             int typeOfService);

/*
 * A snapshot at once after the bind of a DISH and one a moment later.
 */
[[nodiscard]] size_t runEarly(zmq::context_t &context,
                              const netcom::Clock::Clock &clock,
                              const std::string &endpoint,
                              uint64_t snapshotCount,
                              int hops,
                              int typeOfService);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultSnapshotCount = 20;
    static constexpr uint64_t lossSnapshotCount = 1000;
    static constexpr uint64_t maximumSnapshotCount = 100000;
    static constexpr uint64_t maximumHops = 255;
    static constexpr uint64_t maximumTypeOfService = 255;
    CommandLine::CommandLine commandLine("netcom_example_43_multicast_radio_dish", "");
    commandLine.addTextOption(
        "--mode",
        "MODE",
        "lo: two DISHes on the loopback interface, lab: the same on d0 of the multicast lab, "
        "loop-off: the loop on and off on d0, loss: many snapshots for netem, early: a send at "
        "once after the bind",
        "lo",
        {"lo", "lab", "loop-off", "loss", "early"});
    commandLine
        .addTextOption("--interface",
                       "ADDRESS",
                       "address of the interface, 127.0.0.1 for lo, loss and early, the address of "
                       "d0 for lab and loop-off",
                       "");
    commandLine.addFlag("--no-interface",
                        "leave the interface out of the endpoint, the multicast route decides");
    commandLine.addNumberOption("--snapshots",
                                "N",
                                "snapshots that the RADIO sends, default 1000 in the mode loss",
                                defaultSnapshotCount,
                                1,
                                maximumSnapshotCount);
    commandLine.addNumberOption("--port",
                                "PORT",
                                "UDP port of the group",
                                Settings::RADIO_DISH_PORT,
                                1024,
                                65535);
    commandLine.addNumberOption("--hops",
                                "N",
                                "TTL of the datagrams, ZMQ_MULTICAST_HOPS",
                                Settings::MULTICAST_HOPS,
                                1,
                                maximumHops);
    commandLine
        .addNumberOption("--tos",
                         "N",
                         "ToS byte that the RADIO asks for with ZMQ_TOS, udp:// does not apply it",
                         0,
                         0,
                         maximumTypeOfService);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the mode picks the interface and the snapshot count unless the command line names them
    const std::string mode = commandLine.getText("--mode");
    const bool labInterface = mode == "lab" || mode == "loop-off";
    std::string interface = commandLine.getGiven("--interface")
                                ? commandLine.getText("--interface")
                                : std::string(labInterface ? Settings::MULTICAST_LAB_ADDRESS
                                                           : Settings::LOOPBACK_ADDRESS);
    if (commandLine.getFlag("--no-interface")) {
        interface.clear();
    }
    const uint64_t snapshotCount = commandLine.getGiven("--snapshots") || mode != "loss"
                                       ? commandLine.getNumber("--snapshots")
                                       : lossSnapshotCount;
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));
    const int hops = static_cast<int>(commandLine.getNumber("--hops"));
    const int typeOfService = static_cast<int>(commandLine.getNumber("--tos"));

    // one endpoint for the RADIO and every DISH: the interface, the group and the port
    const std::string endpoint = Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                                interface,
                                                                Settings::RADIO_DISH_GROUP,
                                                                port);
    Utils::printLine("mode " + mode + ", endpoint " + endpoint + ", hops " + std::to_string(hops));

    // run the mode
    HostClock::HostClock hostClock;
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    size_t mismatchCount = 0;
    if (mode == "loop-off") {
        mismatchCount = runLoopOff(context, hostClock, endpoint, snapshotCount, hops, typeOfService);
    } else if (mode == "loss") {
        mismatchCount = runLoss(context, hostClock, endpoint, snapshotCount, hops, typeOfService);
    } else if (mode == "early") {
        mismatchCount = runEarly(context, hostClock, endpoint, snapshotCount, hops, typeOfService);
    } else {
        mismatchCount
            = runTwoDishes(context, hostClock, endpoint, snapshotCount, hops, typeOfService);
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

std::vector<uint8_t> getSnapshotBytes(const netcom::Clock::Clock &clock, const uint64_t tick)
{
    using namespace netcom;

    // two players of the room, the request id of the envelope is the tick
    std::vector<ArenaMessages::EntityState> entityStates;
    for (uint16_t entityId = 1; entityId <= 2; ++entityId) {
        ArenaMessages::EntityState entityState;
        entityState.entityId = entityId;
        entityState.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
        entityState.positionX = static_cast<uint16_t>(10 * entityId);
        entityState.positionY = static_cast<uint16_t>(tick % 100);
        entityState.directionType = ArenaDefinitions::DirectionType::EAST;
        entityState.health = 100;
        entityState.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        entityStates.push_back(entityState);
    }
    const ArenaMessages::KeyframeMessage keyframeMessage(tick, 0, entityStates);
    const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                          ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME),
                                      tick,
                                      clock.getWallTime(),
                                      keyframeMessage.getBytes());
    return envelope.getBytes();
}

bool sendSnapshot(zmq::socket_t &radio,
                  const std::string &group,
                  const std::vector<uint8_t> &payload)
{
    using namespace netcom;

    // refuse before the socket sees the message
    if (payload.empty() || !ArenaMessages::getDatagramSizeAllowed(group.size(), payload.size())) {
        return false;
    }

    // the group is a property of the message, set it through the C API that reports an error as a result
    zmq_msg_t message;
    if (zmq_msg_init_size(&message, payload.size()) != 0) {
        return false;
    }
    std::memcpy(zmq_msg_data(&message), payload.data(), payload.size());
    if (zmq_msg_set_group(&message, group.c_str()) != 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }

    // send without waiting, a full queue is a refusal
    if (zmq_msg_send(&message, radio.handle(), ZMQ_DONTWAIT) < 0) {
        [[maybe_unused]] const int closeResult = zmq_msg_close(&message);
        return false;
    }
    return true;
}

void readSnapshots(const std::vector<zmq::socket_t *> &dishes,
                   const std::string &group,
                   std::vector<size_t> &snapshotCounts,
                   std::vector<size_t> &otherGroupCounts,
                   std::vector<size_t> &probeCounts)
{
    using namespace netcom;

    // read every DISH until it is empty
    for (size_t index = 0; index < dishes.size(); ++index) {
        zmq::message_t message;
        while (dishes[index]->recv(message, zmq::recv_flags::dontwait).has_value()) {
            // a datagram of another group must never get through the filter of the DISH
            if (message.group() != group) {
                ++otherGroupCounts[index];
                continue;
            }

            // the request id of the envelope is the tick, zero is a probe
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(message.data()),
                                       message.size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            if (envelope.getRequestId() == 0) {
                ++probeCounts[index];
            } else {
                ++snapshotCounts[index];
            }
        }
    }
}

bool waitForProbes(zmq::socket_t &radio,
                   const std::vector<zmq::socket_t *> &dishes,
                   const netcom::Clock::Clock &clock,
                   const std::string &group,
                   std::vector<size_t> &snapshotCounts,
                   std::vector<size_t> &otherGroupCounts,
                   std::vector<size_t> &probeCounts)
{
    // one probe every ten milliseconds for one second at most
    static constexpr std::chrono::milliseconds probeTimeout = std::chrono::milliseconds(1000);
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(10);
    const std::vector<uint8_t> probe = getSnapshotBytes(clock, 0);
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    return waitUntil(probeTimeout,
                     [&radio,
                      &dishes,
                      &group,
                      &snapshotCounts,
                      &otherGroupCounts,
                      &probeCounts,
                      &probe,
                      &nextProbe]() {
                         if (std::chrono::steady_clock::now() >= nextProbe) {
                             nextProbe += probePeriod;
                             if (!sendSnapshot(radio, group, probe)) {
                                 return false;
                             }
                         }
                         readSnapshots(dishes, group, snapshotCounts, otherGroupCounts, probeCounts);
                         return std::find(probeCounts.cbegin(), probeCounts.cend(), 0)
                                == probeCounts.cend();
                     });
}

size_t sendAndCount(zmq::socket_t &radio,
                    const std::vector<zmq::socket_t *> &dishes,
                    const netcom::Clock::Clock &clock,
                    const std::string &group,
                    const uint64_t snapshotCount,
                    std::vector<size_t> &snapshotCounts,
                    std::vector<size_t> &otherGroupCounts,
                    std::vector<size_t> &probeCounts)
{
    // a pause after every snapshot keeps the queues of the DISHes short
    static constexpr std::chrono::microseconds sendPause = std::chrono::microseconds(500);
    static constexpr std::chrono::milliseconds quietPeriod = std::chrono::milliseconds(500);
    static constexpr std::chrono::milliseconds readPeriod = std::chrono::milliseconds(1);
    size_t sentCount = 0;
    for (uint64_t tick = 1; tick <= snapshotCount; ++tick) {
        if (sendSnapshot(radio, group, getSnapshotBytes(clock, tick))) {
            ++sentCount;
        }
        readSnapshots(dishes, group, snapshotCounts, otherGroupCounts, probeCounts);
        std::this_thread::sleep_for(sendPause);
    }

    // read until no DISH got anything for the quiet period
    std::vector<size_t> lastCounts = snapshotCounts;
    std::chrono::steady_clock::time_point quietSince = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - quietSince < quietPeriod) {
        readSnapshots(dishes, group, snapshotCounts, otherGroupCounts, probeCounts);
        if (snapshotCounts != lastCounts) {
            lastCounts = snapshotCounts;
            quietSince = std::chrono::steady_clock::now();
        }
        std::this_thread::sleep_for(readPeriod);
    }
    return sentCount;
}

bool openRadio(zmq::socket_t &radio,
               const int hops,
               const int typeOfService,
               const bool multicastLoop,
               const std::string &endpoint)
{
    // the options apply before the connect, the C API reports a refusal as a result
    const int lingerValue = 0;
    const int loopValue = multicastLoop ? 1 : 0;
    return zmq_setsockopt(radio.handle(), ZMQ_LINGER, &lingerValue, sizeof(lingerValue)) == 0
           && zmq_setsockopt(radio.handle(), ZMQ_MULTICAST_HOPS, &hops, sizeof(hops)) == 0
           && zmq_setsockopt(radio.handle(), ZMQ_MULTICAST_LOOP, &loopValue, sizeof(loopValue)) == 0
           && zmq_setsockopt(radio.handle(), ZMQ_TOS, &typeOfService, sizeof(typeOfService)) == 0
           && zmq_connect(radio.handle(), endpoint.c_str()) == 0;
}

bool openDish(zmq::socket_t &dish, const std::string &endpoint, const std::string &group)
{
    // the DISH drops what it did not read at close
    const int lingerValue = 0;
    return zmq_setsockopt(dish.handle(), ZMQ_LINGER, &lingerValue, sizeof(lingerValue)) == 0
           && zmq_bind(dish.handle(), endpoint.c_str()) == 0
           && zmq_join(dish.handle(), group.c_str()) == 0;
}

size_t runTwoDishes(zmq::context_t &context,
                    const netcom::Clock::Clock &clock,
                    const std::string &endpoint,
                    const uint64_t snapshotCount,
                    const int hops,
                    const int typeOfService)
{
    using namespace netcom;

    // two DISH sockets bind the same group and port, the second bind shares the port
    size_t mismatchCount = 0;
    const std::string group = ArenaMessages::getRoomTopic(7);
    const std::string otherGroup = ArenaMessages::getRoomTopic(8);
    zmq::socket_t firstDish(context, zmq::socket_type::dish);
    zmq::socket_t secondDish(context, zmq::socket_type::dish);
    zmq::socket_t radio(context, zmq::socket_type::radio);
    const bool opened = openDish(firstDish, endpoint, group)
                        && openDish(secondDish, endpoint, group)
                        && openRadio(radio, hops, typeOfService, Settings::MULTICAST_LOOP, endpoint);
    printCheck("two DISHes joined " + group + " and the RADIO connected, libzmq reported no error",
               opened,
               mismatchCount);
    if (!opened) {
        return mismatchCount;
    }

    // the probes show that both sockets are open, the snapshots of room 8 reach nobody
    const std::vector<zmq::socket_t *> dishes({&firstDish, &secondDish});
    std::vector<size_t> snapshotCounts(dishes.size(), 0);
    std::vector<size_t> otherGroupCounts(dishes.size(), 0);
    std::vector<size_t> probeCounts(dishes.size(), 0);
    const bool probed
        = waitForProbes(radio, dishes, clock, group, snapshotCounts, otherGroupCounts, probeCounts);
    size_t otherSentCount = 0;
    for (uint64_t tick = 1; tick <= snapshotCount; ++tick) {
        if (sendSnapshot(radio, otherGroup, getSnapshotBytes(clock, tick))) {
            ++otherSentCount;
        }
    }
    const size_t sentCount = sendAndCount(radio,
                                          dishes,
                                          clock,
                                          group,
                                          snapshotCount,
                                          snapshotCounts,
                                          otherGroupCounts,
                                          probeCounts);
    Utils::printLine("the RADIO sent " + std::to_string(sentCount) + " snapshots of " + group
                     + " and " + std::to_string(otherSentCount) + " of " + otherGroup);
    Utils::printLine("  first DISH: " + group + " " + std::to_string(snapshotCounts[0])
                     + ", other groups " + std::to_string(otherGroupCounts[0]));
    Utils::printLine("  second DISH: " + group + " " + std::to_string(snapshotCounts[1])
                     + ", other groups " + std::to_string(otherGroupCounts[1]));
    printCheck("each DISH received every snapshot of its group and nothing of another group",
               probed && sentCount == snapshotCount && snapshotCounts[0] == sentCount
                   && snapshotCounts[1] == sentCount && otherGroupCounts[0] == 0
                   && otherGroupCounts[1] == 0,
               mismatchCount);
    if (!probed) {
        Utils::printLine("  no probe arrived: without an interface the group needs a multicast "
                         "route, the loss is silent");
    }

    // after a leave the first DISH gets nothing more of the group, the second one goes on
    const bool left = zmq_leave(firstDish.handle(), group.c_str()) == 0;
    std::vector<size_t> afterCounts(dishes.size(), 0);
    const size_t afterSentCount = sendAndCount(radio,
                                               dishes,
                                               clock,
                                               group,
                                               snapshotCount,
                                               afterCounts,
                                               otherGroupCounts,
                                               probeCounts);
    Utils::printLine("after the first DISH left " + group + ": first DISH "
                     + std::to_string(afterCounts[0]) + ", second DISH "
                     + std::to_string(afterCounts[1]));
    printCheck("the DISH that left got nothing more, the other one got every snapshot",
               left && afterCounts[0] == 0 && afterCounts[1] == afterSentCount && afterSentCount > 0,
               mismatchCount);
    return mismatchCount;
}

size_t runLoopOff(zmq::context_t &context,
                  const netcom::Clock::Clock &clock,
                  const std::string &endpoint,
                  const uint64_t snapshotCount,
                  const int hops,
                  const int typeOfService)
{
    using namespace netcom;

    // a DISH of the sending host and a RADIO with the loop on
    size_t mismatchCount = 0;
    const std::string group = ArenaMessages::getRoomTopic(7);
    zmq::socket_t dish(context, zmq::socket_type::dish);
    zmq::socket_t loopRadio(context, zmq::socket_type::radio);
    const bool opened = openDish(dish, endpoint, group)
                        && openRadio(loopRadio, hops, typeOfService, true, endpoint);
    const std::vector<zmq::socket_t *> dishes({&dish});
    std::vector<size_t> loopCounts(dishes.size(), 0);
    std::vector<size_t> otherGroupCounts(dishes.size(), 0);
    std::vector<size_t> probeCounts(dishes.size(), 0);
    const bool probed = opened
                        && waitForProbes(loopRadio,
                                         dishes,
                                         clock,
                                         group,
                                         loopCounts,
                                         otherGroupCounts,
                                         probeCounts);
    const size_t loopSentCount = sendAndCount(loopRadio,
                                              dishes,
                                              clock,
                                              group,
                                              snapshotCount,
                                              loopCounts,
                                              otherGroupCounts,
                                              probeCounts);
    Utils::printLine("ZMQ_MULTICAST_LOOP 1: the DISH received " + std::to_string(loopCounts[0])
                     + " of " + std::to_string(loopSentCount));
    printCheck("with the loop on, the DISH of the sending host received every snapshot",
               opened && probed && loopCounts[0] == loopSentCount,
               mismatchCount);

    // the same with the loop off: a real NIC sends the datagram away and keeps no copy for this host
    loopRadio.close();
    zmq::socket_t quietRadio(context, zmq::socket_type::radio);
    const bool quietOpened = openRadio(quietRadio, hops, typeOfService, false, endpoint);
    std::vector<size_t> quietCounts(dishes.size(), 0);
    std::vector<size_t> quietProbeCounts(dishes.size(), 0);
    [[maybe_unused]] const bool quietProbed = waitForProbes(quietRadio,
                                                            dishes,
                                                            clock,
                                                            group,
                                                            quietCounts,
                                                            otherGroupCounts,
                                                            quietProbeCounts);
    const size_t quietSentCount = sendAndCount(quietRadio,
                                               dishes,
                                               clock,
                                               group,
                                               snapshotCount,
                                               quietCounts,
                                               otherGroupCounts,
                                               quietProbeCounts);
    Utils::printLine("ZMQ_MULTICAST_LOOP 0: the DISH received " + std::to_string(quietCounts[0])
                     + " of " + std::to_string(quietSentCount));
    printCheck("with the loop off, the DISH of the sending host received nothing on " + endpoint,
               quietOpened && quietSentCount == snapshotCount && quietCounts[0] == 0
                   && quietProbeCounts[0] == 0,
               mismatchCount);
    return mismatchCount;
}

size_t runLoss(zmq::context_t &context,
               const netcom::Clock::Clock &clock,
               const std::string &endpoint,
               const uint64_t snapshotCount,
               const int hops,
               const int typeOfService)
{
    using namespace netcom;

    // one DISH and a RADIO that asks for a ToS that udp:// never sets
    size_t mismatchCount = 0;
    const std::string group = ArenaMessages::getRoomTopic(7);
    zmq::socket_t dish(context, zmq::socket_type::dish);
    zmq::socket_t radio(context, zmq::socket_type::radio);
    const bool opened = openDish(dish, endpoint, group)
                        && openRadio(radio, hops, typeOfService, Settings::MULTICAST_LOOP, endpoint);
    const std::vector<zmq::socket_t *> dishes({&dish});
    std::vector<size_t> snapshotCounts(dishes.size(), 0);
    std::vector<size_t> otherGroupCounts(dishes.size(), 0);
    std::vector<size_t> probeCounts(dishes.size(), 0);
    const bool probed = opened
                        && waitForProbes(radio,
                                         dishes,
                                         clock,
                                         group,
                                         snapshotCounts,
                                         otherGroupCounts,
                                         probeCounts);
    printCheck("the DISH is open and a probe arrived", probed, mismatchCount);

    // nothing repairs a datagram that the network drops
    const size_t sentCount = sendAndCount(radio,
                                          dishes,
                                          clock,
                                          group,
                                          snapshotCount,
                                          snapshotCounts,
                                          otherGroupCounts,
                                          probeCounts);
    Utils::printLine("radio sent " + std::to_string(sentCount) + ", dish received "
                     + std::to_string(snapshotCounts[0]));
    printCheck("the DISH received some snapshots and no more than the RADIO sent",
               snapshotCounts[0] > 0 && snapshotCounts[0] <= sentCount && otherGroupCounts[0] == 0,
               mismatchCount);
    return mismatchCount;
}

size_t runEarly(zmq::context_t &context,
                const netcom::Clock::Clock &clock,
                const std::string &endpoint,
                [[maybe_unused]] const uint64_t snapshotCount,
                const int hops,
                const int typeOfService)
{
    using namespace netcom;

    // a RADIO that is known to send: a DISH of a probe group gets its probes
    size_t mismatchCount = 0;
    const std::string probeGroup = ArenaMessages::getRoomTopic(8);
    const std::string group = ArenaMessages::getRoomTopic(7);
    zmq::socket_t probeDish(context, zmq::socket_type::dish);
    zmq::socket_t radio(context, zmq::socket_type::radio);
    const bool opened = openDish(probeDish, endpoint, probeGroup)
                        && openRadio(radio, hops, typeOfService, Settings::MULTICAST_LOOP, endpoint);
    const std::vector<zmq::socket_t *> probeDishes({&probeDish});
    std::vector<size_t> snapshotCounts(probeDishes.size(), 0);
    std::vector<size_t> otherGroupCounts(probeDishes.size(), 0);
    std::vector<size_t> probeCounts(probeDishes.size(), 0);
    const bool probed = opened
                        && waitForProbes(radio,
                                         probeDishes,
                                         clock,
                                         probeGroup,
                                         snapshotCounts,
                                         otherGroupCounts,
                                         probeCounts);
    printCheck("the RADIO sends, the DISH of the probe group got a probe", probed, mismatchCount);

    // a new DISH binds and the first snapshot leaves at once, the I/O thread opens the socket after the bind returned
    static constexpr std::chrono::milliseconds lateDelay = std::chrono::milliseconds(20);
    static constexpr std::chrono::milliseconds readTimeout = std::chrono::milliseconds(1000);
    zmq::socket_t dish(context, zmq::socket_type::dish);
    const bool bound = openDish(dish, endpoint, group);
    const bool earlySent = sendSnapshot(radio, group, getSnapshotBytes(clock, 1));
    std::this_thread::sleep_for(lateDelay);
    const bool lateSent = sendSnapshot(radio, group, getSnapshotBytes(clock, 2));

    // the snapshot of tick 2 must arrive, the one of tick 1 is lost in nearly every run and the program says which
    std::vector<uint64_t> receivedTicks;
    const bool lateReceived = waitUntil(readTimeout, [&dish, &group, &receivedTicks]() {
        zmq::message_t message;
        while (dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
            Envelope::Envelope envelope;
            if (message.group() == group
                && Envelope::readEnvelope(static_cast<const uint8_t *>(message.data()),
                                          message.size(),
                                          envelope)
                       == Definitions::MessageStatusType::DECODED) {
                receivedTicks.push_back(envelope.getRequestId());
            }
        }
        return !receivedTicks.empty() && receivedTicks.back() == 2;
    });
    const bool earlyLost = receivedTicks.size() == 1;
    Utils::printLine(std::string("the snapshot sent at once after the bind: ")
                     + (earlyLost ? "lost" : "received"));
    Utils::printLine(std::string("the snapshot sent ") + std::to_string(lateDelay.count())
                     + " ms later: " + (lateReceived ? "received" : "lost"));
    printCheck("the snapshot sent after the wait arrived, the bind reported no error",
               bound && earlySent && lateSent && lateReceived,
               mismatchCount);
    return mismatchCount;
}
