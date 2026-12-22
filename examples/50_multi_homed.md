# 50 Multi-Homed Host

This example serves one port on a host with two networks, a data network and a management network, and shows the tcp
options that such a host needs: a bind on one address or one interface by name, a client that connects from a chosen
source address, a client pinned to a network device with `ZMQ_BINDTODEVICE`, packets marked for the queues of the
network with `ZMQ_TOS`, and the draft `ZMQ_PRIORITY` that sets `SO_PRIORITY` for the queueing classes of Linux. The two
networks are two loopback addresses, `127.0.0.1` and `127.0.0.2`, so the example runs on any Linux host; inside the
multicast lab the data network is the dummy device `d0`. Devices and the type of service are options of Linux sockets:
on Windows the example prints a skip line for them. The program checks itself: every `PASS` line is a step that behaved
as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`.
`tools/run_examples.sh` runs it in every build.

## What you will learn

- How to bind a port on one address or one interface by name, and why two addresses of one host can bind the same port.
- How a client connects from a chosen source address, and what the server reads in `Peer-Address`.
- How `ZMQ_BINDTODEVICE` pins the connections of a socket to a device, and what a missing device does.
- Why `ZMQ_BINDTODEVICE` and `ZMQ_PRIORITY` did nothing in a libzmq built by CMake with `-std=c11`, and the fix.
- How `ZMQ_TOS` marks the packets that one socket sends with DSCP 46, Expedited Forwarding, and not those of its peer.
- Why netcom refuses a priority above 6: libzmq aborts the process on it without `CAP_NET_ADMIN`.

## Before you start

1. Watch lecture L122 "Multi-homed hosts: source addresses, interface binds, devices and ToS" (section S023).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure and build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build build`
6. The program of this example is `build/netcom_example_50_multi_homed`. The priority steps need the draft API, build it
   with `tools/run_draft_api_test.sh --build-dir build-drafts` for Step 6.

## Step 1: Run the example

Run `build/netcom_example_50_multi_homed`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
data network on tcp://127.0.0.1:5553, management network on tcp://127.0.0.2:5553
Peer-Address on the REP side: 127.0.0.2
PASS the client that connects from 127.0.0.2 shows that address
PASS the client pinned to lo got its reply
the client pinned to netcom0 retried 4 times in 500 ms
PASS the client pinned to a missing device got nothing and kept retrying
ZMQ_TOS of the PUSH reads back B8, of the PULL 00
PASS the PULL received 5 of 5 messages of the PUSH with ZMQ_TOS B8
PASS priority 6 opens in a draft build and is refused in a stable one
PASS priority 7 is refused by netcom before libzmq can abort on it
every step behaved as expected
```

In a stable build netcom also logs a warning on the standard error for each priority, because the option needs the
draft API. The count of retries depends on the reconnect interval of libzmq, 100 ms at first.

## Step 2: Bind each network on its own address

Open `examples/50_multi_homed.cpp` and find `// the data network and the management network bind the same port on
their own address`. A bind names an address, `tcp://127.0.0.1:5553`, an interface by name, `tcp://lo:5553`, or every
address, `tcp://*:5553`. libzmq resolves an interface name to the first IPv4 address of the device, so
`tcp://lo:*` binds `127.0.0.1`. Two sockets bind the same port without a conflict as long as their addresses differ:
the management network keeps `tcp://127.0.0.2:5553` while the data network has `tcp://127.0.0.1:5553`. A wildcard bind
of the same port would take both, and the second bind would fail with `EADDRINUSE`.

## Step 3: Connect from a source address

Find `// a client leaves from the address of the management network`. `Endpoint::getSourceTcpEndpoint()` writes
`tcp://127.0.0.2:0;127.0.0.1:5553`: the part before the semicolon is the source, the part after it the target, and the
source port `0` lets the system pick one. libzmq binds the connecting socket to the source before it connects, so the
packets leave from `127.0.0.2`, and the server reads that address from the `Peer-Address` property of the message.
`last_endpoint` of the client repeats the whole text with the semicolon.

## Step 4: Pin a client to a device

Find `// the device is set before the connect, libzmq pins every connection of the socket`.
`ZMQ_BINDTODEVICE` takes the name of a device of at most 15 characters and sets `SO_BINDTODEVICE` on every connection
of the socket; since Linux 5.7 a plain user may set it. A client pinned to `lo` reaches `127.0.0.1`. A client pinned
to `netcom0`, a device that the host lacks, fails every connect: the monitor shows `CONNECT_RETRIED` again and again,
and the request waits in its queue forever. The set itself succeeds, libzmq checks the name only when it connects.

libzmq tests whether the system has `SO_BINDTODEVICE` and `SO_PRIORITY` with small C programs in its CMake files, and
these programs are compiled with `-std=c11`, which hides both names without `_GNU_SOURCE`. A libzmq built that way
refuses every connect of a pinned socket with `ENOTSUP`, so the client retries forever even on `lo`. netcom's
`CMakeLists.txt` adds `-D_GNU_SOURCE` to `CMAKE_REQUIRED_DEFINITIONS` around `add_subdirectory(dep/libzmq)` on Linux,
and `platform.hpp` of the build then has `ZMQ_HAVE_SO_BINDTODEVICE` and `ZMQ_HAVE_SO_PRIORITY`.

