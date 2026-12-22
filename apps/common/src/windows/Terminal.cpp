#include "../../include/Terminal.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include "../../../../core/include/Utils.h"
#include "../../include/TerminalSequence.h"

namespace netcom::Terminal {

namespace {

/*
 * Get the text of the arrow, home, end and delete keys of a console that does not send sequences.
 */
[[nodiscard]] std::string getKeySequence(const WORD virtualKeyCode)
{
    // name the keys that have a sequence
    static constexpr char escapeCharacter = 0x1B;
    const std::string start = std::string(1, escapeCharacter) + "[";
    if (virtualKeyCode == VK_UP) {
        return start + "A";
    }
    if (virtualKeyCode == VK_DOWN) {
        return start + "B";
    }
    if (virtualKeyCode == VK_RIGHT) {
        return start + "C";
    }
    if (virtualKeyCode == VK_LEFT) {
        return start + "D";
    }
    if (virtualKeyCode == VK_HOME) {
        return start + "H";
    }
    if (virtualKeyCode == VK_END) {
        return start + "F";
    }
    if (virtualKeyCode == VK_DELETE) {
        return start + "3~";
    }

    // the other keys send their characters
    return {};
}

/*
 * Get the modes of a console handle and get false when the handle is no console.
 */
[[nodiscard]] bool getModes(HANDLE handle, DWORD &modes)
{
    // ask the console
    return GetConsoleMode(handle, &modes) != 0;
}

/*
 * Get the saved value at a position of the saved modes, the input modes, the output modes and the code page in turn.
 */
[[nodiscard]] DWORD getSavedValue(const std::vector<uint8_t> &savedModes, const size_t position)
{
    // the saved modes hold the values one after another
    DWORD savedValue = 0;
    std::memcpy(&savedValue, savedModes.data() + position * sizeof(DWORD), sizeof(DWORD));
    return savedValue;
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

    // keys come from a console and the drawing goes to one
    HANDLE inputHandle = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE outputHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD inputModes = 0;
    DWORD outputModes = 0;
    if (!getModes(inputHandle, inputModes) || !getModes(outputHandle, outputModes)) {
        Utils::logWarning(
            "The standard input and output are no console, raw keys are not available");
        return false;
    }

    // keep the modes and the code page of the output one after another to give them back
    const std::vector<DWORD> savedValues = {inputModes, outputModes, GetConsoleOutputCP()};
    const uint8_t *savedBytes = reinterpret_cast<const uint8_t *>(savedValues.data());
    this->savedModes.assign(savedBytes, savedBytes + savedValues.size() * sizeof(DWORD));

    // name the modes of Windows 10 that the headers of MinGW 7.3 lack
    static constexpr DWORD virtualTerminalProcessingMode = 0x0004;
    static constexpr DWORD virtualTerminalInputMode = 0x0200;

    // read single keys without echo and without waiting, the interrupt key still stops the program
    const DWORD lineInputModes = static_cast<DWORD>(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
    const DWORD changedInputModes = (inputModes & ~lineInputModes) | virtualTerminalInputMode;
    const DWORD changedOutputModes = outputModes | virtualTerminalProcessingMode;
    if (SetConsoleMode(outputHandle, changedOutputModes) == 0) {
        Utils::logWarning(
            "The console does not know the virtual terminal mode, ANSI drawing is not available");
        this->savedModes.clear();
        return false;
    }

    // a console without the virtual terminal input still sends key events, the keys are named from them
    if (SetConsoleMode(inputHandle, changedInputModes) == 0
        && SetConsoleMode(inputHandle, changedInputModes & ~virtualTerminalInputMode) == 0) {
        [[maybe_unused]] const BOOL restored = SetConsoleMode(outputHandle, outputModes);
        Utils::logWarning("The modes of the console can not be set");
        this->savedModes.clear();
        return false;
    }

    // the drawing is UTF-8 text, the code page of a new console is an OEM page that shows it wrongly
    if (SetConsoleOutputCP(CP_UTF8) == 0) {
        Utils::logWarning(
            "The console does not take the UTF-8 code page, other than ASCII text shows wrongly");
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

    // take what the console sent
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
    HANDLE outputHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    size_t writtenSize = 0;
    while (writtenSize < text.size()) {
        DWORD resultSize = 0;
        if (WriteFile(outputHandle,
                      text.data() + writtenSize,
                      static_cast<DWORD>(text.size() - writtenSize),
                      &resultSize,
                      nullptr)
                == 0
            || resultSize == 0) {
            return false;
        }
        writtenSize += resultSize;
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

    // show the cursor again and restore the modes and the code page
    [[maybe_unused]] const bool shown = this->write(TerminalSequence::getShowCursorText());
    static constexpr size_t inputModesPosition = 0;
    static constexpr size_t outputModesPosition = 1;
    static constexpr size_t codePagePosition = 2;
    [[maybe_unused]] const BOOL inputRestored = SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE),
                                                               getSavedValue(this->savedModes,
                                                                             inputModesPosition));
    [[maybe_unused]] const BOOL outputRestored = SetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE),
                                                                getSavedValue(this->savedModes,
                                                                              outputModesPosition));
    [[maybe_unused]] const BOOL codePageRestored = SetConsoleOutputCP(
        getSavedValue(this->savedModes, codePagePosition));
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
    // the size of the window of an open terminal when the console knows it
    CONSOLE_SCREEN_BUFFER_INFO bufferInfo = {};
    if (this->opened
        && GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &bufferInfo) != 0) {
        rowCount = static_cast<size_t>(bufferInfo.srWindow.Bottom - bufferInfo.srWindow.Top + 1);
        columnCount = static_cast<size_t>(bufferInfo.srWindow.Right - bufferInfo.srWindow.Left + 1);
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
    // count the input events that wait, so the read never blocks
    HANDLE inputHandle = GetStdHandle(STD_INPUT_HANDLE);
    DWORD eventCount = 0;
    if (GetNumberOfConsoleInputEvents(inputHandle, &eventCount) == 0 || eventCount == 0) {
        return;
    }

    // read at most the events that wait
    static constexpr DWORD maximumEventCount = 64;
    std::vector<INPUT_RECORD> records(maximumEventCount);
    DWORD readCount = 0;
    if (ReadConsoleInputA(inputHandle,
                          records.data(),
                          std::min(eventCount, maximumEventCount),
                          &readCount)
        == 0) {
        return;
    }

    // keep the characters of the key presses as often as a held key repeated them
    std::for_each(records.cbegin(),
                  records.cbegin() + static_cast<std::ptrdiff_t>(readCount),
                  [this](const INPUT_RECORD &record) {
                      // a key release and the mouse, focus and size events hold no key
                      if (record.EventType != KEY_EVENT || record.Event.KeyEvent.bKeyDown == 0) {
                          return;
                      }

                      // a key without a character is named by its key code
                      const KEY_EVENT_RECORD &keyEvent = record.Event.KeyEvent;
                      const std::string keyText = keyEvent.uChar.AsciiChar != 0
                                                      ? std::string(1, keyEvent.uChar.AsciiChar)
                                                      : getKeySequence(keyEvent.wVirtualKeyCode);
                      for (WORD repeatIndex = 0; repeatIndex < keyEvent.wRepeatCount;
                           ++repeatIndex) {
                          this->pendingBytes += keyText;
                      }
                  });
}

} // namespace netcom::Terminal
