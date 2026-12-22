# 42 Draft RADIO and DISH

This example sends room snapshots of the arena over `udp://` from a `RADIO` to a `DISH` in a group of its room. It is
built only in the draft API build, because `RADIO` and `DISH` belong to the draft API of libzmq 4.3.5. The snapshot
sender refuses a payload above the cap of 1472 bytes; the group and its length byte come on top, so with the group
`room.1.` a payload of at most 1464 bytes keeps one snapshot in one Ethernet frame. The second limit, 8192 bytes
with the group and its length byte, is the buffer of the UDP engine of libzmq 4.3.5, which copies above it without a
check. The program checks itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one
that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in the draft
API build only and skips it with a line in every other build.

## What you will learn

- How a `DISH` joins and leaves groups and why a `RADIO` needs no subscription message: the filter is on the `DISH`.
- Why the number of a star port of `udp://` cannot be read back in libzmq 4.3.5, and how the example finds a free port instead.
- Why a group of 256 bytes is refused with `EINVAL` by `join`, and why the sender of the arena still checks the size
  before `zmq_send`.
- How much of a datagram a snapshot may use: the cap of `ArenaMessages::getDatagramSizeAllowed()`.

## Before you start

1. Watch lecture L107 "Optional: the ZeroMQ draft API, UDP snapshots with RADIO and DISH" (section S018).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the draft API build: `NETCOM_TEST_DRAFT_API=ON cmake -S . -B build-drafts -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build the example: `NETCOM_TEST_DRAFT_API=ON cmake --build build-drafts --target netcom_example_42_draft_radio_dish`
   (`tools/run_draft_api_test.sh` does both steps and runs the tests of the draft API as well).
7. The program of this example is `build-drafts/netcom_example_42_draft_radio_dish`.

## Step 1: Read the sockets

Open `examples/42_draft_radio_dish.cpp` and find `// the DISH binds a UDP port`. A `DISH` binds, a `RADIO` connects, the
other way round from `PUB` and `SUB`. The loop that follows tries the port of `--port` and the nineteen after it,
because the number of the port that `udp://127.0.0.1:*` binds cannot be read back in libzmq 4.3.5. The first port that
binds is the endpoint of the example. The default is 5596, the port that `docs/OVERVIEW.md` lists for this example.

Find `// the RADIO connects to the port of the DISH`. The `DISH` joins the group `room.1.`, the topic of room 1 in the
arena. A group is a text of at most 255 bytes that travels with the message and not in its data.

## Step 2: Read the snapshots

Find `// every snapshot goes out in its own datagram`. A snapshot here is an `Envelope` with a `KeyframeMessage` as its
body, the same bytes that the room simulation publishes. `sendSnapshot()` sets the group on a `zmq_msg_t` and sends it
with `ZMQ_DONTWAIT`. UDP promises no delivery and the `RADIO` may send before the `DISH` is ready, so
`sendUntilReceived()` sends the snapshot of a tick once in every round and reads once, until the `DISH` has it. The
program decodes the datagram and compares its tick with the tick that it sent.

## Step 3: Read the groups

Find `// a message to a group that the DISH did not join`. The `RADIO` sends to `room.2.` first. The `DISH` filters it
out and no error shows anywhere: the proof is the next datagram that arrives, which belongs to `room.1.`, and
`sendUntilReceived()` counts every datagram of another group that it reads on the way, which must stay zero. Both
datagrams take the same UDP path on the loopback address, so the one of `room.2.` would have come first. After
`// after a leave` the roles swap: the `DISH` leaves `room.1.` and joins `room.2.`, and `room.2.` arrives. The `DISH`
checks the group at every read and not when the datagram comes in, so even a datagram of `room.1.` that waited in the
queue since before the leave stays out; the program counts any that gets through as a failure.

## Step 4: Read the limits

