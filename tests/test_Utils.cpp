#include <algorithm>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Utils.h"

using namespace netcom;

class TestUtils
{
public:
    /*
     * Utils test fixture.
     */
    TestUtils()
        : outputBuffer(std::cout.rdbuf())
        , errorBuffer(std::cerr.rdbuf())
    {
        // capture the standard output and the standard error
        std::cout.rdbuf(this->output.rdbuf());
        std::cerr.rdbuf(this->error.rdbuf());
    }
    ~TestUtils()
    {
        // give the streams back their buffers
        std::cout.rdbuf(this->outputBuffer);
        std::cerr.rdbuf(this->errorBuffer);

        // keep the process running for the next tests
        Utils::setRunning(true);
    }

    /*
     * Split the captured text into its lines.
     */
    [[nodiscard]] static std::vector<std::string> getLines(const std::string &text)
    {
        // read the text line by line
        std::vector<std::string> lines;
        std::istringstream textAsStream(text);
        std::string line;
        while (std::getline(textAsStream, line)) {
            lines.push_back(line);
        }

        // expose the lines
        return lines;
    }

    // delete copy and move operators
    TestUtils(const TestUtils &other) = delete;
    TestUtils &operator=(const TestUtils &other) = delete;
    TestUtils(TestUtils &&other) noexcept = delete;
    TestUtils &operator=(TestUtils &&other) noexcept = delete;

protected:
    std::ostringstream output;    // captured standard output
    std::ostringstream error;     // captured standard error
    std::streambuf *outputBuffer; // buffer of the standard output
    std::streambuf *errorBuffer;  // buffer of the standard error
};

TEST_CASE_METHOD(TestUtils, "Result line goes to the standard output", "[Utils][printLine]")
{
    // print a result line
    Utils::printLine("examples passed: 3");

    // check the standard output and the standard error
    REQUIRE(output.str() == "examples passed: 3\n");
    REQUIRE(error.str().empty());
}

TEST_CASE_METHOD(TestUtils,
                 "Error line goes to the standard error as it is",
                 "[Utils][printErrorLine]")
{
    // print the first line of a usage text
    Utils::printErrorLine("usage: netcom_cli [options] COMMAND");

    // check the standard error and the standard output
    REQUIRE(error.str() == "usage: netcom_cli [options] COMMAND\n");
    REQUIRE(output.str().empty());
}

TEST_CASE_METHOD(TestUtils,
                 "Debug message goes to the standard error with a timestamp",
                 "[Utils][logDebug]")
{
    // print a debug message
    Utils::logDebug("Started the server on tcp://127.0.0.1:5555");

    // check the line with its timestamp
    static const std::regex debugLine(
        R"(\[ *[0-9]+\.[0-9]{3}\] Started the server on tcp://127\.0\.0\.1:5555\n)");
    REQUIRE(std::regex_match(error.str(), debugLine));
    REQUIRE(output.str().empty());
}

TEST_CASE_METHOD(TestUtils,
                 "Warning message goes to the standard error with a timestamp and a marker",
                 "[Utils][logWarning]")
{
    // print a warning message
    Utils::logWarning("Request 7 EXHAUSTED");

    // check the line with its timestamp and its marker
    static const std::regex warningLine(R"(\[ *[0-9]+\.[0-9]{3}\] WARNING Request 7 EXHAUSTED\n)");
    REQUIRE(std::regex_match(error.str(), warningLine));
    REQUIRE(output.str().empty());
}

