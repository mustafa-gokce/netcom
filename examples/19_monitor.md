# 19 Monitor

This example watches the sockets of a connection through the netcom `Monitor`. A server and a client meet on the loopback interface and part again, and each of them prints the events that libzmq reports: `LISTENING`, `ACCEPTED`, `CONNECT_DELAYED`, `CONNECTED`, `HANDSHAKE_SUCCEEDED` and `DISCONNECTED`. Two more modes show the events that tell you why a connection does not work: a client that retries a connect that nobody answers, with the waiting time that doubles on every attempt, and a handshake that fails because the two sides speak different security mechanisms. The program ends with the exit code `1` when the events that the guide describes do not arrive.

## What you will learn

- What `zmq_socket_monitor` does: libzmq sends the events of one socket to an inproc `PAIR` socket as messages of two frames.
- How an event looks on the wire: a 16-bit event id and a 32-bit value in the first frame, the endpoint in the second.
- How netcom hides the two frames: `Monitor::readSocketEvent()` decodes them and `Monitor::onReceivedMessage()` tells a `MonitorHandler`.
- Which thread reads the events: the thread that owns the monitored socket, through its `Reactor`, because a socket belongs to one thread.
- How the events answer the question "why does my connect hang quietly": a wrong address gives `CONNECT_RETRIED` again and again, a wrong mechanism gives `HANDSHAKE_FAILED_PROTOCOL`.

## Before you start

1. Watch lecture L027 "The socket monitor: every event, connection state and mismatched pairs" (section S007).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_19_monitor`.

To build only this example, run `cmake --build build --target netcom_example_19_monitor`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the handler

Open `examples/19_monitor.cpp`. The two classes at the top exist for the example only, so their names start with `Mock`. Find `MockEventLog`. It derives from `MonitorHandler`, the class with one function, `onReceivedSocketEvent(const SocketEvent &)`. A `SocketEvent` holds the event type (`Definitions::SocketEventType`), the 32-bit value and the endpoint. `MockEventLog` only keeps the events in the order of their arrival, so the story can count them and print them. Nothing in the handler is thread-safe on purpose: it is called by the thread that runs the reactor, and that is the thread that owns the monitored socket.

## Step 2: Read the dispatcher

Find `MockEventDispatcher`. It is the `ReactorHandler` of the example: the reactor calls `onReceivedMessage(socketIndex, frames)` for every message that one of its sockets received, and the dispatcher hands the frames of each monitor socket to its `Monitor`. `Monitor::onReceivedMessage()` decodes the two frames and calls the handler, or warns and returns `false` when the frames hold no event. The dispatcher also keeps the bytes of the first frame of the first event as hex text, so you can see the layout of the wire.

## Step 3: Read the connection story

Find `runConnection`. The order of the calls matters:

1. `server.open()` creates the socket in this thread. The monitor can only watch an open socket.
2. `serverMonitor.open(server)` opens an inproc `PAIR` socket, calls `zmq_socket_monitor` on the handle of the server and connects the `PAIR` to the endpoint `inproc://server.monitor`. The start comes *before* `bind()`, because an event that happens before the monitor starts is never reported.
3. `reactor.addSocket(serverMonitor.getSocket())` lets the reactor read that `PAIR` socket, and `dispatcher.addMonitor()` tells the dispatcher which monitor belongs to its index. Someone must read it: libzmq sends every event with a blocking send, so a monitor that nobody reads stalls libzmq once its queue is full.
4. `server.bind()` makes the server listen. The `LISTENING` event follows, and its endpoint holds the port that the system picked, not the wildcard.
5. The client does the same with its own monitor and connects. The server reports `ACCEPTED` and `HANDSHAKE_SUCCEEDED`, the client reports `CONNECT_DELAYED`, `CONNECTED` and `HANDSHAKE_SUCCEEDED`.
6. `clientMonitor.close()` stops the monitor and `client.close()` ends the connection. The server reports `DISCONNECTED`.

`runUntil` polls the reactor in steps of 10 ms until a condition holds or the timeout of the story passes, ten seconds here. It never sleeps for a guessed time: it waits for the event that it needs.

## Step 4: Run the program

Run `build/netcom_example_19_monitor 2>/dev/null`. You get these lines, with another port and another number in the first line:

```
the server listens on tcp://127.0.0.1:33257
first event as bytes: 08 00 0B 00 00 00
server LISTENING tcp://127.0.0.1:33257
server ACCEPTED tcp://127.0.0.1:33257
server HANDSHAKE_SUCCEEDED tcp://127.0.0.1:33257
server DISCONNECTED tcp://127.0.0.1:33257
client CONNECT_DELAYED tcp://127.0.0.1:33257
client CONNECTED tcp://127.0.0.1:33257
client HANDSHAKE_SUCCEEDED tcp://127.0.0.1:33257
```

Run `echo $?`. It prints `0`.

## Step 5: Understand the output

