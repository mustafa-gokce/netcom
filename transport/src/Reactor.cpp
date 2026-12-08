#include "../include/Reactor.h"

#include <string>

#include "../../core/include/Definitions.h"
#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"

namespace netcom::Reactor {

Reactor::Reactor(ReactorHandler::ReactorHandler &reactorHandler, const Clock::Clock &clock)
    : reactorHandler(reactorHandler)
    , clock(clock)
    , poller()
    , sockets()
    , threadPipe(nullptr)
    , threadPipeIndex(0)
    , running(false)
{}

Reactor::~Reactor() {}

size_t Reactor::addSocket(Socket::Socket &socket)
{
    // keep track of the socket
    this->sockets.push_back(&socket);

    // watch the socket, the index of the poller is the index of the reactor
    return this->poller.add(socket, Poller::PollEventType::READABLE);
}

void Reactor::addThreadPipe(ThreadPipe::ThreadPipe &threadPipe)
{
    // reactor must not watch a thread pipe yet
    if (this->threadPipe != nullptr) {
        // warn the user
        const std::string warningMessage = "Reactor watches a thread pipe already, "
                                           + threadPipe.getEndpoint() + " is not added";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // watch the socket of the pipe
    this->threadPipe = &threadPipe;
    this->threadPipeIndex = this->addSocket(threadPipe.getSocket());
}

Poller::PollStatusType Reactor::runOnce(const std::chrono::milliseconds timeout)
{
    // wait for an event
    const Poller::PollStatusType pollStatusType = this->poller.poll(timeout);

    // context must not be shut down
    if (pollStatusType == Poller::PollStatusType::TERMINATED) {
        this->running = false;
        return pollStatusType;
    }

    // hand the waiting messages and commands to their owners
    if (pollStatusType == Poller::PollStatusType::READY) {
        for (size_t socketIndex = 0; socketIndex < this->sockets.size(); ++socketIndex) {
            // socket must have a message waiting
            if (!this->poller.getReadable(socketIndex)) {
                continue;
            }

            // commands of the thread pipe are for the reactor itself
            if (this->threadPipe != nullptr && socketIndex == this->threadPipeIndex) {
                this->receiveCommands();
                continue;
            }

            // messages of the other sockets are for the handler
            this->receiveMessages(socketIndex);
        }
    }

    // maintain the timers, also after a poll without an event
    this->reactorHandler.maintain(this->clock.getTime());

    // expose how the poll ended
    return pollStatusType;
}

void Reactor::run()
{
    // the loop runs
    this->running = true;

    // run until a stop request, the stop flag of the process or the end of the context
    while (this->running && Utils::getRunning()) {
        // poll once
        const Poller::PollStatusType pollStatusType = this->runOnce(Settings::POLL_PERIOD_MSEC);

        // poll must not fail, a failed poll would fail again at once
        if (pollStatusType == Poller::PollStatusType::FAILED) {
            this->running = false;
        }
    }

    // the loop ended
    this->running = false;
}

void Reactor::stop()
{
    // stop the loop at the end of the current round
    this->running = false;
}

bool Reactor::getRunning() const
{
    // expose whether the loop runs
    return this->running;
}

size_t Reactor::getSocketCount() const
{
    // expose the number of watched sockets
    return this->sockets.size();
}

void Reactor::receiveMessages(const size_t socketIndex)
{
    // receive at most a receive high-water mark of messages, so that a flood does not starve the timers
    const size_t maximumMessageCount = static_cast<size_t>(Settings::RECEIVE_HIGH_WATER_MARK);
    size_t receivedMessageCount = 0;
    while (receivedMessageCount < maximumMessageCount) {
        // receive the next message without waiting
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType socketStatusType = this->sockets.at(socketIndex)
                                                                   ->receive(frames, true);
        ++receivedMessageCount;

        // message must be within the frame count, the socket warned about the dropped one
        if (socketStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            // NOTE: a REP must answer the request that it received, or it never receives again
            if (this->sockets.at(socketIndex)->getSocketType() == Definitions::SocketType::REP) {
                this->reactorHandler.onReceivedMessage(socketIndex, frames);
            }
            continue;
        }

        // socket must have had another message
        if (socketStatusType != Definitions::SocketStatusType::RECEIVED) {
            return;
        }

        // notify listeners about the message
        this->reactorHandler.onReceivedMessage(socketIndex, frames);
    }
}

void Reactor::receiveCommands()
{
    // receive every waiting command
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    while (this->threadPipe->receiveCommand(threadCommandType, true)
           == Definitions::SocketStatusType::RECEIVED) {
        // act on the command
        switch (threadCommandType) {
        case Definitions::ThreadCommandType::STOP: {
            this->running = false;
            break;
        }
        case Definitions::ThreadCommandType::STATUS: {
            // answer with the same command, a peer that does not listen must not block the loop
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = this->threadPipe->sendCommand(Definitions::ThreadCommandType::STATUS);
            break;
        }
        case Definitions::ThreadCommandType::UNKNOWN:
        default: {
            Utils::logWarning("Reactor ignored an unknown command of its thread pipe");
            break;
        }
        }
    }
}

} // namespace netcom::Reactor
