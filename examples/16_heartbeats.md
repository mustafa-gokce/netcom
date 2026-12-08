# 16 Heartbeats

This example shows three things that decide how fast a ZeroMQ program notices a dead peer, all on the loopback interface in one process. First, a *handshake timeout*: a server drops a TCP peer that never sends the ZMTP greeting. Second, *heartbeats*: a DEALER with a heartbeat period of 100 ms and a timeout of 300 ms drops a peer that completed the handshake and then went dead, although the program sends no message at all. Third, the control case: a live peer that is silent for a full second keeps its connection, because the heartbeats are answered. With the words `server` and `client` the same options run between two terminals, for a test with the hostile relay.

## What you will learn

- What a ZMTP heartbeat is: the PING command that a peer sends after `heartbeatPeriod`, and the `heartbeatTimeout` within which some traffic, normally the PONG, must come back.
- Why TCP alone does not tell a program that a peer is dead (a half-open connection stays "up" for hours) and how heartbeats find it, with the short values of this example in under a second.
- What `handshakeTimeout` limits: the time that a new connection may take to finish the ZMTP handshake, which stops a client that connects and says nothing from holding a slot for ever.
- How to read the ZMTP bytes of the handshake: the 64-byte greeting and the READY command, written by hand into a STREAM socket.
- Why a live but silent peer is no problem: the I/O thread of libzmq answers PING commands without the application.

## Before you start

1. Watch lecture L024 "Dead peers: reconnect, ZMTP heartbeats, TCP keepalive and handshake limits" (section S007).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_16_heartbeats`.

To build only this example, run `cmake --build build --target netcom_example_16_heartbeats`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the options

Open `examples/16_heartbeats.cpp` and find `getHeartbeatOptions`. Three `SocketOptions` fields drive the heartbeats: `heartbeatPeriod` (100 ms) is the time between two PING commands, `heartbeatTimeout` (300 ms) is how long the sender waits for *any* traffic after a PING, and `heartbeatTimeToLive` (300 ms) is what the sender tells the peer: "drop me if you hear nothing from me for this long". The defaults of netcom are 1 second, 3 seconds and 3 seconds (`Settings::HEARTBEAT_PERIOD_MSEC` and its two neighbours). The example uses short values so that it ends in two seconds; a production value should be longer than the pauses of your network.

## Step 2: Read experiment 1, the silent TCP peer

Find `runHandshakeTimeout`. A ROUTER socket with `handshakeTimeout = 300 ms` is the server. A STREAM socket plays a *raw TCP client*: it connects and sends nothing. A ZMTP server expects the greeting first, so after 300 ms it closes the connection. The STREAM socket reports that as a second empty message (the first one was the connect). The program measures the time between the two and checks that it is not below the timeout.

## Step 3: Read experiment 2, the dead peer

Find `runDeadPeer`. A STREAM socket binds a port and plays a peer that speaks ZMTP by hand. When the DEALER connects, the fake peer answers at once with `getGreeting()` and `getReadyCommand("ROUTER")` in one message.

`getGreeting()` builds the 64 bytes of a ZMTP 3.1 greeting: the signature `FF 00 00 00 00 00 00 00 01 7F`, the version `03 01`, the mechanism `NULL` padded to 20 bytes, the as-server byte and 31 bytes of filler. Version 3.1 is the version of RFC 37, which defines the PING and PONG commands, so a peer that answers heartbeats greets with it. The as-server byte is `00`, because the NULL mechanism has no server side. `getReadyCommand()` builds a command frame: the flag byte `04` (command), the size, the name `READY` and the property `Socket-Type`. The DEALER accepts a ROUTER peer, finishes the handshake and sends its own READY.

Then the fake peer *never sends a byte again*. After 100 ms the DEALER sends a PING command, and the fake peer sees it: the program looks for the text `PING` in the bytes it received. Nobody answers. After the heartbeat timeout of 300 ms the DEALER drops the connection, and the STREAM socket reports a disconnect. No application message was sent in either direction after the handshake: only the heartbeat found the dead peer.

## Step 4: Read experiment 3, the live peer

Find `runLivePeer`. A real ROUTER and a real DEALER with the same options connect, and the DEALER sends `hello`. The ROUTER puts a routing id of its own in front of every message, and `receiveRoutingId()` keeps it. The program waits for one full second without sending anything, which is longer than the period and the timeout together, and the ROUTER must see nothing in that time. Then the DEALER sends `still here`. Find `// a reconnect would have given the connection a new routing id`: a failed heartbeat would have dropped the connection, the DEALER would have reconnected, and the ROUTER would have named the new connection with a new routing id. The same routing id on both messages proves that the first connection survived the silence.

## Step 5: Run the self-test

Run `build/netcom_example_16_heartbeats 2>/dev/null`. You get these lines (the times vary by a few milliseconds):

