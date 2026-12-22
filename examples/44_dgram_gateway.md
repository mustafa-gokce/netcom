# 44 DGRAM gateway

This example bridges a GPS receiver that sends NMEA sentences as plain UDP datagrams into ZeroMQ. A `DGRAM` socket
binds a UDP port on `127.0.0.1`: every message that it reads is an address frame that names the sender and a body, the
sentence. The gateway puts each sentence into a netcom envelope, publishes it on a `PUB` for the rest of the system and
replies `ack` to the sender through its address frame. It is built only in the draft API build, because `DGRAM`
belongs to the draft API of libzmq 4.3.5. By default the GPS receiver is a second `DGRAM` socket of the same process;
with `--external` the gateway waits for the sentences of `tools/udp_sender.py`, which plays the receiver with a plain
socket of the Python standard library. The program checks itself: every `PASS` line is a step that behaved as
expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`.
`tools/run_examples.sh` runs it in the draft API build and skips it with a line in every other build.

## What you will learn

- What a `DGRAM` message is: an address frame of the form `127.0.0.1:5845` with a zero byte at its end, and a body.
- How a reply finds its way back: the address frame of the received message goes first, the reply second.
- Why a send without the address frame fails with `EINVAL`, while a wrong address is dropped in silence.
- How `DGRAM` differs from `STREAM` (L019): datagrams instead of a byte stream, no ZMTP, no security, no reconnect and
  no size check, so netcom's `Socket` caps every datagram body at 1472 bytes before libzmq copies it.
- Why the first datagram after a bind is lost: `zmq_bind` on `udp://` returns before the I/O thread opens the socket
  (ZP50), so a gateway is ready only once its own probe came back.

## Before you start

1. Watch lecture L112 "DGRAM sockets: plain UDP sensors and NMEA receivers bridged into ZeroMQ" (section S020), and
   L019 for `STREAM`.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the draft API build: `NETCOM_TEST_DRAFT_API=ON cmake -S . -B build-drafts -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build the example: `NETCOM_TEST_DRAFT_API=ON cmake --build build-drafts --target netcom_example_44_dgram_gateway`
7. The program of this example is `build-drafts/netcom_example_44_dgram_gateway`.

## Step 1: Read the gateway

Open `examples/44_dgram_gateway.cpp` and find `// the gateway binds a UDP port and publishes what it receives`. The
gateway is a `Socket` of the type `DGRAM`, the publisher a `Publisher` on `inproc://nmea`, and a `SUB` of cppzmq stands
for the rest of the system. A stable build of netcom refuses `DGRAM` in `Socket::open()` with `UNKNOWN`: libzmq 4.3.5
would create the socket all the same, only its public header hides the name.

## Step 2: Read the address frame

Find `// the address is the text before the zero byte`. The UDP engine of libzmq writes the address of the sender as a
C string: `127.0.0.1:5845` is 14 characters and the frame holds 15 bytes. `receiveDatagram()` keeps the text before
the zero byte. A send takes the address with or without that byte, because libzmq reads it with its length.

Find `// the address frame names the peer`. `sendDatagram()` sends the address frame and then the body. That is the
whole protocol: no greeting, no routing id, no handshake.

## Step 3: Run the example

Run `build-drafts/netcom_example_44_dgram_gateway`. The log lines of the sockets go to the standard error; the
standard output reads:

```
the gateway is a DGRAM on udp://127.0.0.1:5541, its PUB is inproc://nmea
PASS the GPS receiver and the gateway bound their ports and got their own probes
the sentence sent at once after the bind of the gateway: lost
the gateway received the address frame "127.0.0.1:5845" of 15 bytes with its zero byte and the body "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"
PASS the address frame names the GPS receiver and the body is its sentence
PASS the subscriber of the PUB got the sentence in an envelope
the GPS receiver got "ack" from "127.0.0.1:5541"
PASS the reply went back through the address frame to the GPS receiver
a send without the address frame: -1 EINVAL
PASS libzmq refused the send without an address frame with EINVAL
PASS Socket refused a reply of 1473 bytes before zmq_send and sent one of 1472
every step behaved as expected
```

The exit code is `0`.

## Step 4: Lose the first sentence

