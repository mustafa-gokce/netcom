#ifndef NETCOM_ROOM_SIMULATION_H
#define NETCOM_ROOM_SIMULATION_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <msgpack.hpp>
#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../message/include/MessageReader.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaSettings.h"
#include "../include/Room.h"
#include "../include/TickClock.h"

namespace netcom::RoomSimulation {

constexpr size_t JOIN_COMMAND_FIELD_COUNT = 3;   // join token, room id and name
constexpr size_t INPUT_COMMAND_FIELD_COUNT = 3;  // room id, entity id and the INPUT envelope
constexpr size_t NACK_COMMAND_FIELD_COUNT = 4;   // room id, entity id, channel and last tick
constexpr size_t SEAT_COMMAND_FIELD_COUNT = 2;   // room id and entity id of a LEAVE, LOST or RESUME
constexpr size_t RESUME_COMMAND_FIELD_COUNT = 3; // seat and the join token of a rejoin
constexpr size_t JOINED_COMMAND_FIELD_COUNT = 6; // join token, status, seat, tick and seed
constexpr size_t SEND_COMMAND_FIELD_COUNT = 4;   // seat, message type and body
constexpr size_t KICK_COMMAND_FIELD_COUNT = 3;   // seat and kick reason
constexpr size_t REPORT_COMMAND_FIELD_COUNT = 4; // free rooms, players, tick time p99 and rooms

/*
 * Get the options of both ends of the PAIR with the queue size of the configuration at each end.
 */
[[nodiscard]] SocketOptions::SocketOptions getPairOptions(size_t queueSize);

/*
 * Get the array of a JOIN command: join token, room id and name.
 */
[[nodiscard]] std::vector<uint8_t> getJoinCommandBytes(uint64_t joinToken,
                                                       uint32_t roomId,
                                                       const std::string &name);

/*
 * Get the array of an INPUT command: room id, entity id and the bytes of the INPUT envelope.
 */
[[nodiscard]] std::vector<uint8_t> getInputCommandBytes(uint32_t roomId,
                                                        uint16_t entityId,
                                                        const std::vector<uint8_t> &envelopeBytes);

/*
 * Get the array of a NACK command: room id, entity id, channel and last tick.
 */
[[nodiscard]] std::vector<uint8_t> getNackCommandBytes(uint32_t roomId,
                                                       uint16_t entityId,
                                                       ArenaDefinitions::ChannelType channelType,
                                                       uint64_t lastTick);

/*
 * Get the array of a LEAVE or LOST command: room id and entity id.
 */
[[nodiscard]] std::vector<uint8_t> getSeatCommandBytes(uint32_t roomId, uint16_t entityId);

/*
 * Get the array of a RESUME command: room id, entity id and the join token of a rejoin, zero for none.
 * NOTE: the join token is a third field beyond the RESUME of ARENA.md, a rejoin is answered with JOINED.
 */
[[nodiscard]] std::vector<uint8_t> getResumeCommandBytes(uint32_t roomId,
                                                         uint16_t entityId,
                                                         uint64_t joinToken);

/*
 * Get the array of a JOINED command: join token, status, room id, entity id, tick and seed.
 */
[[nodiscard]] std::vector<uint8_t> getJoinedCommandBytes(
    uint64_t joinToken,
    ArenaDefinitions::ArenaStatusType arenaStatusType,
    uint32_t roomId,
    uint16_t entityId,
    uint64_t tick,
    uint64_t seed);

/*
 * Get the array of a SEND command: room id, entity id, message type and the body of the envelope.
 */
[[nodiscard]] std::vector<uint8_t> getSendCommandBytes(uint32_t roomId,
                                                       uint16_t entityId,
                                                       uint16_t messageType,
                                                       const std::vector<uint8_t> &body);

/*
 * Get the array of a KICK command: room id, entity id and the kick reason.
 */
[[nodiscard]] std::vector<uint8_t> getKickCommandBytes(
    uint32_t roomId, uint16_t entityId, ArenaDefinitions::KickReasonType kickReasonType);

/*
 * Get the array of a REPORT command: free rooms, players, tick time p99 and the rooms with their names.
 */
[[nodiscard]] std::vector<uint8_t> getReportCommandBytes(
    uint32_t capacity,
    uint32_t playerCount,
    uint32_t tickTimeP99,
    const std::vector<ArenaMessages::NodeRoom> &nodeRooms);

/*
 * Read a REPORT command into the load and the rooms of a node status, the endpoints stay as they are.
 */
[[nodiscard]] bool readReportCommand(const zmq::message_t &frame,
                                     ArenaMessages::NodeStatus &nodeStatus);

/*
 * Read the elements of the array of a command frame, at least the field count of them.
 */
[[nodiscard]] bool readCommandFields(MessageReader::MessageReader &messageReader,
                                     const zmq::message_t &frame,
                                     size_t fieldCount,
                                     std::vector<msgpack::object> &elements);

/*
 * Free the in-process endpoint of a bound socket before it closes, so a restart in the process binds it again.
 * libzmq frees an in-process endpoint only a moment after the close, a context that shuts down frees it anyway.
 */
void unbindInprocEndpoint(Socket::Socket &socket, const Context::Context &context);

/*
 * Configuration of a room node, the options of netcom_arena_room.
 */
struct RoomNodeConfiguration
{
    uint32_t nodeId = 1;           // number of the node, it names the ticket audience and the ports
    std::string commandEndpoint;   // endpoint that the command ROUTER binds
    std::string snapshotEndpoint;  // endpoint that the snapshot PUB binds
    std::string spectatorEndpoint; // endpoint that the spectator XPUB binds
    std::string advertisedAddress; // address in the endpoints that the node reports to the lobby
    std::string lobbyEndpoint; // lobby ROUTER, empty for a node without lobby and with open rooms
    uint64_t seed = 1;         // seed of the first room, the next rooms count up from it
    std::vector<uint8_t> ticketKey; // key of the join tickets and the node token, empty for open rooms
    std::string keyDirectory;       // arena_room CURVE pair and arena_lobby.key, empty for NULL
    std::string recordDirectory;    // directory of the replay files, empty for no replay
    size_t roomCapacity = ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM; // players of one room
    size_t maximumRoomCount = ArenaSettings::MAXIMUM_ROOM_COUNT;   // rooms of the node
    size_t maximumUsedTicketCount
        = ArenaSettings::MAXIMUM_USED_TICKET_COUNT; // ticket nonces that the node remembers
    size_t pairQueueSize
        = ArenaSettings::PAIR_QUEUE_SIZE; // commands at each end of the PAIR, a full end drops them
    std::chrono::milliseconds tickPeriod
        = ArenaSettings::TICK_PERIOD_MSEC; // simulated time of one tick
};

/*
 * Counters of the simulation thread of a room node.
 */
struct SimulationStatistics
{
    uint64_t tickCount = 0;           // ticks of every room run
    uint64_t droppedPeriodCount = 0;  // tick periods dropped after late wake-ups
    uint64_t overBudgetCount = 0;     // steps of the rooms that took longer than the tick budget
    uint64_t tickTimeP50 = 0;         // median step time of the rooms of the node in microseconds
    uint64_t tickTimeP99 = 0;         // 99th percentile of the step time in microseconds
    uint64_t roomCount = 0;           // open rooms
    uint64_t playerCount = 0;         // seated players
    uint64_t acceptedInputCount = 0;  // inputs taken by the input queues, late ones included
    uint64_t refusedInputCount = 0;   // inputs refused by the input queues
    uint64_t kickCount = 0;           // sessions kicked for refused inputs
    uint64_t keyframeCount = 0;       // keyframes sent on every channel
    uint64_t deltaCount = 0;          // deltas sent on every channel
    uint64_t nackCount = 0;           // NACKs answered
    uint64_t snapshotByteCount = 0;   // body bytes of every snapshot
    uint64_t spectatorFrameCount = 0; // spectator keyframes published
    uint64_t watchedRoomCount = 0;    // rooms with a spectator subscription
};

class RoomSimulation final : public GenericWorker::GenericWorker
{
public:
    /*
     * Simulation thread of a room node: the rooms, the tick clock, the snapshot PUB and the spectator XPUB.
     * It talks to the network thread over one inproc PAIR only, the network thread owns every session socket.
     * The loop waits in the reactor until the next tick is due, a quiet reactor alone wakes only every poll period.
     * The ticks run from maintain(), a late wake-up runs the bounded catch-up of the tick clock.
     * The XPUB runs with xpub_verbose, so every subscription to a spectator topic reaches the simulation.
     * libzmq passes an unsubscription only when the last subscriber of a topic leaves, so the watched rooms are a set.
     * A spectator topic is published only while somebody subscribes to it.
     * NOTE: the step time is measured with the steady clock for the statistics, the ticks follow the injected clock.
     */
    explicit RoomSimulation(Context::Context &context,
                            const Clock::Clock &clock,
                            std::string_view name,
                            const RoomNodeConfiguration &roomNodeConfiguration,
                            const std::string &pairEndpoint);
    ~RoomSimulation() final;

