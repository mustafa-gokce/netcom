# 53 Draft Presence

This example tracks who is in a game lobby without heartbeats: a `ROUTER` with `ZMQ_ROUTER_NOTIFY` reads an empty
message under the routing id of every player that connects or leaves. It then sends a hello on every connection with
`ZMQ_HELLO_MSG`, lets libzmq tell a client that its connection dropped with `ZMQ_HICCUP_MSG` and tell a server that an
accepted client left with `ZMQ_DISCONNECT_MSG`, and makes a client give up on a refused connect with
`ZMQ_RECONNECT_STOP`. Every option is a draft option of libzmq 4.3.5, so the example is built only with the draft API.
The lobby and the players are `Socket` objects of netcom, the options are fields of `SocketOptions`. The program checks
itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is
`1` when there is at least one `FAIL`.

## What you will learn

- How `ZMQ_ROUTER_NOTIFY` with `ZMQ_NOTIFY_CONNECT` and `ZMQ_NOTIFY_DISCONNECT` turns connects and disconnects into
  messages, and why such a message looks like an empty message of the peer.
- Which socket types send `ZMQ_HELLO_MSG`, `ZMQ_DISCONNECT_MSG` and `ZMQ_HICCUP_MSG`, and that the other types accept the
  options and do nothing.
- How `ZMQ_RECONNECT_STOP_CONN_REFUSED` ends the retries of a client whose server is not there.
- Which message properties a peer carries, and why `ZMQ_MSG_PROPERTY_ROUTING_ID` finds nothing in libzmq 4.3.5.
- What presence by notification can not see: a peer whose application thread hangs, only an application heartbeat does.

## Before you start

1. Watch lecture L125 "Presence without heartbeats: ROUTER_NOTIFY, hello, disconnect and hiccup" (section S024).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build the draft API build once: `tools/run_draft_api_test.sh --build-dir build-drafts`. The script sets
   `NETCOM_TEST_DRAFT_API=ON` for CMake; a later `cmake --build build-drafts` needs the same variable in its
   environment, because CMake reads it again whenever it configures.
6. The program of this example is `build-drafts/netcom_example_53_draft_presence`.

## Step 1: Run the example

Run `build-drafts/netcom_example_53_draft_presence`. The log lines of the sockets are left out here:

```
libzmq 4.3.5 curve=1 ipc=1 draft=1 tipc=1 pgm=0 norm=0 gssapi=0
PASS the lobby ROUTER opens with ZMQ_ROUTER_NOTIFY 3 and binds
presence: P1 joined
presence: P2 joined
presence: P3 joined
PASS the lobby read three notifications [P1][], [P2][] and [P3][]
PASS the move of P3 has Identity P3, Socket-Type DEALER and Peer-Address 127.0.0.1, Routing-Id is empty
presence: P2 left
PASS the lobby read [P2][] when P2 closed, P1 and P3 stay
PASS the server reads [D1][hello] on the connect
PASS the client reads [hiccup] when the server closed
PASS a new server on port 35047 reads [D1][hello] again
PASS the server reads [D1][bye] when the client closed
PASS ZMQ_HICCUP_MSG on a ROUTER and ZMQ_HELLO_MSG on a PUB are accepted with 0
without ZMQ_RECONNECT_STOP over 600 ms: CONNECT_DELAYED 4, CONNECT_RETRIED 4, CLOSED 4
PASS without the option the refused connect retries at least twice
with ZMQ_RECONNECT_STOP_CONN_REFUSED: CONNECT_DELAYED 1, CONNECT_RETRIED 0, CLOSED 1
PASS with ZMQ_RECONNECT_STOP_CONN_REFUSED the counts are 1, 0 and 1
every step behaved as expected
```

## Step 2: Watch the lobby

Open `examples/53_draft_presence.cpp` and find `// the lobby ROUTER announces every connect and every disconnect`.
`routerNotify` of `SocketOptions` becomes `ZMQ_ROUTER_NOTIFY` with the mask `ZMQ_NOTIFY_CONNECT | ZMQ_NOTIFY_DISCONNECT`,
3; a larger mask is refused with `EINVAL`, and so is the option on any socket type but `ROUTER`. Every connect arrives
as two frames, the routing id of the player and an empty frame. The notification has no flag: an empty message that a
player sends itself looks the same, so a protocol that uses presence never sends an empty message of its own. The
lobby keeps its own list of the players and removes `P2` when `[P2][]` arrives a second time.

