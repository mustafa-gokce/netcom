# 45 PGM feed

This example sends market data quotes from one `PUB` to a `SUB` over `epgm://`, PGM inside UDP, the reliable
multicast transport that libzmq takes from OpenPGM. One send reaches every subscriber of the group, and a subscriber
that misses a packet asks for it with a NAK: the publisher repairs it from its transmit window. The example is built
only in the PGM test build (`tools/run_pgm_test.sh`), the only build whose libzmq links OpenPGM 5.3.128. With `--raw`
it uses `pgm://`, PGM as its own IP protocol, which needs `CAP_NET_RAW`. The program checks itself: every `PASS` line
is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least
one `FAIL`. `tools/run_examples.sh` runs it in the PGM build and skips it with a line in every other build.

## What you will learn

- How an `epgm://` endpoint names the interface by its address, the group and the port, and why `lo` by name fails.
- That a bind of pgm and epgm is a connect: the `SUB` binds, the `PUB` connects, and both only join the group.
- What `ZMQ_RATE`, `ZMQ_RECOVERY_IVL` and `ZMQ_MULTICAST_HOPS` do on a PGM socket.
- Why raw `pgm://` aborts a process without `CAP_NET_RAW` after a `zmq_connect()` that returned `0`.
- Why a `SUB` on the sending host gets nothing on a real NIC: pgm turns the multicast loop off.
- How NAK, NCF and RDATA repair what the network drops, measured with netem in the multicast lab.

## Before you start

1. Watch lectures L114 "Building OpenPGM and libzmq with PGM: reliable multicast market data" and L115 "PGM in depth:
   rate, recovery window, NAK repair and the traps that abort" (section S021), and L110 for the lab.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git autoconf automake
   libtool pkg-config`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build OpenPGM, libzmq with PGM and every test and example, and run them: `tools/run_pgm_test.sh --build-dir build-pgm`
6. The program of this example is `build-pgm/netcom_example_45_pgm_feed`.
7. For the lab cases load the modules once as root: `sudo modprobe -a dummy sch_netem`.

## Step 1: Read the endpoint

Open `examples/45_pgm_feed.cpp` and find `// one endpoint for the PUB and the SUB`.
`Endpoint::getMulticastEndpoint()` writes `epgm://127.0.0.1;239.192.20.3:5546`: the address of the interface, a
semicolon, the group `Settings::PGM_FEED_GROUP` and the port `Settings::PGM_FEED_PORT`. epgm sends its PGM packets in
UDP datagrams to that port. The builder gives an empty text for an interface by name, because by name OpenPGM skips
loopback devices such as `lo`; the example then writes the endpoint by hand to show what libzmq says.

## Step 2: Read the options and the attach

Find `// rate and recovery window on both ends`. `setFeedOptions()` sets `ZMQ_RATE` (kilobits per second, default
100), `ZMQ_RECOVERY_IVL` (the milliseconds that the transmit window keeps for repairs, default 10000) and
`ZMQ_MULTICAST_HOPS` (the TTL) through the C API, so a refusal shows its errno. The `SUB` binds and the `PUB` connects
the same endpoint: on pgm and epgm a bind is a connect, there is no listener. `ZMQ_SNDHWM` 0 lets the `PUB` keep every
quote until the rate lets it out; with the default of 1000 a burst of 1000 quotes lost the last one.

## Step 3: Run the example

Run `build-pgm/netcom_example_45_pgm_feed`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=1 norm=0 gssapi=0
transports tcp inproc ipc pgm epgm tipc
PASS zmq_has("pgm") is 1 in this build
endpoint epgm://127.0.0.1;239.192.20.3:5546, rate 100 kbit/s, recovery 10000 ms, hops 1
Warn: Interface lo reports as a loopback device.
Warn: Interface lo reports as a non-multicast capable device.
Warn: Interface lo reports as a loopback device.
Warn: Interface lo reports as a non-multicast capable device.
PASS the SUB bound and the PUB connected the same endpoint
Warn: Interface lo reports as a loopback device.
Warn: Interface lo reports as a non-multicast capable device.
Warn: Interface lo reports as a loopback device.
Warn: Interface lo reports as a non-multicast capable device.
a probe arrived at the SUB
the SUB received 40 of 40 quotes
PASS the SUB received every quote on the loopback interface
every step behaved as expected
```

The `Warn:` lines come from OpenPGM on the standard error, one pair each time it looks the interface up: in the bind, in
the connect, and when the I/O thread opens each of the two sockets. `lo` has no multicast flag, OpenPGM uses it all the
same. `Capability::getTransportText()` names the transports of the linked libzmq; `pgm` and `epgm` appear only in this
build.

## Step 4: Name the interface

Run `build-pgm/netcom_example_45_pgm_feed --interface lo`. The builder refuses the name, the hand-written
`epgm://lo;239.192.20.3:5546` goes to libzmq, and `zmq_bind()` fails with `errno 22 Invalid argument`. The exit code
is `1`. `tests/test_TransportPgm.cpp` checks the same `EINVAL` and the `ENOCOMPATPROTO` of a `REP` or a `PULL` on epgm.

