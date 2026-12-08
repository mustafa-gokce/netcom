#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * What the timer callbacks of a test record.
 */
struct TimerLog
{
    std::vector<int> firedIds;  // ids of the timers in the order they fired
    bool stopRequested = false; // a stop timer fired
};

} // namespace

class TestApiPoll
{
public:
    /*
     * ZeroMQ poll API test fixture.
     */
    TestApiPoll()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiPoll()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Open a socket of a type, bind it to an in-process endpoint of the feature and get the endpoint.
     */
    [[nodiscard]] zmq::socket_t openBound(const zmq::socket_type socketType,
                                          std::string &endpoint) const
    {
        // open and bind the socket
        zmq::socket_t socket = this->openSocket(socketType);
        endpoint = TestSupport::getUniqueInprocEndpoint("poll");
        socket.bind(endpoint);

        // expose the socket
        return socket;
    }

    /*
     * Get whether a flag is set in a set of flags.
     */
    [[nodiscard]] static bool getFlagSet(const int flags, const int flag)
    {
        // check the flag
        return (flags & flag) == flag;
    }

    /*
     * Send a text as one frame without waiting.
     */
    [[nodiscard]] static bool sendText(zmq::socket_t &socket, const std::string &text)
    {
        // send the frame
        return socket.send(zmq::buffer(text), zmq::send_flags::dontwait).has_value();
    }

    /*
     * Take the texts that wait at a socket until it would block.
     */
    [[nodiscard]] static std::vector<std::string> drainTexts(zmq::socket_t &socket)
    {
        // read until the socket would block
        std::vector<std::string> texts;
        zmq::message_t message;
        while (socket.recv(message, zmq::recv_flags::dontwait).has_value()) {
            texts.push_back(message.to_string());
        }

        // expose the texts
        return texts;
    }

    /*
     * Run a poll loop with a set of timers: wait for the next timer or a ready socket, then run the due timers.
     * Get false when the condition does not hold in time.
     */
    [[nodiscard]] static bool runLoop(zmq::timers &timers,
                                      std::vector<zmq::pollitem_t> &items,
                                      const std::function<bool()> &condition)
    {
        // loop until the condition holds or the test wait time is over
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                               + Settings::TEST_WAIT_TIMEOUT_MSEC;
        while (!condition()) {
            // stop at the deadline
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }

            // wait until the next timer is due, a poll period without timers
            const std::chrono::milliseconds waitTime = timers.timeout().value_or(
                Settings::POLL_PERIOD_MSEC);
            zmq::poll(items, waitTime);

            // run the timers that are due
            timers.execute();
        }

        // condition held successfully
        return true;
    }

    /*
     * Timer callback that records the id of its timer.
     */
    static void onTimer(const int timerId, void *argument)
    {
        // record the timer
        TimerLog *timerLog = static_cast<TimerLog *>(argument);
        timerLog->firedIds.push_back(timerId);
    }

    /*
     * Timer callback that asks the loop to stop.
     */
    static void onStopTimer(const int timerId, void *argument)
    {
        // record the timer and the stop request
        TimerLog *timerLog = static_cast<TimerLog *>(argument);
        timerLog->firedIds.push_back(timerId);
        timerLog->stopRequested = true;
    }

    /*
     * Start a thread that opens its own PUSH socket, sends one text to the endpoint and closes the socket.
     * The future gets whether the text was sent.
     */
    [[nodiscard]] std::future<bool> startSender(const std::string &endpoint,
                                                const std::string &text) const
    {
        // NOTE: an exception that leaves a std::thread ends the process, std::async keeps it in the future
        return std::async(std::launch::async, [this, endpoint, text]() {
            // open and connect the socket of this thread, unsent messages are kept for a bounded time
            zmq::socket_t socket(*this->context, zmq::socket_type::push);
            socket.set(zmq::sockopt::linger,
                       static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
            socket.connect(endpoint);

            // send the text and close the socket in the thread that opened it
            const bool sent = socket.send(zmq::buffer(text), zmq::send_flags::none).has_value();
            socket.close();
            return sent;
        });
    }

    // delete copy and move operators
    TestApiPoll(const TestApiPoll &other) = delete;
    TestApiPoll &operator=(const TestApiPoll &other) = delete;
    TestApiPoll(TestApiPoll &&other) noexcept = delete;
    TestApiPoll &operator=(TestApiPoll &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiPoll,
                 "A poll of an idle socket returns nothing after its timeout",
                 "[ApiPoll][testIdleTimeout]")
{
    // open a socket that nobody writes to
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    std::vector<zmq::pollitem_t> items = {{pull.handle(), 0, ZMQ_POLLIN, 0}};

    // poll with a timeout of zero, which returns at once
    REQUIRE(zmq::poll(items, 0ms) == 0);
    REQUIRE(items.at(0).revents == 0);

    // poll with a timeout of 30 ms and measure the wait
    static constexpr std::chrono::milliseconds pollTimeout = 30ms;
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    REQUIRE(zmq::poll(items, pollTimeout) == 0);
    const std::chrono::milliseconds waited = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);

    // the poll waited for the timeout, a coarse system timer may end it a few milliseconds early
    static constexpr std::chrono::milliseconds timerTolerance = 10ms;
    CAPTURE(waited.count());
    REQUIRE(waited >= pollTimeout - timerTolerance);
    REQUIRE(items.at(0).revents == 0);
}

