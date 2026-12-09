#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * Integer option of a socket with a value for a case.
 */
struct IntegerOption
{
    std::string name; // name of the option for the report
    int option = 0;   // option number of the header
    int value = 0;    // value that the case expects or sets
};

} // namespace

class TestApiOptions
{
public:
    /*
     * ZeroMQ socket option API test fixture.
     */
    TestApiOptions()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiOptions()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Read an integer option with the C API.
     * Get false when the call fails, the error number stays in zmq_errno.
     */
    [[nodiscard]] static bool getIntegerOption(zmq::socket_t &socket, const int option, int &value)
    {
        // read the option with its size of an integer
        size_t valueSize = sizeof(value);
        return zmq_getsockopt(socket.handle(), option, &value, &valueSize) == 0;
    }

    /*
     * Set an integer option with the C API.
     * Get false when the call fails, the error number stays in zmq_errno.
     */
    [[nodiscard]] static bool setIntegerOption(zmq::socket_t &socket,
                                               const int option,
                                               const int value)
    {
        // set the option with its size of an integer
        return zmq_setsockopt(socket.handle(), option, &value, sizeof(value)) == 0;
    }

    /*
     * Get the integer options that every socket has, with the value of a new socket of the dealer type.
     */
    [[nodiscard]] static std::vector<IntegerOption> getDefaultOptions()
    {
        // the defaults of libzmq 4.3.5 and, where Settings names the same value, of netcom
        std::vector<IntegerOption> options;
        options.push_back({"ZMQ_TYPE", ZMQ_TYPE, ZMQ_DEALER});
        options.push_back({"ZMQ_RCVMORE", ZMQ_RCVMORE, 0});
        options.push_back({"ZMQ_EVENTS", ZMQ_EVENTS, 0});
        options.push_back({"ZMQ_THREAD_SAFE", ZMQ_THREAD_SAFE, 0});
        options.push_back({"ZMQ_MECHANISM", ZMQ_MECHANISM, ZMQ_NULL});
        options.push_back({"ZMQ_SNDHWM", ZMQ_SNDHWM, Settings::SEND_HIGH_WATER_MARK});
        options.push_back({"ZMQ_RCVHWM", ZMQ_RCVHWM, Settings::RECEIVE_HIGH_WATER_MARK});
        options.push_back({"ZMQ_SNDBUF", ZMQ_SNDBUF, -1});
        options.push_back({"ZMQ_RCVBUF", ZMQ_RCVBUF, -1});
        options.push_back({"ZMQ_RATE", ZMQ_RATE, 100});
        options.push_back({"ZMQ_RECOVERY_IVL", ZMQ_RECOVERY_IVL, 10000});
        options.push_back({"ZMQ_MULTICAST_HOPS", ZMQ_MULTICAST_HOPS, 1});
        options.push_back({"ZMQ_MULTICAST_MAXTPDU", ZMQ_MULTICAST_MAXTPDU, 1500});
        options.push_back({"ZMQ_RCVTIMEO", ZMQ_RCVTIMEO, -1});
        options.push_back({"ZMQ_SNDTIMEO", ZMQ_SNDTIMEO, -1});
        options.push_back({"ZMQ_TOS", ZMQ_TOS, 0});
        options.push_back({"ZMQ_BACKLOG", ZMQ_BACKLOG, 100});
        options.push_back({"ZMQ_CONFLATE", ZMQ_CONFLATE, 0});
        options.push_back({"ZMQ_IMMEDIATE", ZMQ_IMMEDIATE, 0});
        options.push_back({"ZMQ_IPV6", ZMQ_IPV6, 0});
        options.push_back({"ZMQ_USE_FD", ZMQ_USE_FD, -1});
        options.push_back({"ZMQ_HANDSHAKE_IVL", ZMQ_HANDSHAKE_IVL, 30000});
        options.push_back({"ZMQ_CONNECT_TIMEOUT", ZMQ_CONNECT_TIMEOUT, 0});
        options.push_back({"ZMQ_TCP_MAXRT", ZMQ_TCP_MAXRT, 0});
        options.push_back({"ZMQ_TCP_KEEPALIVE", ZMQ_TCP_KEEPALIVE, -1});
        options.push_back({"ZMQ_TCP_KEEPALIVE_CNT", ZMQ_TCP_KEEPALIVE_CNT, -1});
        options.push_back({"ZMQ_TCP_KEEPALIVE_IDLE", ZMQ_TCP_KEEPALIVE_IDLE, -1});
        options.push_back({"ZMQ_TCP_KEEPALIVE_INTVL", ZMQ_TCP_KEEPALIVE_INTVL, -1});
        options.push_back({"ZMQ_RECONNECT_IVL",
                           ZMQ_RECONNECT_IVL,
                           static_cast<int>(Settings::RECONNECT_PERIOD_MSEC.count())});
        options.push_back({"ZMQ_RECONNECT_IVL_MAX", ZMQ_RECONNECT_IVL_MAX, 0});
        options.push_back({"ZMQ_HEARTBEAT_IVL", ZMQ_HEARTBEAT_IVL, 0});
        options.push_back({"ZMQ_HEARTBEAT_TIMEOUT", ZMQ_HEARTBEAT_TIMEOUT, -1});
        options.push_back({"ZMQ_HEARTBEAT_TTL", ZMQ_HEARTBEAT_TTL, 0});
        options.push_back({"ZMQ_PLAIN_SERVER", ZMQ_PLAIN_SERVER, 0});
        options.push_back({"ZMQ_CURVE_SERVER", ZMQ_CURVE_SERVER, 0});
        options.push_back({"ZMQ_INVERT_MATCHING", ZMQ_INVERT_MATCHING, 0});

        // expose the table
        return options;
    }

