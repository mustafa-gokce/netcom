#ifndef NETCOM_TERMINAL_H
#define NETCOM_TERMINAL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../include/TerminalSequence.h"

namespace netcom::Terminal {

class Terminal final
{
public:
    /*
     * Terminal of a program with raw keys and ANSI drawing, a class of the repository with a source file per platform.
     * It reads keys without echo and without waiting, a Windows console is switched to the virtual terminal mode and UTF-8.
     * Read the keys from the maintain() of the owner of the sockets, never as an item of a poll: Windows polls sockets only.
     */
    Terminal();
    ~Terminal();

    // delete copy constructor and copy assignment operator
    Terminal(const Terminal &) = delete;
    Terminal &operator=(const Terminal &) = delete;

    // delete move constructor and move assignment operator
    Terminal(Terminal &&) = delete;
    Terminal &operator=(Terminal &&) = delete;

public:
    /*
     * Switch the terminal to raw keys without echo and to the ANSI mode, a Windows console also to the UTF-8 output.
     * Get false with a warning when the standard input or the standard output is no terminal.
     */
    [[nodiscard]] bool open();

    /*
     * Read the next key without waiting.
     * Get false when no key is waiting or the terminal is not open.
     */
    [[nodiscard]] bool readKey(TerminalSequence::KeyType &keyType, char &character);

    /*
     * Write text to the open terminal at once.
     * Get false when the terminal is not open or the text could not be written.
     */
    [[nodiscard]] bool write(std::string_view text) const;

    /*
     * Give the terminal back its modes, the code page of a Windows console included, and show the cursor.
     */
    void close();

public:
    /*
     * Get whether the terminal is open.
     */
    [[nodiscard]] bool getOpened() const;

    /*
     * Get the size of the open terminal in rows and columns.
     * Get false when the terminal is not open or its size is not known, the size is then 24 rows and 80 columns.
     */
    [[nodiscard]] bool getSize(size_t &rowCount, size_t &columnCount) const;

private:
    /*
     * Read the bytes that wait on the standard input without waiting and append them to the pending bytes.
     */
    void receiveBytes();

private:
    bool opened;                     // terminal is switched to raw keys
    std::vector<uint8_t> savedModes; // modes before the switch, laid out by the platform source
    std::string pendingBytes;        // received bytes that are not a decoded key yet
};

} // namespace netcom::Terminal

#endif // NETCOM_TERMINAL_H
