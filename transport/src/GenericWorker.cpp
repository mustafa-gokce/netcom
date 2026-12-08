#include "../include/GenericWorker.h"

#include <string>
#include <thread>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Utils.h"

namespace netcom::GenericWorker {

GenericWorker::GenericWorker(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view name)
    : startLock()
    , context(context)
    , clock(clock)
    , name(name)
    , ownerPipe(context, Endpoint::getInprocEndpoint(std::string(name) + ".pipe"), true)
    , workerPipe(context, Endpoint::getInprocEndpoint(std::string(name) + ".pipe"), false)
    , workerThread(nullptr)
    , running(false)
    , startCondition()
    , startReported(false)
    , started(false)
{}

GenericWorker::~GenericWorker()
{
    // leaf must have stopped the worker in its own destructor, its members are gone here
    if (this->workerThread != nullptr) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name
                                           + " still runs in its base destructor";
        Utils::logWarning(warningMessage);
    }

    // stop the thread that still runs, a destructor reaches only the stop of this class
    this->GenericWorker::stop();

    // invoke clean up procedure
    this->cleanUp();
}

bool GenericWorker::start()
{
    // worker must not run already
    if (this->workerThread != nullptr) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name + " runs already";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the worker " + this->name;
    Utils::logDebug(startingDebugMessage);

    // forget the report of an earlier start
    {
        const std::lock_guard<std::mutex> locker(this->startLock);
        this->startReported = false;
        this->started = false;
    }

    // owner end of the thread pipe must be bound, a name that another worker uses fails here
    if (this->ownerPipe.open() != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name + " can not open its thread pipe";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // run the thread
    this->workerThread.reset(new std::thread(&GenericWorker::runThread, this));

    // wait until the thread reports the result of its start
    bool threadStarted = false;
    {
        std::unique_lock<std::mutex> locker(this->startLock);
        this->startCondition.wait(locker, [this]() { return this->startReported; });
        threadStarted = this->started;
    }

    // thread must have opened its sockets
    if (!threadStarted) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name + " can not open its sockets";
        Utils::logWarning(warningMessage);

        // do not proceed further
        this->cleanUp();
        this->ownerPipe.close();
        return false;
    }

    // notify the user
    const std::string startedDebugMessage = "Started the worker " + this->name;
    Utils::logDebug(startedDebugMessage);

    // worker started successfully
    return true;
}

void GenericWorker::stop()
{
    // worker must have a thread
    if (this->workerThread == nullptr) {
        return;
    }

    // calling thread must own the owner end, a thread that ended already does not need the command
    const Definitions::SocketStatusType socketStatusType = this->ownerPipe.sendCommand(
        Definitions::ThreadCommandType::STOP);
    if (socketStatusType == Definitions::SocketStatusType::WRONG_THREAD) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name
                                           + " must be stopped by the thread that started it";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // notify the user
    const std::string stoppingDebugMessage = "Stopping the worker " + this->name;
    Utils::logDebug(stoppingDebugMessage);

    // wait for the thread
    this->cleanUp();

    // close the owner end of the thread pipe, which frees the endpoint for the next start
    this->ownerPipe.close();

    // notify the user
    const std::string stoppedDebugMessage = "Stopped the worker " + this->name;
    Utils::logDebug(stoppedDebugMessage);
}

bool GenericWorker::getRunning() const
{
    // expose whether the thread runs
    return this->running;
}

std::string GenericWorker::getName() const
{
    // expose the name
    return this->name;
}

void GenericWorker::runLoop(Reactor::Reactor &reactor)
{
    // run the reactor
    reactor.run();
}

void GenericWorker::cleanUp()
{
    // worker must have a thread
    if (this->workerThread == nullptr) {
        return;
    }

    // thread must not join itself
    if (this->workerThread->get_id() == std::this_thread::get_id()) {
        // warn the user
        const std::string warningMessage = "Worker " + this->name + " can not join its own thread";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // join the thread before the thread object is freed
    if (this->workerThread->joinable()) {
        this->workerThread->join();
    }
    this->workerThread.reset(nullptr);
}

Context::Context &GenericWorker::getContext() const
{
    // expose the context
    return this->context;
}

const Clock::Clock &GenericWorker::getClock() const
{
    // expose the clock
    return this->clock;
}

void GenericWorker::runThread()
{
    // worker end of the thread pipe must be connected
    if (this->workerPipe.open() != Definitions::SocketStatusType::CONNECTED) {
        this->setStarted(false);
        return;
    }

    // the reactor lives as long as the thread
    Reactor::Reactor reactor(*this, this->clock);
    reactor.addThreadPipe(this->workerPipe);

    // sockets of the worker must open, a failure leaves the other sockets for closeSockets
    if (!this->openSockets(reactor)) {
        this->closeSockets();
        this->workerPipe.close();
        this->setStarted(false);
        return;
    }

    // report the start
    this->running = true;
    this->setStarted(true);

    // run the loop
    this->runLoop(reactor);
    this->running = false;

    // close the sockets in the thread that owns them
    this->closeSockets();
    this->workerPipe.close();
}

void GenericWorker::setStarted(const bool started)
{
    // report the result of the start
    {
        const std::lock_guard<std::mutex> locker(this->startLock);
        this->started = started;
        this->startReported = true;
    }

    // wake the thread that waits in start
    this->startCondition.notify_all();
}

} // namespace netcom::GenericWorker
