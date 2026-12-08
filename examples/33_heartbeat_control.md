# 33 Heartbeat and Control

This example runs the two liveness tools of a long-running program in one process. A `HeartbeatTracker` watches two peers, `alpha` and `beta`, and expires `beta` when it falls silent. A `ControlServer` answers STATUS, STATISTICS and STOP on a TCP endpoint, and a `ControlClient` in a thread of its own asks the three questions and then stops the server. The run time comes from `--seconds N`.

## What you will learn

- Why a program has two kinds of heartbeat: the ZMTP heartbeats keep a connection honest, the application heartbeats of the `HeartbeatTracker` keep the peer table honest.
- How the tracker works without a timer: you tell it when a peer was seen, and it names the peers that were silent for at least its timeout.
- What a `ControlServer` is: a REP socket that answers every request exactly once, even a request that is no control request.
- Why the `ControlClient` is a DEALER that sends the empty delimiter frame itself, and what it does with a reply that comes too late.
- How a program stops through its control endpoint, which also works on Windows, where no other process can send SIGTERM.

## Before you start

1. Watch lecture L046 "Liveness and control: HeartbeatTracker, ControlServer and ProgramRunner" (section S011).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_33_heartbeat_control`.

To build only this example, run `cmake --build build --target netcom_example_33_heartbeat_control`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the handler

Open `examples/33_heartbeat_control.cpp`. Find `MockControlHandler`. It derives from `ControlHandler` and has one function, `onReceivedControlRequest()`. The server calls it with the decoded request and an empty response, and the handler fills the response. Here the response of STATISTICS holds two named counters, `expired_peers` and `known_peers`, and a STOP request sets a flag that the loop of the program reads. The handler does not send anything and does not stop anything itself: the server sends the response, and the program ends its loop after that.

## Step 2: Read the server loop

Find `// the control server answers on its endpoint`. `open()` binds the endpoint, `127.0.0.1:5590` unless you pass `--endpoint`, and the program prints the line `Started ControlServer on <endpoint>`, the line that the end-to-end scripts of the library look for.

Find `// serve the control endpoint for up to one poll period`. The loop is the smallest reactor: a `Poller` waits up to 100 ms for the socket of the server, and `serveControlRequests()` receives every waiting request and hands it to `onReceivedMessage()`. The server decodes the envelope and the request, asks the handler and sends the response with the request id of the request. A frame that is no envelope, an envelope of another message type or a request without a response from the handler all get an error response. A REP socket that does not answer stalls forever, so the server never stays silent.

Find `serveControlRequests()`. A request of more frames than the maximum frame count of the build is dropped by the socket, which says `TOO_MANY_FRAMES`. The REP has received it all the same and waits for its reply, so the function hands it to the server without frames, and the server answers with an error response. A `Reactor` does the same for every REP socket that it watches.

## Step 3: Read the heartbeats

Find `// mark both peers as seen, the second one only until a third of the run time`. Every round calls `setSeen("alpha", elapsedTime)`, and `beta` only while the run is in its first third. The time is the steady time since the start of the loop, in milliseconds, the same time base that `getExpiredPeers()` gets in the next call.

Find `// the tracker names the peers that were silent for too long`. `getExpiredPeers()` returns the peers that were silent for the timeout of 300 ms and forgets them, so a peer is named once. The example prints `Peer beta expired` and counts it for the statistics. `alpha` was seen in every round and lives on.

## Step 4: Read the control client

Find `runControlClient()` at the end of the file. The function runs in a thread of its own, because a socket belongs to the thread that opened it, and the main thread is busy serving the server. It opens a `ControlClient`, asks for the STATUS, waits until the run time is over, asks for the STATISTICS and sends STOP. Every call is `sendControlRequest()` with the command and a response to fill, and its result is one of `ANSWERED`, `TIMED_OUT`, `REJECTED` or `UNKNOWN`, the last one for a request that was not sent, such as an unknown command or a call from another thread. A request that gets no answer within the timeout returns `TIMED_OUT`, it never blocks forever.

The client numbers its requests and ignores a response with another number, so the late answer of a request that timed out is dropped and never taken for the answer of the next one.

## Step 5: Run the program

Run `build/netcom_example_33_heartbeat_control 2>/dev/null`. You get:

```
Started ControlServer on tcp://127.0.0.1:5590
Peers alpha and beta are marked as seen, a peer that is silent for 300 ms expires
STATUS: running
Peer beta expired
STATISTICS: expired_peers=1
STATISTICS: known_peers=1
STOP: stopping
Closed ControlServer
silent peer expired and the other lives: yes
```

Then run `echo $?`. It prints `0`.

To stop the program from outside, run it with a long run time, `build/netcom_example_33_heartbeat_control --seconds 60 2>/dev/null`, and press Ctrl-C. The stop handler ends the loop like a STOP request does, the client prints `The server was stopped from outside`, and the program ends with `Stopped before the run time was over` and the exit code `0`. The tool `netcom_cli` of the same lecture sends the control requests from a second terminal once it is part of your build, for example `build/netcom_cli control tcp://127.0.0.1:5590 stop`, and the program ends the same way.

## Step 6: Understand the output

- `Started ControlServer on ...` comes first, because a script that starts the program waits for this line before it connects.
- `STATUS: running` is the response of the first request. The word `running` is the status text that the handler wrote.
- `Peer beta expired` comes in the first round of the loop that finds 300 ms of silence since the last `setSeen` of `beta`, which is at about a third of the run time. The line may come before or after `STATUS`, because the two run in two threads.
- `known_peers=1` says that the tracker has forgotten `beta` and still knows `alpha`.
- `STOP: stopping` is the response of the server before it ends. The server closes its socket with a linger, so the response leaves before the program exits.
- A wrong command line, such as `--seconds many`, prints its reason, `option --seconds needs a number, got many`, and the usage text on the standard error and ends with the exit code `64`. The exit code `1` means that the control port was busy, that a request was not answered or that the peers did not behave as described.

## Step 7: Ask for the usage

Run `build/netcom_example_33_heartbeat_control --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_33_heartbeat_control [options]
  --help               print this usage text and exit
  --seconds N          run time in seconds (1 to 3600, default 2)
  --endpoint ENDPOINT  control endpoint of the server, tcp://127.0.0.1:* picks a port (default tcp://127.0.0.1:5590)
```

An unknown option or argument, such as `build/netcom_example_33_heartbeat_control --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run the example twice at once. The second program prints a warning that the control endpoint can not be bound and ends with the exit code `1`: the first program already listens on `127.0.0.1:5590`, so the bind fails. Start it with `--endpoint tcp://127.0.0.1:*` and it prints the port that the system picked.
2. Change the heartbeat timeout `300ms` in `main` to `3000ms` and run with `--seconds 2`. `beta` does not expire in time and the last line says `no`.
3. Make the handler answer nothing: remove the line that assigns `controlResponse`. The server sends an error response with the reason BUSY, and the client gets `REJECTED` instead of `ANSWERED`.

## Where this is used

- `tests/test_ControlServer.cpp`: every answer of the server, the refused requests, the three outcomes of the client and the stale response.
- `tests/test_HeartbeatTracker.cpp`: expiry on a `MockClock`.
- `patterns/include/ControlServer.h`: every long-running program of the case studies has a `ControlServer`, and the end-to-end scripts stop their programs through it.
- Lectures: L046 (this example) and L062 (the ledger server, which has a control endpoint of the same kind).