    // delete copy constructor and copy assignment operator
    RoomSimulation(const RoomSimulation &) = delete;
    RoomSimulation &operator=(const RoomSimulation &) = delete;

    // delete move constructor and move assignment operator
    RoomSimulation(RoomSimulation &&) = delete;
    RoomSimulation &operator=(RoomSimulation &&) = delete;

public:
    /*
     * Ask the loop to end and stop the thread, from the thread that started it.
     * The loop polls with its own timeout, so the stop request of the thread pipe alone does not end it.
     */
    void stop() final;

public:
    /*
     * Get the bound snapshot endpoint, empty before the start.
     */
    [[nodiscard]] std::string getSnapshotEndpoint() const;

    /*
     * Get the bound spectator endpoint, empty before the start.
     */
    [[nodiscard]] std::string getSpectatorEndpoint() const;

    /*
     * Get the counters of the simulation, from any thread.
     */
    [[nodiscard]] SimulationStatistics getSimulationStatistics() const;

protected:
    /*
     * Connect the PAIR to the network thread, bind the PUB and the XPUB and start the tick clock.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the rooms with their replays and the sockets.
     */
    void closeSockets() final;

    /*
     * Wait in the reactor until the next tick is due, until a stop request.
     */
    void runLoop(Reactor::Reactor &reactor) final;

