# Multicast

This document describes how netcom sends one datagram to every interested host: the groups and ports of the
repository, IGMP and the reach of a datagram, the endpoint forms of the multicast transports of libzmq 4.3.5 and the
lab that tests all of them without a real network. It is the source of the lectures L110 to L117.

## 1. Groups, IGMP and TTL

A multicast sender sends one datagram to a group address, and the network copies it to every host that joined the
group. A stadium with a wall of 400 screens sends a game snapshot once, not 400 times: the cost of the sender and of
its link stays the cost of one receiver.

| Range | Scope | Use in netcom |
|---|---|---|
| `224.0.0.0/24` | link-local, never routed: `224.0.0.1` all hosts, `224.0.0.22` the IGMPv3 reports | none, the kernel sends the reports |
| `239.0.0.0/8` | administratively scoped (RFC 2365), the private range of multicast | the route of the lab |
| `239.192.0.0/14` | organisation-local scope inside `239.0.0.0/8` | the groups `239.192.20.0/24` of the table in section 2 |

- **Joining** a group is a local decision of a receiver. The kernel sends an IGMP membership report (IGMPv3 type
  `0x22` to `224.0.0.22`, TTL 1, ToS `0xC0`) and lists the group in `/proc/net/igmp`, in host byte order:
  `239.192.20.1` is `0114C0EF` there.
- **Snooping switches** read the reports and send a group only to the ports with members. A switch without snooping
  floods every group to every port, so a busy group loads every host of the segment.
- **TTL** is the reach of a datagram: every router decrements it and drops the datagram at zero. TTL 1, the default of
  the kernel and of `ZMQ_MULTICAST_HOPS`, keeps a datagram on its own segment. A border router keeps `239.192.x.y`
  inside the site whatever the TTL only when it is configured with that scope boundary (RFC 2365).
- **No delivery promise.** UDP multicast loses what the network drops, and nothing tells the sender or the receiver.
  PGM and NORM repair losses with NAKs, the lectures L114 to L116 build them.

## 2. Ports and groups

The data ports 5540 to 5555 and the control ports 5650 to 5656 were free in netcom 1.4.0. `Settings.h` holds every
value of the table, and `tests/test_Settings.cpp` checks that each is unique and in its range.

| Port | Group | User | Lecture |
|---|---|---|---|
| 5540 | `239.192.20.1` | example 43, RADIO and DISH | L111 |
| 5541 | | example 44, DGRAM gateway, unicast | L112 |
| 5542 to 5545 | `239.192.20.2` | `netcom_arena_lanfeed`, one port per room node, `--node N` uses 5541 + N; its recovery `ROUTER` has the same number over TCP | L113 |
| 5546 | `239.192.20.3` | example 45, epgm | L114 |
| 5547 | `239.192.20.4` | example 46, norm | L116 |
| 5548 | `239.192.20.5` | `netcom_fleet_floor`, epgm | L117 |
| 5549 to 5554 | | the WebSocket, VMCI, TIPC and multi-homed examples and programs of S022 and S023 | L118 to L123 |
| 5555 | | `netcom_fleet_lvc`, the XPUB of the draft last value cache (draft API build) | L126 |
| 5650 | | control of `netcom_arena_lanfeed` | L113 |
| 5651 | | control of `netcom_fleet_floor` | L117 |
| 5652 to 5656 | | control of the programs of S022 and later, 5656 spare | |

The groups never leave the host or the lab: the organisation-local scope belongs inside a site, and TTL 1 keeps
them on their segment.

## 3. Endpoint forms and socket types

| Transport | Endpoint | Built by | Socket types |
|---|---|---|---|
| udp | `udp://127.0.0.1;239.192.20.1:5540`, `udp://239.192.20.1:5540` without an interface | `Endpoint::getMulticastEndpoint(TransportType::UDP, ...)` | `DISH` and `DGRAM` bind, only `RADIO` connects (draft API) |
| udp, unicast | `udp://127.0.0.1:5541`, `udp://*:5541` binds every interface | `Endpoint::getUdpEndpoint` | the same |
| epgm | `epgm://127.0.0.1;239.192.20.3:5546` | `Endpoint::getMulticastEndpoint(TransportType::EPGM, ...)` | `PUB`, `XPUB`, `SUB`, `XSUB` |
| pgm | `pgm://10.9.0.1;239.192.20.3:5546` | `Endpoint::getMulticastEndpoint(TransportType::PGM, ...)` | the same, and `CAP_NET_RAW` |
| norm | `norm://7,lo;239.192.20.4:5547`, node id 7 | `Endpoint::getNormEndpoint` | the same (draft options) |

