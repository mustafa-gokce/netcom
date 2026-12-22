# 51 Inherited Sockets

This example shows the tcp and ipc options of a server that runs under a supervisor and of a client inside a company
network: a listening socket that the supervisor opened and the server adopts with `ZMQ_USE_FD`, an ipc name in the
abstract namespace of Linux that no file stands for, the filters that refuse local peers by their user, group or
process and remote peers by their address, and a client that leaves the network through a SOCKS5 proxy with
`ZMQ_SOCKS_PROXY` and, in a build with the draft API, the login of RFC 1929. Abstract names and the credentials of a
local peer are features of Linux sockets: on Windows the example prints a skip line for them. The SOCKS5 step needs a
proxy, `tools/socks5_server.py`, and runs only with `--socks`. The program checks itself: every `PASS` line is a step
that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one
`FAIL`. `tools/run_examples.sh` runs it in every build, `tests/e2e/socks_proxy_test.sh` runs it with a supervisor and
two proxies.

## What you will learn

- How a supervisor opens the listening socket and a server adopts it with `ZMQ_USE_FD`, systemd socket activation.
- Why an abstract ipc name suits sidecars in one network namespace, and what `Peer-Address` says about a local peer.
- How `ZMQ_IPC_FILTER_UID`, `_GID` and `_PID` refuse local peers and `ZMQ_TCP_ACCEPT_FILTER` remote ones.
- How a client connects through a SOCKS5 proxy, with or without the user and password of RFC 1929.
- What `ZMQ_BACKLOG` and `ZMQ_IPV4ONLY` change.

## Before you start

1. Watch lecture L123 "Inherited sockets, local peers and SOCKS5: USE_FD, abstract ipc, filters" (section S023).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure and build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build build`
6. The program of this example is `build/netcom_example_51_inherited_sockets`. The login of the proxy needs the draft
   API, build it with `tools/run_draft_api_test.sh --build-dir build-drafts` for Step 5.

## Step 1: Run the example

Run `build/netcom_example_51_inherited_sockets`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
the supervisor listens on port 42639 with descriptor 4
ZMQ_USE_FD 4, last_endpoint tcp://127.0.0.1:42639
PASS last_endpoint names the port of the adopted socket
PASS every request over the adopted socket got its reply
round trip over ipc://@netcom-abstract (4), Peer-Address localhost:1000:1000:3949392
PASS every request over the abstract name got its reply
PASS the Peer-Address of ipc names the user, the group and the process of the client
ZMQ_IPC_FILTER_UID 1001: 0 replies, 7 ACCEPT_FAILED
PASS a client of user 1000 is refused by a filter of another user
PASS ZMQ_TCP_ACCEPT_FILTER 127.0.0.2 refuses 127.0.0.1 and serves the client from 127.0.0.2
skip the SOCKS5 step: give --socks HOST:PORT of tools/socks5_server.py
every step behaved as expected
```

The port, the descriptor, the user id, the process id and the count of refused connects differ from run to run.

## Step 2: Adopt the socket of a supervisor

Open `examples/51_inherited_sockets.cpp` and find `// the bind adopts the descriptor instead of opening a socket, libzmq
closes it with the REP`. Without `--fd` the example plays the supervisor itself: `ListeningSocket` of `apps/common`
binds `127.0.0.1` and a port of the system and listens, with the system calls of its platform. The REP sets `ZMQ_USE_FD`
to the descriptor before its bind; libzmq then takes that socket instead of opening one, and the text of the endpoint
only has to be a tcp endpoint: `last_endpoint` names the address and the port of the adopted socket. libzmq closes the
descriptor when the REP closes, so the owner releases it after the bind. A supervisor that binds a port below 1024 keeps
that privilege away from the server. `ZMQ_BACKLOG`, 100 by default, is the argument of `listen()` of a listener that
libzmq opens itself; an adopted socket keeps the backlog of its supervisor, libzmq calls neither `bind()` nor `listen()`
for it. `ZMQ_IPV4ONLY` 0 is the deprecated spelling of `ZMQ_IPV6` 1. Let `tools/inherit_socket.py` play the supervisor,
as systemd does with `LISTEN_FDS=1` and the first descriptor 3:

```
python3 tools/inherit_socket.py -- build/netcom_example_51_inherited_sockets --fd 3
```

```
listening on 127.0.0.1:46535, passed as descriptor 3
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
ZMQ_USE_FD 3, last_endpoint tcp://127.0.0.1:46535
PASS last_endpoint names the port of the adopted socket
PASS every request over the adopted socket got its reply
```

## Step 3: Serve an abstract name

