#ifndef NETCOM_DASHBOARD_APPLICATION_H
#define NETCOM_DASHBOARD_APPLICATION_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/ReactorHandler.h"
#include "../../common/include/Terminal.h"
#include "../include/Dashboard.h"
#include "../include/RegistryMirror.h"

namespace netcom::DashboardApplication {

/*
 * Endpoints and choices of the dashboard program.
 */
struct DashboardConfiguration
{
    std::string valueEndpoint;    // last value cache, or the public XPUB of the proxy
    std::string snapshotEndpoint; // snapshot ROUTER of the registry, empty for no device count
    std::string updateEndpoint;   // update XPUB of the registry
    std::string prefix;           // prefix of the topics
    uint32_t seed = 1;            // seed of the backoff
    bool drawing = true; // draw on the terminal, false prints one summary line per refresh period
};

class DashboardApplication final : public ReactorHandler::ReactorHandler,
                                   public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * The dashboard program in the main thread: the terminal, a subscriber of the last value cache and a mirror.
     * The registry mirror gives the device count.
     * A late start gets every current value at once from the cache, then the live stream.
     * A silence of the stream for the live silence of FleetSettings is a lost proxy or cache.
     * Then the dashboard subscribes again with the backoff of the retry policy, the reconnect of libzmq stays on.
     * A dashboard that misses more than the maximum subscriber lag of FleetSettings within a live silence is too slow.
     * It gives up its subscription with the queue behind it and subscribes anew, the cache sends the current values.
     * The status line shows the attempt, the resynchronisations and the last retry report of the mirror.
     * The quit key q is read in maintain through Terminal::readKey, never as a poll item.
     * Windows polls sockets only.
     */
    explicit DashboardApplication(Context::Context &context,
                                  const Clock::Clock &clock,
                                  const DashboardConfiguration &dashboardConfiguration);
    ~DashboardApplication() final;

    // delete copy constructor and copy assignment operator
    DashboardApplication(const DashboardApplication &) = delete;
    DashboardApplication &operator=(const DashboardApplication &) = delete;

    // delete move constructor and move assignment operator
    DashboardApplication(DashboardApplication &&) = delete;
    DashboardApplication &operator=(DashboardApplication &&) = delete;

public:
    /*
     * Open the terminal, start the mirror and run the reactor until q, Ctrl-C or a failure.
     * Get 0 for a run that ended by the user and 1 for a failure.
     */
    [[nodiscard]] int run();

    /*
     * Keep a sample of the stream in the model.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Count the samples that the dashboard missed.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

    /*
     * Hand a message to the subscriber.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Read the keys, draw at the refresh period and resubscribe after a silence.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Open the subscriber of the values and run the reactor until the user ends the run or the subscriber is given up.
     * Get false when the subscriber can not be opened.
     */
    [[nodiscard]] bool runSubscription();

    /*
     * Act on the keys that wait: q quits, the cursor keys scroll the rows.
     */
    void readKeys();

    /*
     * Subscribe again after a silence of the stream, with the backoff of the retry policy.
     */
    void resubscribe(std::chrono::milliseconds currentTime);

    /*
     * Draw the frame on the terminal or print the summary line.
     */
    void draw(std::chrono::milliseconds currentTime);

    /*
     * Get the status text: the state of the stream, of the mirror and its last retry report.
     */
    [[nodiscard]] std::string getStatusText(std::chrono::milliseconds currentTime) const;

private:
    Context::Context &context;                           // reference for context
    const Clock::Clock &clock;                           // reference for clock
    const DashboardConfiguration dashboardConfiguration; // endpoints and choices
    Dashboard::Dashboard dashboard;                      // model of the screen
    Terminal::Terminal terminal;                         // terminal of the screen and the keys
    std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror; // device count of the registry
    std::unique_ptr<Subscriber::Subscriber> subscriber;             // SUB of the values
    std::unique_ptr<Reactor::Reactor> reactor;                      // reactor of the main thread
    RetryPolicy::RetryPolicy retryPolicy;          // backoff of the resubscriptions
    size_t subscriberIndex;                        // reactor index of the subscriber
    size_t firstRow;                               // first row on the screen
    uint32_t resubscribeAttempt;                   // resubscriptions in a row
    std::chrono::milliseconds lastHeardTime;       // steady time of the last sample
    std::chrono::milliseconds nextResubscribeTime; // steady time of the next resubscription
    std::chrono::milliseconds nextDrawTime;        // steady time of the next frame
    std::chrono::milliseconds lagStartTime;        // steady time of the start of the lag window
    uint64_t lagCount;                             // samples missed in the lag window
    uint64_t sampleCount;                          // samples handed to the model
    uint64_t gapCount;                             // samples missed in the whole run
    uint64_t resubscribeCount;                     // subscriptions sent again after a silence
    uint64_t resyncCount;                          // subscribers given up for being too slow
    bool resyncRequested;                          // the subscriber is given up after this poll
    bool quitRequested;                            // the user pressed q
};

} // namespace netcom::DashboardApplication

#endif // NETCOM_DASHBOARD_APPLICATION_H
