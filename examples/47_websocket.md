# 47 WebSocket

This example carries ZeroMQ messages over `ws://`, the WebSocket transport of libzmq 4.3.5, so a client behind a
firewall that lets only HTTP through still reaches the service. The transport is part of the stable API: it needs
`ENABLE_WS=ON` in the libzmq build and nothing else, libzmq brings its own SHA-1 for the upgrade. The example is built
only in the WebSocket and the TLS test builds (`tools/run_websocket_test.sh`). It runs requests and replies and a
publication with a topic filter over `ws://127.0.0.1:5549/netcom`, shows what the server does with the path of the
endpoint, and sends a plain HTTP GET from a `STREAM` socket to read the monitor of a failed upgrade. With `--serve` it
answers `tools/zws_client.py`, a ZWS 2.0 client in Python with the standard library only. The program checks itself:
every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when
there is at least one `FAIL`. `tools/run_examples.sh` runs it in the WebSocket build and skips it with a line in every
other build.

## What you will learn

- How to probe the transport: `zmq_has("WS")` is `1`, the lower case `zmq_has("ws")` is `0`.
- How a `ws://` endpoint names the address, the port and a path, and why the path selects nothing on the server.
- That `last_endpoint` of a bind without a path ends with `/`.
- How ZWS 2.0 (RFC 45) puts one ZeroMQ frame into one binary WebSocket message with a flag byte in front.
- What the two subprotocols `ZWS2.0/NULL` and bare `ZWS2.0` change: the NULL handshake and the metadata.
- What the monitor of the server reports for a GET without the upgrade or with an unknown subprotocol.

## Before you start

1. Watch lecture L118 "WebSocket transport: ws:// in the stable build and the ZWS 2.0 frames" (section S022), and
   L027 for the monitor.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build libzmq with ws and every test and example, and run them: `tools/run_websocket_test.sh --build-dir build-ws`;
   on Windows `tools/run_websocket_test.ps1 --build-dir build-ws`.
6. The program of this example is `build-ws/netcom_example_47_websocket`.

## Step 1: Read the endpoint

Open `examples/47_websocket.cpp` and find `// this build must have ws`. `Capability::getCapabilityReport()` reads
`zmq_has("WS")` into `wsAvailable`; libzmq compares the name case-sensitively, so `"ws"` is unknown. The endpoint
comes from `Endpoint::getWebSocketEndpoint()`: `ws://127.0.0.1:5549/netcom`, the address, the port
`Settings::WEBSOCKET_PORT` and the path `Settings::WEBSOCKET_PATH`. The builder gives an empty text for a path that
does not start with `/`, and puts an IPv6 address into brackets.

## Step 2: Run the example

Run `build-ws/netcom_example_47_websocket`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
transports tcp inproc ipc ws tipc
PASS zmq_has("WS") is 1 in this build
PASS zmq_has("ws") is 0, the name is upper case
PASS last_endpoint of the REP is ws://127.0.0.1:5549/netcom
PASS the monitor of the REP started
Peer-Address on the REP side: 127.0.0.1, Socket-Type of the reply: REP
round trip over ws://127.0.0.1:5549/netcom (4)
PASS every request got its reply over ws
Peer-Address on the REP side: 127.0.0.1, Socket-Type of the reply: REP
PASS a REQ that asks for ws://127.0.0.1:5549/other reaches the same REP: the server reads no path
monitor ACCEPTED value 0x0000000E ws://127.0.0.1:5549/netcom
monitor HANDSHAKE_SUCCEEDED value 0x00000000 ws://127.0.0.1:5549/netcom
monitor HANDSHAKE_SUCCEEDED value 0x00000000 ws://127.0.0.1:5549/netcom
...
a STREAM sends: GET /netcom HTTP/1.1 without Upgrade
monitor ACCEPTED value 0x0000000E ws://127.0.0.1:5549/netcom
monitor HANDSHAKE_FAILED_PROTOCOL value 0x30000000 ws://127.0.0.1:5549/netcom
monitor DISCONNECTED value 0x0000000E ws://127.0.0.1:5549/netcom
PASS a plain GET gave HANDSHAKE_FAILED_PROTOCOL with ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED
PASS DISCONNECTED of that connection followed the failed handshake
a bind of ws://127.0.0.1:* reports ws://127.0.0.1:43685/
PASS last_endpoint without a path ends with /
the SUB of "fleet." received 10 of 10 and 0 of "arena."
PASS the SUB received every publication of its prefix and none of another one
every step behaved as expected
```

The lines in between are the closes of the two `REQ` sockets; their order against the GET differs from run to run.
A libzmq client offers `ZWS2.0/NULL,ZWS2.0` and the server chooses `ZWS2.0/NULL`, so the two peers run the NULL
handshake of ZMTP: the reply carries the `Socket-Type` of the server and the request the `Peer-Address` of the client.
The monitor reports `HANDSHAKE_SUCCEEDED` twice for such a connection, once for the upgrade and once for the NULL
handshake.

## Step 3: Read the path

Find `// requests over the endpoint, then over another path of the same port`. The second `REQ` asks for
`ws://127.0.0.1:5549/other` and reaches the `REP` of `/netcom` all the same: the server of libzmq 4.3.5 reads the path
of the upgrade request and never compares it. One port carries one socket, whatever path a client names; two services
need two ports, or a reverse proxy in front that routes by path. A bind without a path takes `/`, and
`last_endpoint` says so: `ws://127.0.0.1:43685/` with the port that the system picked for `*`.