TEST_CASE_METHOD(TestApiPoll,
                 "A poll reports a socket as readable when a message arrived",
                 "[ApiPoll][testReadable]")
{
    // connect a PUSH socket to a PULL socket
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    zmq::socket_t push = openSocket(zmq::socket_type::push);
    push.connect(endpoint);

    // poll the PULL socket for input, errors and urgent data
    std::vector<zmq::pollitem_t> items = {
        {pull.handle(), 0, ZMQ_POLLIN | ZMQ_POLLERR | ZMQ_POLLPRI, 0}};
    REQUIRE(zmq::poll(items, 0ms) == 0);

    // send a message and wait for the poll to report it
    REQUIRE(sendText(push, "ready"));
    REQUIRE(zmq::poll(items, Settings::TEST_WAIT_TIMEOUT_MSEC) == 1);

    // only the input flag is set
    REQUIRE(getFlagSet(items.at(0).revents, ZMQ_POLLIN));
    REQUIRE_FALSE(getFlagSet(items.at(0).revents, ZMQ_POLLERR));
    REQUIRE_FALSE(getFlagSet(items.at(0).revents, ZMQ_POLLPRI));

    // the poll leaves the message in the socket
    REQUIRE(drainTexts(pull) == std::vector<std::string>({"ready"}));
}

TEST_CASE_METHOD(
    TestApiPoll,
    "A PUSH socket without a connection is not ready for output and a connected one is",
    "[ApiPoll][testWritable]")
{
    // open a PUSH socket that has not connected yet
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    zmq::socket_t push = openSocket(zmq::socket_type::push);
    std::vector<zmq::pollitem_t> items = {{push.handle(), 0, ZMQ_POLLOUT, 0}};

    // a PUSH socket without a connection cannot take a message
    REQUIRE(zmq::poll(items, 0ms) == 0);
    REQUIRE(items.at(0).revents == 0);

    // after the connect the socket can take messages
    push.connect(endpoint);
    REQUIRE(zmq::poll(items, Settings::TEST_WAIT_TIMEOUT_MSEC) == 1);
    REQUIRE(getFlagSet(items.at(0).revents, ZMQ_POLLOUT));
}

