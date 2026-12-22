#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Socket.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/Terminal.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaSettings.h"
#include "../include/ArenaView.h"
#include "../include/ReplayPlayer.h"

namespace {

/*
 * Get whether the text is a checksum of eight hexadecimal digits.
 */
[[nodiscard]] bool getChecksumText(const std::string &text)
{
    // eight digits of 0 to 9 and a to f in any case
    static constexpr size_t checksumDigitCount = 8;
    return text.size() == checksumDigitCount
           && std::all_of(text.cbegin(), text.cend(), [](const char character) {
                  return (character >= '0' && character <= '9')
                         || (character >= 'a' && character <= 'f')
                         || (character >= 'A' && character <= 'F');
              });
}

/*
 * Get the text in upper case.
 */
[[nodiscard]] std::string getUpperText(const std::string &text)
{
    // upper every letter
    std::string upperText = text;
    std::transform(upperText.begin(), upperText.end(), upperText.begin(), [](const char character) {
        return static_cast<char>(std::toupper(static_cast<int>(static_cast<uint8_t>(character))));
    });
    return upperText;
}

/*
 * Replay a file on the terminal, one tick after the other at the speed of the percent, q or Ctrl-C ends it.
 */
[[nodiscard]] bool playOnTerminal(netcom::ReplayPlayer::ReplayPlayer &replayPlayer,
                                  const uint64_t speedPercent)
{
    // terminal must open, it is restored on every way out
    using namespace netcom;
    Terminal::Terminal terminal;
    if (!terminal.open()) {
        Utils::printErrorLine("netcom_arena_replay: --view needs a terminal");
        return false;
    }
    ArenaView::ArenaView arenaView;
    size_t rowCount = 0;
    size_t columnCount = 0;
    [[maybe_unused]] const bool sizeKnown = terminal.getSize(rowCount, columnCount);
    arenaView.setSize(rowCount, columnCount);
    [[maybe_unused]] const bool cleared = terminal.write(TerminalSequence::getHideCursorText()
                                                         + TerminalSequence::getClearScreenText());

    // one frame for each tick of the file
    const std::chrono::milliseconds tickPeriod = replayPlayer.getTickPeriod() * 100
                                                 / static_cast<int64_t>(speedPercent);
    bool ticking = replayPlayer.stepTick();
    while (ticking && Utils::getRunning()) {
        // the overlay names the room and the tick
        ArenaView::Overlay overlay;
        overlay.statusText = "replay of room "
                             + std::to_string(replayPlayer.getReplayResult().roomId) + " tick "
                             + std::to_string(replayPlayer.getWorld().getTick()) + ", q ends";
        [[maybe_unused]] const bool written = terminal.write(
            arenaView.getFrameText(replayPlayer.getWorld(),
                                   replayPlayer.getWorld().getEntityStates(),
                                   0,
                                   overlay));

        // q ends the view, the keys wait in the input of the terminal
        TerminalSequence::KeyType keyType = TerminalSequence::KeyType::UNKNOWN;
        char character = 0;
        bool quit = false;
        while (terminal.readKey(keyType, character)) {
            quit = quit
                   || (keyType == TerminalSequence::KeyType::CHARACTER
                       && std::tolower(static_cast<int>(static_cast<uint8_t>(character))) == 'q');
        }
        if (quit) {
            break;
        }

        // the next tick is due after its period
        std::this_thread::sleep_for(tickPeriod);
        ticking = replayPlayer.stepTick();
    }

    // give the terminal back
    terminal.close();
    return true;
}

/*
 * Watch a room through the conflated spectator feed until the time is over or a stop, print or draw each keyframe.
 */
[[nodiscard]] int watchRoom(const netcom::CommandLine::CommandLine &commandLine)
{
    // the feed is one frame per keyframe, a conflated socket keeps only the newest and subscribes before it connects
    using namespace netcom;
    Context::Context context;
    Socket::Socket spectatorSocket(context, Definitions::SocketType::SUB, "netcom_arena_replay");
    SocketOptions::SocketOptions socketOptions;
    socketOptions.conflate = true;
    const uint32_t roomId = static_cast<uint32_t>(commandLine.getNumber("--room-id"));
    if (spectatorSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || spectatorSocket.subscribe(ArenaMessages::getSpectatorTopic(roomId))
               != Definitions::SocketStatusType::OPENED
        || spectatorSocket.connect(commandLine.getText("--watch"))
               != Definitions::SocketStatusType::CONNECTED) {
        Utils::printErrorLine("netcom_arena_replay: can not watch "
                              + commandLine.getText("--watch"));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a view needs a terminal and the walls of a room, the feed carries no seed so the map of the first room is drawn
    Terminal::Terminal terminal;
    ArenaView::ArenaView arenaView;
    World::World world(1);
    if (commandLine.getFlag("--view")) {
        if (!terminal.open()) {
            Utils::printErrorLine("netcom_arena_replay: --view needs a terminal");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        size_t rowCount = 0;
        size_t columnCount = 0;
        [[maybe_unused]] const bool sizeKnown = terminal.getSize(rowCount, columnCount);
        arenaView.setSize(rowCount, columnCount);
    }

    // wait for keyframes
    HostClock::HostClock clock;
    Poller::Poller poller;
    const size_t spectatorIndex = poller.add(spectatorSocket, Poller::PollEventType::READABLE);
    const std::chrono::milliseconds startTime = clock.getTime();
    const std::chrono::seconds runTime(static_cast<int64_t>(commandLine.getNumber("--seconds")));
    uint64_t keyframeCount = 0;
    while (Utils::getRunning()
           && (runTime <= std::chrono::seconds::zero() || clock.getTime() - startTime < runTime)) {
        // poll for a frame
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            ArenaSettings::CLIENT_POLL_PERIOD_MSEC);
        std::vector<zmq::message_t> frames;
        if (!poller.getReadable(spectatorIndex)
            || spectatorSocket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 1) {
            continue;
        }

        // the first byte 00 ends the topic, the envelope follows and holds at least one byte
        const uint8_t *data = frames.at(0).data<uint8_t>();
        const std::vector<uint8_t> bytes(data, data + frames.at(0).size());
        const std::vector<uint8_t>::const_iterator separator = std::find(bytes.cbegin(),
                                                                         bytes.cend(),
                                                                         0);
        const size_t envelopeOffset = static_cast<size_t>(separator - bytes.cbegin()) + 1;
        if (separator == bytes.cend() || envelopeOffset >= bytes.size()) {
            continue;
        }
        const Envelope::Envelope envelope(bytes.data() + envelopeOffset,
                                          bytes.size() - envelopeOffset);
        if (!envelope.getValid()
            || ArenaDefinitions::toArenaMessageType(envelope.getMessageType())
                   != ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME) {
            continue;
        }
        const ArenaMessages::KeyframeMessage keyframeMessage(envelope.getBody().data(),
                                                             envelope.getBody().size());
        if (!keyframeMessage.getValid()) {
            continue;
        }

        // print the keyframe or draw it
        ++keyframeCount;
        const std::string statusText = "watch: room " + std::to_string(roomId) + " tick "
                                       + std::to_string(keyframeMessage.getTick()) + " entities "
                                       + std::to_string(keyframeMessage.getEntityStates().size());
        if (terminal.getOpened()) {
            ArenaView::Overlay overlay;
            overlay.statusText = statusText;
            [[maybe_unused]] const bool written = terminal.write(
                arenaView.getFrameText(world, keyframeMessage.getEntityStates(), 0, overlay));
        } else {
            Utils::printLine(statusText);
        }
    }

    // give the terminal back and report what was seen
    terminal.close();
    Utils::printLine("watch: " + std::to_string(keyframeCount) + " keyframes of room "
                     + std::to_string(roomId));
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

} // namespace

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_arena_replay", versionText);
    commandLine.setArguments("[FILE]", 0, 1);
    commandLine.addTextOption(
        "--golden",
        "CHECKSUM",
        "expected final checksum in eight hexadecimal digits, the exit code is 1 for another",
        "");
    commandLine.addFlag("--print-checksum",
                        "print only the final checksum, the line of a golden file");
    commandLine
        .addTextOption("--watch",
                       "ENDPOINT",
                       "spectator endpoint of a lobby or a room node to watch instead of a file",
                       "");
    commandLine.addNumberOption("--room-id",
                                "N",
                                "room to watch",
                                1,
                                1,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addFlag("--view", "draw the replay or the watched room on the terminal");
    commandLine.addNumberOption("--speed", "PERCENT", "replay speed of --view", 100, 10, 1000);
    commandLine.addNumberOption("--seconds",
                                "N",
                                "watch time in seconds, zero runs until a stop",
                                0,
                                0,
                                86400);
    commandLine.addNote(
        "a file is replayed and checked, --watch shows a room through a conflated SUB");
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // a golden checksum must be eight hexadecimal digits
    const std::string goldenText = commandLine.getText("--golden");
    if (commandLine.getGiven("--golden") && !getChecksumText(goldenText)) {
        return commandLine.refuse("--golden needs a checksum of eight hexadecimal digits");
    }

    // a stop ends a watch like its time does
    Utils::installStopHandlers();

    // watch a room instead of a file
    if (commandLine.getGiven("--watch")) {
        if (!commandLine.getArguments().empty()) {
            return commandLine.refuse("--watch and a replay file exclude each other");
        }
        return watchRoom(commandLine);
    }

    // a file must be given
    if (commandLine.getArguments().empty()) {
        return commandLine.refuse("a replay FILE or --watch ENDPOINT is needed");
    }

    // load the file, a damaged tail is skipped and counted
    ReplayPlayer::ReplayPlayer replayPlayer;
    if (!replayPlayer.load(commandLine.getArguments().front())) {
        Utils::printErrorLine("netcom_arena_replay: " + commandLine.getArguments().front()
                              + " is no replay file");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // play it, on the terminal at the given speed or at once
    ReplayPlayer::ReplayResult replayResult;
    if (commandLine.getFlag("--view")) {
        if (!playOnTerminal(replayPlayer, commandLine.getNumber("--speed"))) {
            return CommonSettings::FAILED_EXIT_CODE;
        }
        replayResult = replayPlayer.getReplayResult();
    } else if (!replayPlayer.play(replayResult)) {
        Utils::printErrorLine("netcom_arena_replay: the replay of "
                              + commandLine.getArguments().front() + " failed");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const std::string checksumText = Utils::getHexText(replayResult.finalChecksum, 8);

    // print only the checksum for the line of a golden file
    if (commandLine.getFlag("--print-checksum")) {
        Utils::printLine(checksumText);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // print the result, a replay that does not reach its recorded checksums failed
    Utils::printLine(ReplayPlayer::getReplayResultText(replayResult));
    if (replayResult.mismatchCount > 0) {
        Utils::printErrorLine("netcom_arena_replay: the first mismatch is at tick "
                              + std::to_string(replayResult.firstMismatchTick));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // compare the final checksum with the golden one
    if (commandLine.getGiven("--golden")) {
        if (checksumText != getUpperText(goldenText)) {
            Utils::printLine("replay: differs from golden " + getUpperText(goldenText) + ", got "
                             + checksumText);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        Utils::printLine("replay: equal to golden");
    }
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
