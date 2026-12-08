#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/GenericWorker.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/ReactorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockMonitorHandler final : public MonitorHandler::MonitorHandler
{
public:
    /*
     * Mock monitor handler that records every event, the lock lets another thread read the record.
     */
    MockMonitorHandler()
        : MonitorHandler::MonitorHandler()
        , socketEventLock()
        , socketEvents()
    {}
    ~MockMonitorHandler() final {}

    // delete copy constructor and copy assignment operator
    MockMonitorHandler(const MockMonitorHandler &) = delete;
    MockMonitorHandler &operator=(const MockMonitorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockMonitorHandler(MockMonitorHandler &&) = delete;
    MockMonitorHandler &operator=(MockMonitorHandler &&) = delete;

public:
    /*
     * Listen for an event of the monitored socket and record it.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // keep track of events
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        this->socketEvents.push_back(socketEvent);
    }

public:
    /*
     * Get every event in the order of its arrival.
     */
    [[nodiscard]] std::vector<netcom::MonitorHandler::SocketEvent> getSocketEvents() const
    {
        // expose a copy of the events
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        return this->socketEvents;
    }

    /*
     * Get the values of the events of a type in the order of their arrival.
     */
    [[nodiscard]] std::vector<uint32_t> getValues(
        const Definitions::SocketEventType socketEventType) const
    {
        // collect the values of the type
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        std::vector<uint32_t> values;
        std::for_each(this->socketEvents.cbegin(),
                      this->socketEvents.cend(),
                      [socketEventType,
                       &values](const netcom::MonitorHandler::SocketEvent &socketEvent) {
                          if (socketEvent.socketEventType == socketEventType) {
                              values.push_back(socketEvent.value);
                          }
                      });
        return values;
    }

    /*
     * Get the number of events of a type.
     */
    [[nodiscard]] size_t getCount(const Definitions::SocketEventType socketEventType) const
    {
        // count the events of the type
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        return static_cast<size_t>(
            std::count_if(this->socketEvents.cbegin(),
                          this->socketEvents.cend(),
                          [socketEventType](const netcom::MonitorHandler::SocketEvent &socketEvent) {
                              return socketEvent.socketEventType == socketEventType;
                          }));
    }

    /*
     * Get the first event of a type, a default event when there is none.
     */
    [[nodiscard]] netcom::MonitorHandler::SocketEvent getFirst(
        const Definitions::SocketEventType socketEventType) const
    {
        // event of the type must be recorded
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        const std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator socketEventIterator
            = std::find_if(this->socketEvents.cbegin(),
                           this->socketEvents.cend(),
                           [socketEventType](
                               const netcom::MonitorHandler::SocketEvent &socketEvent) {
                               return socketEvent.socketEventType == socketEventType;
                           });
        if (socketEventIterator == this->socketEvents.cend()) {
            return netcom::MonitorHandler::SocketEvent();
        }

        // expose the event
        return *socketEventIterator;
    }

    /*
     * Get the position of the first event of a type, the event count when there is none.
     */
    [[nodiscard]] size_t getFirstPosition(const Definitions::SocketEventType socketEventType) const
    {
        // look for the first event of the type
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        const std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator socketEventIterator
            = std::find_if(this->socketEvents.cbegin(),
                           this->socketEvents.cend(),
                           [socketEventType](
                               const netcom::MonitorHandler::SocketEvent &socketEvent) {
                               return socketEvent.socketEventType == socketEventType;
                           });

        // expose the position
        return static_cast<size_t>(std::distance(this->socketEvents.cbegin(), socketEventIterator));
    }

    /*
     * Get the number of events.
     */
    [[nodiscard]] size_t getEventCount() const
    {
        // expose the number of events
        const std::lock_guard<std::mutex> locker(this->socketEventLock);
        return this->socketEvents.size();
    }

private:
    mutable std::mutex socketEventLock;                            // lock of the record
    std::vector<netcom::MonitorHandler::SocketEvent> socketEvents; // events in arrival order
};

class MockReactorHandler final : public ReactorHandler::ReactorHandler
{
public:
    /*
     * Mock reactor handler that hands the messages of the monitor sockets to their monitors.
     */
    MockReactorHandler()
        : ReactorHandler::ReactorHandler()
        , monitors()
        , refusedCount(0)
    {}
    ~MockReactorHandler() final {}

    // delete copy constructor and copy assignment operator
    MockReactorHandler(const MockReactorHandler &) = delete;
    MockReactorHandler &operator=(const MockReactorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockReactorHandler(MockReactorHandler &&) = delete;
    MockReactorHandler &operator=(MockReactorHandler &&) = delete;

public:
    /*
     * Listen for a message of a watched socket and hand it to the monitor of the socket index.
     */
    void onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames) final
    {
        // message must belong to a known monitor
        const std::map<size_t, Monitor::Monitor *>::const_iterator monitorIterator
            = this->monitors.find(socketIndex);
        if (monitorIterator == this->monitors.cend()) {
            ++this->refusedCount;
            return;
        }

        // monitor decodes the event and counts a message without one
        if (!monitorIterator->second->onReceivedMessage(frames)) {
            ++this->refusedCount;
        }
    }

    /*
     * Check the timers, the monitor tests have none.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

public:
    /*
     * Hand the messages of the socket index to a monitor.
     */
    void addMonitor(const size_t socketIndex, Monitor::Monitor &monitor)
    {
        // keep track of the monitor
        this->monitors[socketIndex] = &monitor;
    }

    /*
     * Get the number of messages that no monitor took.
     */
    [[nodiscard]] size_t getRefusedCount() const
    {
        // expose the number of refused messages
        return this->refusedCount;
    }

private:
    std::map<size_t, Monitor::Monitor *> monitors; // monitor of each socket index
    size_t refusedCount;                           // messages that no monitor took
};

class MockMonitoredWorker final : public GenericWorker::GenericWorker
{
public:
    /*
     * Mock worker whose thread owns a ROUTER, its monitor and the reactor that reads the monitor.
     */
    explicit MockMonitoredWorker(Context::Context &context, const Clock::Clock &clock)
        : GenericWorker::GenericWorker(context, clock, "monitored-worker")
        , endpointLock()
        , endpoint()
        , monitorOpened(false)
        , routerSocket(context, Definitions::SocketType::ROUTER, "worker-router")
        , monitorHandler()
        , monitor(context, monitorHandler, "worker-router")
        , reactorHandler()
    {}
    ~MockMonitoredWorker() final
    {
        // NOTE: the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockMonitoredWorker(const MockMonitoredWorker &) = delete;
    MockMonitoredWorker &operator=(const MockMonitoredWorker &) = delete;

    // delete move constructor and move assignment operator
    MockMonitoredWorker(MockMonitoredWorker &&) = delete;
    MockMonitoredWorker &operator=(MockMonitoredWorker &&) = delete;

public:
    /*
     * Listen for a message of the monitor socket and hand it to the monitor in the thread of the worker.
     */
    void onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames) final
    {
        // the monitor socket is read in the thread that owns the monitored socket
        this->reactorHandler.onReceivedMessage(socketIndex, frames);
    }

    /*
     * Check the timers, the worker has none.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

public:
    /*
     * Get the endpoint that the ROUTER of the thread bound.
     */
    [[nodiscard]] std::string getEndpoint() const
    {
        // expose the endpoint
        const std::lock_guard<std::mutex> locker(this->endpointLock);
        return this->endpoint;
    }

    /*
     * Get the handler that records the events which the thread of the worker read.
     */
    [[nodiscard]] const MockMonitorHandler &getMonitorHandler() const
    {
        // expose the handler
        return this->monitorHandler;
    }

    /*
     * Get whether the monitor was opened in the thread of the worker.
     */
    [[nodiscard]] bool getMonitorOpened() const
    {
        // expose whether the monitor is open
        return this->monitorOpened;
    }

protected:
    /*
     * Open the ROUTER and its monitor in the thread, let the reactor read the monitor and bind the ROUTER.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final
    {
        // the monitor starts before the bind, so the listening event is not missed
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = 0ms;
        if (this->routerSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
            || !this->monitor.open(this->routerSocket)) {
            return false;
        }
        this->monitorOpened = true;

        // the reactor of the thread reads the monitor socket
        this->reactorHandler.addMonitor(reactor.addSocket(this->monitor.getSocket()), this->monitor);

        // bind to a wildcard port and publish the endpoint
        if (this->routerSocket.bind(TestSupport::getWildcardEndpoint())
            != Definitions::SocketStatusType::BOUND) {
            return false;
        }
        const std::lock_guard<std::mutex> locker(this->endpointLock);
        this->endpoint = this->routerSocket.getLastEndpoint();
        return true;
    }

    /*
     * Close the monitor before the socket that it watches.
     */
    void closeSockets() final
    {
        // close in the order of the dependencies
        this->monitor.close();
        this->routerSocket.close();
    }

private:
    mutable std::mutex endpointLock;   // lock of the endpoint
    std::string endpoint;              // endpoint of the router
    std::atomic<bool> monitorOpened;   // monitor was opened in the thread
    Socket::Socket routerSocket;       // router of the thread
    MockMonitorHandler monitorHandler; // events of the router
    Monitor::Monitor monitor;          // monitor of the router
    MockReactorHandler reactorHandler; // dispatcher of the monitor messages
};

} // namespace