TEST_CASE_METHOD(TestApiPoll,
                 "A poll over several sockets marks only the sockets that are ready",
                 "[ApiPoll][testSeveralSockets]")
{
    // open three PULL sockets, the second and the third with a PUSH socket each
    std::string firstEndpoint;
    std::string secondEndpoint;
    std::string thirdEndpoint;
    zmq::socket_t firstPull = openBound(zmq::socket_type::pull, firstEndpoint);
    zmq::socket_t secondPull = openBound(zmq::socket_type::pull, secondEndpoint);
    zmq::socket_t thirdPull = openBound(zmq::socket_type::pull, thirdEndpoint);
    zmq::socket_t secondPush = openSocket(zmq::socket_type::push);
    secondPush.connect(secondEndpoint);
    zmq::socket_t thirdPush = openSocket(zmq::socket_type::push);
    thirdPush.connect(thirdEndpoint);

    // poll all three sockets through the pointer and the count of the items
    std::vector<zmq::pollitem_t> items = {{firstPull.handle(), 0, ZMQ_POLLIN, 0},
                                          {secondPull.handle(), 0, ZMQ_POLLIN, 0},
                                          {thirdPull.handle(), 0, ZMQ_POLLIN, 0}};

    // a message for the second socket makes only its item ready
    REQUIRE(sendText(secondPush, "second"));
    REQUIRE(zmq::poll(items.data(), items.size(), Settings::TEST_WAIT_TIMEOUT_MSEC) == 1);
    REQUIRE(items.at(0).revents == 0);
    REQUIRE(items.at(1).revents == ZMQ_POLLIN);
    REQUIRE(items.at(2).revents == 0);

    // a message for the third socket makes two items ready, the poll returns the number of ready items
    REQUIRE(sendText(thirdPush, "third"));
    REQUIRE(TestSupport::waitFor(
        [&items]() { return zmq::poll(items.data(), items.size(), 0ms) == 2; }));
    REQUIRE(items.at(0).revents == 0);
    REQUIRE(items.at(1).revents == ZMQ_POLLIN);
    REQUIRE(items.at(2).revents == ZMQ_POLLIN);
}

TEST_CASE_METHOD(TestApiPoll,
                 "A ready socket is drained with non-blocking reads until they would block",
                 "[ApiPoll][testDrain]")
{
    // send five messages
    static constexpr size_t messageCount = 5;
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    zmq::socket_t push = openSocket(zmq::socket_type::push);
    push.connect(endpoint);
    for (size_t messageIndex = 0; messageIndex < messageCount; ++messageIndex) {
        REQUIRE(sendText(push, "message " + std::to_string(messageIndex)));
    }

    // wait until the socket is readable
    std::vector<zmq::pollitem_t> items = {{pull.handle(), 0, ZMQ_POLLIN, 0}};
    REQUIRE(zmq::poll(items, Settings::TEST_WAIT_TIMEOUT_MSEC) == 1);

    // read until the socket would block, one poll can stand for several messages
    std::vector<std::string> texts;
    REQUIRE(TestSupport::waitFor([&pull, &texts]() {
        const std::vector<std::string> taken = drainTexts(pull);
        texts.insert(texts.end(), taken.begin(), taken.end());
        return texts.size() >= messageCount;
    }));

    // check the messages and their order
    REQUIRE(texts.size() == messageCount);
    REQUIRE(texts.front() == "message 0");
    REQUIRE(texts.back() == "message 4");

    // an empty socket makes the C API return an error with the again code
    std::string buffer(8, '\0');
    REQUIRE(zmq_recv(pull.handle(), &buffer.front(), buffer.size(), ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == EAGAIN);

    // the C++ API reports the same case as an empty result
    zmq::message_t message;
    REQUIRE_FALSE(pull.recv(message, zmq::recv_flags::dontwait).has_value());
}

TEST_CASE_METHOD(TestApiPoll,
                 "The events option names the readiness of a socket",
                 "[ApiPoll][testEvents]")
{
    // connect two PAIR sockets
    std::string endpoint;
    zmq::socket_t first = openBound(zmq::socket_type::pair, endpoint);
    zmq::socket_t second = openSocket(zmq::socket_type::pair);
    second.connect(endpoint);

    // an idle PAIR socket with a peer can write and has nothing to read
    REQUIRE(TestSupport::waitFor(
        [&first]() { return getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLOUT); }));
    REQUIRE_FALSE(getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLIN));

    // after a send the sender can still write and has nothing to read
    REQUIRE(sendText(second, "ping"));
    REQUIRE(getFlagSet(second.get(zmq::sockopt::events), ZMQ_POLLOUT));
    REQUIRE_FALSE(getFlagSet(second.get(zmq::sockopt::events), ZMQ_POLLIN));

    // the message makes the receiver readable as well
    REQUIRE(TestSupport::waitFor(
        [&first]() { return getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLIN); }));
    REQUIRE(getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLOUT));

    // after the read the input flag is gone again
    REQUIRE(drainTexts(first) == std::vector<std::string>({"ping"}));
    REQUIRE_FALSE(getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLIN));
}