## Step 5: Mark the packets of a socket

Find `// the PULL binds unmarked, the PUSH marks every packet it sends`. `ZMQ_TOS` writes the byte of the IPv4 header
that carries the DSCP in its upper six bits and the ECN in its lower two: `0xB8` is DSCP 46, Expedited Forwarding, the
class of voice and of other traffic that must not wait. Only the packets of the socket that set it are marked, from the
`SYN` of its connect on; the packets of the PULL, its greeting and its acknowledgements, keep the ToS `0x00`. Watch it
in the lab with the sniffer:

```
tools/multicast_lab.sh sniff lo -- build/netcom_example_50_multi_homed
```

```
TCP 127.0.0.1 -> 127.0.0.1 tos 0xB8 (DSCP 46) ttl 64 ports 56320 -> 41419 flags SYN bytes 0
TCP 127.0.0.1 -> 127.0.0.1 tos 0x00 (DSCP 0) ttl 64 ports 41419 -> 56320 flags SYN,ACK bytes 0
TCP 127.0.0.1 -> 127.0.0.1 tos 0xB8 (DSCP 46) ttl 64 ports 56320 -> 41419 flags ACK bytes 0
TCP 127.0.0.1 -> 127.0.0.1 tos 0x00 (DSCP 0) ttl 64 ports 41419 -> 56320 flags PSH,ACK bytes 10
...
TCP 127.0.0.1 -> 127.0.0.1 tos 0xB8 (DSCP 46) ttl 64 ports 56320 -> 41419 flags PSH,ACK bytes 10
TCP 127.0.0.1 -> 127.0.0.1 tos 0x00 (DSCP 0) ttl 64 ports 41419 -> 56320 flags ACK bytes 0
```

The PULL binds a port that the system picks, 41419 in this run, and the port of the PUSH differs from run to run too. A
message `sample 3` is 10 bytes on the wire, 2 bytes of ZMTP frame header and 8 of text. A RADIO of `udp://` ignores
`ZMQ_TOS`: example 43 with `--tos 184` sends datagrams with the ToS `0x00` (`tools/run_multicast_lab_test.sh` checks
both).

## Step 6: Set the priority of the connections

Find `// the priority is a draft option, netcom refuses a value that would abort the process`. `ZMQ_PRIORITY` is a draft
option: libzmq stores any value from 0 and sets `SO_PRIORITY` on each new connection in its I/O thread. The kernel
allows 0 to 6 to every user and a higher priority only with `CAP_NET_ADMIN`, and libzmq treats the refusal as a broken
invariant: it aborts the whole process. `SocketOptions::priority` therefore opens a socket with a priority up to 6 in a
draft build and refuses 7 and more with `OPTION_FAILED` and a warning. Run the example past that guard in the draft
build:

```
build-drafts/netcom_example_50_multi_homed --raw-priority 7
```

```
libzmq 4.3.5 curve=1 ipc=1 draft=1 tipc=1 pgm=0 norm=0 gssapi=0
ZMQ_PRIORITY 7 was stored, the I/O thread sets SO_PRIORITY on connect
Operation not permitted (/home/user/netcom/dep/libzmq/src/ip.cpp:212)
```

The path is the source directory of your clone. The exit code is `134`, the abort. Inside the lab the root of the user
and network namespace has `CAP_NET_ADMIN` over its own devices: `tools/multicast_lab.sh run --
build-drafts/netcom_example_50_multi_homed --raw-priority 7` delivers the message. In a stable build the option is
unknown and the set fails with `EINVAL`.

## Step 7: Ask for the usage

Run `build/netcom_example_50_multi_homed --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_50_multi_homed [options]
  --help             print this usage text and exit
  --address ADDRESS  address of the data network, 10.9.0.1 is d0 of the multicast lab (default 127.0.0.1)
  --device NAME      device of the pinned client, d0 in the lab (default lo)
  --port PORT        port of both networks (1024 to 65535, default 5553)
  --tos BYTE         ZMQ_TOS of the PUSH, 184 is 0xB8, DSCP 46 (0 to 255, default 184)
  --messages N       messages of the marked PUSH (1 to 100000, default 5)
  --raw-priority N   ZMQ_PRIORITY set past the guard of netcom for one push instead of the checks, above 6 it aborts without CAP_NET_ADMIN (0 to 15, default 0)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run the example in the lab with the data network on `d0`:
   `tools/multicast_lab.sh run -- build/netcom_example_50_multi_homed --address 10.9.0.1 --device d0`.
2. Pin the client to `d0` and keep the address `127.0.0.1`: does it connect?
3. Mark the PUSH with `--tos 46` and read the DSCP that the sniffer prints. Why is it not 46?

## Where this is used

- `tests/test_ApiTcpExtras.cpp`: the source address and its `Peer-Address`, the bind of an interface by name, a client
  pinned to `lo` and one pinned to a missing device, the type of service set and read back, and the options of a
  netcom `Socket`.
- `tests/test_DraftOptions.cpp`: `ZMQ_PRIORITY` set and read back, and a netcom `Socket` that applies 6 and refuses 7.
- `tools/run_multicast_lab_test.sh`: the ToS on the wire, the client pinned to `d0` and the abort at priority 7.
- Lecture: L122 (multi-homed hosts).
