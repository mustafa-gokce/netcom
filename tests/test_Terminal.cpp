#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/Terminal.h"
#include "../apps/common/include/TerminalSequence.h"

using namespace netcom;

class TestTerminal
{
public:
    /*
     * Terminal test fixture.
     */
    TestTerminal()
        : keyType(TerminalSequence::KeyType::UNKNOWN)
        , character('\0')
        , consumedCount(0)
    {}
    ~TestTerminal() = default;

    /*
     * Get the key type of the first key of the bytes.
     */
    [[nodiscard]] TerminalSequence::KeyType getKeyTypeWithBytes(const std::string &bytes)
    {
        // read the key and keep the character and the consumed count
        REQUIRE(TerminalSequence::getKeyWithBytes(bytes,
                                                  this->keyType,
                                                  this->character,
                                                  this->consumedCount));

        // expose the key type
        return this->keyType;
    }

    // delete copy and move operators
    TestTerminal(const TestTerminal &other) = delete;
    TestTerminal &operator=(const TestTerminal &other) = delete;
    TestTerminal(TestTerminal &&other) noexcept = delete;
    TestTerminal &operator=(TestTerminal &&other) noexcept = delete;

protected:
    TerminalSequence::KeyType keyType; // key type of the last decode
    char character;                    // character of the last decode
    size_t consumedCount;              // bytes that the last decode consumed
};

TEST_CASE_METHOD(TestTerminal,
                 "Drawing sequences are the ANSI sequences of their effect",
                 "[Terminal][testSequences]")
{
    // check the sequences of the cursor and the screen
    REQUIRE(TerminalSequence::getClearScreenText() == "\x1B[2J\x1B[H");
    REQUIRE(TerminalSequence::getEraseLineText() == "\x1B[K");
    REQUIRE(TerminalSequence::getMoveCursorText(3, 12) == "\x1B[3;12H");
    REQUIRE(TerminalSequence::getHideCursorText() == "\x1B[?25l");
    REQUIRE(TerminalSequence::getShowCursorText() == "\x1B[?25h");

    // check the sequences of the text attributes
    REQUIRE(TerminalSequence::getBoldText() == "\x1B[1m");
    REQUIRE(TerminalSequence::getResetText() == "\x1B[0m");
    REQUIRE(TerminalSequence::getColorText(TerminalSequence::ColorType::RED) == "\x1B[31m");
    REQUIRE(TerminalSequence::getColorText(TerminalSequence::ColorType::WHITE) == "\x1B[37m");
    REQUIRE(TerminalSequence::getColorText(TerminalSequence::ColorType::DEFAULT) == "\x1B[39m");
    REQUIRE(TerminalSequence::getColoredText("ok", TerminalSequence::ColorType::GREEN)
            == "\x1B[32mok\x1B[0m");
}

TEST_CASE_METHOD(TestTerminal, "Every color has its own sequence", "[Terminal][testColors]")
{
    // collect the sequences of the colors
    static const std::vector<TerminalSequence::ColorType> colorTypes
        = {TerminalSequence::ColorType::RED,
           TerminalSequence::ColorType::GREEN,
           TerminalSequence::ColorType::YELLOW,
           TerminalSequence::ColorType::BLUE,
           TerminalSequence::ColorType::MAGENTA,
           TerminalSequence::ColorType::CYAN,
           TerminalSequence::ColorType::WHITE};
    std::vector<std::string> sequences;
    std::for_each(colorTypes.cbegin(),
                  colorTypes.cend(),
                  [&sequences](const TerminalSequence::ColorType colorType) {
                      // keep the sequence
                      sequences.push_back(TerminalSequence::getColorText(colorType));
                  });

    // no two colors share a sequence
    std::sort(sequences.begin(), sequences.end());
    REQUIRE(std::adjacent_find(sequences.cbegin(), sequences.cend()) == sequences.cend());
}

