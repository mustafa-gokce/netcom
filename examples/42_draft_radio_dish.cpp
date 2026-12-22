#include <cerrno>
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
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/HostClock.h"
#include "../core/include/Utils.h"
#include "../message/include/Envelope.h"

/*
 * Wait up to ten seconds for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(const std::function<bool()> &condition);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Get the states of a number of players, one entity each, with rising ids and the wire types of the arena.
 */
[[nodiscard]] std::vector<netcom::ArenaMessages::EntityState> getEntityStates(size_t entityCount);

/*
 * Get the bytes of the room snapshot of a tick as the arena sends it: an envelope that holds a keyframe.
 */
[[nodiscard]] std::vector<uint8_t> getSnapshotBytes(const netcom::Clock::Clock &clock,
                                                    uint64_t tick,
                                                    size_t entityCount);

/*
 * Send one snapshot as a RADIO message of a group.
 * libzmq 4.3.5 copies the length of the group, the group and the payload into a buffer of 8192 bytes.
 * It checks nothing, so a datagram that getDatagramSizeAllowed rejects never reaches zmq_send.
 * Get false for such a datagram.
 */
[[nodiscard]] bool sendSnapshot(zmq::socket_t &radio,
                                const std::string &group,
                                const std::vector<uint8_t> &payload);

/*
 * Send the snapshot of a tick until the DISH has received it, UDP promises no delivery and a datagram may be early.
 * Get the tick that the DISH read from the datagram, zero when nothing arrived.
 * Count the datagrams of another group than room 1 that the DISH handed out on the way, the filter lets none pass.
 */