class TestMonitor
{
public:
    /*
     * Monitor test fixture.
     */
    TestMonitor()
        : mockClock(0ms)
        , serverHandler()
        , clientHandler()
        , reactorHandler()
        , context(nullptr)
        , serverSocket(nullptr)
        , clientSocket(nullptr)
        , serverMonitor(nullptr)
        , clientMonitor(nullptr)
        , reactor(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize sockets, the ROUTER listens and the DEALER connects
        this->serverSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::ROUTER, "server"));
        this->clientSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::DEALER, "client"));

        // initialize monitors
        this->serverMonitor.reset(
            new Monitor::Monitor(*this->context, this->serverHandler, "server"));
        this->clientMonitor.reset(
            new Monitor::Monitor(*this->context, this->clientHandler, "client"));

        // initialize reactor, this thread owns every socket and reads both monitors with it
        this->reactor.reset(new Reactor::Reactor(this->reactorHandler, this->mockClock));
    }
    ~TestMonitor()
    {
        // close reactor, it only watches the sockets
        this->reactor.reset(nullptr);

        // close monitors before the sockets that they watch
        this->clientMonitor.reset(nullptr);
        this->serverMonitor.reset(nullptr);

        // close sockets and context
        this->clientSocket.reset(nullptr);
        this->serverSocket.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Get the options of the test sockets: no linger and short reconnect periods.
     */
    [[nodiscard]] static SocketOptions::SocketOptions getTestOptions()
    {
        // shorten what a test waits for
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = 0ms;
        socketOptions.reconnectPeriod = ReconnectPeriod;
        socketOptions.reconnectMaximumPeriod = ReconnectMaximumPeriod;

        // expose the options
        return socketOptions;
    }

    /*
     * Open the server socket with its monitor and let the reactor read the monitor.
     */
    void openServer(const uint16_t eventMask = ZMQ_EVENT_ALL)
    {
        // open the socket and start its monitor before it binds, so the listening event is not missed
        REQUIRE(this->serverSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->serverMonitor->open(*this->serverSocket, eventMask));
        this->reactorHandler.addMonitor(this->reactor->addSocket(this->serverMonitor->getSocket()),
                                        *this->serverMonitor);
    }

    /*
     * Open the client socket with the options and its monitor and let the reactor read the monitor.
     */
    void openClient(const SocketOptions::SocketOptions &socketOptions)
    {
        // open the socket and start its monitor before it connects
        REQUIRE(this->clientSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->clientMonitor->open(*this->clientSocket));
        this->reactorHandler.addMonitor(this->reactor->addSocket(this->clientMonitor->getSocket()),
                                        *this->clientMonitor);
    }

    /*
     * Bind the server to a wildcard port and get the endpoint with the port of the system.
     */
    [[nodiscard]] std::string bindServer()
    {
        // bind the wildcard endpoint
        REQUIRE(this->serverSocket->bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);

        // expose the endpoint
        return this->serverSocket->getLastEndpoint();
    }

    /*
     * Get a TCP endpoint on the loopback address that nobody listens on.
     */
    [[nodiscard]] std::string getRefusedEndpoint() const
    {
        // bind a socket of a context of its own, whose end waits until libzmq closed the listener
        Context::Context probeContext;
        Socket::Socket probeSocket(probeContext, Definitions::SocketType::PULL, "probe");
        REQUIRE(probeSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(probeSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);

        // expose the endpoint
        return probeSocket.getLastEndpoint();
    }

    /*
     * Poll the reactor until the handler saw the number of events of the type.
     */
    [[nodiscard]] bool waitForEvent(const MockMonitorHandler &monitorHandler,
                                    const Definitions::SocketEventType socketEventType,
                                    const size_t count = 1) const
    {
        // poll without waiting and check the record
        return TestSupport::waitFor([this, &monitorHandler, socketEventType, count]() {
            return this->reactor->runOnce(0ms) != Poller::PollStatusType::FAILED
                   && monitorHandler.getCount(socketEventType) >= count;
        });
    }

    /*
     * Send a message from a socket and wait until the socket takes it.
     */
    static void sendTexts(Socket::Socket &socket, const std::vector<std::string> &texts)
    {
        // copy the texts into frames
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });

        // wait until the socket takes the message
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    /*
     * Receive the frames of the next message as texts, waiting until it is there.
     */
    [[nodiscard]] static std::vector<std::string> receiveTexts(Socket::Socket &socket)
    {
        // wait for the message
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));

        // copy the frames into texts
        std::vector<std::string> texts;
        std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
            texts.push_back(frame.to_string());
        });
        return texts;
    }

    /*
     * Get the frames of a raw event of the monitor protocol.
     */
    [[nodiscard]] static std::vector<zmq::message_t> getEventFrames(const uint16_t eventId,
                                                                    const uint32_t eventValue,
                                                                    const std::string &endpoint)
    {
        // the first frame holds both numbers in the byte order of the host
        std::vector<zmq::message_t> frames;
        frames.emplace_back(sizeof(eventId) + sizeof(eventValue));
        uint8_t *headerData = static_cast<uint8_t *>(frames.at(0).data());
        std::memcpy(headerData, &eventId, sizeof(eventId));
        std::memcpy(headerData + sizeof(eventId), &eventValue, sizeof(eventValue));

        // the second frame holds the endpoint
        frames.emplace_back(endpoint.data(), endpoint.size());
        return frames;
    }

    // delete copy and move operators
    TestMonitor(const TestMonitor &other) = delete;
    TestMonitor &operator=(const TestMonitor &other) = delete;
    TestMonitor(TestMonitor &&other) noexcept = delete;
    TestMonitor &operator=(TestMonitor &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds ReconnectPeriod = 10ms; // first reconnect wait
    static constexpr std::chrono::milliseconds ReconnectMaximumPeriod = 80ms; // longest reconnect wait

protected:
    MockClock::MockClock mockClock;                  // clock of the reactor, it never moves
    MockMonitorHandler serverHandler;                // events of the server socket
    MockMonitorHandler clientHandler;                // events of the client socket
    MockReactorHandler reactorHandler;               // dispatcher of the monitor messages
    std::unique_ptr<Context::Context> context;       // context of the sockets
    std::unique_ptr<Socket::Socket> serverSocket;    // ROUTER that listens
    std::unique_ptr<Socket::Socket> clientSocket;    // DEALER that connects
    std::unique_ptr<Monitor::Monitor> serverMonitor; // monitor of the server socket
    std::unique_ptr<Monitor::Monitor> clientMonitor; // monitor of the client socket
    std::unique_ptr<Reactor::Reactor> reactor;       // reactor that reads both monitors
};

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reads every defined event id with its value and endpoint",
                 "[Monitor][testReadSocketEvent]")
{
    // every defined id decodes to its type with the value and the endpoint of the frames
    static constexpr uint32_t eventValue = 0x01020304;
    const std::string endpoint = TestSupport::getWildcardEndpoint();
    const std::vector<Definitions::SocketEventType> socketEventTypes
        = {Definitions::SocketEventType::CONNECTED,
           Definitions::SocketEventType::CONNECT_DELAYED,
           Definitions::SocketEventType::CONNECT_RETRIED,
           Definitions::SocketEventType::LISTENING,
           Definitions::SocketEventType::BIND_FAILED,
           Definitions::SocketEventType::ACCEPTED,
           Definitions::SocketEventType::ACCEPT_FAILED,
           Definitions::SocketEventType::CLOSED,
           Definitions::SocketEventType::CLOSE_FAILED,
           Definitions::SocketEventType::DISCONNECTED,
           Definitions::SocketEventType::MONITOR_STOPPED,
           Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL,
           Definitions::SocketEventType::HANDSHAKE_SUCCEEDED,
           Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL,
           Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH};
    std::for_each(socketEventTypes.cbegin(),
                  socketEventTypes.cend(),
                  [&endpoint](const Definitions::SocketEventType socketEventType) {
                      CAPTURE(Definitions::getSocketEventTypeText(socketEventType));
                      const std::vector<zmq::message_t> frames
                          = getEventFrames(Definitions::fromSocketEventType(socketEventType),
                                           eventValue,
                                           endpoint);
                      MonitorHandler::SocketEvent socketEvent;
                      REQUIRE(Monitor::readSocketEvent(frames, socketEvent));
                      REQUIRE(socketEvent.socketEventType == socketEventType);
                      REQUIRE(socketEvent.value == eventValue);
                      REQUIRE(socketEvent.endpoint == endpoint);
                  });
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reads the numbers in the byte order of the host",
                 "[Monitor][testReadSocketEventByteOrder]")
{
    // build the first frame byte by byte in the order of the host
    static constexpr uint32_t eventValue = 0xA1B2C3D4;
    const uint16_t eventId = Definitions::fromSocketEventType(
        Definitions::SocketEventType::ACCEPTED);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("monitor-text");
    std::vector<zmq::message_t> frames;
    frames.emplace_back(sizeof(eventId) + sizeof(eventValue));
    uint8_t *headerData = static_cast<uint8_t *>(frames.at(0).data());
    std::memcpy(headerData, &eventId, sizeof(eventId));
    std::memcpy(headerData + sizeof(eventId), &eventValue, sizeof(eventValue));
    frames.emplace_back(endpoint.data(), endpoint.size());

    // the value keeps every byte
    MonitorHandler::SocketEvent socketEvent;
    REQUIRE(Monitor::readSocketEvent(frames, socketEvent));
    REQUIRE(socketEvent.socketEventType == Definitions::SocketEventType::ACCEPTED);
    REQUIRE(socketEvent.value == eventValue);
    REQUIRE(socketEvent.endpoint == endpoint);

    // the largest value and an empty endpoint are an event too
    static constexpr uint32_t largestValue = 0xFFFFFFFF;
    const std::vector<zmq::message_t> largeFrames
        = getEventFrames(Definitions::fromSocketEventType(
                             Definitions::SocketEventType::CONNECT_RETRIED),
                         largestValue,
                         std::string());
    REQUIRE(Monitor::readSocketEvent(largeFrames, socketEvent));
    REQUIRE(socketEvent.value == largestValue);
    REQUIRE(socketEvent.endpoint.empty());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor refuses frames that hold no event and leaves the event as it was",
                 "[Monitor][testReadSocketEventRefused]")
{
    // an event that every refusal must leave untouched
    static constexpr uint32_t keptValue = 77;
    const std::string endpoint = TestSupport::getWildcardEndpoint();
    const uint16_t listening = Definitions::fromSocketEventType(
        Definitions::SocketEventType::LISTENING);
    MonitorHandler::SocketEvent socketEvent;
    socketEvent.socketEventType = Definitions::SocketEventType::CLOSED;
    socketEvent.value = keptValue;
    socketEvent.endpoint = "kept";

    // no frame and one frame
    std::vector<zmq::message_t> frames;
    REQUIRE_FALSE(Monitor::readSocketEvent(frames, socketEvent));
    frames = getEventFrames(listening, 1, endpoint);
    frames.pop_back();
    REQUIRE_FALSE(Monitor::readSocketEvent(frames, socketEvent));

    // three frames
    frames = getEventFrames(listening, 1, endpoint);
    frames.emplace_back(endpoint.data(), endpoint.size());
    REQUIRE_FALSE(Monitor::readSocketEvent(frames, socketEvent));

    // a header frame of every wrong size around the six bytes
    const std::vector<size_t> wrongSizes = {0, 1, 2, 5, 7, 8, 16};
    std::for_each(wrongSizes.cbegin(),
                  wrongSizes.cend(),
                  [&listening, &endpoint, &socketEvent](const size_t wrongSize) {
                      CAPTURE(wrongSize);
                      std::vector<zmq::message_t> wrongFrames;
                      wrongFrames.emplace_back(wrongSize);
                      if (wrongSize >= sizeof(listening)) {
                          std::memcpy(wrongFrames.at(0).data(), &listening, sizeof(listening));
                      }
                      wrongFrames.emplace_back(endpoint.data(), endpoint.size());
                      REQUIRE_FALSE(Monitor::readSocketEvent(wrongFrames, socketEvent));
                  });

    // an id that no stable event has: zero, two bits, an unused bit and all ones
    const std::vector<uint16_t> wrongIds = {0x0000, 0x0003, 0x0006, 0x8000, 0xFFFF};
    std::for_each(wrongIds.cbegin(),
                  wrongIds.cend(),
                  [&endpoint, &socketEvent](const uint16_t wrongId) {
                      CAPTURE(wrongId);
                      const std::vector<zmq::message_t> wrongFrames = getEventFrames(wrongId,
                                                                                     1,
                                                                                     endpoint);
                      REQUIRE_FALSE(Monitor::readSocketEvent(wrongFrames, socketEvent));
                  });

    // every refusal left the event untouched
    REQUIRE(socketEvent.socketEventType == Definitions::SocketEventType::CLOSED);
    REQUIRE(socketEvent.value == keptValue);
    REQUIRE(socketEvent.endpoint == "kept");
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor onReceivedMessage notifies the handler and counts valid events only",
                 "[Monitor][testOnReceivedMessage]")
{
    // a monitor that is not open still decodes the messages that it gets
    static constexpr uint32_t eventValue = 9;
    const std::string endpoint = TestSupport::getWildcardEndpoint();
    REQUIRE(serverMonitor->getSocketEventCounter() == static_cast<uint64_t>(0));
    const std::vector<zmq::message_t> goodFrames
        = getEventFrames(Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPTED),
                         eventValue,
                         endpoint);
    REQUIRE(serverMonitor->onReceivedMessage(goodFrames));
    REQUIRE(serverMonitor->getSocketEventCounter() == static_cast<uint64_t>(1));
    REQUIRE(serverHandler.getEventCount() == static_cast<size_t>(1));
    const MonitorHandler::SocketEvent socketEvent = serverHandler.getFirst(
        Definitions::SocketEventType::ACCEPTED);
    REQUIRE(socketEvent.value == eventValue);
    REQUIRE(socketEvent.endpoint == endpoint);

    // a message without an event is refused and neither counted nor handed on
    const std::vector<zmq::message_t> badFrames = getEventFrames(0x0000, eventValue, endpoint);
    REQUIRE_FALSE(serverMonitor->onReceivedMessage(badFrames));
    REQUIRE_FALSE(serverMonitor->onReceivedMessage(std::vector<zmq::message_t>()));
    REQUIRE(serverMonitor->getSocketEventCounter() == static_cast<uint64_t>(1));
    REQUIRE(serverHandler.getEventCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor names its endpoint after the monitor and exposes the PAIR socket",
                 "[Monitor][testAccessors]")
{
    // the endpoint is the inproc endpoint of the name with the monitor suffix
    REQUIRE(serverMonitor->getEndpoint() == "inproc://server.monitor");
    REQUIRE(clientMonitor->getEndpoint() == "inproc://client.monitor");

    // the socket is a closed PAIR until the monitor opens
    REQUIRE(serverMonitor->getSocket().getSocketType() == Definitions::SocketType::PAIR);
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());
    openServer();
    REQUIRE(serverMonitor->getSocket().getOpened());
    REQUIRE(serverMonitor->getSocket().getLastEndpoint() == "inproc://server.monitor");
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports listening with the endpoint that the system picked",
                 "[Monitor][testListening]")
{
    // bind a wildcard port with the monitor already running
    openServer();
    const std::string endpoint = bindServer();

    // the event carries the port of the system, never the wildcard
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
    const MonitorHandler::SocketEvent socketEvent = serverHandler.getFirst(
        Definitions::SocketEventType::LISTENING);
    REQUIRE(socketEvent.endpoint == endpoint);
    REQUIRE(socketEvent.endpoint.find('*') == std::string::npos);
    REQUIRE(reactorHandler.getRefusedCount() == static_cast<size_t>(0));
    REQUIRE(serverMonitor->getSocketEventCounter() == serverHandler.getEventCount());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports accepted and handshake succeeded of a server in order",
                 "[Monitor][testAccepted]")
{
    // connect a client to the monitored server
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the server sees the connection and then the handshake
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::ACCEPTED));
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));
    REQUIRE(serverHandler.getFirstPosition(Definitions::SocketEventType::LISTENING)
            < serverHandler.getFirstPosition(Definitions::SocketEventType::ACCEPTED));
    REQUIRE(serverHandler.getFirstPosition(Definitions::SocketEventType::ACCEPTED)
            < serverHandler.getFirstPosition(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));
    REQUIRE(serverHandler.getFirst(Definitions::SocketEventType::ACCEPTED).endpoint == endpoint);
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports connect delayed, connected and handshake succeeded of a client",
                 "[Monitor][testConnected]")
{
    // connect a monitored client to a listening server
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the client sees the pending attempt, the connection and the handshake in this order
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));
    REQUIRE(clientHandler.getCount(Definitions::SocketEventType::CONNECTED)
            == static_cast<size_t>(1));
    REQUIRE(clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECT_DELAYED)
            < clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECTED));
    REQUIRE(clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECTED)
            < clientHandler.getFirstPosition(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));
    REQUIRE(clientHandler.getFirst(Definitions::SocketEventType::CONNECTED).endpoint == endpoint);

    // the monitored sockets carry messages as before, in both directions
    sendTexts(*clientSocket, {"question"});
    const std::vector<std::string> request = receiveTexts(*serverSocket);
    REQUIRE(request.size() == static_cast<size_t>(2));
    REQUIRE(request.at(1) == "question");
    sendTexts(*serverSocket, {request.at(0), "answer"});
    REQUIRE(receiveTexts(*clientSocket) == std::vector<std::string>({"answer"}));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports disconnected on the server when the client closes",
                 "[Monitor][testDisconnected]")
{
    // join the sockets and wait until the connection works
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));

    // the client leaves
    clientMonitor->close();
    clientSocket->close();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::DISCONNECTED));
    REQUIRE(serverHandler.getFirst(Definitions::SocketEventType::DISCONNECTED).endpoint == endpoint);
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports disconnected and retries on the client when the server closes",
                 "[Monitor][testDisconnectedClient]")
{
    // join the sockets and wait until the connection works
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));

    // the server leaves, the client notices and keeps trying
    serverMonitor->close();
    serverSocket->close();
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::DISCONNECTED));
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::CONNECT_RETRIED, 2));

    // the waits start again at the first period and double (libzmq adds no jitter with a maximum)
    const std::vector<uint32_t> waits = clientHandler.getValues(
        Definitions::SocketEventType::CONNECT_RETRIED);
    REQUIRE(waits.at(0) == static_cast<uint32_t>(ReconnectPeriod.count()));
    REQUIRE(waits.at(1) == static_cast<uint32_t>(2 * ReconnectPeriod.count()));
    REQUIRE(clientHandler.getFirstPosition(Definitions::SocketEventType::DISCONNECTED)
            < clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECT_RETRIED));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports a restarted server as a second connection of the client",
                 "[Monitor][testReconnected]")
{
    // connect to a server and take it away
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));
    serverMonitor->close();
    serverSocket->close();
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::DISCONNECTED));

    // a new server on the same endpoint is found by the retry of libzmq
    Socket::Socket restartedSocket(*context, Definitions::SocketType::ROUTER, "restarted");
    REQUIRE(restartedSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&restartedSocket, &endpoint]() {
        return restartedSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }));
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED, 2));
    REQUIRE(clientHandler.getCount(Definitions::SocketEventType::CONNECTED)
            == static_cast<size_t>(2));
    restartedSocket.close();
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports bind failed with the error number of the address in use",
                 "[Monitor][testBindFailed]")
{
    // take an endpoint with the server and bind the same one with the client
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->bind(endpoint) == Definitions::SocketStatusType::BIND_FAILED);

    // the monitor of the second socket tells why
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::BIND_FAILED));
    const MonitorHandler::SocketEvent socketEvent = clientHandler.getFirst(
        Definitions::SocketEventType::BIND_FAILED);
    REQUIRE(socketEvent.value == static_cast<uint32_t>(EADDRINUSE));

    // libzmq names the address of a failed bind without the transport prefix
    REQUIRE("tcp://" + socketEvent.endpoint == endpoint);
    REQUIRE(clientHandler.getCount(Definitions::SocketEventType::LISTENING)
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports closed when the server unbinds",
                 "[Monitor][testClosed]")
{
    // bind and unbind a monitored server
    openServer();
    const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
    REQUIRE(serverSocket->unbind(endpoint) == Definitions::SocketStatusType::OPENED);

    // the listener closes
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::CLOSED));
    REQUIRE(serverHandler.getFirst(Definitions::SocketEventType::CLOSED).endpoint == endpoint);
}