TEST_CASE_METHOD(TestTerminal,
                 "Printable characters and control characters are keys",
                 "[Terminal][testKeys]")
{
    // a printable character
    REQUIRE(getKeyTypeWithBytes("q") == TerminalSequence::KeyType::CHARACTER);
    REQUIRE(character == 'q');
    REQUIRE(consumedCount == static_cast<size_t>(1));

    // the control characters
    REQUIRE(getKeyTypeWithBytes("\r") == TerminalSequence::KeyType::ENTER);
    REQUIRE(getKeyTypeWithBytes("\n") == TerminalSequence::KeyType::ENTER);
    REQUIRE(getKeyTypeWithBytes("\t") == TerminalSequence::KeyType::TAB);
    REQUIRE(getKeyTypeWithBytes("\x7F") == TerminalSequence::KeyType::BACKSPACE);
    REQUIRE(getKeyTypeWithBytes("\x08") == TerminalSequence::KeyType::BACKSPACE);
    REQUIRE(getKeyTypeWithBytes("\x01") == TerminalSequence::KeyType::UNKNOWN);

    // only the first key of several bytes is consumed
    REQUIRE(getKeyTypeWithBytes("ab") == TerminalSequence::KeyType::CHARACTER);
    REQUIRE(character == 'a');
    REQUIRE(consumedCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestTerminal,
                 "Escape sequences name the cursor keys",
                 "[Terminal][testEscapeSequences]")
{
    // a lone escape byte is the escape key
    REQUIRE(getKeyTypeWithBytes("\x1B") == TerminalSequence::KeyType::ESCAPE);
    REQUIRE(consumedCount == static_cast<size_t>(1));

    // the arrows in both introducer forms
    REQUIRE(getKeyTypeWithBytes("\x1B[A") == TerminalSequence::KeyType::UP);
    REQUIRE(getKeyTypeWithBytes("\x1B[B") == TerminalSequence::KeyType::DOWN);
    REQUIRE(getKeyTypeWithBytes("\x1B[C") == TerminalSequence::KeyType::RIGHT);
    REQUIRE(getKeyTypeWithBytes("\x1B[D") == TerminalSequence::KeyType::LEFT);
    REQUIRE(getKeyTypeWithBytes("\x1BOA") == TerminalSequence::KeyType::UP);
    REQUIRE(consumedCount == static_cast<size_t>(3));

    // home, end and delete
    REQUIRE(getKeyTypeWithBytes("\x1B[H") == TerminalSequence::KeyType::HOME);
    REQUIRE(getKeyTypeWithBytes("\x1B[F") == TerminalSequence::KeyType::END);
    REQUIRE(getKeyTypeWithBytes("\x1B[1~") == TerminalSequence::KeyType::HOME);
    REQUIRE(getKeyTypeWithBytes("\x1B[4~") == TerminalSequence::KeyType::END);
    REQUIRE(getKeyTypeWithBytes("\x1B[3~") == TerminalSequence::KeyType::DELETE);
    REQUIRE(consumedCount == static_cast<size_t>(4));

    // a sequence with a number that names no key is consumed as an unknown key
    REQUIRE(getKeyTypeWithBytes("\x1B[5~") == TerminalSequence::KeyType::UNKNOWN);
    REQUIRE(consumedCount == static_cast<size_t>(4));

    // bytes after the sequence stay
    REQUIRE(getKeyTypeWithBytes("\x1B[Aq") == TerminalSequence::KeyType::UP);
    REQUIRE(consumedCount == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestTerminal,
                 "Escape followed by another byte is the escape key",
                 "[Terminal][testEscapeByte]")
{
    // an escape that starts no sequence is the escape key and leaves the next byte
    REQUIRE(getKeyTypeWithBytes("\x1Bq") == TerminalSequence::KeyType::ESCAPE);
    REQUIRE(consumedCount == static_cast<size_t>(1));

    // an unfinished sequence is the escape key too
    REQUIRE(getKeyTypeWithBytes("\x1B[") == TerminalSequence::KeyType::ESCAPE);
    REQUIRE(consumedCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestTerminal, "No bytes hold no key", "[Terminal][testNoBytes]")
{
    // decode empty bytes
    REQUIRE_FALSE(
        TerminalSequence::getKeyWithBytes(std::string(), keyType, character, consumedCount));
    REQUIRE(consumedCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestTerminal, "Key and color converters round trip", "[Terminal][testConverters]")
{
    // convert every key
    static const std::vector<TerminalSequence::KeyType> keyTypes
        = {TerminalSequence::KeyType::CHARACTER,
           TerminalSequence::KeyType::ENTER,
           TerminalSequence::KeyType::ESCAPE,
           TerminalSequence::KeyType::BACKSPACE,
           TerminalSequence::KeyType::TAB,
           TerminalSequence::KeyType::UP,
           TerminalSequence::KeyType::DOWN,
           TerminalSequence::KeyType::RIGHT,
           TerminalSequence::KeyType::LEFT,
           TerminalSequence::KeyType::HOME,
           TerminalSequence::KeyType::END,
           TerminalSequence::KeyType::DELETE};
    std::for_each(keyTypes.cbegin(), keyTypes.cend(), [](const TerminalSequence::KeyType keyType) {
        // the text names the key
        REQUIRE(TerminalSequence::toKeyType(TerminalSequence::fromKeyType(keyType)) == keyType);
    });
    REQUIRE(TerminalSequence::toKeyType("bogus") == TerminalSequence::KeyType::UNKNOWN);

    // convert every color
    static const std::vector<TerminalSequence::ColorType> colorTypes
        = {TerminalSequence::ColorType::DEFAULT,
           TerminalSequence::ColorType::RED,
           TerminalSequence::ColorType::GREEN,
           TerminalSequence::ColorType::YELLOW,
           TerminalSequence::ColorType::BLUE,
           TerminalSequence::ColorType::MAGENTA,
           TerminalSequence::ColorType::CYAN,
           TerminalSequence::ColorType::WHITE};
    std::for_each(colorTypes.cbegin(),
                  colorTypes.cend(),
                  [](const TerminalSequence::ColorType colorType) {
                      // the text names the color
                      REQUIRE(
                          TerminalSequence::toColorType(TerminalSequence::fromColorType(colorType))
                          == colorType);
                  });
    REQUIRE(TerminalSequence::toColorType("bogus") == TerminalSequence::ColorType::UNKNOWN);
}

TEST_CASE_METHOD(TestTerminal,
                 "Terminal that is not open reads no key and keeps its size default",
                 "[Terminal][testNotOpen]")
{
    // a new terminal is closed and has no key
    Terminal::Terminal terminal;
    REQUIRE_FALSE(terminal.getOpened());
    REQUIRE_FALSE(terminal.readKey(keyType, character));

    // closing a closed terminal does nothing
    terminal.close();
    REQUIRE_FALSE(terminal.getOpened());

    // a closed terminal takes no drawing and has the classic size
    REQUIRE_FALSE(terminal.write("text"));
    size_t rowCount = 0;
    size_t columnCount = 0;
    REQUIRE_FALSE(terminal.getSize(rowCount, columnCount));
    REQUIRE(rowCount == static_cast<size_t>(24));
    REQUIRE(columnCount == static_cast<size_t>(80));
}
