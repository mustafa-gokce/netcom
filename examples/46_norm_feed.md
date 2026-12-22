# 46 NORM feed

This example sends ship telemetry samples from one `PUB` to a `SUB` over `norm://`, NORM (NACK-Oriented Reliable
Multicast, RFC 5740) from NORM 1.5.9 and its protolib. A receiver that misses a segment sends a NACK, and the sender
answers with parity segments that repair any lost segment of the block; with autoparity it sends parity before any
NACK. The example is built only in the NORM test build (`tools/run_norm_test.sh`), the only build whose libzmq links
NORM, and that build has the draft API because every NORM option of libzmq 4.3.5 is a draft name. The program checks
itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is
`1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in the NORM build and skips it with a line in
every other build.

## What you will learn

- How a `norm://` endpoint names a node id, the interface by name, the group and the port.
- How `ZMQ_NORM_MODE`, `ZMQ_RATE`, `ZMQ_NORM_NUM_PARITY` and `ZMQ_NORM_NUM_AUTOPARITY` are set through the C API,
  since cppzmq has no option for the draft names.
- That NORM always loops on the sending host, where pgm never does and udp follows `ZMQ_MULTICAST_LOOP`.
- Which three endpoints abort the process after a `zmq_connect()` that returned `0`.
- What a run under injected loss measures on one host, with and without autoparity.

## Before you start

1. Watch lecture L116 "NORM: NACK-oriented multicast with FEC for lossy radio and satellite links" (section S021),
   and L110 for the lab.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build NORM, libzmq with NORM and the draft API and every test and example, and run them:
   `tools/run_norm_test.sh --build-dir build-norm`
6. The program of this example is `build-norm/netcom_example_46_norm_feed`.
7. For the lab cases load the modules once as root: `sudo modprobe -a dummy sch_netem`.

## Step 1: Read the endpoint

Open `examples/46_norm_feed.cpp` and find `// one endpoint for the PUB and the SUB`. `Endpoint::getNormEndpoint()`
writes `norm://lo;239.192.20.4:5547`: the interface by name, a semicolon, the group `Settings::NORM_FEED_GROUP` and
the port `Settings::NORM_FEED_PORT`. NORM takes the name `lo` that epgm refuses. `--node 7` puts the node id of the
socket in front, `norm://7,lo;239.192.20.4:5547`; without one NORM picks an id from the address of the host. An empty
`--interface` leaves the interface out, and the group then needs a route.

## Step 2: Read the options and the attach

Find `// options on both ends`. `setFeedOptions()` sets `ZMQ_NORM_MODE` (one of `ZMQ_NORM_FIXED`, `ZMQ_NORM_CC`, the
default, `ZMQ_NORM_CCL`, `ZMQ_NORM_CCE` and `ZMQ_NORM_CCE_ECNONLY`), `ZMQ_RATE`, which NORM reads only in the fixed
mode, and the parity counts through `zmq_setsockopt()`, so a refusal shows its errno. libzmq takes a parity of 0 to 254,
and the command line refuses another one first: `--parity 255` prints `option --parity needs a number from 0 to 254, got
255` with the usage and ends with `64`. As on pgm, the `SUB` binds and the `PUB` connects, and `ZMQ_SNDHWM` 0 lets the
`PUB` keep every sample. `tests/test_DraftNorm.cpp` reads every NORM option back, with the defaults 2048 for the buffer,
1400 for the segment, 16 for the block, 4 parity and 0 autoparity.

## Step 3: Run the example

