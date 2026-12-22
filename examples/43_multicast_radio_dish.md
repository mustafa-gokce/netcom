# 43 Multicast RADIO and DISH

This example sends game snapshots of the arena from one `RADIO` to two `DISH` sockets over `udp://` multicast: one
send to the group `239.192.20.1` reaches every `DISH` that bound the group and joined the room. It is built only in the
draft API build, because `RADIO` and `DISH` belong to the draft API of libzmq 4.3.5. Its modes show the silent failures
of multicast: a group without an interface and without a multicast route, the multicast loop on a real NIC, injected
loss that nothing repairs, and the datagram that the first send after a bind loses. The program checks itself: every
`PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when there
is at least one `FAIL`. `tools/run_examples.sh` runs the mode `lo` in the draft API build and skips the example with a
line in every other build. The modes `lab` and `loop-off` need the multicast lab of `tools/multicast_lab.sh` (Linux
only, see docs/MULTICAST.md).

## What you will learn

- How a multicast endpoint of `udp://` names the interface, the group and the port, and why every `DISH` of a group
  binds the same endpoint while the `RADIO` connects to it.
- Why a group without an interface needs a multicast route, and why its loss is silent: no error, no event, nothing.
- What `ZMQ_MULTICAST_LOOP` does on a real NIC, and why `lo` loops every datagram whatever the option says.
- What `ZMQ_MULTICAST_HOPS` writes into the TTL of a datagram, and that `ZMQ_TOS` does nothing on `udp://`.
- Why the first datagram after a bind may be lost: `zmq_bind` on `udp://` returns before the I/O thread opens the
  socket (ZP50).

## Before you start

1. Watch lecture L111 "RADIO and DISH over UDP multicast: one game snapshot for every screen" (section S020), and
   L110 for the groups and the lab.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git iproute2`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the draft API build: `NETCOM_TEST_DRAFT_API=ON cmake -S . -B build-drafts -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build the example: `NETCOM_TEST_DRAFT_API=ON cmake --build build-drafts --target netcom_example_43_multicast_radio_dish`
7. The program of this example is `build-drafts/netcom_example_43_multicast_radio_dish`.
8. For the lab modes load the modules once as root: `sudo modprobe -a dummy sch_netem`, and check the lab with
   `tools/multicast_lab.sh show`.

## Step 1: Read the endpoint

Open `examples/43_multicast_radio_dish.cpp` and find `// one endpoint for the RADIO and every DISH`.
`Endpoint::getMulticastEndpoint()` writes `udp://127.0.0.1;239.192.20.1:5540`: the address of the interface, a
semicolon, the group and the port. `--interface` names another interface, `--no-interface` leaves it out
(`udp://239.192.20.1:5540`), and then the kernel sends the group where its multicast route points. The group and the
port are `Settings::RADIO_DISH_GROUP` and `Settings::RADIO_DISH_PORT`, the first row of the table in
docs/MULTICAST.md.

## Step 2: Read the two DISHes

Find `// two DISH sockets bind the same group and port`. Both `DISH` sockets bind the same endpoint: libzmq sets
`SO_REUSEADDR` on the UDP socket of every `DISH`, so the second bind shares the port, and the kernel joins the group
for each socket. `openDish()` binds and then joins the room `room.7.`; `openRadio()` sets the hops, the loop and the
ToS and connects.

Find `// the probes show that both sockets are open`. A probe is a snapshot of tick 0. `waitForProbes()` sends one
every ten milliseconds until each `DISH` has read one, because the bind returns before the socket exists. Then the
`RADIO` sends 20 snapshots to `room.8.`, which no `DISH` joined, and 20 to `room.7.`. Each `DISH` must count 20 of
`room.7.` and none of another group.

Find `// after a leave`. The first `DISH` leaves `room.7.`: it gets nothing more, the second one gets the next 20. A
leave only filters inside libzmq, the socket stays in the IP group until it is closed.

## Step 3: Run the mode lo

Run `build-drafts/netcom_example_43_multicast_radio_dish 2>/dev/null`. The lines are:

