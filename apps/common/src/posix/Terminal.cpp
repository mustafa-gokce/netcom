#include "../../include/Terminal.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <system_error>

#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "../../../../core/include/Utils.h"
#include "../../include/TerminalSequence.h"

namespace netcom::Terminal {

namespace {

/*
 * Get the rows and columns of the terminal that a Linux terminal reports.
 */
[[nodiscard]] bool getWindowSize(size_t &rowCount, size_t &columnCount)
{
    // ask the standard output for its size
    struct winsize windowSize = {};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &windowSize) != 0 || windowSize.ws_row == 0
        || windowSize.ws_col == 0) {
        return false;
    }

    // expose the size
    rowCount = windowSize.ws_row;
    columnCount = windowSize.ws_col;

    // size read successfully
    return true;
}

} // namespace

Terminal::Terminal()
    : opened(false)
    , savedModes()
    , pendingBytes()
{}

Terminal::~Terminal()
{
    // give the terminal back its modes
    this->close();
}

bool Terminal::open()
{
    // a terminal is opened once
    if (this->opened) {
        return true;
    }

    // keys come from a terminal and the drawing goes to one
    if (isatty(STDIN_FILENO) == 0 || isatty(STDOUT_FILENO) == 0) {
        Utils::logWarning(
            "The standard input and output are no terminal, raw keys are not available");
        return false;
    }

    // keep the modes to give them back
    struct termios currentModes = {};
    if (tcgetattr(STDIN_FILENO, &currentModes) != 0) {
        const std::string warningMessage = "The modes of the terminal can not be read: "
                                           + std::generic_category().message(errno);
        Utils::logWarning(warningMessage);
        return false;
    }
    const uint8_t *modeBytes = reinterpret_cast<const uint8_t *>(&currentModes);
    this->savedModes.assign(modeBytes, modeBytes + sizeof(currentModes));

    // read single keys without echo and without waiting, the interrupt key still stops the program
    struct termios changedModes = currentModes;
    changedModes.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
    changedModes.c_cc[VMIN] = 0;
    changedModes.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &changedModes) != 0) {
        const std::string warningMessage = "The modes of the terminal can not be set: "
                                           + std::generic_category().message(errno);
        Utils::logWarning(warningMessage);
        this->savedModes.clear();
        return false;
    }

    // terminal opened successfully
    this->opened = true;
    return true;
}

bool Terminal::readKey(TerminalSequence::KeyType &keyType, char &character)
{
    // a closed terminal has no keys
    if (!this->opened) {
        return false;
    }

    // take what the terminal sent
    this->receiveBytes();

    // decode the first key of the bytes
    size_t consumedCount = 0;
    if (!TerminalSequence::getKeyWithBytes(this->pendingBytes, keyType, character, consumedCount)) {
        return false;
    }
    this->pendingBytes.erase(0, consumedCount);

    // key read successfully
    return true;
}

bool Terminal::write(const std::string_view text) const
{
    // only an open terminal takes the drawing
    if (!this->opened) {
        return false;
    }

    // write until the text is out
    size_t writtenSize = 0;
    while (writtenSize < text.size()) {
        const ssize_t resultSize = ::write(STDOUT_FILENO,
                                           text.data() + writtenSize,
                                           text.size() - writtenSize);
        if (resultSize < 0 && errno == EINTR) {
            continue;
        }
        if (resultSize <= 0) {
            return false;
        }
        writtenSize += static_cast<size_t>(resultSize);
    }

    // text written successfully
    return true;
}

void Terminal::close()
{
    // a closed terminal has nothing to give back
    if (!this->opened) {
        return;
    }

    // show the cursor again and restore the modes
    [[maybe_unused]] const bool shown = this->write(TerminalSequence::getShowCursorText());
    struct termios savedTerminalModes = {};
    std::memcpy(&savedTerminalModes, this->savedModes.data(), sizeof(savedTerminalModes));
    [[maybe_unused]] const int restored = tcsetattr(STDIN_FILENO, TCSANOW, &savedTerminalModes);
    this->savedModes.clear();
    this->pendingBytes.clear();
    this->opened = false;
}

bool Terminal::getOpened() const
{
    // expose the flag
    return this->opened;
}

bool Terminal::getSize(size_t &rowCount, size_t &columnCount) const
{
    // the size of the window of an open terminal when the system knows it
    if (this->opened && getWindowSize(rowCount, columnCount)) {
        return true;
    }

    // the classic size otherwise
    static constexpr size_t defaultRowCount = 24;
    static constexpr size_t defaultColumnCount = 80;
    rowCount = defaultRowCount;
    columnCount = defaultColumnCount;
    return false;
}

void Terminal::receiveBytes()
{
    // read what is waiting, the terminal returns zero bytes when nothing waits
    static constexpr size_t readSize = 64;
    std::string buffer(readSize, '\0');
    const ssize_t resultSize = ::read(STDIN_FILENO, &buffer[0], buffer.size());
    if (resultSize <= 0) {
        return;
    }

    // keep the bytes
    this->pendingBytes.append(buffer, 0, static_cast<size_t>(resultSize));
}

} // namespace netcom::Terminal
