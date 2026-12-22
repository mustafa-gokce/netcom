#ifndef NETCOM_TERMINAL_SEQUENCE_H
#define NETCOM_TERMINAL_SEQUENCE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace netcom::TerminalSequence {

/*
 * Key type.
 */
enum class KeyType : uint8_t {
    UNKNOWN = 0,   // unknown key
    CHARACTER = 1, // printable character, the character tells which
    ENTER = 2,     // enter key
    ESCAPE = 3,    // escape key
    BACKSPACE = 4, // backspace key
    TAB = 5,       // tab key
    UP = 6,        // cursor up key
    DOWN = 7,      // cursor down key
    RIGHT = 8,     // cursor right key
    LEFT = 9,      // cursor left key
    HOME = 10,     // home key
    END = 11,      // end key
    DELETE = 12,   // delete key
};

/*
 * Key type to string.
 */
std::string_view fromKeyType(KeyType keyType);

/*
 * String to key type.
 */
KeyType toKeyType(std::string_view keyType);

/*
 * Color type.
 */
enum class ColorType : uint8_t {
    UNKNOWN = 0, // unknown color
    DEFAULT = 1, // color of the terminal
    RED = 2,     // red text
    GREEN = 3,   // green text
    YELLOW = 4,  // yellow text
    BLUE = 5,    // blue text
    MAGENTA = 6, // magenta text
    CYAN = 7,    // cyan text
    WHITE = 8,   // white text
};

/*
 * Color type to string.
 */
std::string_view fromColorType(ColorType colorType);

/*
 * String to color type.
 */
ColorType toColorType(std::string_view colorType);

/*
 * Get the sequence that clears the screen and moves the cursor to its top left corner.
 */
[[nodiscard]] std::string getClearScreenText();

/*
 * Get the sequence that erases the line of the cursor from the cursor to its end.
 */
[[nodiscard]] std::string getEraseLineText();

/*
 * Get the sequence that moves the cursor to a row and a column, both count from one.
 */
[[nodiscard]] std::string getMoveCursorText(size_t row, size_t column);

/*
 * Get the sequence that hides the cursor.
 */
[[nodiscard]] std::string getHideCursorText();

/*
 * Get the sequence that shows the cursor.
 */
[[nodiscard]] std::string getShowCursorText();

/*
 * Get the sequence that sets the text color.
 */
[[nodiscard]] std::string getColorText(ColorType colorType);

/*
 * Get the sequence that sets bold text.
 */
[[nodiscard]] std::string getBoldText();

/*
 * Get the sequence that resets the color and the bold text.
 */
[[nodiscard]] std::string getResetText();

/*
 * Get the text with the color, followed by the reset sequence.
 */
[[nodiscard]] std::string getColoredText(std::string_view text, ColorType colorType);

/*
 * Decode the first key of the bytes that the terminal sent.
 * Get false when the bytes hold no complete key, the consumed count is then zero.
 * A lone escape byte is the escape key, a sequence that starts with it is an arrow, home, end or delete key.
 */
[[nodiscard]] bool getKeyWithBytes(const std::string &bytes,
                                   KeyType &keyType,
                                   char &character,
                                   size_t &consumedCount);

} // namespace netcom::TerminalSequence

#endif // NETCOM_TERMINAL_SEQUENCE_H