TEST_CASE_METHOD(TestApiPoll,
                 "The descriptor of a socket fires once per change until the socket handles it",
                 "[ApiPoll][testDescriptorEdge]")
{
    // connect two PAIR sockets and get the descriptor of the first
    std::string endpoint;
    zmq::socket_t first = openBound(zmq::socket_type::pair, endpoint);
    zmq::socket_t second = openSocket(zmq::socket_type::pair);
    second.connect(endpoint);
    const zmq::fd_t descriptor = first.get(zmq::sockopt::fd);
    std::vector<zmq::pollitem_t> items = {{nullptr, descriptor, ZMQ_POLLIN, 0}};

    // let the connection settle by reading the events until the descriptor is quiet
    REQUIRE(TestSupport::waitFor([&first, &items]() {
        return getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLOUT)
               && zmq::poll(items, 0ms) == 0;
    }));

    // three messages make the descriptor readable
    REQUIRE(sendText(second, "one"));
    REQUIRE(sendText(second, "two"));
    REQUIRE(sendText(second, "three"));
    REQUIRE(zmq::poll(items, Settings::TEST_WAIT_TIMEOUT_MSEC) == 1);

    // it stays readable until the socket handles the change, here by reading the events option
    REQUIRE(zmq::poll(items, 0ms) == 1);

    // read the events and then read messages for as long as they show input
    std::vector<std::string> texts;
    REQUIRE(TestSupport::waitFor([&first, &texts]() {
        while (getFlagSet(first.get(zmq::sockopt::events), ZMQ_POLLIN)) {
            zmq::message_t message;
            if (first.recv(message, zmq::recv_flags::dontwait).has_value()) {
                texts.push_back(message.to_string());
            }
        }
        return texts.size() >= static_cast<size_t>(3);
    }));

    // every message arrived although the descriptor fired only once, the descriptor is quiet again
    REQUIRE(texts == std::vector<std::string>({"one", "two", "three"}));
    REQUIRE(zmq::poll(items, 0ms) == 0);
}

TEST_CASE_METHOD(TestApiPoll,
                 "The poll call refuses a missing item array and a negative count",
                 "[ApiPoll][testPollErrors]")
{
    // open a socket for the item
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    zmq_pollitem_t item = {pull.handle(), 0, ZMQ_POLLIN, 0};

    // NOTE: a libzmq with the draft API reads the items before it checks them, only the stable one refuses them
    if (zmq_has("draft") == 0) {
        // a missing array of items is a bad address
        REQUIRE(zmq_poll(nullptr, 1, 0) == -1);
        REQUIRE(zmq_errno() == EFAULT);

        // a negative count is an invalid argument
        REQUIRE(zmq_poll(&item, -1, 0) == -1);
        REQUIRE(zmq_errno() == EINVAL);
    }

    // the C function takes the timeout in milliseconds as a plain number
    REQUIRE(zmq_poll(&item, 1, 10) == 0);
    REQUIRE(item.revents == 0);

    // the default count of items of the library is a small constant
    REQUIRE(ZMQ_POLLITEMS_DFLT == 16);
}

TEST_CASE_METHOD(TestApiPoll,
                 "A blocked poll wakes up when a thread of its own sends a message",
                 "[ApiPoll][testWakeFromThread]")
{
    // bind the receiving socket in this thread
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    std::vector<zmq::pollitem_t> items = {{pull.handle(), 0, ZMQ_POLLIN, 0}};

    // start the sender, which opens and closes its own socket
    std::future<bool> sender = startSender(endpoint, "from a thread");

    // the poll returns when the message arrives
    const int readyCount = zmq::poll(items, Settings::TEST_WAIT_TIMEOUT_MSEC);

    // wait for the sender with a bound
    REQUIRE(sender.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC) == std::future_status::ready);
    REQUIRE(sender.get());

    // check the message
    REQUIRE(readyCount == 1);
    REQUIRE(drainTexts(pull) == std::vector<std::string>({"from a thread"}));
}

