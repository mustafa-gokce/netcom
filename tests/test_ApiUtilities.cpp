#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiUtilities
{
public:
    /*
     * ZeroMQ utility API test fixture.
     */
    TestApiUtilities() = default;
    ~TestApiUtilities() = default;

    /*
     * Get whether the libzmq of this build has a capability.
     */
    [[nodiscard]] static bool getCapability(const std::string &capability)
    {
        // expose whether the capability is built in
        return zmq_has(capability.c_str()) == 1;
    }

    /*
     * Get the text that a ZeroMQ error number has.
     */
    [[nodiscard]] static std::string getErrorText(const int errorNumber)
    {
        // expose the text of the error number
        return std::string(zmq_strerror(errorNumber));
    }

    /*
     * Count one run of a thread helper in the counter that the argument points to.
     */
    static void runCounterThread(void *argument)
    {
        // skip without a counter
        if (argument == nullptr) {
            return;
        }

        // count one run of the thread
        static_cast<std::atomic<int> *>(argument)->fetch_add(1);
    }

    // delete copy and move operators
    TestApiUtilities(const TestApiUtilities &other) = delete;
    TestApiUtilities &operator=(const TestApiUtilities &other) = delete;
    TestApiUtilities(TestApiUtilities &&other) noexcept = delete;
    TestApiUtilities &operator=(TestApiUtilities &&other) noexcept = delete;

protected:
    static constexpr size_t KeyTextLength = 40;  // Z85 characters of a CURVE key
    static constexpr size_t KeyByteLength = 32;  // bytes of a CURVE key
    static constexpr int ThreadCount = 4;        // threads that share one counter
    static constexpr int ThreadStepCount = 1000; // increments of each thread
};

