# 32 Publish-Subscribe Proxy

This example sends publications from a `Publisher` through a steerable `Proxy` to a `Subscriber`, with a tracer on the capture socket of the proxy. It pauses and resumes the proxy and reads its counters, and it feeds the subscriber a sequence gap, a duplicate and a publisher restart by hand. The program checks itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- How a `Publisher` sends two frames, the topic and the envelope, and counts a sequence from 1 for every topic.
- How a `Subscriber` reports a gap, drops a duplicate and accepts a restarted publisher as a new epoch.
- How a subscription travels backwards through the XPUB and the XSUB of a proxy to the publisher.
- How `PAUSE`, `RESUME`, `STATISTICS` and `TERMINATE` steer `zmq_proxy_steerable`, and why libzmq 4.3.5 needs a note.
- How the capture socket copies the traffic for a tracer, the Espresso pattern of L050.

## Before you start

1. Watch lecture L045 "Publisher, Subscriber and Proxy: topics, sequence gaps and steerable proxies" (section S011). Lecture L050 uses the capture socket of this program as the Espresso tracer.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_32_pub_sub_proxy`.

To build only this example, run `cmake --build build --target netcom_example_32_pub_sub_proxy`.

## Step 1: Read the proxy setup

Open `examples/32_pub_sub_proxy.cpp` and find `// the proxy of the example forwards`. A `ProxyConfiguration` names the socket types and the endpoints of the three sockets that the proxy binds: the frontend (XSUB, where publishers connect), the backend (XPUB, where subscribers connect) and an optional capture socket (a PUB that gets a copy of every message). `proxy.start()` runs the proxy in a thread of its own. The thread opens, binds and closes every socket of the proxy, so each socket stays in one thread. The control socket of the proxy is an REP socket on `inproc://example32.control`. The REQ socket that talks to it opens with the first command, in the thread that sends it, which is the main thread here.

## Step 2: Read the tracer, the publisher and the subscriber

Find `// the tracer listens to the capture socket before anybody subscribes`. The tracer is a plain SUB socket with the empty prefix, so it sees every message. It joins first, so the capture socket knows its subscription before the first message passes.

Find `// the publisher binds an endpoint of its own`. `Publisher::open()` binds. The proxy connects nothing by itself, so the publisher also connects its socket to the frontend of the proxy with `publisher.getSocket().connect()`. A ZeroMQ socket may bind and connect at the same time. The publisher is an XPUB, so it receives the subscriptions as messages and counts them in `onReceivedMessage()`.

Find `// the subscriber listens to the topics that start with "temp."`. A subscription is a byte prefix of the first frame, so `temp.room` and `temp.lab` match and `humidity.room` does not.

## Step 3: Read the publications

Find `// three topics`. `publish()` takes a topic, a message type and a body. It builds an `Envelope` whose request id is the sequence of the topic and sends two frames: the topic and the envelope bytes. `temp.room` counts 1 and 2, `temp.lab` counts 1, because every topic has its own sequence. A subscriber of only some topics then sees no false gaps. `humidity.room` has no subscriber, so the XPUB of the publisher drops it before it reaches the proxy.

The wait before it, `// the subscription passes both sockets of the proxy`, shows the other direction: the subscription of the subscriber goes into the XPUB backend, through the proxy and out of the XSUB frontend to the XPUB of the publisher, which counts it. Never publish before this, or the first messages are lost (the slow joiner of lecture L017).

## Step 4: Read the counters

Find `// the proxy counts frames`. `proxy.getStatistics()` sends the `STATISTICS` command, which returns eight numbers, and `readProxyStatistics()` turns the eight frames into the `ProxyStatistics` struct. The numbers count frames and not messages: three publications of two frames are 6 frames received by the frontend and sent by the backend, and the one subscription of one frame is 1 frame received by the backend and sent by the frontend.

## Step 5: Read pause and resume

Find `// pause: the proxy stops forwarding`. `proxy.pause()` sends a command to the control socket and waits for the reply, because the control socket is a REP socket and answers every command. While the proxy is paused it only reads its control socket, so the two publications wait in the sockets: the subscriber has nothing and the frontend counter stays at 6. `proxy.resume()` lets it go on and both publications arrive, with the sequences 3 and 4 and without a gap.

The first `NOTE` of `pause()` in `Proxy.h` says why this is worth a test: libzmq 4.3.5 has the commands swapped, its `RESUME` pauses the proxy and its `PAUSE` resumes it. `Proxy::pause()` sends the command that gives the documented state, so your code does not depend on the bug. Tests of the library cover both states, so they fail once a fixed libzmq comes in.