[[nodiscard]] uint64_t sendUntilReceived(zmq::socket_t &radio,
                                         zmq::socket_t &dish,
                                         const netcom::Clock::Clock &clock,
                                         uint64_t tick,
                                         std::string &receivedGroup,
                                         size_t &receivedSize,
                                         size_t &otherGroupCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultSnapshotCount = 20;
    static constexpr uint64_t maximumSnapshotCount = 10000;
    static constexpr uint64_t portAttemptCount = 20;
    CommandLine::CommandLine commandLine("netcom_example_42_draft_radio_dish", "");
    commandLine.addNumberOption("--snapshots",
                                "N",
                                "room snapshots that the RADIO sends to the DISH",
                                defaultSnapshotCount,
                                1,
                                maximumSnapshotCount);
    commandLine.addNumberOption("--port",
                                "PORT",
                                "UDP port of the DISH on the loopback address",
                                5596,
                                1024,
                                65535);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint64_t snapshotCount = commandLine.getNumber("--snapshots");
    const uint64_t firstPort = commandLine.getNumber("--port");

    // the DISH binds a UDP port, the number of a star port cannot be read back, so the example tries the next ports
    HostClock::HostClock hostClock;
    zmq::context_t context(1);
    zmq::socket_t dish(context, zmq::socket_type::dish);
    zmq::socket_t radio(context, zmq::socket_type::radio);
    dish.set(zmq::sockopt::linger, 0);
    radio.set(zmq::sockopt::linger, 0);
    size_t mismatchCount = 0;
    std::string endpoint;
    for (uint64_t offset = 0;
         offset < portAttemptCount && endpoint.empty() && firstPort + offset <= 65535;
         ++offset) {
        const std::string candidate = "udp://127.0.0.1:" + std::to_string(firstPort + offset);
        if (zmq_bind(dish.handle(), candidate.c_str()) == 0) {
            endpoint = candidate;
        }
    }
    if (endpoint.empty()) {
        // warn the user
        const std::string warningMessage = "No UDP port from " + std::to_string(firstPort)
                                           + " is free";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the RADIO connects to the port of the DISH, the DISH takes the messages of the groups that it joined only
    const std::string group = ArenaMessages::getRoomTopic(1);
    const std::string otherGroup = ArenaMessages::getRoomTopic(2);
    Utils::printLine("the DISH binds a UDP port of the loopback address and joins the group "
                     + group);
    const bool connected = zmq_connect(radio.handle(), endpoint.c_str()) == 0;
    const bool joined = zmq_join(dish.handle(), group.c_str()) == 0;
    printCheck("the RADIO connected to the DISH and the DISH joined the group",
               connected && joined,
               mismatchCount);

    // every snapshot goes out in its own datagram and arrives with its tick
    Utils::printLine("the RADIO sends " + std::to_string(snapshotCount) + " snapshots to the group "
                     + group);
    size_t receivedCount = 0;
    size_t otherGroupCount = 0;
    uint64_t lastTick = 0;
    bool inOrder = true;
    for (uint64_t tick = 1; tick <= snapshotCount; ++tick) {
        std::string receivedGroup;
        size_t receivedSize = 0;
        const uint64_t receivedTick = sendUntilReceived(radio,
                                                        dish,
                                                        hostClock,
                                                        tick,
                                                        receivedGroup,
                                                        receivedSize,
                                                        otherGroupCount);
        if (receivedTick == 0 || receivedGroup != group) {
            inOrder = false;
            break;
        }
        ++receivedCount;
        inOrder = inOrder && receivedTick >= lastTick;
        lastTick = receivedTick;
        if (tick == 1 || tick == snapshotCount) {
            Utils::printLine("  the DISH got the snapshot of tick " + std::to_string(receivedTick)
                             + " in the group " + receivedGroup + ", "
                             + std::to_string(receivedSize) + " bytes");
        }
    }
    printCheck("the DISH received every snapshot",
               receivedCount == snapshotCount && inOrder,
               mismatchCount);

    // a message to a group that the DISH did not join is filtered out by the DISH
    Utils::printLine("the RADIO sends to " + otherGroup + " that the DISH did not join");
    const bool sentToOther = sendSnapshot(radio, otherGroup, getSnapshotBytes(hostClock, 1, 1));
    std::string sentinelGroup;
    size_t sentinelSize = 0;
    const uint64_t sentinelTick = sendUntilReceived(radio,
                                                    dish,
                                                    hostClock,
                                                    snapshotCount + 1,
                                                    sentinelGroup,
                                                    sentinelSize,
                                                    otherGroupCount);
    printCheck("the next datagram that the DISH got was the one of its own group",
               sentToOther && sentinelTick == snapshotCount + 1 && sentinelGroup == group
                   && otherGroupCount == 0,
               mismatchCount);

    // after a leave the group is filtered out as well, a second group shows it
    Utils::printLine("the DISH leaves " + group + " and joins " + otherGroup);
    const bool left = zmq_leave(dish.handle(), group.c_str()) == 0;
    const bool joinedOther = zmq_join(dish.handle(), otherGroup.c_str()) == 0;
    const bool sentToLeft = sendSnapshot(radio, group, getSnapshotBytes(hostClock, 1, 1));
    std::string afterGroup;
    size_t afterSize = 0;
    size_t leftGroupCount = 0;
    const std::vector<uint8_t> otherBytes = getSnapshotBytes(hostClock, 1, 1);
    const bool afterReceived = waitUntil(
        [&radio, &dish, &otherGroup, &otherBytes, &afterGroup, &afterSize, &leftGroupCount]() {
            const bool sent = sendSnapshot(radio, otherGroup, otherBytes);
            zmq::message_t message;
            if (!sent || !dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
                return false;
            }

            // the DISH filters at every read, so even a datagram of room 1 that waited since before the leave stays out
            if (message.group() != otherGroup) {
                ++leftGroupCount;
                return false;
            }
            afterGroup = message.group();
            afterSize = message.size();
            return true;
        });
    printCheck("the DISH got room 2 and nothing of room 1 after it left room 1",
               left && joinedOther && sentToLeft && afterReceived && afterGroup == otherGroup
                   && afterSize > 0 && leftGroupCount == 0,
               mismatchCount);

    // a group is at most 255 bytes long, libzmq refuses a longer one
    const std::string longestGroup(ArenaSettings::MAXIMUM_GROUP_SIZE, 'g');
    const std::string tooLongGroup(ArenaSettings::MAXIMUM_GROUP_SIZE + 1, 'g');
    Utils::printLine("a group of " + std::to_string(longestGroup.size()) + " bytes and one of "
                     + std::to_string(tooLongGroup.size()) + " bytes");
    const bool longestJoined = zmq_join(dish.handle(), longestGroup.c_str()) == 0;
    const bool tooLongRefused = zmq_join(dish.handle(), tooLongGroup.c_str()) == -1
                                && zmq_errno() == EINVAL;
    printCheck("the group of 255 bytes joined and the group of 256 bytes was refused with EINVAL",
               longestJoined && tooLongRefused,
               mismatchCount);

    // a snapshot over the datagram cap never reaches zmq_send
    const size_t fullEntityCount = ArenaSettings::MAXIMUM_ENTITY_COUNT;
    const std::vector<uint8_t> fullSnapshot = getSnapshotBytes(hostClock, 1, fullEntityCount);
    Utils::printLine("a snapshot of a full room has " + std::to_string(fullEntityCount)
                     + " entities and " + std::to_string(fullSnapshot.size()) + " bytes, the cap is "
                     + std::to_string(ArenaSettings::DATAGRAM_PAYLOAD_SIZE) + " bytes");
    printCheck("the sender refused the full snapshot before zmq_send",
               !ArenaMessages::getDatagramSizeAllowed(group.size(), fullSnapshot.size())
                   && !sendSnapshot(radio, group, fullSnapshot),
               mismatchCount);

    // the largest snapshot that passes fits into one datagram below the path MTU
    const size_t passingEntityCount = 100;
    const std::vector<uint8_t> passingSnapshot = getSnapshotBytes(hostClock, 1, passingEntityCount);
    Utils::printLine("a snapshot of " + std::to_string(passingEntityCount) + " entities has "
                     + std::to_string(passingSnapshot.size()) + " bytes");
    printCheck("the sender accepted the snapshot below the cap",
               ArenaMessages::getDatagramSizeAllowed(group.size(), passingSnapshot.size())
                   && sendSnapshot(radio, otherGroup, passingSnapshot),
               mismatchCount);

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool waitUntil(const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::seconds waitTimeout = std::chrono::seconds(10);
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + waitTimeout;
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

std::vector<netcom::ArenaMessages::EntityState> getEntityStates(const size_t entityCount)
{
    using namespace netcom;

    // players with rising ids on a diagonal of the map
    std::vector<ArenaMessages::EntityState> entityStates;
    for (size_t index = 0; index < entityCount; ++index) {
        ArenaMessages::EntityState entityState;
        entityState.entityId = static_cast<uint16_t>(index + 1);
        entityState.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
        entityState.positionX = static_cast<uint16_t>(16 + index);
        entityState.positionY = static_cast<uint16_t>(8 + index % 100);
        entityState.directionType = ArenaDefinitions::DirectionType::EAST;
        entityState.health = 100;
        entityState.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        entityStates.push_back(entityState);
    }
    return entityStates;
}

std::vector<uint8_t> getSnapshotBytes(const netcom::Clock::Clock &clock,
                                      const uint64_t tick,
                                      const size_t entityCount)
{
    using namespace netcom;

    // the keyframe is the body, the request id of the envelope is the tick
    const ArenaMessages::KeyframeMessage keyframeMessage(tick, 0, getEntityStates(entityCount));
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

uint64_t sendUntilReceived(zmq::socket_t &radio,
                           zmq::socket_t &dish,
                           const netcom::Clock::Clock &clock,
                           const uint64_t tick,
                           std::string &receivedGroup,
                           size_t &receivedSize,
                           size_t &otherGroupCount)
{
    using namespace netcom;

    // every round sends the snapshot once and reads once, a datagram of an older round is read first
    const std::string group = ArenaMessages::getRoomTopic(1);
    const std::vector<uint8_t> bytes = getSnapshotBytes(clock, tick, 1);
    uint64_t receivedTick = 0;
    const bool received = waitUntil([&radio,
                                     &dish,
                                     &group,
                                     &bytes,
                                     &tick,
                                     &receivedTick,
                                     &receivedGroup,
                                     &receivedSize,
                                     &otherGroupCount]() {
        if (!sendSnapshot(radio, group, bytes)) {
            return false;
        }
        zmq::message_t message;
        if (!dish.recv(message, zmq::recv_flags::dontwait).has_value()) {
            return false;
        }

        // a datagram of another group must never get through the filter of the DISH
        if (message.group() != group) {
            ++otherGroupCount;
            return false;
        }

        // the datagram holds an envelope with a keyframe, its request id is the tick
        Envelope::Envelope envelope;
        if (Envelope::readEnvelope(static_cast<const uint8_t *>(message.data()),
                                   message.size(),
                                   envelope)
            != Definitions::MessageStatusType::DECODED) {
            return false;
        }
        const ArenaMessages::KeyframeMessage keyframeMessage(envelope.getBody().data(),
                                                             envelope.getBody().size());
        if (!keyframeMessage.getValid() || keyframeMessage.getTick() != tick) {
            return false;
        }
        receivedTick = keyframeMessage.getTick();
        receivedGroup = message.group();
        receivedSize = message.size();
        return true;
    });
    return received ? receivedTick : 0;
}