```
experiment 1: a peer that never greets
the raw peer is connected and stays silent
the server dropped the silent peer after 300 ms, its handshake timeout is 300 ms
experiment 2: a peer that greets and then goes dead
the fake peer greeted the dealer and went dead
the fake peer saw a PING after 100 ms and does not answer
the dealer dropped the dead peer after 400 ms without any message to send, its heartbeat timeout is 300 ms
experiment 3: a peer that is alive but silent
no message for 1000 ms, the heartbeats ran in the background
the message arrived on the same connection: yes
```

Run `echo $?`. It prints `0`. The whole run takes about two seconds.

## Step 6: Understand the output

- `after 300 ms` in experiment 1 is the handshake timeout at work. Without it a connection like this one stays for ever.
- `PING after 100 ms` is `heartbeatPeriod`; `dropped ... after 400 ms` is the period plus the timeout. The detection time of a dead peer is at most *about period + timeout*, and a longer period means fewer packets but a slower alarm.
- In experiment 3 the answer comes from the I/O thread of the other socket. The ROUTER never called `receive()` during the silence, yet it answered every PING. That is why the heartbeat finds a silent machine, network or stopped *process*, not a *busy* application whose receive queue has room.

## Step 7: Run the server and the client in two terminals

The same options run between two programs. In terminal 1 run `build/netcom_example_16_heartbeats server --port 5600 --seconds 30`. It prints `Started the heartbeat server on tcp://127.0.0.1:5600` and echoes every message. In terminal 2 run `build/netcom_example_16_heartbeats client tcp://127.0.0.1:5600 --seconds 20`. The client sends a message every half second, prints each reply and prints the events of its socket monitor, each with the time since the start:

```
event after 0 ms: CONNECTED tcp://127.0.0.1:5600
event after 0 ms: HANDSHAKE_SUCCEEDED tcp://127.0.0.1:5600
reply: message 1
```

Find `runClient`. The monitor is the C function `zmq_socket_monitor`: libzmq binds an inproc PAIR and sends every event of the mask to it, and the client reads the events with a PAIR of its own, in the same poll as the replies. `readEvent()` takes the 16-bit event id from the first frame and the endpoint from the second. Lecture L027 wraps all of this in the `Monitor` class of netcom.

Now put the hostile relay between them. Start `python3 tools/hostile_relay.py --target 127.0.0.1:5600 --listen 127.0.0.1:5601 --profile blackhole --after 5 --until 12` and point the client at port 5601. After 5 seconds the relay swallows every byte and closes nothing. Within about 400 ms, the heartbeat period plus the timeout, the client prints `DISCONNECTED`; the time to live in the last PING of the server can run out in the client before its own timeout does. The client schedules a reconnect at once, and after the first wait of 100 ms the TCP connection to the relay opens (`CONNECTED`). No handshake can finish inside the hole: the handshake timeout of 5 seconds ends that try with `HANDSHAKE_FAILED_NO_DETAIL` and the client tries again. When the hole ends at second 12 the relay resets the try that is still open, the next try prints `HANDSHAKE_SUCCEEDED`, and the replies continue, also those of the messages that the DEALER queued during the hole. Add `--bytes relay.bytes` to the relay and run `python3 tools/zmtp_dissect.py relay.bytes | grep -E "PING|PONG"` to see the commands on the wire.

## Step 8: Ask for the usage

Run `build/netcom_example_16_heartbeats --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_16_heartbeats [options] [server | client ENDPOINT]
  --help       print this usage text and exit
  --port PORT  port of the server, 0 lets the system pick it (0 to 65535, default 0)
  --seconds N  run time of the server or the client in seconds (1 to 86400, default 10)
  Without arguments the example runs three experiments on the loopback interface.
```

An unknown option or argument, such as `build/netcom_example_16_heartbeats --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change `heartbeatTimeout = 300ms` to `heartbeatTimeout = 1000ms` in `getHeartbeatOptions`. Experiment 2 now needs about 1.1 seconds to find the dead peer, and its line says `its heartbeat timeout is 1000 ms`, because the program prints the option. The check at its end follows the option too: the drop must come at least the timeout, less a margin of 50 ms, after the PING.
2. Set `heartbeatPeriod` to zero. The DEALER sends no PING at all and never drops the silent peer: experiment 2 ends with the warning `The heartbeats did not find the dead peer` and the exit code `1` after its 5 seconds. Heartbeats are off by default in libzmq, and netcom turns them on.
3. Change `handshakeTimeout = 300ms` in `runHandshakeTimeout` to `1000ms`. The drop comes after a second.

## Where this is used

- `tests/test_ApiHeartbeat.cpp`: the heartbeat and keepalive options set and read, and the handshake timeout of a STREAM peer.
- `tools/hostile_relay.py` and `tools/zmtp_dissect.py`: the relay with the `blackhole` profile and the dissector of the bytes.
- `HeartbeatTracker` (example 33) adds the application level: a peer that is silent for the peer deactivation period is gone, whatever TCP says.
- Lectures: L024 (this example), L027 (the monitor events of the client) and L046 (heartbeat and control).