TEST_CASE_METHOD(TestApiPoll,
                 "A timer fires after its interval and again until it is cancelled",
                 "[ApiPoll][testTimerFires]")
{
    // add a timer of 10 ms
    static constexpr std::chrono::milliseconds interval = 10ms;
    zmq::timers timers;
    TimerLog timerLog;
    const zmq::timers::id_t timerId = timers.add(interval, &TestApiPoll::onTimer, &timerLog);

    // a new timer is due within its interval
    REQUIRE(timers.timeout().has_value());
    REQUIRE(timers.timeout().value() <= interval);

    // run the loop until the timer fired three times
    std::string endpoint;
    zmq::socket_t idle = openBound(zmq::socket_type::pull, endpoint);
    std::vector<zmq::pollitem_t> items = {{idle.handle(), 0, ZMQ_POLLIN, 0}};
    REQUIRE(
        runLoop(timers, items, [&timerLog]() noexcept { return timerLog.firedIds.size() >= 3; }));

    // every call carried the id of the timer
    REQUIRE(timerLog.firedIds.at(0) == timerId);
    REQUIRE(timerLog.firedIds.at(2) == timerId);

    // after the cancel no timer is left and the loop has no deadline
    timers.cancel(timerId);
    REQUIRE_FALSE(timers.timeout().has_value());
    const size_t firedCount = timerLog.firedIds.size();
    timers.execute();
    REQUIRE(timerLog.firedIds.size() == firedCount);
}

TEST_CASE_METHOD(TestApiPoll,
                 "A timer that is not due is not run by the execute call",
                 "[ApiPoll][testTimerNotDue]")
{
    // add a timer of one hour
    static constexpr std::chrono::milliseconds interval = 1h;
    zmq::timers timers;
    TimerLog timerLog;
    const zmq::timers::id_t timerId = timers.add(interval, &TestApiPoll::onTimer, &timerLog);

    // the next due time is close to the interval
    REQUIRE(timers.timeout().has_value());
    REQUIRE(timers.timeout().value() > interval - 1min);
    REQUIRE(timers.timeout().value() <= interval);

    // execute runs nothing yet
    timers.execute();
    REQUIRE(timerLog.firedIds.empty());

    // clean up
    timers.cancel(timerId);
}

TEST_CASE_METHOD(TestApiPoll,
                 "The interval of a timer can change and the timer can start its interval again",
                 "[ApiPoll][testTimerIntervalAndReset]")
{
    // add a timer of one hour
    static constexpr std::chrono::milliseconds longInterval = 1h;
    static constexpr std::chrono::milliseconds shortInterval = 40ms;
    zmq::timers timers;
    TimerLog timerLog;
    const zmq::timers::id_t timerId = timers.add(longInterval, &TestApiPoll::onTimer, &timerLog);
    REQUIRE(timers.timeout().value() > longInterval - 1min);

    // a shorter interval makes the timer due within the shorter interval
    timers.set_interval(timerId, shortInterval);
    REQUIRE(timers.timeout().value() <= shortInterval);

    // let half of the interval pass without running the timer
    REQUIRE(TestSupport::waitFor(
        [&timers]() { return timers.timeout().value() <= shortInterval / 2; }));
    REQUIRE(timerLog.firedIds.empty());

    // a reset starts the interval from now, the due time moves back above the half
    timers.reset(timerId);
    REQUIRE(timers.timeout().value() > shortInterval / 2);
    REQUIRE(timers.timeout().value() <= shortInterval);

    // the timer fires after the shorter interval
    std::string endpoint;
    zmq::socket_t idle = openBound(zmq::socket_type::pull, endpoint);
    std::vector<zmq::pollitem_t> items = {{idle.handle(), 0, ZMQ_POLLIN, 0}};
    REQUIRE(runLoop(timers, items, [&timerLog]() noexcept { return !timerLog.firedIds.empty(); }));
    REQUIRE(timerLog.firedIds.front() == timerId);
}

TEST_CASE_METHOD(TestApiPoll,
                 "Timers of different intervals fire in the order of their due times",
                 "[ApiPoll][testTimerOrder]")
{
    // add a slow timer first and a fast timer second
    zmq::timers timers;
    TimerLog timerLog;
    const zmq::timers::id_t slowId = timers.add(60ms, &TestApiPoll::onTimer, &timerLog);
    const zmq::timers::id_t fastId = timers.add(10ms, &TestApiPoll::onTimer, &timerLog);
    REQUIRE_FALSE(slowId == fastId);

    // run until the slow timer fired once
    std::string endpoint;
    zmq::socket_t idle = openBound(zmq::socket_type::pull, endpoint);
    std::vector<zmq::pollitem_t> items = {{idle.handle(), 0, ZMQ_POLLIN, 0}};
    REQUIRE(runLoop(timers, items, [&timerLog, slowId]() {
        return std::find(timerLog.firedIds.cbegin(), timerLog.firedIds.cend(), slowId)
               != timerLog.firedIds.cend();
    }));

    // the fast timer fired first, a late loop still runs the earlier due time first
    REQUIRE(timerLog.firedIds.front() == fastId);

    // clean up
    timers.cancel(slowId);
    timers.cancel(fastId);
}