## Step 4: Fail the upgrade

Find `// a plain GET without the upgrade fails the handshake`. A `STREAM` socket speaks raw TCP to the port of the
`REP` and sends `GET /netcom HTTP/1.1` without `Upgrade: websocket`. libzmq answers nothing and closes the connection,
and its monitor reports `HANDSHAKE_FAILED_PROTOCOL` with the value `0x30000000`, `ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED`,
then `DISCONNECTED`. An upgrade with a subprotocol that libzmq does not know, such as `ZWS3.0`, ends the same way;
`tests/test_TransportWebSocket.cpp` checks both.

## Step 5: Talk ZWS 2.0 from Python

Start the server in one terminal: `build-ws/netcom_example_47_websocket --serve 30`. In a second terminal run
`python3 tools/zws_client.py ws://127.0.0.1:5549/netcom ping`:

```
HTTP/1.1 101 Switching Protocols
Sec-WebSocket-Protocol: ZWS2.0
frames [(0, ''), (1, ''), (0, 'pong to ping')]
```

The client offers bare `ZWS2.0`, the subprotocol of a browser. There is no mechanism: each side sends one routing-id
frame, `(0, '')`, then the client sends the envelope of a `REQ`, an empty delimiter with the flag `0x01` (more) and
`ping` with the flag `0x00` (last). The reply comes back the same way. The server prints
`request "ping" Peer-Address none`: without a mechanism libzmq builds no metadata, so a message of a bare `ZWS2.0`
connection has no `Peer-Address` and no other property, and `zmq_msg_gets()` returns `NULL`. The example reads the
properties through `zmq_msg_gets()` for that reason, `message_t::gets()` of cppzmq throws.

Run `python3 tools/zws_client.py --protocol ZWS2.0/NULL ws://127.0.0.1:5549/netcom hello`. The client now runs the
NULL handshake and prints `command READY Socket-Type=REP`: a command is a message with the flag `0x02`. The server
prints `Peer-Address 127.0.0.1` this time. `--protocol ZWS3.0` ends with `the server refused the upgrade: closed`, and
`--plain-get` with `the server closed the connection after 0 bytes`; the server prints the monitor lines of both.

## Step 6: Dissect the bytes

Put `tools/hostile_relay.py` between the client and the server and write a byte log:
`python3 tools/hostile_relay.py --target 127.0.0.1:5549 --listen 127.0.0.1:5649 --bytes ws.log --duration 20`, run
the client against `ws://127.0.0.1:5649/netcom`, then `python3 tools/zmtp_dissect.py --websocket ws.log`. The
dissector prints the upgrade request and the response with their subprotocols, then every ZWS frame as a `FRAME` or a
`COMMAND` line, unmasked; the client masks every frame it sends, as RFC 6455 demands. A libzmq `REQ` through the relay
shows `COMMAND READY size=38 Socket-Type="REQ" Identity=""`, the same metadata as on `tcp://`.

## Step 7: Ask for the usage

Run `build-ws/netcom_example_47_websocket --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_47_websocket [options]
  --help           print this usage text and exit
  --port PORT      port of ws://127.0.0.1:PORT/netcom (1024 to 65535, default 5549)
  --serve SECONDS  serve tools/zws_client.py for that long instead of the checks (0 to 3600, default 0)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `python3 tools/zws_client.py --subscribe fleet. ws://127.0.0.1:5549/netcom` against a `PUB` of your own and
   read the subscription frame `00 01 66 6c 65 65 74 2e` in the byte log: libzmq's ws encoder has no `SUBSCRIBE`
   command, so a subscription is a message that starts with `01`.
2. Bind two `REP` sockets to `ws://127.0.0.1:5549/a` and `ws://127.0.0.1:5549/b` and read the error of the second
   bind.
3. Open `ws://127.0.0.1:5549/netcom` in the developer console of a browser with
   `new WebSocket('ws://127.0.0.1:5549/netcom', 'ZWS2.0')` and send `new Uint8Array([0])` as the routing-id frame.

## Where this is used

- `tests/test_TransportWebSocket.cpp`: the round trip through the `Socket` of netcom with the properties, the path
  that the server does not read, the `/` of a bind without a path, the topic filter, and the monitor events of a
  plain GET and of an unknown subprotocol.
- `tools/zws_client.py` and `tools/zmtp_dissect.py --websocket`: the client and the dissector of ZWS 2.0.
- `netcom_fleet_web`: the browser dashboard of fleetscope (L119) gets its data over the same transport.
- Lecture: L118 (the build, the endpoint, the frames and the monitor).
