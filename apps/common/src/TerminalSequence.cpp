#include "../include/TerminalSequence.h"

#include <string>

namespace netcom::TerminalSequence {

namespace {

/*
 * Get the start of every control sequence, the escape character and the bracket.
 */
[[nodiscard]] std::string getSequenceStart()
{
    // expose the control sequence introducer
    static constexpr char escapeCharacter = 0x1B;
    return std::string(1, escapeCharacter) + "[";
}

/*
 * Get the code of a color in the select graphic rendition sequence.
 */
[[nodiscard]] int getColorCode(const ColorType colorType)
{
    switch (colorType) {
    case ColorType::RED: {
        return 31;
    }
    case ColorType::GREEN: {
        return 32;
    }
    case ColorType::YELLOW: {
        return 33;
    }
    case ColorType::BLUE: {
        return 34;
    }
    case ColorType::MAGENTA: {
        return 35;
    }
    case ColorType::CYAN: {
        return 36;
    }
    case ColorType::WHITE: {
        return 37;
    }
    case ColorType::DEFAULT:
    case ColorType::UNKNOWN:
    default: {
        return 39;
    }
    }
}

/*
 * Decode the key that a control sequence after the escape character names.
 * Get false when the sequence is not complete or names no key, the consumed count is the length of the sequence.
 */
[[nodiscard]] bool getControlSequenceKey(const std::string &bytes,
                                         KeyType &keyType,
                                         size_t &consumedCount)
{
    // the sequence is the escape character, an introducer, optional digits and a final letter or tilde
    static constexpr size_t introducerIndex = 1;
    static constexpr size_t minimumSize = 3;
    if (bytes.size() < minimumSize) {
        return false;
    }
    if (bytes[introducerIndex] != '[' && bytes[introducerIndex] != 'O') {
        return false;
    }

    // read up to the final byte, a letter or a tilde
    size_t finalIndex = introducerIndex + 1;
    while (finalIndex < bytes.size() && (bytes[finalIndex] >= '0' && bytes[finalIndex] <= '9')) {
        ++finalIndex;
    }
    if (finalIndex >= bytes.size()) {
        return false;
    }
    consumedCount = finalIndex + 1;

    // name the key of the sequence
    const std::string digits = bytes.substr(introducerIndex + 1, finalIndex - introducerIndex - 1);
    const char finalByte = bytes[finalIndex];
    keyType = KeyType::UNKNOWN;
    if (finalByte == 'A') {
        keyType = KeyType::UP;
    } else if (finalByte == 'B') {
        keyType = KeyType::DOWN;
    } else if (finalByte == 'C') {
        keyType = KeyType::RIGHT;
    } else if (finalByte == 'D') {
        keyType = KeyType::LEFT;
    } else if (finalByte == 'H' || (finalByte == '~' && (digits == "1" || digits == "7"))) {
        keyType = KeyType::HOME;
    } else if (finalByte == 'F' || (finalByte == '~' && (digits == "4" || digits == "8"))) {
        keyType = KeyType::END;
    } else if (finalByte == '~' && digits == "3") {
        keyType = KeyType::DELETE;
    }

    // sequence decoded successfully
    return true;
}

} // namespace

std::string_view fromKeyType(const KeyType keyType)
{
    switch (keyType) {
    case KeyType::CHARACTER: {
        return {"CHARACTER"};
    }
    case KeyType::ENTER: {
        return {"ENTER"};
    }
    case KeyType::ESCAPE: {
        return {"ESCAPE"};
    }
    case KeyType::BACKSPACE: {
        return {"BACKSPACE"};
    }
    case KeyType::TAB: {
        return {"TAB"};
    }
    case KeyType::UP: {
        return {"UP"};
    }
    case KeyType::DOWN: {
        return {"DOWN"};
    }
    case KeyType::RIGHT: {
        return {"RIGHT"};
    }
    case KeyType::LEFT: {
        return {"LEFT"};
    }
    case KeyType::HOME: {
        return {"HOME"};
    }
    case KeyType::END: {
        return {"END"};
    }
    case KeyType::DELETE: {
        return {"DELETE"};
    }
    case KeyType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

KeyType toKeyType(const std::string_view keyType)
{
    if (keyType == std::string_view("CHARACTER")) {
        return KeyType::CHARACTER;
    }
    if (keyType == std::string_view("ENTER")) {
        return KeyType::ENTER;
    }
    if (keyType == std::string_view("ESCAPE")) {
        return KeyType::ESCAPE;
    }
    if (keyType == std::string_view("BACKSPACE")) {
        return KeyType::BACKSPACE;
    }
    if (keyType == std::string_view("TAB")) {
        return KeyType::TAB;
    }
    if (keyType == std::string_view("UP")) {
        return KeyType::UP;
    }
    if (keyType == std::string_view("DOWN")) {
        return KeyType::DOWN;
    }
    if (keyType == std::string_view("RIGHT")) {
        return KeyType::RIGHT;
    }
    if (keyType == std::string_view("LEFT")) {
        return KeyType::LEFT;
    }
    if (keyType == std::string_view("HOME")) {
        return KeyType::HOME;
    }
    if (keyType == std::string_view("END")) {
        return KeyType::END;
    }
    if (keyType == std::string_view("DELETE")) {
        return KeyType::DELETE;
    }
    return KeyType::UNKNOWN;
}

std::string_view fromColorType(const ColorType colorType)
{
    switch (colorType) {
    case ColorType::DEFAULT: {
        return {"DEFAULT"};
    }
    case ColorType::RED: {
        return {"RED"};
    }
    case ColorType::GREEN: {
        return {"GREEN"};
    }
    case ColorType::YELLOW: {
        return {"YELLOW"};
    }
    case ColorType::BLUE: {
        return {"BLUE"};
    }
    case ColorType::MAGENTA: {
        return {"MAGENTA"};
    }
    case ColorType::CYAN: {
        return {"CYAN"};
    }
    case ColorType::WHITE: {
        return {"WHITE"};
    }
    case ColorType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ColorType toColorType(const std::string_view colorType)
{
    if (colorType == std::string_view("DEFAULT")) {
        return ColorType::DEFAULT;
    }
    if (colorType == std::string_view("RED")) {
        return ColorType::RED;
    }
    if (colorType == std::string_view("GREEN")) {
        return ColorType::GREEN;
    }
    if (colorType == std::string_view("YELLOW")) {
        return ColorType::YELLOW;
    }
    if (colorType == std::string_view("BLUE")) {
        return ColorType::BLUE;
    }
    if (colorType == std::string_view("MAGENTA")) {
        return ColorType::MAGENTA;
    }
    if (colorType == std::string_view("CYAN")) {
        return ColorType::CYAN;
    }
    if (colorType == std::string_view("WHITE")) {
        return ColorType::WHITE;
    }
    return ColorType::UNKNOWN;
}

std::string getClearScreenText()
{
    // clear the screen and move to the top left corner
    return getSequenceStart() + "2J" + getSequenceStart() + "H";
}

std::string getEraseLineText()
{
    // erase from the cursor to the end of the line
    return getSequenceStart() + "K";
}

std::string getMoveCursorText(const size_t row, const size_t column)
{
    // a position counts from one
    return getSequenceStart() + std::to_string(row) + ";" + std::to_string(column) + "H";
}

std::string getHideCursorText()
{
    // hide the cursor
    return getSequenceStart() + "?25l";
}

std::string getShowCursorText()
{
    // show the cursor
    return getSequenceStart() + "?25h";
}

std::string getColorText(const ColorType colorType)
{
    // set the foreground color
    return getSequenceStart() + std::to_string(getColorCode(colorType)) + "m";
}

std::string getBoldText()
{
    // set bold text
    return getSequenceStart() + "1m";
}

std::string getResetText()
{
    // reset every attribute
    return getSequenceStart() + "0m";
}

std::string getColoredText(const std::string_view text, const ColorType colorType)
{
    // color the text and reset the color after it
    return getColorText(colorType) + std::string(text) + getResetText();
}

bool getKeyWithBytes(const std::string &bytes,
                     KeyType &keyType,
                     char &character,
                     size_t &consumedCount)
{
    // no bytes hold no key
    consumedCount = 0;
    if (bytes.empty()) {
        return false;
    }

    // an escape byte starts a sequence or is the escape key on its own
    static constexpr char escapeCharacter = 0x1B;
    character = bytes.front();
    if (bytes.front() == escapeCharacter) {
        // a lone escape byte is the escape key
        static constexpr size_t loneEscapeSize = 1;
        if (bytes.size() == loneEscapeSize) {
            keyType = KeyType::ESCAPE;
            consumedCount = loneEscapeSize;
            return true;
        }

        // a sequence names a key, any other byte pair is an escape key followed by that byte
        if (getControlSequenceKey(bytes, keyType, consumedCount)) {
            character = 0;
            return true;
        }
        keyType = KeyType::ESCAPE;
        consumedCount = loneEscapeSize;
        return true;
    }

    // the control characters of the keys
    consumedCount = 1;
    if (bytes.front() == '\r' || bytes.front() == '\n') {
        keyType = KeyType::ENTER;
    } else if (bytes.front() == '\t') {
        keyType = KeyType::TAB;
    } else if (bytes.front() == 0x7F || bytes.front() == 0x08) {
        keyType = KeyType::BACKSPACE;
    } else if (bytes.front() >= ' ' && bytes.front() < 0x7F) {
        keyType = KeyType::CHARACTER;
    } else {
        keyType = KeyType::UNKNOWN;
    }

    // key decoded successfully
    return true;
}

} // namespace netcom::TerminalSequence