TEST_CASE_METHOD(
    TestMonitor,
    "Monitor reports connect retried with doubling waits for a port that nobody serves",
    "[Monitor][testConnectRetried]")
{
    // connect a monitored client to a port that was free a moment ago
    const std::string endpoint = getRefusedEndpoint();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::CONNECT_RETRIED, 2));

    // the attempt was pending first and the connection never came
    REQUIRE(clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECT_DELAYED)
            < clientHandler.getFirstPosition(Definitions::SocketEventType::CONNECT_RETRIED));
    REQUIRE(clientHandler.getCount(Definitions::SocketEventType::CONNECTED)
            == static_cast<size_t>(0));
    REQUIRE(clientHandler.getFirst(Definitions::SocketEventType::CONNECT_RETRIED).endpoint
            == endpoint);

    // the value is the wait before the next attempt: the first period, then twice as long
    const std::vector<uint32_t> waits = clientHandler.getValues(
        Definitions::SocketEventType::CONNECT_RETRIED);
    REQUIRE(waits.at(0) == static_cast<uint32_t>(ReconnectPeriod.count()));
    REQUIRE(waits.at(1) == static_cast<uint32_t>(2 * ReconnectPeriod.count()));
    std::for_each(waits.cbegin(), waits.cend(), [](const uint32_t wait) {
        REQUIRE(wait <= static_cast<uint32_t>(ReconnectMaximumPeriod.count()));
    });
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports a handshake that fails on the protocol of a mismatched mechanism",
                 "[Monitor][testHandshakeFailed]")
{
    // a PLAIN client meets a server that speaks the NULL mechanism
    openServer();
    const std::string endpoint = bindServer();
    SocketOptions::SocketOptions plainOptions = getTestOptions();
    plainOptions.mechanismType = Definitions::MechanismType::PLAIN;
    plainOptions.plainUserName = "user";
    plainOptions.plainPassword = "password";
    openClient(plainOptions);
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the server refuses the handshake with the mechanism mismatch and never completes one
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL));
    REQUIRE(serverHandler.getFirst(Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH));
    REQUIRE(serverHandler.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
            == static_cast<size_t>(0));

    // the client never gets a usable connection either
    REQUIRE(waitForEvent(clientHandler, Definitions::SocketEventType::DISCONNECTED));
    REQUIRE(clientHandler.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor delivers only the events of its mask",
                 "[Monitor][testEventMask]")
{
    // watch the accepted connections and nothing else
    openServer(Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPTED));
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::ACCEPTED));

    // a message passes only after the handshake, so a handshake event would be queued by now
    sendTexts(*clientSocket, {"flush"});
    [[maybe_unused]] const std::vector<std::string> flushedTexts = receiveTexts(*serverSocket);
    REQUIRE_FALSE(reactor->runOnce(0ms) == Poller::PollStatusType::FAILED);
    REQUIRE(serverHandler.getEventCount() == static_cast<size_t>(1));
    REQUIRE(serverHandler.getCount(Definitions::SocketEventType::LISTENING)
            == static_cast<size_t>(0));
    REQUIRE(serverHandler.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor reports monitor stopped when the monitored socket closes",
                 "[Monitor][testMonitorStopped]")
{
    // close the monitored socket while the monitor is open
    openServer();
    [[maybe_unused]] const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
    serverSocket->close();

    // libzmq ends the monitor itself and says so as its last event
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::MONITOR_STOPPED));
    const std::vector<MonitorHandler::SocketEvent> socketEvents = serverHandler.getSocketEvents();
    REQUIRE(socketEvents.back().socketEventType == Definitions::SocketEventType::MONITOR_STOPPED);

    // closing the monitor afterwards touches no dead handle
    serverMonitor->close();
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor close stops the events, keeps the monitored socket and may repeat",
                 "[Monitor][testClose]")
{
    // join the sockets with a monitor on the server
    openServer();
    const std::string endpoint = bindServer();
    openClient(getTestOptions());
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::HANDSHAKE_SUCCEEDED));

    // close the monitor twice
    serverMonitor->close();
    serverMonitor->close();
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());
    const size_t eventCount = serverHandler.getEventCount();

    // the monitored socket works on and its events no longer arrive
    sendTexts(*clientSocket, {"still there"});
    REQUIRE(receiveTexts(*serverSocket).back() == "still there");
    REQUIRE(serverSocket->getOpened());
    REQUIRE_FALSE(reactor->runOnce(0ms) == Poller::PollStatusType::FAILED);
    REQUIRE(serverHandler.getEventCount() == eventCount);
    REQUIRE(serverMonitor->getSocketEventCounter() == static_cast<uint64_t>(eventCount));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor that never opened or whose socket closed can close and be destroyed",
                 "[Monitor][testCloseWithoutOpen]")
{
    // closing a monitor that never opened does nothing
    serverMonitor->close();
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());

    // destroying a monitor after its socket is gone is safe
    openServer();
    serverSocket->close();
    serverMonitor.reset(nullptr);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor close after the context shut down closes the PAIR without a dead handle",
                 "[Monitor][testCloseAfterShutdown]")
{
    // the context shuts down while the monitor runs, the socket learns it on its next call
    openServer();
    [[maybe_unused]] const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
    context->shutdown();
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::TERMINATED);

    // libzmq ended the monitor with the context, the close of the monitor only closes the PAIR
    serverMonitor->close();
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());
    REQUIRE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor can start again on the same name after it closed",
                 "[Monitor][testReopen]")
{
    // close the monitor and start it again, libzmq frees the old endpoint in the background
    openServer();
    serverMonitor->close();
    REQUIRE(TestSupport::waitFor([this]() { return serverMonitor->open(*serverSocket); }));

    // the reactor polls the reopened PAIR under its old index and the new monitor sees what the socket does
    [[maybe_unused]] const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
    REQUIRE(reactor->getSocketCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor of a socket that another monitor takes over receives monitor stopped",
                 "[Monitor][testReplaced]")
{
    // a second monitor of another name starts on the socket that the first one watches
    openServer();
    MockMonitorHandler secondHandler;
    Monitor::Monitor secondMonitor(*context, secondHandler, "server-second");
    REQUIRE(secondMonitor.open(*serverSocket));
    reactorHandler.addMonitor(reactor->addSocket(secondMonitor.getSocket()), secondMonitor);

    // libzmq keeps one monitor per socket, so the first one is told that it stopped
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::MONITOR_STOPPED));

    // the events of the socket go to the second monitor only
    [[maybe_unused]] const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(secondHandler, Definitions::SocketEventType::LISTENING));
    REQUIRE(serverHandler.getCount(Definitions::SocketEventType::LISTENING)
            == static_cast<size_t>(0));

    // the second monitor closes before it goes out of scope, the reactor then leaves its PAIR out
    secondMonitor.close();
    REQUIRE_FALSE(reactor->runOnce(0ms) == Poller::PollStatusType::FAILED);
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor open refuses a socket that is not open and starts nothing",
                 "[Monitor][testOpenRefused]")
{
    // the socket was never opened
    REQUIRE_FALSE(serverMonitor->open(*serverSocket));
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());

    // the socket was closed again
    REQUIRE(serverSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    serverSocket->close();
    REQUIRE_FALSE(serverMonitor->open(*serverSocket));
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor open refuses an endpoint that another monitor holds",
                 "[Monitor][testOpenTwice]")
{
    // two monitors with the same name want the same inproc endpoint
    Monitor::Monitor secondMonitor(*context, serverHandler, "server");
    openServer();
    REQUIRE(clientSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE_FALSE(secondMonitor.open(*clientSocket));
    REQUIRE_FALSE(secondMonitor.getSocket().getOpened());

    // the first monitor is not harmed
    [[maybe_unused]] const std::string endpoint = bindServer();
    REQUIRE(waitForEvent(serverHandler, Definitions::SocketEventType::LISTENING));
}

TEST_CASE_METHOD(
    TestMonitor,
    "Monitor open fails without a trace when a context has no room for one of the PAIRs",
    "[Monitor][testOpenNoRoom]")
{
    // one socket leaves no room for the PAIR of the monitor, two leave none for the PAIR of libzmq
    const std::vector<int> socketLimits = {1, 2};
    std::for_each(socketLimits.cbegin(), socketLimits.cend(), [](const int socketLimit) {
        CAPTURE(socketLimit);
        Context::Context smallContext(Settings::IO_THREAD_COUNT, socketLimit);
        MockMonitorHandler monitorHandler;
        Socket::Socket socket(smallContext, Definitions::SocketType::ROUTER, "limited");
        Monitor::Monitor monitor(smallContext, monitorHandler, "limited");
        REQUIRE(socket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE_FALSE(monitor.open(socket));
        REQUIRE_FALSE(monitor.getSocket().getOpened());

        // the monitored socket is not harmed, binds as before and closes without a monitor event
        REQUIRE(socket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        socket.close();
        REQUIRE(monitorHandler.getEventCount() == static_cast<size_t>(0));
    });
}

TEST_CASE_METHOD(
    TestMonitor,
    "Monitor open from another thread is refused because the thread does not own the socket",
    "[Monitor][testThreadRules]")
{
    // this thread owns the socket
    REQUIRE(serverSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);

    // another thread must not start its monitor and must not see its handle
    bool opened = true;
    void *handle = &opened;
    std::thread otherThread([this, &opened, &handle]() {
        opened = serverMonitor->open(*serverSocket);
        handle = serverSocket->getHandle();
    });
    otherThread.join();
    REQUIRE_FALSE(opened);
    REQUIRE(handle == nullptr);
    REQUIRE_FALSE(serverMonitor->getSocket().getOpened());

    // the owner thread starts it as usual
    REQUIRE(serverMonitor->open(*serverSocket));
}

TEST_CASE_METHOD(TestMonitor,
                 "Monitor events are read in the thread that owns the monitored socket",
                 "[Monitor][testWorkerThread]")
{
    // a worker opens a monitored ROUTER in its own thread and reads the monitor with its reactor
    MockClock::MockClock workerClock(0ms);
    MockMonitoredWorker worker(*context, workerClock);
    REQUIRE(worker.start());
    REQUIRE(worker.getMonitorOpened());
    REQUIRE(TestSupport::waitFor([&worker]() { return !worker.getEndpoint().empty(); }));

    // the worker saw its own listening event
    REQUIRE(TestSupport::waitFor([&worker]() {
        return worker.getMonitorHandler().getCount(Definitions::SocketEventType::LISTENING) == 1;
    }));

    // a client in this thread connects and the worker sees the accepted connection
    REQUIRE(clientSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->connect(worker.getEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(TestSupport::waitFor([&worker]() {
        return worker.getMonitorHandler().getCount(Definitions::SocketEventType::ACCEPTED) == 1;
    }));
    REQUIRE(TestSupport::waitFor([&worker]() {
        return worker.getMonitorHandler().getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED)
               == 1;
    }));

    // stopping the worker closes the monitor before the socket
    worker.stop();
    REQUIRE_FALSE(worker.getRunning());
}