- `first event as bytes: 08 00 0B 00 00 00` is the first frame of the `LISTENING` event. The first two bytes are the event id `0x0008` in the byte order of your computer (a little-endian PC writes the low byte first). The last four bytes are the value, here `0x0000000B`: for the events of a connection it is the file descriptor of the socket, so your number differs. The second frame, the endpoint, is not part of the line.
- `CONNECT_DELAYED` comes first on the client: the connection is not ready yet, and libzmq says so before it connects. `CONNECTED` means that the TCP connection is up. `HANDSHAKE_SUCCEEDED` means that the ZMTP handshake is done, and only now does the connection carry messages. A test that sends right after `CONNECTED` may be too early.
- The server lines follow the same path: `ACCEPTED` for the TCP connection, `HANDSHAKE_SUCCEEDED` for the handshake. `DISCONNECTED` is the loss of the connection, whatever the reason.
- The order of the lines of one socket is fixed. The two sockets are read by the same reactor, so the program prints the server lines first and the client lines second, and the order *between* the sockets is not part of the story.

## Step 6: Watch the reconnect intervals

Run `build/netcom_example_19_monitor tcp://127.0.0.1:1 2>/dev/null`. Port 1 is a port that nobody serves, so every attempt fails:

```
the client connects to tcp://127.0.0.1:1 with a reconnect period of 50 ms up to 400 ms
client CONNECT_DELAYED tcp://127.0.0.1:1
client CLOSED tcp://127.0.0.1:1
client CONNECT_RETRIED (next attempt in 50 ms) tcp://127.0.0.1:1
client CONNECT_DELAYED tcp://127.0.0.1:1
client CLOSED tcp://127.0.0.1:1
client CONNECT_RETRIED (next attempt in 100 ms) tcp://127.0.0.1:1
client CONNECT_DELAYED tcp://127.0.0.1:1
client CLOSED tcp://127.0.0.1:1
client CONNECT_RETRIED (next attempt in 200 ms) tcp://127.0.0.1:1
client CONNECT_DELAYED tcp://127.0.0.1:1
client CLOSED tcp://127.0.0.1:1
client CONNECT_RETRIED (next attempt in 400 ms) tcp://127.0.0.1:1
client CONNECT_DELAYED tcp://127.0.0.1:1
client CLOSED tcp://127.0.0.1:1
client CONNECT_RETRIED (next attempt in 400 ms) tcp://127.0.0.1:1
the waits grew up to the longest reconnect period
```

This is the answer to "my connect hangs and nothing happens": `connect()` returns at once and libzmq tries again in the background. The value of `CONNECT_RETRIED` is the time until the next attempt. It starts at `reconnectPeriod` (50 ms here, 100 ms by default in `Settings`), doubles on every failure and stops growing at `reconnectMaximumPeriod` (400 ms here, 5 s by default). The program checks that no wait is shorter than the one before and none is longer than the maximum. On Windows a refused attempt takes about two seconds, so the lines come more slowly there, and this story waits up to thirty seconds.

## Step 7: Watch a failed handshake

Run `build/netcom_example_19_monitor mismatch 2>/dev/null`. A client that insists on the PLAIN mechanism meets a server with the NULL mechanism:

```
server LISTENING tcp://127.0.0.1:40973
server ACCEPTED tcp://127.0.0.1:40973
server HANDSHAKE_FAILED_PROTOCOL (mechanism mismatch) tcp://127.0.0.1:40973
server DISCONNECTED tcp://127.0.0.1:40973
```

The TCP connection is accepted, the handshake fails, and libzmq closes the connection. Without a monitor the client sees nothing but a connection that never becomes ready; a monitor on the client reports the same event with the same error code. The value of `HANDSHAKE_FAILED_PROTOCOL` is an error code of libzmq, here `ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH`. The events `ACCEPT_FAILED`, `CLOSE_FAILED` and `HANDSHAKE_FAILED_NO_DETAIL` exist too; this example does not trigger them.

## Step 8: Ask for the usage

Run `build/netcom_example_19_monitor --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_19_monitor [options] [mismatch | ENDPOINT]
  --help  print this usage text and exit
  Without arguments a server and a client meet and part, and both print their events.
  mismatch lets a PLAIN client meet a NULL server, the handshake fails.
  A TCP ENDPOINT, such as tcp://127.0.0.1:1, lets a client retry a connect that nobody answers.
```

An unknown option or argument, such as `build/netcom_example_19_monitor --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Start the monitor with a mask. Change `serverMonitor.open(server)` to `serverMonitor.open(server, Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPTED))`. The server then reports `ACCEPTED` and nothing else, and after ten seconds of waiting for `LISTENING` the program ends with the exit code `1`.
2. Move `serverMonitor.open(server)` behind `server.bind(...)`. The `LISTENING` event is gone, because the monitor started after it happened.
3. Call `build/netcom_example_19_monitor tcp://127.0.0.1:1` and change `reconnectMaximumPeriod` in `getExampleOptions` to `100`. The waits stop at 100 ms, and the check at the end still holds.
4. In `runMismatch`, remove the `mechanismType` and the credentials of the client. The handshake now succeeds, and after ten seconds of waiting for a failure the program ends with the exit code `1`.

## Where this is used

- `tests/test_Monitor.cpp`: the decoding of the two frames, every event of this story as a test through a `Reactor`, and the thread rules of the monitor.
- `tests/test_SleepFree.cpp`: a test that waits for `HANDSHAKE_SUCCEEDED` instead of sleeping for a guessed time after a connect.
- `tests/test_ApiMonitor.cpp`: the raw events of the libzmq C API and the doubling reconnect intervals, without the netcom classes.
- `tests/test_ApiSocketPairs.cpp`: the compatibility matrix of socket types, where an invalid pair fails in the handshake.
- Lectures: L027 (this example), L028 (tests wait for monitor events instead of sleeping) and L024 (reconnect and heartbeats on a dead peer).