    /*
     * Get the integer options that a case sets, with a value that differs from the default.
     */
    [[nodiscard]] static std::vector<IntegerOption> getChangedOptions()
    {
        // every value is accepted and read back unchanged
        std::vector<IntegerOption> options;
        options.push_back({"ZMQ_SNDHWM", ZMQ_SNDHWM, 10});
        options.push_back({"ZMQ_RCVHWM", ZMQ_RCVHWM, 20});
        options.push_back({"ZMQ_SNDBUF", ZMQ_SNDBUF, 65536});
        options.push_back({"ZMQ_RCVBUF", ZMQ_RCVBUF, 65536});
        options.push_back({"ZMQ_RATE", ZMQ_RATE, 50});
        options.push_back({"ZMQ_RECOVERY_IVL", ZMQ_RECOVERY_IVL, 5000});
        options.push_back({"ZMQ_MULTICAST_HOPS", ZMQ_MULTICAST_HOPS, 2});
        options.push_back({"ZMQ_MULTICAST_MAXTPDU", ZMQ_MULTICAST_MAXTPDU, 1400});
        options.push_back({"ZMQ_RCVTIMEO", ZMQ_RCVTIMEO, 100});
        options.push_back({"ZMQ_SNDTIMEO", ZMQ_SNDTIMEO, 100});
        options.push_back({"ZMQ_LINGER",
                           ZMQ_LINGER,
                           static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count())});
        options.push_back({"ZMQ_TOS", ZMQ_TOS, 16});
        options.push_back({"ZMQ_BACKLOG", ZMQ_BACKLOG, 10});
        options.push_back({"ZMQ_CONFLATE", ZMQ_CONFLATE, 1});
        options.push_back({"ZMQ_IMMEDIATE", ZMQ_IMMEDIATE, 1});
        options.push_back({"ZMQ_IPV6", ZMQ_IPV6, 1});
        options.push_back({"ZMQ_HANDSHAKE_IVL",
                           ZMQ_HANDSHAKE_IVL,
                           static_cast<int>(Settings::HANDSHAKE_TIMEOUT_MSEC.count())});
        options.push_back({"ZMQ_CONNECT_TIMEOUT", ZMQ_CONNECT_TIMEOUT, 500});
        options.push_back({"ZMQ_TCP_MAXRT", ZMQ_TCP_MAXRT, 5000});
        options.push_back({"ZMQ_TCP_KEEPALIVE", ZMQ_TCP_KEEPALIVE, 1});
        options.push_back(
            {"ZMQ_TCP_KEEPALIVE_CNT", ZMQ_TCP_KEEPALIVE_CNT, Settings::TCP_KEEPALIVE_COUNT});
        options.push_back(
            {"ZMQ_TCP_KEEPALIVE_IDLE",
             ZMQ_TCP_KEEPALIVE_IDLE,
             static_cast<int>(Settings::TCP_KEEPALIVE_IDLE_PERIOD_MSEC.count() / 1000)});
        options.push_back(
            {"ZMQ_TCP_KEEPALIVE_INTVL",
             ZMQ_TCP_KEEPALIVE_INTVL,
             static_cast<int>(Settings::TCP_KEEPALIVE_INTERVAL_PERIOD_MSEC.count() / 1000)});
        options.push_back({"ZMQ_RECONNECT_IVL", ZMQ_RECONNECT_IVL, 50});
        options.push_back({"ZMQ_RECONNECT_IVL_MAX",
                           ZMQ_RECONNECT_IVL_MAX,
                           static_cast<int>(Settings::RECONNECT_MAXIMUM_PERIOD_MSEC.count())});
        options.push_back({"ZMQ_HEARTBEAT_IVL",
                           ZMQ_HEARTBEAT_IVL,
                           static_cast<int>(Settings::HEARTBEAT_PERIOD_MSEC.count())});
        options.push_back({"ZMQ_HEARTBEAT_TIMEOUT",
                           ZMQ_HEARTBEAT_TIMEOUT,
                           static_cast<int>(Settings::HEARTBEAT_TIMEOUT_MSEC.count())});
        options.push_back({"ZMQ_HEARTBEAT_TTL",
                           ZMQ_HEARTBEAT_TTL,
                           static_cast<int>(Settings::PEER_DEACTIVATION_PERIOD_MSEC.count())});
        options.push_back({"ZMQ_INVERT_MATCHING", ZMQ_INVERT_MATCHING, 1});
        options.push_back({"ZMQ_USE_FD", ZMQ_USE_FD, -1});

        // expose the table
        return options;
    }

    /*
     * Get the integer options that libzmq refuses with a value that lies outside of their range.
     */
    [[nodiscard]] static std::vector<IntegerOption> getInvalidOptions()
    {
        // every value fails with EINVAL
        std::vector<IntegerOption> options;
        options.push_back({"ZMQ_SNDHWM", ZMQ_SNDHWM, -1});
        options.push_back({"ZMQ_RCVHWM", ZMQ_RCVHWM, -1});
        options.push_back({"ZMQ_RATE", ZMQ_RATE, 0});
        options.push_back({"ZMQ_MULTICAST_HOPS", ZMQ_MULTICAST_HOPS, 0});
        options.push_back({"ZMQ_MULTICAST_MAXTPDU", ZMQ_MULTICAST_MAXTPDU, 0});
        options.push_back({"ZMQ_RCVTIMEO", ZMQ_RCVTIMEO, -2});
        options.push_back({"ZMQ_SNDTIMEO", ZMQ_SNDTIMEO, -2});
        options.push_back({"ZMQ_LINGER", ZMQ_LINGER, -2});
        options.push_back({"ZMQ_TOS", ZMQ_TOS, -1});
        options.push_back({"ZMQ_BACKLOG", ZMQ_BACKLOG, -1});
        options.push_back({"ZMQ_IMMEDIATE", ZMQ_IMMEDIATE, 2});
        options.push_back({"ZMQ_IPV6", ZMQ_IPV6, 2});
        options.push_back({"ZMQ_HANDSHAKE_IVL", ZMQ_HANDSHAKE_IVL, -1});
        options.push_back({"ZMQ_TCP_KEEPALIVE", ZMQ_TCP_KEEPALIVE, 5});
        options.push_back({"ZMQ_TCP_KEEPALIVE_CNT", ZMQ_TCP_KEEPALIVE_CNT, -2});
        options.push_back({"ZMQ_HEARTBEAT_IVL", ZMQ_HEARTBEAT_IVL, -1});
        options.push_back({"ZMQ_PLAIN_SERVER", ZMQ_PLAIN_SERVER, 2});
        options.push_back({"ZMQ_USE_FD", ZMQ_USE_FD, -2});

        // expose the table
        return options;
    }

    // delete copy and move operators
    TestApiOptions(const TestApiOptions &other) = delete;
    TestApiOptions &operator=(const TestApiOptions &other) = delete;
    TestApiOptions(TestApiOptions &&other) noexcept = delete;
    TestApiOptions &operator=(TestApiOptions &&other) noexcept = delete;