- Every other socket type fails the bind and the connect with `ENOCOMPATPROTO`: a `PUB` on udp, a `RADIO` that binds,
  a `DISH` that connects, a `REP` or a `PULL` on pgm, epgm or norm.
- On pgm, epgm and norm a bind is a connect: both join the group, there is no listener and no peer.
- The interface of udp is an address, a name such as `lo` or nothing; without one the kernel follows its multicast
  route. For pgm and epgm `getMulticastEndpoint` takes the IPv4 address of the interface only and returns an empty text
  for a name or an empty interface: by name OpenPGM skips loopback devices, so `lo` fails with `EINVAL`, and without an
  interface it picks one itself. NORM takes a name.
- `Endpoint::isMulticastEndpoint` accepts udp, pgm, epgm and norm with a group of `224.0.0.0/4` and a port, and
  `Endpoint::getTransportType` names the transport of any scheme of libzmq 4.3.5 (`tcp`, `inproc`, `ipc`, `udp`,
  `pgm`, `epgm`, `norm`, `ws`, `wss`, `tipc`, `vmci`).

## 4. The lab

`tools/multicast_lab.sh` runs a command in an unprivileged user and network namespace that never touches a real NIC:

- `lo` is up, and the dummy device `d0` has the multicast flag and the address `10.9.0.1/24`.
- The route `239.0.0.0/8 dev d0` sends a group without an interface to `d0`, as the default route of a host sends it to
  its NIC. `--no-route` leaves it out, then a send to a group without an interface fails in silence.
- `d0` stands for the NIC of a real host and drops what it sends; a receiver of the same host gets the copy that the
  kernel loops back. `--loss PERCENT` drops packets of `lo` with netem.
- The user who starts the lab is the root of the namespace, with `CAP_NET_ADMIN` and `CAP_NET_RAW` over its own
  devices only: `tc`, raw pgm and the sniffer work inside, the devices and routes of the host stay as they are.

The lab never uses the real NIC: a group that leaves the host can reach every host of the segment, a snooping switch
learns it, and a test would depend on the network it runs in. Every run of the script makes a new namespace that
disappears with its command.

```
$ tools/multicast_lab.sh show
devices:
lo               UNKNOWN        127.0.0.1/8 ::1/128
d0               UNKNOWN        10.9.0.1/24 fe80::f004:3fff:fe5b:353c/64
routes:
10.9.0.0/24 dev d0 proto kernel scope link src 10.9.0.1
239.0.0.0/8 dev d0 scope link
```

`tools/multicast_lab.sh sniff DEVICE -- COMMAND` prints the IPv4 headers that the device sends while the command runs,
with `tools/lab_sniffer.py`: an `AF_PACKET` socket of the Python standard library that decodes the ToS, the TTL, IGMP,
UDP and PGM. tcpdump does not work in the namespace, it cannot drop its privileges to its own user there.

```
IGMP 0.0.0.0 -> 224.0.0.22 tos 0xC0 (DSCP 48) ttl 1 IGMP type 0x22 v3 report: 239.192.20.1 join
UDP 127.0.0.1 -> 239.192.20.1 tos 0x00 (DSCP 0) ttl 3 ports 48221 -> 5540 bytes 5
IGMP 0.0.0.0 -> 224.0.0.22 tos 0xC0 (DSCP 48) ttl 1 IGMP type 0x22 v3 report: 239.192.20.1 leave
```

The lab needs Linux with unprivileged user namespaces and the modules `dummy` and `sch_netem`, which root loads once
with `sudo modprobe -a dummy sch_netem`. Ubuntu 24.04 restricts unprivileged user namespaces with AppArmor;
`sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0` allows them. Windows has no such lab, see
docs/PLATFORMS.md.

## 5. The lab test