TEST_CASE_METHOD(TestUtils, "Lines of threads stay whole", "[Utils][testOutputLock]")
{
    // print lines from several threads at once
    static constexpr size_t threadCount = 4;
    static constexpr int lineCount = 100;
    std::vector<std::thread> threads;
    for (size_t index = 0; index < threadCount; ++index) {
        threads.emplace_back([]() {
            // print the lines of one thread
            for (int line = 0; line < lineCount; ++line) {
                Utils::logDebug("Thread line " + std::to_string(line));
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // check that every line is whole
    static const std::regex threadLine(R"(\[ *[0-9]+\.[0-9]{3}\] Thread line [0-9]+)");
    const std::vector<std::string> lines = getLines(error.str());
    REQUIRE(lines.size() == threadCount * static_cast<size_t>(lineCount));
    REQUIRE(std::all_of(lines.cbegin(), lines.cend(), [](const std::string &line) {
        return std::regex_match(line, threadLine);
    }));
}

TEST_CASE_METHOD(TestUtils, "Running flag follows the stop requests", "[Utils][setRunning]")
{
    // check the flag of a running process
    REQUIRE(Utils::getRunning());

    // ask the process to stop
    Utils::setRunning(false);
    REQUIRE_FALSE(Utils::getRunning());

    // let the process run again
    Utils::setRunning(true);
    REQUIRE(Utils::getRunning());
}

TEST_CASE_METHOD(TestUtils, "Stop handlers clear the running flag", "[Utils][installStopHandlers]")
{
    // iterate over the stop signals
    static const std::vector<int> stopSignals = {SIGINT, SIGTERM};
    std::for_each(stopSignals.cbegin(), stopSignals.cend(), [](const int stopSignal) {
        // install the handlers and take the installed handler back
        CAPTURE(stopSignal);
        Utils::installStopHandlers();
        REQUIRE(Utils::getRunning());
        void (*stopHandler)(int) = std::signal(stopSignal, SIG_DFL);
        REQUIRE_FALSE(stopHandler == SIG_DFL);
        REQUIRE_FALSE(stopHandler == SIG_ERR);

        // call the handler as the signal would
        stopHandler(stopSignal);
        REQUIRE_FALSE(Utils::getRunning());

        // let the process run again
        Utils::setRunning(true);
    });

    // keep the handlers installed
    Utils::installStopHandlers();
    REQUIRE(error.str().empty());
}

TEST_CASE_METHOD(TestUtils, "Texts parse to 16 bit integers", "[Utils][parseUint16]")
{
    // check the decimal and the hexadecimal numbers
    uint16_t value = 0;
    REQUIRE(Utils::parseUint16("0", value));
    REQUIRE(value == 0);
    REQUIRE(Utils::parseUint16("5555", value));
    REQUIRE(value == 5555);
    REQUIRE(Utils::parseUint16("65535", value));
    REQUIRE(value == std::numeric_limits<uint16_t>::max());
    REQUIRE(Utils::parseUint16("0x1F", value));
    REQUIRE(value == 0x1F);
    REQUIRE(Utils::parseUint16("0xffff", value));
    REQUIRE(value == 0xFFFF);

    // check that rejected texts keep the value
    value = 7;
    static const std::vector<std::string> rejectedTexts
        = {"", "65536", "0x10000", "-1", "+1", " 1", "1 ", "0x", "12a", "0xG", "1.5"};
    std::for_each(rejectedTexts.cbegin(), rejectedTexts.cend(), [&value](const std::string &text) {
        CAPTURE(text);
        REQUIRE_FALSE(Utils::parseUint16(text, value));
        REQUIRE(value == 7);
    });
}

TEST_CASE_METHOD(TestUtils, "Texts parse to 32 bit integers", "[Utils][parseUint32]")
{
    // check the limits of 32 bits
    uint32_t value = 0;
    REQUIRE(Utils::parseUint32("4294967295", value));
    REQUIRE(value == std::numeric_limits<uint32_t>::max());
    REQUIRE(Utils::parseUint32("0xFFFFFFFF", value));
    REQUIRE(value == std::numeric_limits<uint32_t>::max());
    REQUIRE(Utils::parseUint32("0010", value));
    REQUIRE(value == static_cast<uint32_t>(10));

    // check the numbers above 32 bits
    REQUIRE_FALSE(Utils::parseUint32("4294967296", value));
    REQUIRE_FALSE(Utils::parseUint32("0x100000000", value));
    REQUIRE(value == static_cast<uint32_t>(10));
}

TEST_CASE_METHOD(TestUtils, "Texts parse to 64 bit integers", "[Utils][parseUint64]")
{
    // check the limits of 64 bits
    uint64_t value = 0;
    REQUIRE(Utils::parseUint64("18446744073709551615", value));
    REQUIRE(value == std::numeric_limits<uint64_t>::max());
    REQUIRE(Utils::parseUint64("0xFFFFFFFFFFFFFFFF", value));
    REQUIRE(value == std::numeric_limits<uint64_t>::max());
    REQUIRE(Utils::parseUint64("42", value));
    REQUIRE(value == static_cast<uint64_t>(42));

    // check the numbers above 64 bits
    REQUIRE_FALSE(Utils::parseUint64("18446744073709551616", value));
    REQUIRE_FALSE(Utils::parseUint64("0x10000000000000000", value));
    REQUIRE_FALSE(Utils::parseUint64("99999999999999999999999", value));
    REQUIRE(value == static_cast<uint64_t>(42));
}

TEST_CASE_METHOD(TestUtils, "Values show with a fixed number of decimals", "[Utils][getDecimalText]")
{
    // check the decimals
    REQUIRE(Utils::getDecimalText(3.14159, 2) == "3.14");
    REQUIRE(Utils::getDecimalText(12.0, 1) == "12.0");
    REQUIRE(Utils::getDecimalText(-1.26, 1) == "-1.3");
    REQUIRE(Utils::getDecimalText(0.512, 3) == "0.512");
    REQUIRE(Utils::getDecimalText(7.6, 0) == "8");
}

TEST_CASE_METHOD(TestUtils, "Bytes show as hex text", "[Utils][getHexText]")
{
    // check bytes
    const std::vector<uint8_t> bytes = {0x00, 0x0A, 0x7F, 0xFF};
    REQUIRE(Utils::getHexText(bytes.data(), bytes.size()) == "00 0A 7F FF");
    REQUIRE(Utils::getHexText(bytes.data(), 1) == "00");

    // check missing and empty data
    REQUIRE(Utils::getHexText(bytes.data(), 0).empty());
    REQUIRE(Utils::getHexText(nullptr, 4).empty());
}

TEST_CASE_METHOD(TestUtils, "Values show as hex text with a digit count", "[Utils][getHexText]")
{
    // check the digit counts
    REQUIRE(Utils::getHexText(0xABCD, 4) == "ABCD");
    REQUIRE(Utils::getHexText(0xABCD, 2) == "CD");
    REQUIRE(Utils::getHexText(0x1, 8) == "00000001");
    REQUIRE(Utils::getHexText(std::numeric_limits<uint64_t>::max(), 16) == "FFFFFFFFFFFFFFFF");

    // check the digit counts without text
    REQUIRE(Utils::getHexText(0xABCD, 0).empty());
    REQUIRE(Utils::getHexText(0xABCD, 17).empty());
}