    /*
     * Handle a command of the network thread or a subscription of the spectator XPUB.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Run the due ticks of every room and send their packets.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Handle one command of the network thread.
     */
    void handleCommand(std::vector<zmq::message_t> &frames);

    /*
     * Handle the join of a player, the room is chosen or opened here.
     */
    void handleJoin(const zmq::message_t &frame);

    /*
     * Handle the input envelope of a player.
     */
    void handleInput(const zmq::message_t &frame);

    /*
     * Handle the NACK of a player, the keyframe of the channel goes out with the next tick.
     */
    void handleNack(const zmq::message_t &frame);

    /*
     * Handle the leave of a player, its seat is free at once.
     */
    void handleLeave(const zmq::message_t &frame);

    /*
     * Handle a session that fell silent, its player stands still.
     */
    void handleLost(const zmq::message_t &frame);

    /*
     * Handle a session that came back, its next snapshots are keyframes and a rejoin is answered.
     */
    void handleResume(const zmq::message_t &frame);

    /*
     * Handle one subscription or unsubscription of a spectator topic.
     */
    void handleSubscription(const zmq::message_t &frame);

    /*
     * Run one tick of every room and send the packets.
     */
    void stepRooms(std::chrono::milliseconds wallTime);

    /*
     * Send a packet of a room to its channel.
     */
    void sendPacket(uint32_t roomId, const Room::RoomPacket &roomPacket);

    /*
     * Hand the load and the rooms of the node to the network thread for the node report.
     */
    void sendReport();

    /*
     * Send one command over the PAIR to the network thread, a command that does not fit is dropped and warned about.
     * The PAIR never blocks the tick, so the caller undoes what a dropped command would have announced.
     */
    [[nodiscard]] bool sendCommand(ArenaDefinitions::SimulationCommandType simulationCommandType,
                                   const std::vector<uint8_t> &body);

    /*
     * Answer a join or a rejoin, a seat whose answer can not be sent goes back to the room.
     */
    void sendJoined(uint64_t joinToken,
                    ArenaDefinitions::ArenaStatusType arenaStatusType,
                    uint32_t roomId,
                    uint16_t entityId);

    /*
     * Find the room of a join, open a new one when the node has space, get null when it has none.
     */
    [[nodiscard]] Room::Room *getJoinRoom(uint32_t roomId);

    /*
     * Open the room with the id and the next seed of the node, the replay and the spectator switch included.
     */
    [[nodiscard]] Room::Room *openRoom(uint32_t roomId);

    /*
     * Close an empty room with its replay and forget its topic sequences.
     */
    void closeRoomWhenEmpty(uint32_t roomId);

    /*
     * Remove a player, tell the network thread to end its session and close the room when it is empty.
     */
    void kickPlayer(uint32_t roomId,
                    uint16_t entityId,
                    ArenaDefinitions::KickReasonType kickReasonType);

    /*
     * Keep track of the time of a step and count it against the tick budget.
     */
    void setStepTime(uint64_t stepTime);

    /*
     * Count the rooms, the players and the watched rooms for the statistics.
     */
    void setCounts();

private:
    const RoomNodeConfiguration roomNodeConfiguration;     // configuration of the node
    const std::string pairEndpoint;                        // inproc endpoint of the network thread
    Socket::Socket pairSocket;                             // PAIR to the network thread
    Socket::Socket snapshotSocket;                         // PUB of the room topics
    Socket::Socket spectatorSocket;                        // XPUB of the spectator topics
    TickClock::TickClock tickClock;                        // fixed-timestep clock of the rooms
    std::map<uint32_t, std::unique_ptr<Room::Room>> rooms; // open rooms by id
    std::set<uint32_t> watchedRoomIds;                     // rooms with a spectator subscription
    std::deque<uint64_t> stepTimes;                        // latest step times in microseconds
    std::map<uint32_t, uint64_t> roomSequences;            // topic sequence of each room
    std::map<uint32_t, uint64_t> spectatorSequences;       // topic sequence of each spectator feed
    uint32_t nextRoomId;                                   // id of the next room without a request
    uint64_t openedRoomCount;                              // rooms opened, the seed of the next one
    std::atomic<bool> stopRequested;                       // loop must end
    size_t pairIndex;                                      // reactor index of the PAIR
    size_t spectatorIndex;                                 // reactor index of the XPUB
    std::chrono::milliseconds nextReportTime;  // time of the next report to the network thread
    mutable std::mutex statisticsMutex;        // lock of the endpoints and the statistics
    std::string boundSnapshotEndpoint;         // bound snapshot endpoint
    std::string boundSpectatorEndpoint;        // bound spectator endpoint
    SimulationStatistics simulationStatistics; // counters of the simulation
};

} // namespace netcom::RoomSimulation

#endif // NETCOM_ROOM_SIMULATION_H