Find `// a group is at most 255 bytes long`. A group of 255 bytes joins, one of 256 bytes is refused with `EINVAL`. The
refusal of `join` protects the `DISH`. It does not protect the `RADIO`: libzmq 4.3.5 copies the length of the group,
the group and the payload into a buffer of 8192 bytes with no size check, so a message that is too large writes past
the buffer. `sendSnapshot()` therefore asks `getDatagramSizeAllowed()` first and returns false for a datagram that is
too large, a payload above 1472 bytes, a group above 127 bytes or 1 + group + payload above 8192 bytes. The check comes
before `zmq_send`, never after it. The limit of the group is below that of `join`, because a longer group over UDP
aborts a `DISH` of libzmq 4.3.5 on x86-64 (docs/MULTICAST.md section 6).

The full snapshot of a room of `MAXIMUM_ENTITY_COUNT` entities does not fit and the sender refuses it. A snapshot of 100
entities does. The arena sends the rest as a delta or splits the interest of a player, as the lecture shows.

## Step 5: Run the program

Run `build-drafts/netcom_example_42_draft_radio_dish`. The lines that the program prints to standard output are:

```
the DISH binds a UDP port of the loopback address and joins the group room.1.
PASS the RADIO connected to the DISH and the DISH joined the group
the RADIO sends 20 snapshots to the group room.1.
  the DISH got the snapshot of tick 1 in the group room.1., 32 bytes
  the DISH got the snapshot of tick 20 in the group room.1., 32 bytes
PASS the DISH received every snapshot
the RADIO sends to room.2. that the DISH did not join
PASS the next datagram that the DISH got was the one of its own group
the DISH leaves room.1. and joins room.2.
PASS the DISH got room 2 and nothing of room 1 after it left room 1
a group of 255 bytes and one of 256 bytes
PASS the group of 255 bytes joined and the group of 256 bytes was refused with EINVAL
a snapshot of a full room has 326 entities and 3284 bytes, the cap is 1472 bytes
PASS the sender refused the full snapshot before zmq_send
a snapshot of 100 entities has 1024 bytes
PASS the sender accepted the snapshot below the cap
every step behaved as expected
```

The log lines of the sockets go to standard error, so `build-drafts/netcom_example_42_draft_radio_dish 2>/dev/null`
prints only these lines. Then run `echo $?`. It prints `0`.

## Step 6: Ask for the usage

Run `build-drafts/netcom_example_42_draft_radio_dish --help`. It prints the usage on the standard output and ends with
the exit code `0`:

```
usage: netcom_example_42_draft_radio_dish [options]
  --help         print this usage text and exit
  --snapshots N  room snapshots that the RADIO sends to the DISH (1 to 10000, default 20)
  --port PORT    UDP port of the DISH on the loopback address (1024 to 65535, default 5596)
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run the program with `--snapshots 500`. UDP on the loopback address rarely loses a datagram, but the program does not
   need that: every round sends again until the `DISH` has the tick. Count how often a tick is sent twice by printing
   the number of rounds in `sendUntilReceived()`.
2. Run two copies of the program at once. The second one finds 5596 taken and uses 5597, because `--port` is the first
   port that it tries.
3. Change `sendSnapshot()` so that it skips the call of `getDatagramSizeAllowed()` and send the full snapshot. Do this
   only in a scratch copy: libzmq 4.3.5 writes past its buffer, and the result is a crash or damaged memory, which is
   why the check is part of the sender and why `tests/test_DraftApi.cpp` pins it.
4. Join a group that is a prefix of `room.1.`, such as `room.`. The `DISH` does not match by prefix, so nothing of
   `room.1.` arrives. This is the difference to the topics of a `SUB`.

## Where this is used

- `tests/test_DraftApi.cpp`: the same steps as tests, with the other draft sockets as well: `CLIENT` and `SERVER`,
  `SCATTER` and `GATHER`, `PEER` and `CHANNEL`, and the draft pollers.
- `apps/arena/include/ArenaMessages.h`: `getDatagramSizeAllowed()` and the topic of a room.
- Lectures: L107 (this example) and L108 (the run book of the arena).