TEST_CASE_METHOD(TestApiUtilities,
                 "Library version is 4.3.5 in the header, the C call and cppzmq",
                 "[ApiUtilities][testVersion]")
{
    // read the version of the linked library with the C call
    int major = 0;
    int minor = 0;
    int patch = 0;
    zmq_version(&major, &minor, &patch);
    REQUIRE(major == ZMQ_VERSION_MAJOR);
    REQUIRE(minor == ZMQ_VERSION_MINOR);
    REQUIRE(patch == ZMQ_VERSION_PATCH);
    REQUIRE(major == 4);
    REQUIRE(minor == 3);
    REQUIRE(patch == 5);

    // check the version macros of the header
    REQUIRE(ZMQ_VERSION == ZMQ_MAKE_VERSION(4, 3, 5));
    REQUIRE(ZMQ_MAKE_VERSION(1, 2, 3) == 10203);

    // read the same version with cppzmq
    const std::tuple<int, int, int> versionTuple = zmq::version();
    REQUIRE(std::get<0>(versionTuple) == major);
    REQUIRE(std::get<1>(versionTuple) == minor);
    REQUIRE(std::get<2>(versionTuple) == patch);

    // check the version macros of cppzmq
    REQUIRE(CPPZMQ_VERSION_MAJOR == 4);
    REQUIRE(CPPZMQ_VERSION_MINOR == 11);
    REQUIRE(CPPZMQ_VERSION_PATCH == 0);
    REQUIRE(CPPZMQ_VERSION
            == ZMQ_MAKE_VERSION(CPPZMQ_VERSION_MAJOR, CPPZMQ_VERSION_MINOR, CPPZMQ_VERSION_PATCH));
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Capability probe answers for the features of this build",
                 "[ApiUtilities][testHas]")
{
    // the probe exists in this library
    REQUIRE(ZMQ_HAS_CAPABILITIES == 1);

    // check the capabilities that every netcom build has or lacks
    REQUIRE(getCapability("curve"));
    REQUIRE(getCapability("ipc") == static_cast<bool>(NETCOM_TEST_EXPECTED_IPC));
    REQUIRE(getCapability("draft") == static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT));
    REQUIRE_FALSE(getCapability("gssapi"));
    REQUIRE_FALSE(getCapability("pgm"));
    REQUIRE_FALSE(getCapability("norm"));

    // an unknown capability and the empty name are not there (zero, not -1)
    REQUIRE(zmq_has("no-such-capability") == 0);
    REQUIRE(zmq_has("") == 0);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "A failed call leaves its error number for zmq_errno and a text for zmq_strerror",
                 "[ApiUtilities][testErrno]")
{
    // a call with an unknown context option fails with -1
    static constexpr int unknownOption = -1;
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    REQUIRE(zmq_ctx_set(context, unknownOption, 1) == -1);

    // the error number names the invalid argument
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(getErrorText(EINVAL).empty());
    REQUIRE(getErrorText(EINVAL) == std::string(std::strerror(EINVAL)));
    REQUIRE(zmq_ctx_term(context) == 0);

    // a socket call on a null handle fails with ENOTSOCK
    REQUIRE(zmq_close(nullptr) == -1);
    REQUIRE(zmq_errno() == ENOTSOCK);

    // the cppzmq error reads the error number of the library
    const zmq::error_t error;
    REQUIRE(error.num() == ENOTSOCK);
    REQUIRE(std::string(error.what()) == getErrorText(ENOTSOCK));
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Every ZeroMQ error number has its own text",
                 "[ApiUtilities][testErrorNumbers]")
{
    // collect the error numbers that zmq.h defines beside the ones of the system
    const std::vector<int> errorNumbers = {EFSM,         ENOCOMPATPROTO,  ETERM,        EMTHREAD,
                                           ENOTSUP,      EPROTONOSUPPORT, ENOBUFS,      ENETDOWN,
                                           EADDRINUSE,   EADDRNOTAVAIL,   ECONNREFUSED, EINPROGRESS,
                                           ENOTSOCK,     EMSGSIZE,        EAFNOSUPPORT, ENETUNREACH,
                                           ECONNABORTED, ECONNRESET,      ENOTCONN,     ETIMEDOUT,
                                           EHOSTUNREACH, ENETRESET};

    // each error number has a text
    const bool allHaveText = std::all_of(errorNumbers.cbegin(),
                                         errorNumbers.cend(),
                                         [](const int errorNumber) {
                                             return !getErrorText(errorNumber).empty();
                                         });
    REQUIRE(allHaveText);

    // the numbers of ZeroMQ itself lie above the base and differ from each other
    REQUIRE(EFSM > ZMQ_HAUSNUMERO);
    REQUIRE(ENOCOMPATPROTO > EFSM);
    REQUIRE(ETERM > ENOCOMPATPROTO);
    REQUIRE(EMTHREAD > ETERM);

    // the texts of ZeroMQ explain the state machine and the termination
    REQUIRE(getErrorText(EFSM) == "Operation cannot be accomplished in current state");
    REQUIRE(getErrorText(ETERM) == "Context was terminated");
    REQUIRE(getErrorText(EMTHREAD) == "No thread available");
    REQUIRE(getErrorText(ENOCOMPATPROTO) == "The protocol is not compatible with the socket type");
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Z85 text decodes to the bytes it was encoded from",
                 "[ApiUtilities][testZ85]")
{
    // the example of the Z85 specification (8 bytes make 10 characters)
    const std::vector<uint8_t> specificationBytes = {0x86, 0x4F, 0xD2, 0x6F, 0xB5, 0x59, 0xF7, 0x5B};
    const std::string specificationText = "HelloWorld";

    // encode the bytes (room for the characters and the terminating zero)
    std::vector<char> z85Text(specificationText.size() + 1, '\0');
    char *z85TextResult = zmq_z85_encode(z85Text.data(),
                                         specificationBytes.data(),
                                         specificationBytes.size());
    REQUIRE(z85TextResult == z85Text.data());
    REQUIRE(std::string(z85Text.data()) == specificationText);

    // decode the text again
    std::vector<uint8_t> z85Bytes(specificationBytes.size(), 0);
    uint8_t *z85BytesResult = zmq_z85_decode(z85Bytes.data(), specificationText.c_str());
    REQUIRE(z85BytesResult == z85Bytes.data());
    REQUIRE(z85Bytes == specificationBytes);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Z85 refuses sizes that are no multiple of the block size",
                 "[ApiUtilities][testZ85Errors]")
{
    // five bytes are no multiple of four
    const std::vector<uint8_t> shortBytes = {1, 2, 3, 4, 5};
    std::vector<char> z85Text(shortBytes.size() * 2, '\0');
    REQUIRE(zmq_z85_encode(z85Text.data(), shortBytes.data(), shortBytes.size()) == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // eleven characters are no multiple of five
    std::vector<uint8_t> z85Bytes(16, 0);
    REQUIRE(zmq_z85_decode(z85Bytes.data(), "HelloWorld!") == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // a character outside the alphabet is refused as well (the space)
    REQUIRE(zmq_z85_decode(z85Bytes.data(), "Hello World") == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // the empty text is refused too (a block has five characters)
    REQUIRE(zmq_z85_decode(z85Bytes.data(), "") == nullptr);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(
    TestApiUtilities,
    "CURVE key pair has keys of 40 characters and the public key derives from the secret key",
    "[ApiUtilities][testCurveKeys]")
{
    // generate a key pair (the keys are text with a terminating zero)
    std::array<char, KeyTextLength + 1> publicKey = {};
    std::array<char, KeyTextLength + 1> secretKey = {};
    REQUIRE(zmq_curve_keypair(publicKey.data(), secretKey.data()) == 0);
    REQUIRE(std::string(publicKey.data()).size() == KeyTextLength);
    REQUIRE(std::string(secretKey.data()).size() == KeyTextLength);
    REQUIRE_FALSE(publicKey == secretKey);

    // two pairs differ
    std::array<char, KeyTextLength + 1> otherPublicKey = {};
    std::array<char, KeyTextLength + 1> otherSecretKey = {};
    REQUIRE(zmq_curve_keypair(otherPublicKey.data(), otherSecretKey.data()) == 0);
    REQUIRE_FALSE(publicKey == otherPublicKey);
    REQUIRE_FALSE(secretKey == otherSecretKey);

    // derive the public key from the secret key
    std::array<char, KeyTextLength + 1> derivedPublicKey = {};
    REQUIRE(zmq_curve_public(derivedPublicKey.data(), secretKey.data()) == 0);
    REQUIRE(derivedPublicKey == publicKey);

    // the keys decode to 32 bytes each
    std::array<uint8_t, KeyByteLength> publicBytes = {};
    REQUIRE(zmq_z85_decode(publicBytes.data(), publicKey.data()) == publicBytes.data());
    std::array<char, KeyTextLength + 1> roundTripPublicKey = {};
    REQUIRE(zmq_z85_encode(roundTripPublicKey.data(), publicBytes.data(), publicBytes.size())
            == roundTripPublicKey.data());
    REQUIRE(roundTripPublicKey == publicKey);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "CURVE public key derivation refuses a secret key that is no Z85 key",
                 "[ApiUtilities][testCurvePublicErrors]")
{
    // a secret key text whose length is no multiple of five fails with -1
    std::array<char, KeyTextLength + 1> derivedPublicKey = {};
    const std::string invalidLengthKey = "this key is not a valid Z85 key of 40 chars";
    REQUIRE(zmq_curve_public(derivedPublicKey.data(), invalidLengthKey.c_str()) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a secret key text of 40 characters outside the alphabet fails as well (spaces)
    const std::string invalidAlphabetKey(KeyTextLength, ' ');
    REQUIRE(zmq_curve_public(derivedPublicKey.data(), invalidAlphabetKey.c_str()) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(
    TestApiUtilities,
    "Atomic counter increment returns the old value and decrement tells whether zero is left",
    "[ApiUtilities][testAtomicCounter]")
{
    // a new counter starts at zero
    void *counter = zmq_atomic_counter_new();
    REQUIRE_FALSE(counter == nullptr);
    REQUIRE(zmq_atomic_counter_value(counter) == 0);

    // increment returns the old value
    REQUIRE(zmq_atomic_counter_inc(counter) == 0);
    REQUIRE(zmq_atomic_counter_inc(counter) == 1);
    REQUIRE(zmq_atomic_counter_value(counter) == 2);

    // decrement returns 1 while the new value is not zero and 0 when it reaches zero
    REQUIRE(zmq_atomic_counter_dec(counter) == 1);
    REQUIRE(zmq_atomic_counter_dec(counter) == 0);
    REQUIRE(zmq_atomic_counter_value(counter) == 0);

    // the counter goes below zero as well
    REQUIRE(zmq_atomic_counter_dec(counter) == 1);
    REQUIRE(zmq_atomic_counter_value(counter) == -1);

    // set replaces the value
    zmq_atomic_counter_set(counter, 42);
    REQUIRE(zmq_atomic_counter_value(counter) == 42);

    // destroy frees the counter and clears the pointer
    zmq_atomic_counter_destroy(&counter);
    REQUIRE(counter == nullptr);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Atomic counter counts the steps of several threads without a loss",
                 "[ApiUtilities][testAtomicCounterThreads]")
{
    // create the counter
    void *counter = zmq_atomic_counter_new();
    REQUIRE_FALSE(counter == nullptr);

    // increment from several threads
    std::vector<std::thread> threads;
    for (int threadIndex = 0; threadIndex < ThreadCount; ++threadIndex) {
        threads.emplace_back([counter]() {
            for (int stepIndex = 0; stepIndex < ThreadStepCount; ++stepIndex) {
                zmq_atomic_counter_inc(counter);
            }
        });
    }

    // join the threads before the check
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });
    REQUIRE(zmq_atomic_counter_value(counter) == ThreadCount * ThreadStepCount);

    // release the counter
    zmq_atomic_counter_destroy(&counter);
    REQUIRE(counter == nullptr);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Stopwatch measures the time since its start in microseconds",
                 "[ApiUtilities][testStopwatch]")
{
    // start the stopwatch
    void *stopwatch = zmq_stopwatch_start();
    REQUIRE_FALSE(stopwatch == nullptr);

    // wait until the stopwatch shows one millisecond
    static constexpr uint64_t oneMillisecond = 1000;
    REQUIRE(TestSupport::waitFor(
        [stopwatch]() { return zmq_stopwatch_intermediate(stopwatch) >= oneMillisecond; }));

    // the intermediate value does not stop the watch, so the final value is not smaller
    const uint64_t intermediateTime = zmq_stopwatch_intermediate(stopwatch);
    const uint64_t finalTime = zmq_stopwatch_stop(stopwatch);
    REQUIRE(intermediateTime >= oneMillisecond);
    REQUIRE(finalTime >= intermediateTime);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Sleep of zero seconds returns at once",
                 "[ApiUtilities][testSleep]")
{
    // measure a sleep of zero seconds with the stopwatch (the one second sleep is never used)
    void *stopwatch = zmq_stopwatch_start();
    REQUIRE_FALSE(stopwatch == nullptr);
    zmq_sleep(0);

    // the call took far less than a second
    static constexpr uint64_t oneSecond = 1000 * 1000;
    REQUIRE(zmq_stopwatch_stop(stopwatch) < oneSecond);
}

TEST_CASE_METHOD(TestApiUtilities,
                 "Thread helper runs the function in its own thread and joins it",
                 "[ApiUtilities][testThreadHelpers]")
{
    // start two threads that share one counter
    std::atomic<int> runCount(0);
    zmq_thread_fn *threadFunction = &TestApiUtilities::runCounterThread;
    void *firstThread = zmq_threadstart(threadFunction, &runCount);
    void *secondThread = zmq_threadstart(threadFunction, &runCount);
    REQUIRE_FALSE(firstThread == nullptr);
    REQUIRE_FALSE(secondThread == nullptr);

    // close joins the thread, so both runs are counted afterwards
    zmq_threadclose(firstThread);
    zmq_threadclose(secondThread);
    REQUIRE(runCount.load() == 2);
}
