#ifndef NETCOM_PROGRAM_RUNNER_H
#define NETCOM_PROGRAM_RUNNER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../patterns/include/ControlHandler.h"
#include "../../../patterns/include/ControlServer.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Socket.h"
#include "../include/CommandLine.h"

namespace netcom::ProgramRunner {

/*
 * Add the --control option with its default control endpoint to the option table of a program.
 */
void addControlOption(CommandLine::CommandLine &commandLine,
                      std::string_view defaultControlEndpoint);

/*
 * Print the line "Started <Class> on <endpoint>" that scripts parse to learn the bound endpoint of a program.
 */
void printStarted(std::string_view className, const std::string &endpoint);

class ProgramRunner final : public ControlHandler::ControlHandler
{
public:
    /*
     * Life of a long-running program: the stop handlers, the Started lines that scripts parse and the control server.
     * A Ctrl-C, a SIGTERM and a STOP request end the run the same way, on Windows no other process can send SIGTERM.
     * The control endpoint is optional, tcp://127.0.0.1:* lets the system pick the port and the bound endpoint is printed.
     */
    explicit ProgramRunner(Context::Context &context,
                           const Clock::Clock &clock,
                           std::string_view programName);
    ~ProgramRunner() final;

    // delete copy constructor and copy assignment operator
    ProgramRunner(const ProgramRunner &) = delete;
    ProgramRunner &operator=(const ProgramRunner &) = delete;

    // delete move constructor and move assignment operator
    ProgramRunner(ProgramRunner &&) = delete;
    ProgramRunner &operator=(ProgramRunner &&) = delete;

public:
    /*
     * Install the stop handlers and bind the control endpoint, an empty endpoint has no control server.
     * The line "Started ControlServer on <bound endpoint>" follows a bound control endpoint.
     * Get false with a warning when the control endpoint can not be bound.
     */
    [[nodiscard]] bool start(const std::string &controlEndpoint);

    /*
     * Answer the control requests that arrive within the timeout and get whether the program goes on running.
     */
    [[nodiscard]] bool serve(std::chrono::milliseconds timeout);

    /*
     * Listen for the messages of the control socket of an owner that watches it in its own reactor.
     */
    void onReceivedControlMessage(std::vector<zmq::message_t> &frames);

    /*
     * Close the control server and print the line "Closed ControlServer".
     */
    void close();

    /*
     * Ask the program to end, like a STOP request does.
     */
    void requestStop();

    /*
     * Listen for a control request, STATUS names the state, STATISTICS lists the counters and STOP ends the run.
     */
    void onReceivedControlRequest(const ControlMessages::ControlRequest &controlRequest,
                                  ControlMessages::ControlResponse &controlResponse) final;

public:
    /*
     * Set a counter that STATISTICS reports.
     */
    void setStatistic(std::string_view name, uint64_t value);

    /*
     * Get whether the program goes on running, a stop signal and a STOP request end it.
     */
    [[nodiscard]] bool getRunning() const;

    /*
     * Get whether a STOP request or requestStop() asked the program to end.
     */
    [[nodiscard]] bool getStopRequested() const;

    /*
     * Get the bound control endpoint, empty without a control server.
     */
    [[nodiscard]] std::string getControlEndpoint() const;

    /*
     * Get the control socket for the reactor of the owner, it exists even when it is not open.
     */
    [[nodiscard]] Socket::Socket &getControlSocket();

    /*
     * Get the number of answered control requests.
     */
    [[nodiscard]] uint64_t getControlRequestCount() const;

private:
    /*
     * Receive the waiting control requests of the socket and let the server answer them.
     */
    void serveControlRequests();

private:
    const std::string programName;              // name of the program in the log lines
    ControlServer::ControlServer controlServer; // REP server of the control endpoint
    bool controlOpened;                         // control server is bound
    bool stopRequested;                         // STOP request or requestStop() arrived
    std::map<std::string, uint64_t> statistics; // counters that STATISTICS reports
};

} // namespace netcom::ProgramRunner

#endif // NETCOM_PROGRAM_RUNNER_H