Run `build-norm/netcom_example_46_norm_feed`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=1 tipc=1 pgm=0 norm=1 gssapi=0
transports tcp inproc ipc udp norm tipc
PASS zmq_has("norm") is 1 in this build
endpoint norm://lo;239.192.20.4:5547, mode cc, parity 4, autoparity 0
PASS the SUB bound and the PUB connected the same endpoint
a probe arrived at the SUB
the SUB received 40 of 40 samples
PASS the SUB received every sample
every step behaved as expected
```

`udp` is in the transports because the build has the draft API, `norm` because it links NORM.

## Step 4: Keep the loop on a real NIC

Run `tools/multicast_lab.sh run build-norm/netcom_example_46_norm_feed --interface d0`. On `d0`, the device of the lab
that stands for a real NIC and drops what it sends, the `SUB` receives 40 of 40 samples: NORM loops every packet back
to the sending host and does not read `ZMQ_MULTICAST_LOOP`. Example 45 receives 0 quotes in the same place, pgm never
loops.

## Step 5: Abort three times

Run `build-norm/netcom_example_46_norm_feed --unicast`. The endpoint names `127.0.0.1` instead of the group, so both
ends bind the same UDP port of one host, and libzmq ends the process with `Address already in use
(.../session_base.cpp:732)` and the exit status `134`, SIGABRT. Then run `tools/multicast_lab.sh run --no-route
build-norm/netcom_example_46_norm_feed --interface ""`: a group without an interface and without a route ends with `No
such device (.../session_base.cpp:743)` and `134`. An interface name that does not exist, `--interface nosuch0`, ends
with `Protocol not available` at the same line and `134`. In all three cases `zmq_bind()` and `zmq_connect()` returned
`0`, the abort comes later from the I/O thread, and nothing in the program can catch it.
`tools/run_multicast_lab_test.sh` checks the first two aborts in a process of their own.

## Step 6: Count under loss

Run `tools/multicast_lab.sh run --loss 10 build-norm/netcom_example_46_norm_feed --messages 1000`, and again with
`--autoparity 2`. netem drops 10 % of the packets of `lo` in both directions, so NACKs and repairs are lost as well as
data. The count varies from run to run on one host. In six runs each, 10 % loss gave 1000 of 1000 in four runs
without autoparity (9 and 791 in the other two) and in four runs with autoparity 2 (132 and 47); 20 % loss gave 1000 of
1000 in one run of six either way, and between 0 and 356 in the others. A run either got every sample or stopped early
and never caught up: it ends after ten seconds without a sample and prints its `FAIL` line. `tools/run_multicast_lab_test.sh` prints one measured line per run for
that reason and does not ask for every sample.

## Step 7: Ask for the usage

Run `build-norm/netcom_example_46_norm_feed --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_46_norm_feed [options]
  --help            print this usage text and exit
  --interface NAME  interface of the endpoint by name (default lo)
  --node N          node id of the publisher in its endpoint, 0 leaves it out and NORM picks one (0 to 4294967294, default 0)
  --messages N      samples that the PUB sends (1 to 100000, default 40)
  --mode MODE       ZMQ_NORM_MODE: a fixed rate or one of the congestion control modes (fixed, cc, ccl, cce, cce-ecnonly, default cc)
  --rate KBITS      ZMQ_RATE in kilobits per second, read only in the mode fixed (1 to 1000000, default 100)
  --parity N        ZMQ_NORM_NUM_PARITY, parity segments that a block can send on a NACK (0 to 254, default 4)
  --autoparity N    ZMQ_NORM_NUM_AUTOPARITY, parity segments sent with every block before any NACK (0 to 254, default 0)
  --unicast         send to 127.0.0.1 instead of the group: NORM aborts with both ends on one host
  --port PORT       UDP port of the group (1024 to 65535, default 5547)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `tools/run_multicast_lab_test.sh build-norm --loss 20 --autoparity 4 --csv norm.csv` three times and compare
   the rows of the two norm runs.
2. Run `--mode fixed --rate 50 --messages 400` and time it, then the same with `--mode cc`: only the fixed mode reads
   the rate.
3. Run `tools/multicast_lab.sh sniff lo -- build-norm/netcom_example_46_norm_feed` and find the UDP datagrams of the
   port 5547 in both directions.

## Where this is used

- `tests/test_DraftNorm.cpp`: the round trip with a node id, every NORM option with its default, the five mode values
  and the ranges that libzmq refuses.
- `tools/run_multicast_lab_test.sh`: the two aborts of this example and its runs under netem.
- Lecture L116: the build, the endpoint, the options, the loop, the aborts and the loss runs.
