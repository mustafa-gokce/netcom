# 09 Publish and Subscribe

This example publishes weather-style updates and shows who receives what. Four subscribers use different topic prefixes, one of them the empty prefix and one of them no prefix at all. A subscriber that joins after the first updates misses them. The example makes the subscribers ready with probe messages and an end marker, which works and is plain to read, and example 10 shows the clean way with an XPUB socket.

## What you will learn

- That a topic is the first bytes of a message and a subscription is a byte prefix of those bytes, with no wildcard and no word boundary.
- That the empty prefix receives everything and that a SUB socket without a subscription receives nothing.
- That a PUB socket never blocks and never fails for lack of subscribers: it drops the message and the send succeeds.
- What the slow joiner and the late joiner are, and that a publisher keeps no history.
- How a probe loop proves that a subscription has arrived, and why it is a workaround.

## Before you start

1. Watch lecture L017 "Publish-subscribe: PUB, SUB, XPUB and XSUB, topics, slow and late joiners" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_09_pub_sub`.

To build only this example, run `cmake --build build --target netcom_example_09_pub_sub`.

## Step 1: Read the helpers

Open `examples/09_pub_sub.cpp`. `publishText()` sends a message on the PUB socket and checks that the send reported a size. `receiveText()` receives with the receive timeout of the socket. `synchronizeSubscribers()` and `collectUntilMarker()` are the two helpers that make the output of the example the same in every run. Read them after step 3.

## Step 2: Read the topics

Find `checkTopics()`. The PUB socket binds an inproc endpoint. The first message, `weather.london lost`, is published while nobody is connected: `send()` reports success and libzmq drops the message, because a PUB socket sends only to the subscribers that asked. A publisher never waits for a subscriber and never reports that nobody listens.

Find `// three subscribers with their prefixes also take the probes`. The lambda `addSubscriber` creates a SUB socket, subscribes it with `set(zmq::sockopt::subscribe, prefix)` and to `probe`, and connects it. `std::all_of()` calls it for every prefix and stops at the first failed connect. The subscriber with the prefix `weather.london` receives the topics `weather.london rain` and `weather.london.heathrow fog`, because the prefix matches the first bytes of those messages. The prefix `weather.` receives all three weather messages, the empty prefix receives everything, among them `sports.football 2-1`. The fourth subscriber subscribes to nothing and receives nothing: a new SUB socket is not subscribed to anything.

The matching is done on bytes, there is no wildcard and no separator. The dots in the topics are only a habit: `weather.lon` would match `weather.london` too. Put the topic in the first bytes of every message, and when you use several frames, the filter looks at the first frame only.

## Step 3: Read the synchronisation

A SUB socket sends its subscription to the publisher in a message of its own. The subscription travels after `connect()` returns, so messages that the publisher sends at once can be lost. That is the *slow joiner*. To publish the updates only after every subscription has arrived, `synchronizeSubscribers()` publishes a `probe` message in a loop, and lets every subscriber that has not seen one try to receive it for 10 milliseconds. `setReceiveTimeout()` sets that short timeout on every subscriber before the loop, and the timeout of `Settings` after it. The loop ends when every subscriber saw a probe, or after `Settings::REQUEST_TIMEOUT_MSEC` with a warning. All subscribers also subscribe to the prefix `probe`, so the probes reach them whatever their other prefix is. A SUB socket sends all its subscriptions together when it connects, and the publisher reads them together, so once a probe arrived, the other prefix of that subscriber is active as well.

The probes that are still queued stand in front of the real updates. After the updates the publisher sends `probe end`, and `collectUntilMarker()` reads until it, ignoring probes. Messages of one publisher reach one subscriber in order, so everything before the marker is what the subscriber was sent, no waiting for a fixed time is needed. The subscriber without a subscription receives not even a probe.

## Step 4: Read the late joiner

Find `checkLateJoiner()`. Three updates are published before the subscriber exists. The subscriber joins with the empty prefix, the probes make sure its subscription arrived, and the publisher sends one more update. The subscriber receives only `weather.oslo 4`. A publisher keeps no history, so the first three updates are lost for good. A subscriber that needs history has to ask for it with a request-reply socket, which is the pattern of the last value cache in lecture L086.

## Step 5: Run the program

Run `build/netcom_example_09_pub_sub`. You get:

```
publish without a subscriber succeeds and drops the message: yes
subscribers: "weather.london", "weather.", "" (everything) and none
prefix "weather.london" received: weather.london rain; weather.london.heathrow fog
prefix "weather." received: weather.london rain; weather.paris sun; weather.london.heathrow fog
prefix "" received: weather.london rain; weather.paris sun; weather.london.heathrow fog; sports.football 2-1
a prefix matches the first bytes of the topic: yes
a shorter prefix lets more topics through: yes
the empty prefix lets everything through: yes
a subscriber without a subscription received nothing: yes
three updates were published before the subscriber joined
late subscriber received: weather.oslo 4
the late subscriber missed the first three updates: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 6: Understand the output

- `publish without a subscriber succeeds and drops the message: yes` is the first rule of PUB.
- The three `prefix ... received` lines show which updates each prefix let through, in the order of the publisher.
- `a subscriber without a subscription received nothing: yes` is the fourth subscriber.
- `late subscriber received: weather.oslo 4` and the check after it show that the update that was sent before the join is gone.

The probe messages and the end marker are not part of the output, the helpers remove them.

## Step 7: Ask for the usage

Run `build/netcom_example_09_pub_sub --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_09_pub_sub [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_09_pub_sub --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Subscribe by a longer prefix. Change `"weather.london"` to `"weather.london."` in `checkTopics()`. The first subscriber now receives only `weather.london.heathrow fog`, and the check of its two updates says `no`.
2. Remove the probe subscription. Delete the line `subscribers.back().set(zmq::sockopt::subscribe, "probe");` in `checkTopics()`. The subscribers with the prefixes `weather.london` and `weather.` never see a probe, so `synchronizeSubscribers()` ends after `Settings::REQUEST_TIMEOUT_MSEC` with the warning `A subscription did not reach the publisher in time` and the exit code is `1`.
3. Publish at once. Move the five `publishText()` calls of the updates in front of `synchronizeSubscribers()`. The first subscribers may miss some of them, the output differs from run to run and `collectUntilMarker()` may time out. That is the slow joiner.
4. Unsubscribe. After the three `prefix` lines call `subscribers.at(2).set(zmq::sockopt::unsubscribe, "")` and publish another update. The subscriber with the empty prefix gets nothing of it, because the unsubscribe removes the empty prefix, and it would still get messages that match the prefix `probe`.

## Where this is used

- `tests/test_ApiPubSub.cpp`: prefixes, the empty subscription, the slow joiner, verbose counts, manual subscriptions and unsubscribe as tests.
- `patterns/src/Publisher.cpp` and `patterns/src/Subscriber.cpp`: the classes of netcom with sequence numbers and topics.
- Lectures: L017 (this example), L045 (the publish-subscribe proxy) and L086 (the last value cache).