```
mode lo, endpoint udp://127.0.0.1;239.192.20.1:5540, hops 1
PASS two DISHes joined room.7. and the RADIO connected, libzmq reported no error
the RADIO sent 20 snapshots of room.7. and 20 of room.8.
  first DISH: room.7. 20, other groups 0
  second DISH: room.7. 20, other groups 0
PASS each DISH received every snapshot of its group and nothing of another group
after the first DISH left room.7.: first DISH 0, second DISH 20
PASS the DISH that left got nothing more, the other one got every snapshot
every step behaved as expected
```

Then run `echo $?`. It prints `0`.

## Step 4: Lose a group in silence

The lab has the dummy device `d0` with the address `10.9.0.1` and the route `239.0.0.0/8 dev d0`. Run the same steps
on `d0`, first with the interface and then without it:

```
tools/multicast_lab.sh run -- build-drafts/netcom_example_43_multicast_radio_dish --mode lab
tools/multicast_lab.sh run -- build-drafts/netcom_example_43_multicast_radio_dish --mode lab --no-interface
```

Both print the 20 snapshots of each `DISH`. Now take the route away with `--no-route`:

```
tools/multicast_lab.sh run --no-route -- build-drafts/netcom_example_43_multicast_radio_dish --mode lab --no-interface
```

The bind, the join and the connect report no error, and nothing arrives:

```
mode lab, endpoint udp://239.192.20.1:5540, hops 1
PASS two DISHes joined room.7. and the RADIO connected, libzmq reported no error
the RADIO sent 20 snapshots of room.7. and 20 of room.8.
  first DISH: room.7. 0, other groups 0
  second DISH: room.7. 0, other groups 0
FAIL each DISH received every snapshot of its group and nothing of another group
  no probe arrived: without an interface the group needs a multicast route, the loss is silent
after the first DISH left room.7.: first DISH 0, second DISH 0
FAIL the DISH that left got nothing more, the other one got every snapshot
at least one step did not behave as expected
```

The exit code is `1`. The fix is the interface in the endpoint or the route, never a retry.

## Step 5: Turn the loop off on a real NIC

Find `// the same with the loop off`. `ZMQ_MULTICAST_LOOP` is a draft option: with `1` the kernel gives a copy of
every datagram to the sockets of the sending host, with `0` it does not. Run
`tools/multicast_lab.sh run -- build-drafts/netcom_example_43_multicast_radio_dish --mode loop-off`:

```
mode loop-off, endpoint udp://10.9.0.1;239.192.20.1:5540, hops 1
ZMQ_MULTICAST_LOOP 1: the DISH received 20 of 20
PASS with the loop on, the DISH of the sending host received every snapshot
ZMQ_MULTICAST_LOOP 0: the DISH received 0 of 20
PASS with the loop off, the DISH of the sending host received nothing on udp://10.9.0.1;239.192.20.1:5540
every step behaved as expected
```

On `lo` the option changes nothing: the loopback device itself carries every datagram back to the host.
`tests/test_DraftMulticast.cpp` pins that with `[testLoopOnLoopback]`.

## Step 6: Lose datagrams on purpose

Run `tools/multicast_lab.sh run --loss 10 -- build-drafts/netcom_example_43_multicast_radio_dish --mode loss`. netem
drops ten percent of the packets of `lo`, and nothing repairs them:

```
mode loss, endpoint udp://127.0.0.1;239.192.20.1:5540, hops 1
PASS the DISH is open and a probe arrived
radio sent 1000, dish received 894
PASS the DISH received some snapshots and no more than the RADIO sent
every step behaved as expected
```

The count changes with the random draws of netem; without `--loss` it is 1000 of 1000. PGM and NORM repair such
losses, lectures L114 to L116 build them.

## Step 7: Read the TTL and the ToS on the wire

Run the sniffer of the lab while the example sends with three hops and the ToS `184` (DSCP 46):

```
tools/multicast_lab.sh sniff lo -- build-drafts/netcom_example_43_multicast_radio_dish --mode early --hops 3 --tos 184
```

Among the lines of the example the sniffer prints the IGMP report of the join and the datagrams:

```
IGMP 0.0.0.0 -> 224.0.0.22 tos 0xC0 (DSCP 48) ttl 1 IGMP type 0x22 v3 report: 239.192.20.1 join
UDP 127.0.0.1 -> 239.192.20.1 tos 0x00 (DSCP 0) ttl 3 ports 40001 -> 5540 bytes 50
```

The TTL is 3, the value of `ZMQ_MULTICAST_HOPS`. The ToS stays `0x00`: libzmq 4.3.5 applies `ZMQ_TOS` to its tcp and ws
sockets only, `setsockopt` of the option returns 0 on a `RADIO` and changes nothing on `udp://`.

## Step 8: Lose the first datagram

Find `// a new DISH binds and the first snapshot leaves at once`. Run
`build-drafts/netcom_example_43_multicast_radio_dish --mode early 2>/dev/null` a few times:

```
mode early, endpoint udp://127.0.0.1;239.192.20.1:5540, hops 1
PASS the RADIO sends, the DISH of the probe group got a probe
the snapshot sent at once after the bind: lost
the snapshot sent 20 ms later: received
PASS the snapshot sent after the wait arrived, the bind reported no error
every step behaved as expected
```

`zmq_bind` returns before the I/O thread has opened the UDP socket, so a datagram that arrives in between has no socket
to go to. The snapshot sent at once is lost in most runs; the one sent 20 ms later always arrives, and only that one
is checked. A program that must not lose its first datagram waits, or sends again, as `waitForProbes()` does.

## Step 9: Ask for the usage

Run `build-drafts/netcom_example_43_multicast_radio_dish --help`. It prints the usage on the standard output and ends
with the exit code `0`:

```
usage: netcom_example_43_multicast_radio_dish [options]
  --help               print this usage text and exit
  --mode MODE          lo: two DISHes on the loopback interface, lab: the same on d0 of the multicast lab, loop-off: the loop on and off on d0, loss: many snapshots for netem, early: a send at once after the bind (lo, lab, loop-off, loss, early, default lo)
  --interface ADDRESS  address of the interface, 127.0.0.1 for lo, loss and early, the address of d0 for lab and loop-off
  --no-interface       leave the interface out of the endpoint, the multicast route decides
  --snapshots N        snapshots that the RADIO sends, default 1000 in the mode loss (1 to 100000, default 20)
  --port PORT          UDP port of the group (1024 to 65535, default 5540)
  --hops N             TTL of the datagrams, ZMQ_MULTICAST_HOPS (1 to 255, default 1)
  --tos N              ToS byte that the RADIO asks for with ZMQ_TOS, udp:// does not apply it (0 to 255, default 0)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `tools/run_multicast_lab_test.sh build-drafts`. It runs every lab case of this example and prints one invariant
   line per case; add `--loss 20` and compare the counts.
2. While the mode `lab` runs with `--snapshots 2000`, read `/proc/net/igmp` inside the same lab:
   `tools/multicast_lab.sh run bash -c 'build-drafts/netcom_example_43_multicast_radio_dish --mode lab --snapshots 2000 > /dev/null 2>&1 & sleep 0.3; cat /proc/net/igmp; wait'`.
   The group is `0114C0EF` on `d0` with two users, `239.192.20.1` in host byte order.
3. Change `openDish()` so that the second `DISH` joins `room.8.` instead and predict the counts before you run it.
4. Run the mode `loss` with `--snapshots 100` five times inside the lab with `--loss 10` and write down the counts.
   Ten percent is a mean, not a promise.

## Where this is used

- `tests/test_DraftMulticast.cpp`: two `DISH` sockets, join and leave, the loop on `lo`, the multicast options of
  `SocketOptions`, the socket types that `udp://` refuses and the endpoint builders against libzmq.
- `tools/run_multicast_lab_test.sh`: the lab cases of this example, run on CI by the lab entry of the transports job.
- `apps/arena`: `LanFeed` and `LanViewer` send the snapshots of a room node to the screens of a venue (L113).
- Lectures: L110 (the groups and the lab), L111 (this example) and L113 (the LAN spectator feed).
