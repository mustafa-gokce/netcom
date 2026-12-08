#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"

using namespace netcom;

class TestContext
{
public:
    /*
     * Context test fixture.
     */
    TestContext()
        : context(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestContext()
    {
        // close context
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestContext(const TestContext &other) = delete;
    TestContext &operator=(const TestContext &other) = delete;
    TestContext(TestContext &&other) noexcept = delete;
    TestContext &operator=(TestContext &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context; // context under test
};

TEST_CASE_METHOD(TestContext,
                 "Default context takes the counts of Settings",
                 "[Context][testDefaults]")
{
    // check the values of the context
    REQUIRE(context->getConfigured());
    REQUIRE_FALSE(context->getShutDown());
    REQUIRE(context->getIoThreadCount() == Settings::IO_THREAD_COUNT);
    REQUIRE(context->getMaximumSocketCount() == Settings::MAXIMUM_SOCKET_COUNT);

    // check that libzmq holds the same values
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == Settings::IO_THREAD_COUNT);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == Settings::MAXIMUM_SOCKET_COUNT);
}

TEST_CASE_METHOD(TestContext,
                 "Context applies the counts of its arguments",
                 "[Context][testArguments]")
{
    // create a context with its own counts
    static constexpr int ioThreadCount = 3;
    static constexpr int maximumSocketCount = 77;
    context.reset(new Context::Context(ioThreadCount, maximumSocketCount));

    // check the values of the context and of libzmq
    REQUIRE(context->getConfigured());
    REQUIRE(context->getIoThreadCount() == ioThreadCount);
    REQUIRE(context->getMaximumSocketCount() == maximumSocketCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == ioThreadCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == maximumSocketCount);
}

TEST_CASE_METHOD(TestContext,
                 "Context with a negative maximum socket count is not configured",
                 "[Context][testNegativeMaximumSockets]")
{
    // create a context whose maximum socket count libzmq refuses
    static constexpr int ioThreadCount = 2;
    context.reset(new Context::Context(ioThreadCount, -1));

    // check that the context reports the failure and keeps the default of libzmq
    REQUIRE_FALSE(context->getConfigured());
    REQUIRE(context->getMaximumSocketCount() == -1);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == ZMQ_MAX_SOCKETS_DFLT);

    // check that the other count was applied all the same
    REQUIRE(context->getIoThreadCount() == ioThreadCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == ioThreadCount);
}

TEST_CASE_METHOD(TestContext,
                 "Shutdown marks the context and twice without harm",
                 "[Context][testShutdown]")
{
    // shut the context down twice
    REQUIRE_FALSE(context->getShutDown());
    context->shutdown();
    REQUIRE(context->getShutDown());
    context->shutdown();
    REQUIRE(context->getShutDown());
}