`tools/run_multicast_lab_test.sh BUILD_DIRECTORY` runs the multicast examples and the multi-homed example 50 of a build
inside the lab and prints one line per case, `invariant,multicast,NAME,ok|FAILED,DETAIL`, a `measured` line per loss
run and with `--csv FILE` one row per loss run (transport, loss percent, sent, received, host). A failed case prints
the output of its example. `--loss PERCENT` sets the loss of netem (default 10) and `--autoparity N` the autoparity of
the second NORM run (default 2). A case of an example that the build lacks prints a skip line with its reason: the udp
cases need the draft API build, the pgm cases the PGM build and the norm cases the NORM build; the tcp cases run in
every build, and their priority cases need the draft API. The exit code is 1 when an invariant failed.

| Case | Example | What it shows |
|------|---------|---------------|
| udp without a route | 43 `--mode lab --no-interface` with `--no-route` | every call succeeds, nothing arrives, exit 1 |
| udp with the route | 43 `--mode lab --no-interface` | the route of the lab delivers the group |
| udp loop 0 on d0 | 43 `--mode loop-off` | `ZMQ_MULTICAST_LOOP` 0 keeps the datagrams from a DISH of the sending host |
| udp tos ignored | 43 `--mode early --hops 3 --tos 184` with `sniff lo` | `ZMQ_TOS` leaves the ToS of a datagram at `0x00` |
| udp netem loss | 43 `--mode loss` with `--loss` | datagrams lost by netem stay lost |
| raw pgm outside the lab | 45 `--raw` | without `CAP_NET_RAW` OpenPGM fails and libzmq aborts, exit 134 |
| raw pgm in the lab | 45 `--raw` in the lab | the root of the namespace has `CAP_NET_RAW`, 40 of 40 |
| epgm loop on d0 | 45 `--interface 10.9.0.1` | pgm turns the multicast loop off: a SUB of the sending host gets nothing |
| epgm netem loss | 45 `--messages 1000` with `--loss` | NAK, NCF and RDATA repair what netem drops, 1000 of 1000 |
| norm unicast on one host | 46 `--unicast` | both ends bind the same port of `127.0.0.1`, libzmq aborts, exit 134 |
| norm without a route | 46 `--interface ""` with `--no-route` | a group without an interface or a route, libzmq aborts, exit 134 |
| norm netem loss | 46 `--messages 1000` with `--loss`, autoparity 0 and N | measured only, the count varies from run to run |
| tcp tos on lo | 50 `--tos 184` with `sniff lo` | the PUSH sends with ToS `0xB8` (DSCP 46), the PULL answers with `0x00` |
| tcp bindtodevice d0 | 50 `--address 10.9.0.1 --device d0` | a client pinned to d0 reaches the address of d0 |
| tcp priority 7 outside the lab | 50 `--raw-priority 7` | `SO_PRIORITY` 7 needs `CAP_NET_ADMIN`, libzmq aborts, exit 134 |
| tcp priority 7 in the lab | 50 `--raw-priority 7` in the lab | the root of the namespace has `CAP_NET_ADMIN`, the message arrives |

```
$ tools/run_multicast_lab_test.sh build-pgm
skipped  udp cases: build-pgm/netcom_example_43_multicast_radio_dish is not built, the build has no draft API
invariant,multicast,raw pgm outside the lab,ok,OpenPGM needs CAP_NET_RAW, libzmq aborts after the connect
invariant,multicast,raw pgm in the lab,ok,the root of the namespace has CAP_NET_RAW, 40 of 40 quotes
invariant,multicast,epgm loop on d0,ok,pgm turns the loop off, a SUB of the sending host gets nothing on d0
invariant,multicast,epgm netem loss,ok,NAK, NCF and RDATA repaired every quote, 1000 of 1000
measured,multicast,epgm loss 10 percent,1000 of 1000,messages on u
skipped  norm cases: build-pgm/netcom_example_46_norm_feed is not built, the build has no NORM
invariant,multicast,tcp tos on lo,ok,the PUSH sends with the ToS 0xB8 (DSCP 46), the PULL answers with 0x00
invariant,multicast,tcp bindtodevice d0,ok,a client pinned to d0 reaches 10.9.0.1, one pinned to netcom0 retries
skipped  tcp priority cases: ZMQ_PRIORITY is a draft option, the build has no draft API
result   passed=6 failed=0
```