Compare it with the jobq broker of L044 and L075: a worker announces itself with `READY` and stays alive by heartbeats.
A notification costs no traffic, but it only reports the TCP connection. The ZMTP heartbeats that netcom sockets send by
default drop the connection of a frozen process. A process whose application thread hangs keeps its connection open and
stays present; only a heartbeat of the application finds it, so a lobby that must notice a hung player keeps one.

## Step 3: Read the properties of a message

Find `A message of a player carries its socket type and its address as properties.`. `zmq_msg_gets` reads the
properties that the handshake and the engine attached to a received frame: `Socket-Type` is `DEALER`, `Peer-Address` is
`127.0.0.1`. The draft name `ZMQ_MSG_PROPERTY_ROUTING_ID` is `"Routing-Id"`, but libzmq 4.3.5 stores the property under
its wire name `Identity` (`src/mechanism.cpp`, the `ZMTP_PROPERTY_IDENTITY` of the `READY` command), and its lookup only
maps the old name to the new one, so `Routing-Id` gives a null pointer and `Identity` gives `P3`. The example reads every
property through a helper that turns the null pointer into an empty text, because cppzmq's `message_t::gets` throws on
it. `ZMQ_MSG_PROPERTY_USER_ID` exists only when a ZAP handler set a user id (L054).

## Step 4: Hello, hiccup and disconnect

Find `// the client greets every connection and hears from libzmq when its connection drops`. The client is a `DEALER`
with `helloMessage` and `hiccupMessage`, the server a `ROUTER` with `disconnectMessage`:

1. On the connect libzmq sends the hello as the first message of the client, the server reads `[D1][hello]`.
2. The server closes. The client's engine fails and libzmq puts `hiccup` into the client's inbox before any reconnect.
3. A new server binds the same port, the client reconnects and the hello goes out again: `[D1][hello]`.
4. The client closes. The server reads `[D1][bye]`, a message that the client never sent: libzmq made it.

The sources say which types use each option: the hello on `ROUTER`, `DEALER`, `CLIENT`, `SERVER` and `PEER`, the
disconnect message on the accepting side of `ROUTER`, `SERVER` and `PEER`, the hiccup on the connecting side of
`DEALER`, `CLIENT` and `PEER`. Any other type accepts the bytes, returns 0 and never sends them; the step with a
`ROUTER` and a `PUB` shows the return of 0.

## Step 5: Stop the retries

Find `// without the option the client retries every reconnect period`. A client connects to a port that nobody
listens on, with a reconnect period of 50 ms that netcom's `reconnectMaximumPeriod` doubles up to its maximum. Without
the option every refusal is a `CLOSED` and a `CONNECT_RETRIED`, the client tries for ever. With
`ZMQ_RECONNECT_STOP_CONN_REFUSED` the first refusal ends the connect: one `CONNECT_DELAYED`, one `CLOSED`, no retry. A
command-line client that must report a missing server at once uses it. The flag does not act on ipc: an ipc client keeps
retrying. `ZMQ_RECONNECT_STOP_HANDSHAKE_FAILED` ends the connect after a failed handshake, and
`ZMQ_RECONNECT_STOP_AFTER_DISCONNECT` ends a refused ipc connect once the socket has disconnected an endpoint; libzmq
4.3.5 never initialises the flag behind it, so the last one may stop a connect early,
`tests/test_DraftPresence.cpp` shows the safe use.

## Step 6: Ask for the usage

Run `build-drafts/netcom_example_53_draft_presence --help`. It prints the usage on the standard output and ends with
the exit code `0`:

```
usage: netcom_example_53_draft_presence [options]
  --help         print this usage text and exit
  --window MSEC  time of each connect to the closed port in the reconnect stop step (100 to 10000, default 600)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run the example with `--window 3000`: how many retries does the client make without the option, and why not 60?
2. Send an empty message from `P1` to the lobby: how would the lobby tell it from a notification?
3. Stop a player with `kill -STOP` in a two-process version of the lobby: does the lobby notice?

## Where this is used

- `tests/test_DraftPresence.cpp`: the notify values, the hello, disconnect and hiccup messages, the socket types that
  ignore them, the reconnect stop with each of its values, the property names and the fields of `SocketOptions`.
- `transport/src/SocketOptionsDraft.cpp`: the fields `routerNotify`, `helloMessage`, `disconnectMessage`,
  `hiccupMessage` and `reconnectStop`; a stable build refuses them in `transport/src/SocketOptionsStable.cpp`.
- Lecture: L125 (presence without heartbeats).