## Step 5: Abort with raw pgm

Run `build-pgm/netcom_example_45_pgm_feed --raw`. `zmq_bind()` and `zmq_connect()` return `0`, and the `PASS` line of
the attach is printed. Then the I/O thread opens the raw socket, OpenPGM prints `Error: PGM protocol requires
CAP_NET_RAW capability`, libzmq asserts with `Invalid argument (.../session_base.cpp:711)` and the process ends with the
exit status `134`, SIGABRT. Nothing in the program can catch it. Inside the lab the root of the namespace has
`CAP_NET_RAW` over its devices: `tools/multicast_lab.sh run build-pgm/netcom_example_45_pgm_feed --raw` receives 40 of
40 quotes.

## Step 6: Lose the loop on a real NIC

Run `tools/multicast_lab.sh run build-pgm/netcom_example_45_pgm_feed --interface 10.9.0.1`. On `d0`, the device of the
lab that stands for a real NIC, no probe arrives and the `SUB` receives 0 of 40 quotes: libzmq sets the multicast loop
of PGM off, and `ZMQ_MULTICAST_LOOP` does not change it. The example expects that and passes. A feed handler on the
host of the publisher needs another path, such as a `tcp://` subscription. On `lo` every packet loops, whatever the
option says.

## Step 7: Repair under loss

Run `tools/multicast_lab.sh sniff --loss 10 --pgm-port 5546 lo -- build-pgm/netcom_example_45_pgm_feed --messages 1000`.
netem drops 10 % of the packets of `lo`. The sniffer shows the repair: a `NAK` from the subscriber for each lost
sequence, an `NCF` that confirms it and an `RDATA` with the repaired packet, for example 4 NAK, 4 NCF and 4 RDATA among
15 ODATA, and the `SUB` receives 1000 of 1000. One ODATA carries many quotes, libzmq packs them up to
`ZMQ_MULTICAST_MAXTPDU`. Every quote arrived in 70 runs at the default rate and in 30 runs with `--rate 1000`.

A NAK is a unicast datagram to the UDP port of the group, and on one host the `PUB` and the `SUB` share that port. The
kernel hands the NAK to the socket that joined last, so the example connects the `PUB` after the `SUB`. With the two
calls swapped 11 of 12 runs lost quotes. On two hosts, the normal case, the order does not matter.
docs/MULTICAST.md section 6 has the counts.

## Step 8: Ask for the usage

Run `build-pgm/netcom_example_45_pgm_feed --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_45_pgm_feed [options]
  --help            print this usage text and exit
  --interface NAME  interface of the endpoint by address; a name such as lo is refused with EINVAL (default 127.0.0.1)
  --raw             pgm:// instead of epgm://, needs CAP_NET_RAW: outside the multicast lab the process aborts
  --messages N      quotes that the PUB sends (1 to 100000, default 40)
  --rate KBITS      ZMQ_RATE in kilobits per second, the send rate of PGM, below 12 OpenPGM aborts (1 to 1000000, default 100)
  --recovery MSEC   ZMQ_RECOVERY_IVL in milliseconds, the window that repairs a NAK (1 to 600000, default 10000)
  --hops N          ZMQ_MULTICAST_HOPS, the TTL of the PGM packets (1 to 255, default 1)
  --port PORT       port of the group, the UDP port of epgm (1024 to 65535, default 5546)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `tools/run_multicast_lab_test.sh build-pgm --loss 20 --csv pgm.csv` and compare the row of epgm with the one
   of 10 %.
2. Run the loss step with `--recovery 1`, count the RDATA lines and the quotes, and explain the difference to the
   default window of ten seconds.
3. Run `--messages 5000 --rate 50` and time it: the rate is a ceiling for the whole feed, including its repairs.

## Where this is used

- `tests/test_TransportPgm.cpp`: the epgm round trip in both directions of bind and connect, the refused socket types
  and the refused name, and the rate, recovery window and maximum TPDU of `SocketOptions`.
- `tools/run_multicast_lab_test.sh`: the pgm cases of this example, raw pgm outside and inside the lab, the loop on
  `d0` and the repair under netem.
- Lectures: L114 (the build and the endpoint) and L115 (the options, the traps and the repair).