Find `// an abstract name has no file, a crashed server leaves nothing behind`. `Endpoint::getAbstractIpcEndpoint()`
writes `ipc://@netcom-abstract`: the `@` puts the name into the abstract namespace of Linux, which belongs to the
network namespace, so two containers of one pod share it and nothing has to be removed after a crash. The
`Peer-Address` of an ipc connection is `localhost:UID:GID:PID`, the credentials of the client process that the kernel
reports with `SO_PEERCRED`; the example reads the user id from it for the next step.

## Step 4: Refuse local and remote peers

Find `// the filters are copied into the listener on the bind, so they are set first`. `ZMQ_IPC_FILTER_UID`,
`ZMQ_IPC_FILTER_GID` and `ZMQ_IPC_FILTER_PID` each add one id to a list; a peer passes when one of its ids is on a list.
A filter set after the bind does not reach the listener. A refused client sees its connection end right after the
connect and tries again, the listener reports `ACCEPT_FAILED` each time, and the request waits in the queue of the
client. `ZMQ_TCP_ACCEPT_FILTER` does the same for tcp by address: with `127.0.0.2` on the list, a client of `127.0.0.1`
is refused and one that connects from `127.0.0.2` is served. The ipc filters cannot be read back. libzmq 4.3.5 lists all
four as deprecated names that still work; the ZAP handler of lecture L054 is the current way to check a peer.

## Step 5: Leave the network through a SOCKS5 proxy

Start the proxy with a user and a password, then run the example of the draft build through it:

```
python3 tools/socks5_server.py --port 5554 --user alice --password secret &
build-drafts/netcom_example_51_inherited_sockets --socks 127.0.0.1:5554 --user alice --password secret
```

```
PASS every request through the SOCKS5 proxy 127.0.0.1:5554 got its reply, Peer-Address 127.0.0.1
every step behaved as expected
```

The proxy prints what it did:

```
listening on 127.0.0.1:5554, method user and password
greeting from 127.0.0.1:56580 offers 02, chosen 02
login of alice accepted
CONNECT 127.0.0.1:41913 from 127.0.0.1:56580, reply 00
closed 127.0.0.1:56580 after 156 bytes up and 127 bytes down
```

`SocketOptions::socksProxy` sets `ZMQ_SOCKS_PROXY`, and libzmq speaks RFC 1928 before ZMTP: the greeting, the
method, the `CONNECT` with the address and the port of the server, then the ZMTP bytes through the tunnel. With a user
name it offers only the method `02` and sends the login of RFC 1929; without one it offers only `00`, and a proxy that
wants a login answers `FF`. A refused login or `CONNECT` ends the connection, and libzmq tries again and again.
A client that is closed between a failed attempt and the next one, also when the proxy is down, aborts the process in
libzmq 4.3.5 with `Bad file descriptor (.../epoll.cpp:86)`: the example then prints its `FAIL` line and ends with the
status `134` instead of `1`.
`ZMQ_SOCKS_USERNAME` and `ZMQ_SOCKS_PASSWORD` are draft names of `zmq.h`, so netcom sets them only in a build with the
draft API and refuses a login in a stable build with `OPTION_FAILED`. The server sees the address of the proxy.

## Step 6: Ask for the usage

Run `build/netcom_example_51_inherited_sockets --help`. It prints the usage on the standard output and ends with the
exit code `0`:

```
usage: netcom_example_51_inherited_sockets [options]
  --help             print this usage text and exit
  --fd N             adopt the listening descriptor N that a supervisor passed, 3 with tools/inherit_socket.py, instead of opening one (0 to 1023, default 0)
  --socks HOST:PORT  SOCKS5 proxy of the socks step, tools/socks5_server.py, empty skips it
  --user NAME        user name of RFC 1929 for the proxy, draft API
  --password TEXT    password of RFC 1929 for the proxy, draft API
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `python3 tools/inherit_socket.py --port 5555 -- build/netcom_example_51_inherited_sockets --fd 3` while another
   program holds port 5555: what does the supervisor print, and does the example start?
2. Run the proxy without `--user` and the example with `--user`: what does the proxy print?
3. Set `ZMQ_BACKLOG` to 1, stop the accepts and connect ten clients: how many reach the queue of the kernel?

## Where this is used

- `tests/test_ApiTcpExtras.cpp`: the adopted descriptor and its close, the backlog and `ZMQ_IPV4ONLY` (the inverse of
  `ZMQ_IPV6`), the abstract name with the credential filters, the accept filter of tcp, and the bytes of RFC 1928
  that a STREAM socket reads as a proxy.
- `tests/test_DraftOptions.cpp`: the login of RFC 1929 read back and on the wire.
- `tests/e2e/socks_proxy_test.sh`: the example under `tools/inherit_socket.py` and through both proxies.
- Lecture: L123 (inherited sockets, local peers and SOCKS5).