protected:
    static constexpr size_t KeyTextLength = 40;         // Z85 characters of a CURVE key
    static constexpr size_t KeyByteLength = 32;         // bytes of a CURVE key
    static constexpr size_t MaximumRoutingIdSize = 255; // longest routing id
    static constexpr size_t TooSmallTextSize = 2;       // room that no endpoint text fits into
    static constexpr int UnknownOption = -1;            // socket option that does not exist

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiOptions,
                 "New socket has the default of each integer option of the table",
                 "[ApiOptions][testDefaults]")
{
    // the linger of a new socket is infinite, which is why netcom always sets a finite one at once
    zmq::socket_t socket(*context, zmq::socket_type::dealer);
    int linger = 0;
    REQUIRE(getIntegerOption(socket, ZMQ_LINGER, linger));
    REQUIRE(linger == -1);
    socket.set(zmq::sockopt::linger, 0);

    // read every other option of the new dealer socket with the C API
    const std::vector<IntegerOption> options = getDefaultOptions();
    std::for_each(options.cbegin(), options.cend(), [&socket](const IntegerOption &option) {
        CAPTURE(option.name);
        int value = 0;
        REQUIRE(getIntegerOption(socket, option.option, value));
        REQUIRE(value == option.value);
    });
}

TEST_CASE_METHOD(TestApiOptions,
                 "Integer options keep the value that they were set to",
                 "[ApiOptions][testSetGet]")
{
    // set every option of the table and read it back
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    const std::vector<IntegerOption> options = getChangedOptions();
    std::for_each(options.cbegin(), options.cend(), [&socket](const IntegerOption &option) {
        CAPTURE(option.name);
        int value = 0;
        REQUIRE(setIntegerOption(socket, option.option, option.value));
        REQUIRE(getIntegerOption(socket, option.option, value));
        REQUIRE(value == option.value);
    });
}

TEST_CASE_METHOD(TestApiOptions,
                 "Integer options refuse a value outside their range with EINVAL",
                 "[ApiOptions][testInvalidValues]")
{
    // each value fails and the option keeps its value
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    const std::vector<IntegerOption> options = getInvalidOptions();
    std::for_each(options.cbegin(), options.cend(), [&socket](const IntegerOption &option) {
        CAPTURE(option.name);
        int before = 0;
        int after = 0;
        REQUIRE(getIntegerOption(socket, option.option, before));
        REQUIRE_FALSE(setIntegerOption(socket, option.option, option.value));
        REQUIRE(zmq_errno() == EINVAL);
        REQUIRE(getIntegerOption(socket, option.option, after));
        REQUIRE(after == before);
    });
}