The second `NOTE` is about the cost of a pause. A paused proxy of libzmq 4.3.5 polls its sockets without rest while a message waits in the frontend, so one core runs at full load until the resume. Keep a pause short, as this program does.

## Step 6: Read the capture

Find `// the tracer got a copy`. The capture socket gets a copy of every message that the proxy forwards in both directions: five publications of two frames and the subscription of one frame. This is the Espresso pattern: a tracer watches a live system without touching the publisher or the subscribers.

## Step 7: Read the gap, the duplicate and the restart

Find `// a gap, a duplicate and a restart`. The program builds the frames of three publications by hand and gives them to `subscriber.onReceivedMessage()`. The topic `temp.room` expects the sequence 5 next. The sequence 7 reveals a gap: the handler hears `onReceivedGap(5, 6)` first and the publication 7 after it. The second 7 is a duplicate and the subscriber drops it. The sequence 1 after 7 is a restarted publisher, a new epoch, and it passes. The `SequenceTracker` of the subscriber counts one gap, one duplicate and one restart.

## Step 8: Run the program

Run `build/netcom_example_32_pub_sub_proxy`. The lines that the program prints to standard output are:

```
the proxy runs: frontend XSUB, backend XPUB and a capture socket
PASS the subscription reached the publisher through the proxy
publishing temp.room, temp.room, humidity.room and temp.lab
  subscriber got temp.room with sequence 1
  subscriber got temp.room with sequence 2
  subscriber got temp.lab with sequence 1
PASS the subscriber heard the three temp. publications in order
  frontend received 6 frames and sent 1, backend received 1 and sent 6
PASS the counters of the proxy match the traffic
pausing the proxy and publishing two more temp.room publications
PASS the paused proxy held the publications back
resuming the proxy
  subscriber got temp.room with sequence 3
  subscriber got temp.room with sequence 4
PASS the resumed proxy delivered both publications without a gap
  the tracer saw 5 publications and 1 subscription
PASS the capture socket copied the traffic
feeding the subscriber the sequences 7, 7 and 1 of temp.room by hand
  subscriber found a gap in temp.room: sequences 5 to 6 are missing
  subscriber got temp.room with sequence 7
  subscriber got temp.room with sequence 1
PASS sequence 7 was a gap, the second 7 a duplicate and sequence 1 a new epoch
PASS the proxy ended
every step behaved as expected
```

The log lines of the sockets go to standard error, so `build/netcom_example_32_pub_sub_proxy 2>/dev/null` prints only these lines. Then run `echo $?`. It prints `0`.

## Step 9: Ask for the usage

Run `build/netcom_example_32_pub_sub_proxy --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_32_pub_sub_proxy [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_32_pub_sub_proxy --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change the subscription from `"temp."` to `""`. The subscriber now also hears `humidity.room`, and the frontend counter after the first publications is 8 frames. Adjust the expected numbers and run again.
2. Publish `temp.lab` a second time right after the first one. Every topic counts on its own, so the subscriber hears `temp.lab` with the sequence 2 and reports no gap, and the numbers of the counters and of the tracer grow by one publication.
3. Replace `proxy.pause()` with `true` and keep `proxy.resume()`. The proxy never pauses, so `proxy.getPaused()` is false and the check of the paused state fails. A running proxy takes the resume as nothing, and the two publications are no longer held back.
4. Make the publisher conflated: pass `true` as the last argument of `Publisher` and of `Subscriber`. The publisher sends one frame of topic, a zero byte and the envelope, so the tracer sees a single frame for every publication and the line that tells publications from subscriptions by their frame count has to change. The reason is in lecture L045: conflate keeps one message for each connection of the socket, not for each topic, so it needs a single frame and a topic as the prefix of that frame.

## Where this is used

- `tests/test_PublishSubscribe.cpp` and `tests/test_Proxy.cpp`: the same steps as tests, with the ROUTER and DEALER queue and the PULL and PUSH streamer as well.
- `patterns/include/LastValueCache.h`: the cache of lecture L086 sits between a publisher and its subscribers like this proxy, and sends the newest value of a topic to a new subscription.
- `examples/33_heartbeat_control.cpp`: the control endpoint pattern again, for a whole program.
- Lectures: L045 (this example), L050 (the capture socket as the Espresso tracer) and L086.