Find `// the gateway binds and the receiver sends at once`. The receiver sends its sentence right after
`gateway.bind()` returned. That sentence is lost: the I/O thread has not opened the UDP socket yet, and the kernel
drops a datagram for a port that nobody holds. In 50 runs it was lost 50 times. A device that sends again after a
timeout heals that; a gateway that must not lose it waits for its own probe first, as `waitForOwnProbe()` does: it
sends `probe` to its own address every ten milliseconds until one comes back. A probe that comes back late is skipped
by `receiveSentence()`.

## Step 5: Publish and reply

Find `// the gateway publishes the sentence and replies to its sender`. `bridgeSentence()` publishes the sentence on
the topic `nmea.` and the address of its sender, in an envelope of the message type `0x0101`, and sends `ack` to the
address. The subscriber reads the envelope and checks the body.

## Step 6: Break the rules of a send

Find `// a DGRAM must get the address frame first`. A single frame has no peer: `zmq_send()` returns `-1` and
`zmq_errno()` is `EINVAL`. A frame without a port is not refused there: the I/O thread reads the address and drops the
datagram in silence (`tests/test_DraftDgram.cpp` shows it).

Find `// a reply above the cap stays in the gateway`. The UDP engine of libzmq 4.3.5 copies every body into a buffer
of 8192 bytes without a check: 9000 bytes go out whole, 30000 bytes crash the process with a segmentation fault.
A received datagram above 8192 bytes is cut to 8192 without a sign.
`Socket::send()` refuses a `RADIO` or `DGRAM` body above `Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE`, 1472 bytes, with
`SEND_FAILED`: for a `DGRAM` that is the UDP payload of an Ethernet frame without IP fragments, a `RADIO` datagram adds
the group and its length byte. The outgoing counter shows that libzmq never saw it.

## Step 7: Bridge an external sender

Run the gateway with `tools/udp_sender.py`, which starts it, waits for its line `ready on udp://127.0.0.1:5541`,
sends one sentence from a plain socket on port 5845 and checks the reply:

```
python3 tools/udp_sender.py --port 5541 -- build-drafts/netcom_example_44_dgram_gateway --external --port 5541
```

The sender prints the lines of the gateway with `gateway| `, then `sent 1 sentences, received 1 replies "ack" from
127.0.0.1:5541` and `the gateway ended with 0`, and ends with the exit code `0`. Without a command after `--` the
sender repeats each sentence every 100 ms until the reply comes, so it may also start first:

```
python3 tools/udp_sender.py --port 5541 --sentence '$GPGGA,123519' &
build-drafts/netcom_example_44_dgram_gateway --external --port 5541
```

## Step 8: Ask for the usage

Run `build-drafts/netcom_example_44_dgram_gateway --help`. It prints the usage on the standard output and ends with
the exit code `0`:

```
usage: netcom_example_44_dgram_gateway [options]
  --help         print this usage text and exit
  --port PORT    UDP port of the gateway on the loopback address (1024 to 65535, default 5541)
  --external     bridge the sentences of an external sender, tools/udp_sender.py, instead of the GPS receiver of this process
  --sentences N  sentences that the external mode bridges before it ends (1 to 1000, default 1)
  --seconds N    longest wait of the external mode for its sentences (1 to 600, default 10)
```

An unknown option, an argument or a port below 1024 prints its reason and the same usage on the standard error and
ends with the exit code `64`.

## Try it yourself

1. Run `python3 tools/udp_sender.py --count 5 -- build-drafts/netcom_example_44_dgram_gateway --external --sentences 5`
   and count the publications in the output of the gateway.
2. Send a sentence with `nc -u 127.0.0.1 5541` while the gateway runs with `--external --seconds 30`: type a line and
   read the reply in the terminal of `nc`.
3. Remove `waitForOwnProbe()` from `runExternal()` and start the sender first: how many sentences does it repeat
   before the first reply?
4. Raise the cap in `Settings.h` to 9000 and read why the `static_assert` refuses it.

## Where this is used

- `tests/test_DraftDgram.cpp`: the address frame with its zero byte, the reply with or without that byte, `EINVAL`
  without an address frame, the silent drop of a wrong address and the cap of `Socket::send()`.
- `tools/udp_sender.py`: the GPS receiver with a plain socket, with its own `--self-test`.
- Lectures: L019 (`STREAM`), L111 (the first datagram after a bind) and L112 (this example).
