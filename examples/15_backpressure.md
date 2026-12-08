# 15 Backpressure

This example fills the queues of four socket pairs on purpose, in five floods, and counts what happens. It sends 100 messages to a peer that does not read, with high-water marks of 5 messages, and prints how many sends were taken, how many said `WOULD_BLOCK` and how many messages arrived. PUSH and DEALER block and lose nothing, PUB and ROUTER drop silently, and a subscriber with the `conflate` option keeps only the newest message. The program checks each pattern against what it expects and ends with the exit code `1` when one behaves differently.

## What you will learn

- What a *high-water mark* (HWM) is: the number of messages that a socket queues for one peer before it reacts.
- What a socket does when its queue is full: it *blocks* (PUSH, DEALER) or it *drops* (PUB, ROUTER).
- How a non-blocking send shows a full queue: `Socket::send()` returns `WOULD_BLOCK` and the frames stay intact, so the caller can try again.
- Why the HWM is set before the connection exists: the options of netcom are applied in `open()`, before `bind()` and `connect()`.
- What `conflate` does: the socket keeps one message, the newest, which suits a stream of states where only the last value counts.

## Before you start

1. Watch lecture L023 "Flow control: high-water marks, buffers, conflate, immediate and timeouts" (section S007).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_15_backpressure`.

To build only this example, run `cmake --build build --target netcom_example_15_backpressure`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the options

Open `examples/15_backpressure.cpp` and find `getSmallQueueOptions`. A `SocketOptions` object holds `sendHighWaterMark` and `receiveHighWaterMark`, both set to 5, and a linger time of 0, so unsent messages do not delay the end of the program. The default of netcom is 1000 messages for each queue (`Settings::SEND_HIGH_WATER_MARK`); a small value lets a few messages fill the queue.

All four pairs use `inproc`, so the numbers do not depend on the kernel buffers of TCP. A TCP connection has the send buffer and the receive buffer of the operating system between the two queues, and the number of messages that fit is a matter of their sizes. On inproc the two HWMs *add up* to one queue: 5 + 5 = 10 messages.

## Step 2: Read the flood

Find `flood`. It sends the texts `1`, `2`, `3` and so on to a peer without waiting. Every result is `SENT` (the message is queued) or `WOULD_BLOCK` (the queue is full and a blocking send would wait). The function counts both. `drain` then reads from the receiver until `receive()` gives `WOULD_BLOCK` and counts what arrived. The pair of numbers tells how a pattern behaves: sends taken minus messages received are the messages that were lost.

## Step 3: Read the five floods

Each pattern has a function of its own: `runPushPull`, `runPubSub`, `runDealerRouter` and `runConflate`. Every function opens its pair with `openPair`, floods it, drains it and returns whether the pattern behaved as expected. `main` runs all of them, also when one fails, and ends with the exit code `1` when any of them returns false.

Find `// PUSH blocks when its queue is full`. 10 of 100 sends are taken, 90 say `WOULD_BLOCK`, and all 10 queued messages arrive. PUSH loses nothing, it just pushes the waiting back to the sender. Find `// a PUB without xpub_nodrop never blocks`. The publisher says `SENT` 100 times and the subscriber, which does not read, gets only the messages that fitted into its queue. A publisher must never wait for a slow subscriber, so ZeroMQ drops for it. Before the flood, `waitForSubscription` publishes a `probe` every 10 ms until one arrives, at most for the wait timeout of the tests, and then drains the probe: the subscription travels to the publisher in the background, and a message sent before it arrives is dropped (the slow joiner of lecture L017).

Find `// DEALER blocks like PUSH`. A DEALER behaves like PUSH. Find `// ROUTER drops like PUB`. A ROUTER sends to a routing id; the DEALER names itself `dealer-1` with the `routingId` option, so the router can address it. A ROUTER that cannot deliver drops the message without an error. Set `routerMandatory` in its options to make the drop visible: an unknown routing id then gives `UNROUTABLE` and a full queue of a known peer gives `WOULD_BLOCK`.

Find `runConflate`. Its subscriber has `conflate = true`. The publisher sends 10 messages, `1` to `10`, and the subscriber receives one message: `10`. A conflated queue holds one message of one frame; the next one replaces it.

## Step 4: Run the program

Run `build/netcom_example_15_backpressure 2>/dev/null`. You get these lines:

```
queue of 5 messages on each side, inproc adds both sides to one queue
PUSH: 10 sent, 90 WOULD_BLOCK, 10 received, 0 lost
PUB: 100 sent, 0 WOULD_BLOCK, 9 received, 91 lost
DEALER: 10 sent, 90 WOULD_BLOCK, 10 received, 0 lost
ROUTER: 100 sent, 0 WOULD_BLOCK, 10 received, 90 lost
conflate: 10 sent, 0 WOULD_BLOCK, 1 received, 9 lost
the conflated subscriber kept the newest message: 10
PUSH and DEALER blocked, PUB and ROUTER dropped, conflate kept one
```

Run `echo $?`. It prints `0`.

## Step 5: Understand the output

- `PUSH: 10 sent, 90 WOULD_BLOCK`: the queue of 5 + 5 messages is full after 10. The program checks that something blocked and that all the sent messages arrived.
- `PUB: ... 9 received`: the subscriber got one message fewer than the 10 that fit. The reader of an inproc queue tells the writer how many messages it has taken only every 5 messages, half the queue. The probe that proved the subscription was read, but the publisher still counts it, so it takes 9 more. The program checks only that some messages arrived and that some were lost, not the exact number.
- `ROUTER: 100 sent, 0 WOULD_BLOCK`: a ROUTER without `router_mandatory` never blocks and never tells. Its caller learns about the lost messages only by counting, which is why a protocol needs sequence numbers (L022).
- `conflate: 10 sent, 1 received`: nine were replaced. Conflate keeps one single-frame message per connection, so it is the wrong tool for several topics on one connection: the newest message of *any* topic wins.

## Step 6: Ask for the usage

Run `build/netcom_example_15_backpressure --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_15_backpressure [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_15_backpressure --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change `highWaterMark = 5` to `50` in `main`. The queue now holds 100 messages: PUSH takes every send and none blocks, and PUB and ROUTER lose nothing or almost nothing. The program says `A pattern did not behave as expected` and ends with the exit code `1`, because its checks expect a flood that is larger than the queue.
2. Give the PUSH socket of `runPushPull` a copy of the options with `sendHighWaterMark = 0`. Zero means no limit: the queue takes all 100 messages and would take millions, until the memory is full. That is why netcom never defaults to it. The PUSH row then shows no `WOULD_BLOCK`, and the program ends with the exit code `1` again.
3. Set `conflate = true` on a SUB socket that subscribes to two topics, and publish `a` and `b` alternately. Only the last message of the two survives.
4. In `sendText`, replace `socket.send(frames, true)` (non-blocking) by `socket.send(frames, false)`. The first PUSH send that finds the queue full blocks the thread for ever, because the peer does not read; the program hangs on purpose, and Ctrl-C ends it.

## Where this is used

- `tests/test_FlowControl.cpp`: the high-water mark drops of PUB and ROUTER and the blocks of PUSH and DEALER as tests, including the full-queue loss of a subscriber that does not read.
- `tests/test_ApiOptions.cpp`: the HWM, conflate and maximum message size options, set and read back.
- Lectures: L023 (this example), L022 (the places where messages vanish) and L055 (memory budgets: HWM x message size x peers).