## 6. Loop, repair and aborts

| Transport | Loop on the sending host | Repair of a lost packet | Aborts after a call that returned 0 |
|---|---|---|---|
| udp | follows `ZMQ_MULTICAST_LOOP` (draft), on by default | none | a `DISH` on x86-64 that receives a datagram whose first byte, the length of the group, is 128 to 255 |
| pgm, epgm | always off, `ZMQ_MULTICAST_LOOP` is not read; `lo` loops all the same | NAK from the receiver, NCF, RDATA from the window of `ZMQ_RECOVERY_IVL` | raw pgm without `CAP_NET_RAW`, a `ZMQ_RATE` below 12 kbit/s with the default maximum TPDU of 1500 bytes |
| norm | always on, `ZMQ_MULTICAST_LOOP` is not read | NACK, then parity segments of the block; autoparity sends parity before any NACK | unicast with both ends on one host, a group without an interface or a route, an interface name that does not exist |

The aborts come from the I/O thread of libzmq after `zmq_bind()` and `zmq_connect()` returned `0`, so a process that
must survive them runs the transport in a child process. The abort of a `DISH` comes from outside: libzmq 4.3.5 reads
the length byte of the group as a `char`, which is signed on x86-64, so any host that reaches the port can end the
process with one datagram, and a `RADIO` with a group of 128 to 255 bytes does it without intent. Keep a group on udp
to 127 bytes and the port away from hosts that are not trusted.

The repair of pgm reaches back as far as the window, `ZMQ_RECOVERY_IVL * (ZMQ_RATE / 8) / ZMQ_MULTICAST_MAXTPDU` packets
in whole numbers. Measured between two network namespaces with 100 quotes a second and 2.5 s of 100 % loss: with
`ZMQ_RATE` 1000, a window of 833 packets, the `SUB` received 1500 of 1500 quotes; with `ZMQ_RATE` 100, 80 packets, it
stayed silent after the loss until the `PUB` had sent its last quote and received 390 in all. A `SUB` that opened a new
socket during the silence heard the feed again at once.

In the lab epgm repaired 1000 of 1000 quotes under 10 % loss in 70 runs at the default `ZMQ_RATE` of 100 kbit/s and in
30 runs at `--rate 1000`. NORM on one host under netem either received every sample or stopped early: under 10 % loss
four runs of six were complete with and without autoparity 2, under 20 % one run of six.

The repair of epgm needs the NAK to reach the publisher. A NAK is a unicast datagram to the UDP port of the group, and
every epgm socket of a host binds that port:

- **One publisher per host and port**, the normal case, gets every NAK: the subscribers run on other hosts. With the two
  ends in two network namespaces 40 runs of 40 were complete at 1 to 20 % loss.
- **Publisher and subscriber on one host** share the port, and the kernel hands each NAK to one of them. OpenPGM shares
  the port with `SO_REUSEPORT` by default, where a hash of the source port picks the socket: 12 runs of 34 under 10 %
  loss lost up to 932 of 1000 quotes, because the subscriber got its own NAKs.
- `tools/build_openpgm.sh` therefore builds OpenPGM with `DISABLE_REUSEPORT`. The sockets then share the port with
  `SO_REUSEADDR`, and Linux hands a unicast datagram to the socket that bound the port last. Example 45 connects the
  `PUB` after the `SUB`; with the order swapped 11 of 12 runs lost quotes.
- Raw pgm has no port to share: the kernel gives every raw socket of the protocol its own copy.

Under the sanitizers the third-party code reports findings of its own, measured with GCC and AddressSanitizer for the
PGM build and Clang 18 for the NORM build: libzmq 4.3.5 never frees the address of a refused pgm or epgm endpoint
(`socket_base.cpp:1003`, 103 bytes for the name case of `tests/test_TransportPgm.cpp`), NORM 1.5.9 passes `memcpy` a
null buffer with a zero count (`normObject.cpp:4189`) and reads `cc_tolerate_loss` before it sets it
(`normSession.h:254`). The netcom sources of both builds run clean once these three are suppressed.