TEST_CASE_METHOD(TestApiPoll,
                 "A poll loop serves a socket and a timer until a stop timer ends it",
                 "[ApiPoll][testLoopWithTimers]")
{
    // connect a PUSH socket to the PULL socket of the loop
    std::string endpoint;
    zmq::socket_t pull = openBound(zmq::socket_type::pull, endpoint);
    zmq::socket_t push = openSocket(zmq::socket_type::push);
    push.connect(endpoint);
    REQUIRE(sendText(push, "work"));

    // add a heartbeat timer and a stop timer that is due later
    zmq::timers timers;
    TimerLog heartbeatLog;
    TimerLog stopLog;
    const zmq::timers::id_t heartbeatId = timers.add(5ms, &TestApiPoll::onTimer, &heartbeatLog);
    const zmq::timers::id_t stopId = timers.add(80ms, &TestApiPoll::onStopTimer, &stopLog);

    // run the loop, it takes messages and ends on the stop flag
    std::vector<std::string> texts;
    std::vector<zmq::pollitem_t> items = {{pull.handle(), 0, ZMQ_POLLIN, 0}};
    REQUIRE(runLoop(timers, items, [&pull, &texts, &stopLog]() {
        const std::vector<std::string> taken = drainTexts(pull);
        texts.insert(texts.end(), taken.begin(), taken.end());
        return stopLog.stopRequested;
    }));

    // the message was served and the heartbeat timer fired in the meantime
    REQUIRE(texts == std::vector<std::string>({"work"}));
    REQUIRE(heartbeatLog.firedIds.size() >= static_cast<size_t>(1));
    REQUIRE(stopLog.firedIds == std::vector<int>({stopId}));

    // clean up
    timers.cancel(heartbeatId);
    timers.cancel(stopId);
}

TEST_CASE_METHOD(TestApiPoll,
                 "The timer functions of the C API report their errors",
                 "[ApiPoll][testTimerErrors]")
{
    // the header announces the timers as part of the stable API
#if defined(ZMQ_HAVE_TIMERS)
    const bool timersAnnounced = true;
#else
    const bool timersAnnounced = false;
#endif
    REQUIRE(timersAnnounced);

    // create a timer set
    void *timerSet = zmq_timers_new();
    REQUIRE_FALSE(timerSet == nullptr);
    TimerLog timerLog;

    // a timer set without timers has no next due time and nothing to execute
    REQUIRE(zmq_timers_timeout(timerSet) == -1);
    REQUIRE(zmq_timers_execute(timerSet) == 0);

    // an unknown timer id is an invalid argument for every call that takes one
    static constexpr int unknownTimerId = 99;
    REQUIRE(zmq_timers_cancel(timerSet, unknownTimerId) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_timers_reset(timerSet, unknownTimerId) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_timers_set_interval(timerSet, unknownTimerId, 5) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a timer without a function is a bad address
    REQUIRE(zmq_timers_add(timerSet, 10, nullptr, &timerLog) == -1);
    REQUIRE(zmq_errno() == EFAULT);

    // a timer of one millisecond with a function of the callback type is due soon and runs once
    zmq_timer_fn *timerFunction = &TestApiPoll::onTimer;
    const int timerId = zmq_timers_add(timerSet, 1, timerFunction, &timerLog);
    REQUIRE(timerId >= 0);
    REQUIRE(TestSupport::waitFor([timerSet]() { return zmq_timers_timeout(timerSet) == 0; }));
    REQUIRE(zmq_timers_execute(timerSet) == 0);
    REQUIRE(timerLog.firedIds == std::vector<int>({timerId}));

    // the destroy call clears the pointer and refuses a pointer that is already cleared
    REQUIRE(zmq_timers_destroy(&timerSet) == 0);
    REQUIRE(timerSet == nullptr);
    REQUIRE(zmq_timers_destroy(&timerSet) == -1);
    REQUIRE(zmq_errno() == EFAULT);
}