TEST_CASE_METHOD(TestApiOptions,
                 "Read-only options refuse a set and the size of a value must fit",
                 "[ApiOptions][testReadOnlyAndSizes]")
{
    // the state of the socket cannot be set from outside
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_TYPE, ZMQ_PAIR));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_RCVMORE, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_EVENTS, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_FD, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_THREAD_SAFE, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(socket, ZMQ_MECHANISM, ZMQ_PLAIN));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_LAST_ENDPOINT, "x", 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // an integer option needs the size of an integer, in both directions
    const int shortValue = 1;
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_SNDHWM, &shortValue, sizeof(shortValue) / 2) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const int64_t longValue = 1;
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_SNDHWM, &longValue, sizeof(longValue)) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    int value = 0;
    size_t valueSize = sizeof(value) / 2;
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_SNDHWM, &value, &valueSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // an option that does not exist fails as well
    REQUIRE(zmq_setsockopt(socket.handle(), UnknownOption, &shortValue, sizeof(shortValue)) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    valueSize = sizeof(value);
    REQUIRE(zmq_getsockopt(socket.handle(), UnknownOption, &value, &valueSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Socket type option tells the type of every socket",
                 "[ApiOptions][testType]")
{
    // collect the stable socket types
    const std::vector<zmq::socket_type> socketTypes = {zmq::socket_type::pair,
                                                       zmq::socket_type::pub,
                                                       zmq::socket_type::sub,
                                                       zmq::socket_type::req,
                                                       zmq::socket_type::rep,
                                                       zmq::socket_type::dealer,
                                                       zmq::socket_type::router,
                                                       zmq::socket_type::pull,
                                                       zmq::socket_type::push,
                                                       zmq::socket_type::xpub,
                                                       zmq::socket_type::xsub,
                                                       zmq::socket_type::stream};

    // each socket reports its own type in both forms
    std::for_each(socketTypes.cbegin(),
                  socketTypes.cend(),
                  [this](const zmq::socket_type socketType) {
                      CAPTURE(static_cast<int>(socketType));
                      zmq::socket_t socket = openSocket(socketType);
                      REQUIRE(socket.get(zmq::sockopt::socket_type) == socketType);
                      REQUIRE(socket.get(zmq::sockopt::type) == static_cast<int>(socketType));
                  });

    // the alias names of the old types stay valid numbers
    REQUIRE(ZMQ_XREQ == ZMQ_DEALER);
    REQUIRE(ZMQ_XREP == ZMQ_ROUTER);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Integer options of cppzmq set and get the types of the options",
                 "[ApiOptions][testTypedIntegers]")
{
    // set typed values
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    socket.set(zmq::sockopt::sndhwm, 10);
    socket.set(zmq::sockopt::rcvhwm, 20);
    socket.set(zmq::sockopt::sndbuf, 65536);
    socket.set(zmq::sockopt::rcvbuf, 65536);
    socket.set(zmq::sockopt::rate, 50);
    socket.set(zmq::sockopt::recovery_ivl, 5000);
    socket.set(zmq::sockopt::multicast_hops, 2);
    socket.set(zmq::sockopt::multicast_maxtpdu, 1400);
    socket.set(zmq::sockopt::rcvtimeo, 100);
    socket.set(zmq::sockopt::sndtimeo, 200);
    socket.set(zmq::sockopt::tos, 16);
    socket.set(zmq::sockopt::backlog, 10);
    socket.set(zmq::sockopt::handshake_ivl, 1000);
    socket.set(zmq::sockopt::connect_timeout, 500);
    socket.set(zmq::sockopt::tcp_maxrt, 5000);
    socket.set(zmq::sockopt::tcp_keepalive, 1);
    socket.set(zmq::sockopt::tcp_keepalive_cnt, 3);
    socket.set(zmq::sockopt::tcp_keepalive_idle, 60);
    socket.set(zmq::sockopt::tcp_keepalive_intvl, 10);
    socket.set(zmq::sockopt::reconnect_ivl, 50);
    socket.set(zmq::sockopt::reconnect_ivl_max, 500);
    socket.set(zmq::sockopt::heartbeat_ivl, 1000);
    socket.set(zmq::sockopt::heartbeat_timeout, 3000);
    socket.set(zmq::sockopt::heartbeat_ttl, 6000);
    socket.set(zmq::sockopt::use_fd, -1);

    // read the typed values
    REQUIRE(socket.get(zmq::sockopt::sndhwm) == 10);
    REQUIRE(socket.get(zmq::sockopt::rcvhwm) == 20);
    REQUIRE(socket.get(zmq::sockopt::sndbuf) == 65536);
    REQUIRE(socket.get(zmq::sockopt::rcvbuf) == 65536);
    REQUIRE(socket.get(zmq::sockopt::rate) == 50);
    REQUIRE(socket.get(zmq::sockopt::recovery_ivl) == 5000);
    REQUIRE(socket.get(zmq::sockopt::multicast_hops) == 2);
    REQUIRE(socket.get(zmq::sockopt::multicast_maxtpdu) == 1400);
    REQUIRE(socket.get(zmq::sockopt::rcvtimeo) == 100);
    REQUIRE(socket.get(zmq::sockopt::sndtimeo) == 200);
    REQUIRE(socket.get(zmq::sockopt::tos) == 16);
    REQUIRE(socket.get(zmq::sockopt::backlog) == 10);
    REQUIRE(socket.get(zmq::sockopt::handshake_ivl) == 1000);
    REQUIRE(socket.get(zmq::sockopt::connect_timeout) == 500);
    REQUIRE(socket.get(zmq::sockopt::tcp_maxrt) == 5000);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive) == 1);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_cnt) == 3);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_idle) == 60);
    REQUIRE(socket.get(zmq::sockopt::tcp_keepalive_intvl) == 10);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl) == 50);
    REQUIRE(socket.get(zmq::sockopt::reconnect_ivl_max) == 500);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ivl) == 1000);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_timeout) == 3000);
    REQUIRE(socket.get(zmq::sockopt::heartbeat_ttl) == 6000);
    REQUIRE(socket.get(zmq::sockopt::use_fd) == -1);

    // the linger is the one that every netcom socket sets
    socket.set(zmq::sockopt::linger, static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    REQUIRE(socket.get(zmq::sockopt::linger)
            == static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
}

TEST_CASE_METHOD(TestApiOptions,
                 "Boolean options of cppzmq take a bool and give an int",
                 "[ApiOptions][testTypedBooleans]")
{
    // set booleans
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    REQUIRE(socket.get(zmq::sockopt::immediate) == 0);
    socket.set(zmq::sockopt::immediate, true);
    socket.set(zmq::sockopt::ipv6, true);
    socket.set(zmq::sockopt::conflate, true);
    socket.set(zmq::sockopt::invert_matching, true);

    // read them back as integers
    REQUIRE(socket.get(zmq::sockopt::immediate) == 1);
    REQUIRE(socket.get(zmq::sockopt::ipv6) == 1);
    REQUIRE(socket.get(zmq::sockopt::conflate) == 1);
    REQUIRE(socket.get(zmq::sockopt::invert_matching) == 1);

    // and set them off again with a bool and with an integer
    socket.set(zmq::sockopt::immediate, false);
    socket.set(zmq::sockopt::ipv6, 0);
    REQUIRE(socket.get(zmq::sockopt::immediate) == 0);
    REQUIRE(socket.get(zmq::sockopt::ipv6) == 0);

    // the state options are read only booleans and numbers
    REQUIRE(socket.get(zmq::sockopt::thread_safe) == 0);
    REQUIRE(socket.get(zmq::sockopt::rcvmore) == 0);
    REQUIRE(socket.get(zmq::sockopt::events) == 0);
    REQUIRE(socket.get(zmq::sockopt::mechanism) == ZMQ_NULL);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Options of 64 bits keep their value and their sign",
                 "[ApiOptions][test64Bit]")
{
    // the affinity is a bit mask of I/O threads
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    REQUIRE(socket.get(zmq::sockopt::affinity) == static_cast<uint64_t>(0));
    socket.set(zmq::sockopt::affinity, static_cast<uint64_t>(3));
    REQUIRE(socket.get(zmq::sockopt::affinity) == static_cast<uint64_t>(3));
    uint64_t affinity = 0;
    size_t affinitySize = sizeof(affinity);
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_AFFINITY, &affinity, &affinitySize) == 0);
    REQUIRE(affinity == static_cast<uint64_t>(3));

    // the maximum message size is -1 for unlimited and a signed 64 bit number otherwise
    REQUIRE(socket.get(zmq::sockopt::maxmsgsize) == static_cast<int64_t>(-1));
    const int64_t maximumSize = static_cast<int64_t>(Settings::MaximumMessageSize);
    socket.set(zmq::sockopt::maxmsgsize, maximumSize);
    REQUIRE(socket.get(zmq::sockopt::maxmsgsize) == maximumSize);
    int64_t value = 0;
    size_t valueSize = sizeof(value);
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_MAXMSGSIZE, &value, &valueSize) == 0);
    REQUIRE(value == maximumSize);

    // a 32 bit buffer is too small for a 64 bit option
    int shortValue = 0;
    size_t shortSize = sizeof(shortValue);
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_MAXMSGSIZE, &shortValue, &shortSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Routing id option takes one to 255 bytes of binary data",
                 "[ApiOptions][testRoutingId]")
{
    // a new socket has no routing id, the generated one only appears on the peer
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    REQUIRE(socket.get(zmq::sockopt::routing_id).empty());

    // set a text and a binary id
    socket.set(zmq::sockopt::routing_id, "client-1");
    REQUIRE(socket.get(zmq::sockopt::routing_id) == "client-1");
    const std::string binaryId("\x01\x00\xFF", 3);
    socket.set(zmq::sockopt::routing_id, binaryId);
    REQUIRE(socket.get(zmq::sockopt::routing_id) == binaryId);

    // read it into a buffer of the C++ API and of the C API
    std::array<char, 8> room = {};
    REQUIRE(socket.get(zmq::sockopt::routing_id, zmq::buffer(room)) == binaryId.size());
    size_t routingIdSize = room.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_ROUTING_ID, room.data(), &routingIdSize) == 0);
    REQUIRE(routingIdSize == binaryId.size());

    // the size limits are one and 255 bytes
    const std::string longestId(MaximumRoutingIdSize, 'x');
    socket.set(zmq::sockopt::routing_id, longestId);
    REQUIRE(socket.get(zmq::sockopt::routing_id) == longestId);
    const std::string tooLongId(MaximumRoutingIdSize + 1, 'x');
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_ROUTING_ID, tooLongId.data(), tooLongId.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_ROUTING_ID, "", 0) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(socket.get(zmq::sockopt::routing_id) == longestId);

    // the old name of the option is the same number
    REQUIRE(ZMQ_IDENTITY == ZMQ_ROUTING_ID);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Text options start empty and read back the text they were given",
                 "[ApiOptions][testTextOptions]")
{
    // the text options of a new socket are empty
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    REQUIRE(socket.get(zmq::sockopt::last_endpoint).empty());
    REQUIRE(socket.get(zmq::sockopt::zap_domain).empty());
    REQUIRE(socket.get(zmq::sockopt::plain_username).empty());
    REQUIRE(socket.get(zmq::sockopt::plain_password).empty());
    REQUIRE(socket.get(zmq::sockopt::socks_proxy).empty());

    // cppzmq reads the device name as binary data, so the value keeps its terminator
    REQUIRE(socket.get(zmq::sockopt::bindtodevice) == std::string(1, '\0'));

    // set and read them
    socket.set(zmq::sockopt::zap_domain, "global");
    socket.set(zmq::sockopt::plain_username, "user");
    socket.set(zmq::sockopt::plain_password, "secret");
    socket.set(zmq::sockopt::socks_proxy, "127.0.0.1:1080");
    socket.set(zmq::sockopt::bindtodevice, "lo");
    REQUIRE(socket.get(zmq::sockopt::zap_domain) == "global");
    REQUIRE(socket.get(zmq::sockopt::plain_username) == "user");
    REQUIRE(socket.get(zmq::sockopt::plain_password) == "secret");
    REQUIRE(socket.get(zmq::sockopt::socks_proxy) == "127.0.0.1:1080");
    REQUIRE(socket.get(zmq::sockopt::bindtodevice) == std::string("lo", 3));

    // the C API counts the terminator in the size
    std::array<char, 32> text = {};
    size_t textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_ZAP_DOMAIN, text.data(), &textSize) == 0);
    REQUIRE(textSize == std::string("global").size() + 1);
    textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_PLAIN_USERNAME, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "user");
    textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_PLAIN_PASSWORD, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "secret");
    textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_SOCKS_PROXY, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "127.0.0.1:1080");
    textSize = text.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_BINDTODEVICE, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == "lo");

    // the last endpoint is the one that a bind or connect made last, a buffer that is too small fails
    socket.bind(TestSupport::getUniqueInprocEndpoint("text-options"));
    REQUIRE(socket.get(zmq::sockopt::last_endpoint).find("inproc://") == static_cast<size_t>(0));
    textSize = TooSmallTextSize;
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_LAST_ENDPOINT, text.data(), &textSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Subscription options belong to the subscriber sockets",
                 "[ApiOptions][testSubscribeOptions]")
{
    // a subscriber takes subscriptions and unsubscriptions
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "weather.");
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.set(zmq::sockopt::unsubscribe, "weather.");
    REQUIRE(zmq_setsockopt(subscriber.handle(), ZMQ_SUBSCRIBE, "a", 1) == 0);
    REQUIRE(zmq_setsockopt(subscriber.handle(), ZMQ_UNSUBSCRIBE, "a", 1) == 0);

    // the options only write, a read fails
    std::array<char, 8> text = {};
    size_t textSize = text.size();
    REQUIRE(zmq_getsockopt(subscriber.handle(), ZMQ_SUBSCRIBE, text.data(), &textSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // other socket types refuse the options
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    REQUIRE(zmq_setsockopt(dealer.handle(), ZMQ_SUBSCRIBE, "a", 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(dealer.handle(), ZMQ_UNSUBSCRIBE, "a", 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the matching of a subscriber can be inverted
    REQUIRE(subscriber.get(zmq::sockopt::invert_matching) == 0);
    subscriber.set(zmq::sockopt::invert_matching, true);
    REQUIRE(subscriber.get(zmq::sockopt::invert_matching) == 1);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Pattern options are set on the socket types that have them and never read",
                 "[ApiOptions][testPatternOptions]")
{
    // the router options
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.set(zmq::sockopt::router_mandatory, true);
    router.set(zmq::sockopt::router_handover, true);
    router.set(zmq::sockopt::probe_router, true);
    router.set(zmq::sockopt::router_raw, 1);
    router.set(zmq::sockopt::connect_routing_id, "peer-1");
    const std::string otherPeer = "peer-2";
    REQUIRE(
        zmq_setsockopt(router.handle(), ZMQ_CONNECT_ROUTING_ID, otherPeer.data(), otherPeer.size())
        == 0);
    int value = 0;
    REQUIRE_FALSE(getIntegerOption(router, ZMQ_ROUTER_MANDATORY, value));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(getIntegerOption(router, ZMQ_ROUTER_HANDOVER, value));
    REQUIRE_FALSE(getIntegerOption(router, ZMQ_PROBE_ROUTER, value));
    REQUIRE_FALSE(getIntegerOption(router, ZMQ_ROUTER_RAW, value));

    // the request options
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    requester.set(zmq::sockopt::req_relaxed, true);
    requester.set(zmq::sockopt::req_correlate, true);
    REQUIRE_FALSE(getIntegerOption(requester, ZMQ_REQ_RELAXED, value));
    REQUIRE_FALSE(getIntegerOption(requester, ZMQ_REQ_CORRELATE, value));

    // the extended publisher options
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_verbose, true);
    publisher.set(zmq::sockopt::xpub_verboser, true);
    publisher.set(zmq::sockopt::xpub_manual, true);
    publisher.set(zmq::sockopt::xpub_nodrop, true);
    publisher.set(zmq::sockopt::xpub_welcome_msg, "welcome");
    REQUIRE_FALSE(getIntegerOption(publisher, ZMQ_XPUB_VERBOSE, value));
    REQUIRE_FALSE(getIntegerOption(publisher, ZMQ_XPUB_VERBOSER, value));
    REQUIRE_FALSE(getIntegerOption(publisher, ZMQ_XPUB_MANUAL, value));
    REQUIRE_FALSE(getIntegerOption(publisher, ZMQ_XPUB_NODROP, value));
    std::array<char, 16> text = {};
    size_t textSize = text.size();
    REQUIRE(zmq_getsockopt(publisher.handle(), ZMQ_XPUB_WELCOME_MSG, text.data(), &textSize) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the raw socket option
    zmq::socket_t stream = openSocket(zmq::socket_type::stream);
    stream.set(zmq::sockopt::stream_notify, true);
    REQUIRE_FALSE(getIntegerOption(stream, ZMQ_STREAM_NOTIFY, value));

    // a socket of another type refuses the options of the type
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    REQUIRE_FALSE(setIntegerOption(dealer, ZMQ_ROUTER_MANDATORY, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(dealer, ZMQ_REQ_RELAXED, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(dealer, ZMQ_XPUB_VERBOSE, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(setIntegerOption(dealer, ZMQ_STREAM_NOTIFY, 1));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(
        zmq_setsockopt(dealer.handle(), ZMQ_CONNECT_ROUTING_ID, otherPeer.data(), otherPeer.size())
        == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the probe option belongs to the dealer as well, which sends the empty probe message too
    REQUIRE(setIntegerOption(dealer, ZMQ_PROBE_ROUTER, 1));
}

TEST_CASE_METHOD(TestApiOptions,
                 "Descriptor and events of a socket tell when it can read and write",
                 "[ApiOptions][testFdAndEvents]")
{
    // a socket has a descriptor that signals changes of its state (a SOCKET of 64 bits on Windows)
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const zmq::sockopt::cppzmq_fd_t descriptor = server.get(zmq::sockopt::fd);
    REQUIRE_FALSE(descriptor == static_cast<zmq::sockopt::cppzmq_fd_t>(-1));
    zmq_fd_t optionDescriptor = 0;
    size_t descriptorSize = sizeof(optionDescriptor);
    REQUIRE(zmq_getsockopt(server.handle(), ZMQ_FD, &optionDescriptor, &descriptorSize) == 0);
    REQUIRE(descriptorSize == sizeof(zmq_fd_t));
    REQUIRE(optionDescriptor == descriptor);

    // an unconnected pair socket can neither read nor write
    REQUIRE(server.get(zmq::sockopt::events) == 0);

    // connected, it can write
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("fd-and-events");
    server.bind(endpoint);
    client.connect(endpoint);
    REQUIRE(TestSupport::waitFor(
        [&server]() { return (server.get(zmq::sockopt::events) & ZMQ_POLLOUT) == ZMQ_POLLOUT; }));
    REQUIRE((server.get(zmq::sockopt::events) & ZMQ_POLLIN) == 0);

    // with a message waiting, it can read as well
    REQUIRE(client.send(zmq::buffer(std::string("x")), zmq::send_flags::none).has_value());
    REQUIRE(TestSupport::waitFor(
        [&server]() { return (server.get(zmq::sockopt::events) & ZMQ_POLLIN) == ZMQ_POLLIN; }));
    REQUIRE((server.get(zmq::sockopt::events) & ZMQ_POLLOUT) == ZMQ_POLLOUT);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Security options select the mechanism and keep their credentials",
                 "[ApiOptions][testSecurityOptions]")
{
    // a new socket has no security
    zmq::socket_t plainSocket = openSocket(zmq::socket_type::dealer);
    REQUIRE(plainSocket.get(zmq::sockopt::mechanism) == ZMQ_NULL);

    // a user name selects the PLAIN mechanism for a client, the server flag for a server
    plainSocket.set(zmq::sockopt::plain_username, "user");
    plainSocket.set(zmq::sockopt::plain_password, "password");
    REQUIRE(plainSocket.get(zmq::sockopt::mechanism) == ZMQ_PLAIN);
    zmq::socket_t plainServer = openSocket(zmq::socket_type::router);
    plainServer.set(zmq::sockopt::plain_server, true);
    REQUIRE(plainServer.get(zmq::sockopt::plain_server) == 1);
    REQUIRE(plainServer.get(zmq::sockopt::mechanism) == ZMQ_PLAIN);

    // the CURVE server flag selects CURVE
    zmq::socket_t curveServer = openSocket(zmq::socket_type::router);
    curveServer.set(zmq::sockopt::curve_server, true);
    REQUIRE(curveServer.get(zmq::sockopt::curve_server) == 1);
    REQUIRE(curveServer.get(zmq::sockopt::mechanism) == ZMQ_CURVE);
    REQUIRE(ZMQ_NULL == 0);
    REQUIRE(ZMQ_PLAIN == 1);
    REQUIRE(ZMQ_CURVE == 2);
    REQUIRE(ZMQ_GSSAPI == 3);
    REQUIRE(ZMQ_GSSAPI_NT_HOSTBASED == 0);
    REQUIRE(ZMQ_GSSAPI_NT_USER_NAME == 1);
    REQUIRE(ZMQ_GSSAPI_NT_KRB5_PRINCIPAL == 2);

    // the ZAP domain is text
    curveServer.set(zmq::sockopt::zap_domain, "global");
    REQUIRE(curveServer.get(zmq::sockopt::zap_domain) == "global");
}

TEST_CASE_METHOD(TestApiOptions,
                 "CURVE key options take 40 characters of Z85 or 32 bytes and read back both",
                 "[ApiOptions][testCurveKeys]")
{
    // generate a key pair and a server key
    std::array<char, KeyTextLength + 1> publicKey = {};
    std::array<char, KeyTextLength + 1> secretKey = {};
    std::array<char, KeyTextLength + 1> serverKey = {};
    std::array<char, KeyTextLength + 1> serverSecretKey = {};
    REQUIRE(zmq_curve_keypair(publicKey.data(), secretKey.data()) == 0);
    REQUIRE(zmq_curve_keypair(serverKey.data(), serverSecretKey.data()) == 0);

    // set the keys of a client as text
    zmq::socket_t client = openSocket(zmq::socket_type::dealer);
    client.set(zmq::sockopt::curve_publickey, publicKey.data());
    client.set(zmq::sockopt::curve_secretkey, secretKey.data());
    client.set(zmq::sockopt::curve_serverkey, serverKey.data());

    // they read back as text of 40 characters
    REQUIRE(client.get(zmq::sockopt::curve_publickey) == std::string(publicKey.data()));
    REQUIRE(client.get(zmq::sockopt::curve_secretkey) == std::string(secretKey.data()));
    REQUIRE(client.get(zmq::sockopt::curve_serverkey) == std::string(serverKey.data()));

    // and as 32 bytes, which are the decoded text
    std::array<uint8_t, KeyByteLength> publicBytes = {};
    REQUIRE(zmq_z85_decode(publicBytes.data(), publicKey.data()) == publicBytes.data());
    std::array<uint8_t, KeyByteLength> readBytes = {};
    REQUIRE(client.get(zmq::sockopt::curve_publickey, zmq::buffer(readBytes)) == KeyByteLength);

    // NOTE: the keys compare as numbers, Catch2 v3.7.1 can abort on a raw 0xFF in a wrapped line
    REQUIRE(std::vector<uint32_t>(readBytes.begin(), readBytes.end())
            == std::vector<uint32_t>(publicBytes.begin(), publicBytes.end()));

    // a key of 32 bytes is accepted as well and the text form shows the same key
    zmq::socket_t binaryClient = openSocket(zmq::socket_type::dealer);
    binaryClient.set(zmq::sockopt::curve_publickey, zmq::buffer(publicBytes));
    REQUIRE(binaryClient.get(zmq::sockopt::curve_publickey) == std::string(publicKey.data()));

    // the same options by their numbers of the C API
    std::array<char, KeyTextLength + 1> text = {};
    size_t textSize = text.size();
    REQUIRE(zmq_getsockopt(client.handle(), ZMQ_CURVE_PUBLICKEY, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == std::string(publicKey.data()));
    textSize = text.size();
    REQUIRE(zmq_getsockopt(client.handle(), ZMQ_CURVE_SECRETKEY, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == std::string(secretKey.data()));
    textSize = text.size();
    REQUIRE(zmq_getsockopt(client.handle(), ZMQ_CURVE_SERVERKEY, text.data(), &textSize) == 0);
    REQUIRE(std::string(text.data()) == std::string(serverKey.data()));

    // a key of any other size is refused
    const std::string shortKey = "short";
    REQUIRE(zmq_setsockopt(client.handle(), ZMQ_CURVE_SECRETKEY, shortKey.data(), shortKey.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(client.handle(), ZMQ_CURVE_SERVERKEY, publicKey.data(), KeyTextLength - 1)
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a server socket takes the server flag and the secret key
    zmq::socket_t server = openSocket(zmq::socket_type::router);
    server.set(zmq::sockopt::curve_server, true);
    server.set(zmq::sockopt::curve_secretkey, serverSecretKey.data());
    REQUIRE(server.get(zmq::sockopt::mechanism) == ZMQ_CURVE);
    REQUIRE(server.get(zmq::sockopt::curve_server) == 1);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Options of mechanisms and transports that are not built fail with EINVAL",
                 "[ApiOptions][testMissingOptions]")
{
    // GSSAPI is not built, so every option of it refuses set and get
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    std::vector<IntegerOption> options;
    options.push_back({"ZMQ_GSSAPI_SERVER", ZMQ_GSSAPI_SERVER, 1});
    options.push_back({"ZMQ_GSSAPI_PLAINTEXT", ZMQ_GSSAPI_PLAINTEXT, 1});
    options.push_back(
        {"ZMQ_GSSAPI_PRINCIPAL_NAMETYPE", ZMQ_GSSAPI_PRINCIPAL_NAMETYPE, ZMQ_GSSAPI_NT_USER_NAME});
    options.push_back({"ZMQ_GSSAPI_SERVICE_PRINCIPAL_NAMETYPE",
                       ZMQ_GSSAPI_SERVICE_PRINCIPAL_NAMETYPE,
                       ZMQ_GSSAPI_NT_HOSTBASED});
    options.push_back({"ZMQ_VMCI_BUFFER_SIZE", ZMQ_VMCI_BUFFER_SIZE, 1});
    options.push_back({"ZMQ_VMCI_CONNECT_TIMEOUT", ZMQ_VMCI_CONNECT_TIMEOUT, 1});
    std::for_each(options.cbegin(), options.cend(), [&socket](const IntegerOption &option) {
        CAPTURE(option.name);
        int value = 0;
        REQUIRE_FALSE(setIntegerOption(socket, option.option, option.value));
        REQUIRE(zmq_errno() == EINVAL);
        REQUIRE_FALSE(getIntegerOption(socket, option.option, value));
        REQUIRE(zmq_errno() == EINVAL);
    });

    // the options of text and of 64 bits fail the same way
    const std::string principal = "principal";
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_GSSAPI_PRINCIPAL, principal.data(), principal.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(socket.handle(),
                           ZMQ_GSSAPI_SERVICE_PRINCIPAL,
                           principal.data(),
                           principal.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const uint64_t bufferSize = 1;
    REQUIRE(
        zmq_setsockopt(socket.handle(), ZMQ_VMCI_BUFFER_MIN_SIZE, &bufferSize, sizeof(bufferSize))
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(
        zmq_setsockopt(socket.handle(), ZMQ_VMCI_BUFFER_MAX_SIZE, &bufferSize, sizeof(bufferSize))
        == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the names of cppzmq exist for them, but a set would throw, so only their types are checked
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_server),
                         const zmq::sockopt::gssapi_server_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_plaintext),
                         const zmq::sockopt::gssapi_plaintext_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_principal),
                         const zmq::sockopt::gssapi_principal_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_principal_nametype),
                         const zmq::sockopt::gssapi_principal_nametype_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_service_principal),
                         const zmq::sockopt::gssapi_service_principal_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::gssapi_service_principal_nametype),
                         const zmq::sockopt::gssapi_service_principal_nametype_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::vmci_buffer_size),
                         const zmq::sockopt::vmci_buffer_size_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::vmci_buffer_min_size),
                         const zmq::sockopt::vmci_buffer_min_size_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::vmci_buffer_max_size),
                         const zmq::sockopt::vmci_buffer_max_size_t>::value);
    REQUIRE(std::is_same<decltype(zmq::sockopt::vmci_connect_timeout),
                         const zmq::sockopt::vmci_connect_timeout_t>::value);
}

TEST_CASE_METHOD(TestApiOptions,
                 "Deprecated names are the numbers of their successors",
                 "[ApiOptions][testDeprecatedNames]")
{
    // the old names that libzmq keeps for programs of older versions
    REQUIRE(ZMQ_CONNECT_RID == ZMQ_CONNECT_ROUTING_ID);
    REQUIRE(ZMQ_DELAY_ATTACH_ON_CONNECT == ZMQ_IMMEDIATE);
    REQUIRE(ZMQ_FAIL_UNROUTABLE == ZMQ_ROUTER_MANDATORY);
    REQUIRE(ZMQ_ROUTER_BEHAVIOR == ZMQ_ROUTER_MANDATORY);
    REQUIRE(ZMQ_NOBLOCK == ZMQ_DONTWAIT);

    // a set of these two deprecated options still succeeds on a socket
    zmq::socket_t socket = openSocket(zmq::socket_type::dealer);
    const std::string filter(Settings::LOOPBACK_ADDRESS);
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_TCP_ACCEPT_FILTER, filter.data(), filter.size())
            == 0);
    const int ipv4Only = 1;
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_IPV4ONLY, &ipv4Only, sizeof(ipv4Only)) == 0);

    // the filters of peer credentials exist where the platform table has ipc (Linux), MinGW refuses them
    const std::vector<IntegerOption> filters = {{"ZMQ_IPC_FILTER_UID", ZMQ_IPC_FILTER_UID, 1},
                                                {"ZMQ_IPC_FILTER_GID", ZMQ_IPC_FILTER_GID, 1},
                                                {"ZMQ_IPC_FILTER_PID", ZMQ_IPC_FILTER_PID, 1}};
    std::for_each(filters.cbegin(), filters.cend(), [&socket](const IntegerOption &option) {
        CAPTURE(option.name);
        const bool accepted = setIntegerOption(socket, option.option, option.value);
        REQUIRE(accepted == static_cast<bool>(NETCOM_TEST_EXPECTED_IPC));
        REQUIRE((accepted || zmq_errno() == EINVAL));
    });
}
