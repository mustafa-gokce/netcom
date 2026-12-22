# 10 XPUB Synchronized Start

This example fixes the slow joiner of example 09 without any waiting for a fixed time. The publisher is an XPUB socket, which receives the subscriptions of its subscribers as messages: a byte 1 followed by the prefix for a subscription, a byte 0 followed by the prefix for an unsubscription. The publisher counts the subscriptions and publishes only when every subscriber has subscribed. It takes the optional command line `subscribers N`.

## What you will learn

- What an XPUB socket adds to PUB: it receives the subscriptions of its peers as messages.
- The form of a subscription message (`01` and the prefix) and of an unsubscription message (`00` and the prefix).
- Why a default XPUB reports only the first subscriber of a prefix, and how `xpub_verbose` and `xpub_verboser` report every one.
- How to start a publisher exactly when its subscribers are ready, with no `sleep`.
- What this proves and what it does not: it proves that the subscriptions arrived, not that the subscribers are alive later.

## Before you start

1. Watch lecture L017 "Publish-subscribe: PUB, SUB, XPUB and XSUB, topics, slow and late joiners" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_10_xpub_sync_start`.

To build only this example, run `cmake --build build --target netcom_example_10_xpub_sync_start`.

## Step 1: Read the command line and the helpers

Open `examples/10_xpub_sync_start.cpp`. `parseArguments()` accepts no argument or `subscribers N`, with N from 1 to 16, and 3 subscribers are the default. Every other command line prints its reason and the usage text and ends with the exit code 64. `addSubscribers()` creates SUB sockets until there are as many as the count, subscribes each one to the prefix and connects it. `printSubscriptionMessage()` prints the bytes of a subscription message in hex and says in words what they mean. `isSubscription()` and `isUnsubscription()` check the first byte (1 or 0) and the prefix after it.

## Step 2: Read the default XPUB

Find `checkFirstSubscription()`. A default XPUB socket binds an inproc endpoint, and every subscriber subscribes to the same prefix `news`. The publisher reads its own socket and receives *one* message: `01 6E 65 77 73`, which is the byte 1 and the text `news`. The second receive, with a timeout of `Settings::POLL_PERIOD_MSEC`, finds nothing. libzmq keeps a count of the subscribers of every prefix and tells the application only about the first one. A publisher that waits for three subscription messages would wait for ever.

## Step 3: Read the synchronised start

Find `checkSynchronizedStart()`. This XPUB socket has the option `xpub_verboser`, which reports every subscription and every unsubscription, repeated ones too (`xpub_verbose` reports the repeated subscriptions only). The subscribers subscribe and connect first, and nothing has been published. The publisher then runs `// the publisher waits for one subscription message per subscriber`: a loop that reads its own socket until it counted one subscription message for each subscriber, with the receive timeout `Settings::REQUEST_TIMEOUT_MSEC` as the only limit. When the timeout is over, the program writes a warning and ends with the exit code 1.

Now every subscription is active in the publisher, so it publishes three updates, and every subscriber receives all three: `std::all_of()` runs the lambda `receiveUpdates` for each subscriber, which receives three updates and checks that the last one is `news 3`. No message is lost, and there is no sleep and no retry: the subscription messages are the synchronisation.

## Step 4: Read the unsubscription

At the end one subscriber unsubscribes with `set(zmq::sockopt::unsubscribe, prefix)`. The publisher receives `00 6E 65 77 73`: the byte 0 and the prefix. That is how a publisher learns that a subscriber left, which a plain PUB socket never tells.

## Step 5: Know the limits

The synchronisation proves that the subscriptions of *this* run arrived. It does not prove that a subscriber that is slow, busy or gone later will receive the updates. A subscriber that joins after the start is a late joiner and gets no history. And XPUB reports subscriptions only: a subscriber that has subscribed and then dies shows no unsubscription until libzmq notices that its connection is gone. Real systems add a heartbeat (example 16) or a request-reply channel for the state.

## Step 6: Run the program

Run `build/netcom_example_10_xpub_sync_start`. You get:

```
subscriber count 3, all subscribed to the same prefix
subscription message 01 6E 65 77 73: subscribe to the prefix "news"
the publisher saw one subscription message for the shared prefix: yes
the publisher received a subscription message from every subscriber: yes
every subscriber received all 3 updates: yes
subscription message 00 6E 65 77 73: unsubscribe from the prefix "news"
the publisher saw the unsubscription: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 7: Understand the output

- `subscriber count 3, all subscribed to the same prefix` is the setup of the first check.
- `subscription message 01 6E 65 77 73: subscribe to the prefix "news"` is the one message of the default XPUB. `01` is the byte 1, then `6E 65 77 73` are the four bytes of `news`.
- `the publisher saw one subscription message for the shared prefix: yes` says that the second receive found nothing.
- `the publisher received a subscription message from every subscriber: yes` is the synchronised start with three messages.
- `every subscriber received all 3 updates: yes` is the result: nothing was lost.
- `subscription message 00 6E 65 77 73: unsubscribe from the prefix "news"` is the unsubscription.

## Step 8: Ask for the usage

Run `build/netcom_example_10_xpub_sync_start --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_10_xpub_sync_start [options] [subscribers COUNT]
  --help  print this usage text and exit
  subscribers COUNT sets the number of subscribers, the publisher waits for each.
```

An unknown option or argument, such as `build/netcom_example_10_xpub_sync_start --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run with more subscribers: `build/netcom_example_10_xpub_sync_start subscribers 8`. The publisher waits for eight subscription messages and every subscriber gets all three updates.
2. Run with one: `build/netcom_example_10_xpub_sync_start subscribers 1`. Both checks agree, because one subscriber is also the first one.
3. Use `xpub_verbose` instead of `xpub_verboser` in `checkSynchronizedStart()`. The synchronised start still works, but the unsubscription of one of three subscribers is not reported, because the prefix still has other subscribers. The last check says `no` and the exit code is `1`.
4. Drop the synchronisation: delete the wait loop. The updates are published at once and the first subscribers may lose them, which is the slow joiner. The output now differs from run to run.
5. Add a subscriber with another prefix, `sports`. The publisher receives `01 73 70 6F 72 74 73`, a separate subscription message, because the prefix is new.

## Where this is used

- `tests/test_ApiPubSub.cpp`: `xpub_verbose`, `xpub_verboser`, `xpub_manual`, `xpub_welcome_msg` and `xpub_nodrop` as tests.
- `patterns/src/Publisher.cpp`: the publisher of netcom counts the subscription messages of its XPUB socket.
- `patterns/src/LastValueCache.cpp`: the cache that answers a late joiner from the subscription message.
- Lectures: L017 (this example), L045 (the publish-subscribe proxy) and L086 (the last value cache).
