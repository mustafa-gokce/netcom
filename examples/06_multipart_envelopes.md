# 06 Multipart Envelopes

This example sends messages of several frames and prints every frame in hex. It shows that a multipart message arrives whole or not at all, how the rcvmore loop reads it, what the helpers `send_multipart`, `recv_multipart` and `multipart_t` do, and what a REQ socket and a DEALER socket put in front of a message that travels through a ROUTER: the routing id frame and the empty delimiter frame.

## What you will learn

- How `send_flags::sndmore` and `message_t::more()` join the frames of one message, and why the receiver sees all of them or none.
- How to write the rcvmore loop, and what a receive that stops early leaves for the next receive.
- How `zmq::send_multipart()`, `zmq::recv_multipart()` and `zmq::multipart_t` replace the loops.
- The envelope of a request that crosses a ROUTER: a routing id frame, an empty delimiter frame and the body.
- How to choose a routing id, which rules it has and how a DEALER differs from a REQ.
- Where netcom stops a message with too many frames.

## Before you start

1. Watch lecture L014 "Multipart messages and envelopes: frames, routing ids and empty delimiters" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_06_multipart_envelopes`.

To build only this example, run `cmake --build build --target netcom_example_06_multipart_envelopes`.

## Step 1: Read the frames of one message

Open `examples/06_multipart_envelopes.cpp` and find `checkMultipart()`. The first frame is sent with `zmq::send_flags::sndmore`: more frames follow, so the message is not complete. A `recv()` with `dontwait` on the other side finds nothing, because libzmq does not show a half message. Then the second frame is sent with `sndmore` and the third without, which completes the message, and the three frames arrive together.

`receiveFrames()` is the rcvmore loop. It receives a frame into the last element of a vector and reads `message_t::more()` of that frame: while it is true, another frame of the same message follows. The vector holds one message and nothing else. `printFrames()` prints the number of frames and, for each frame, its number, its size and its bytes in hex with `Utils::getHexText()`. An empty frame prints `(empty)`.

At the end of the function a receive stops after the first frame of a two-frame message. The next `recv()` returns the second frame of *the same message*, its `more()` is false. A receive loop that does not read to the end of a message mixes it with the next one.

## Step 2: Read the helpers

Find `checkHelpers()`. `zmq::send_multipart(socket, frames)` sends every message of a range with `sndmore`, except the last one. `zmq::recv_multipart(socket, std::back_inserter(frames))` receives every frame of the next message and returns their number. `zmq::multipart_t` is a queue of frames: `addstr()` appends a frame, `pushstr()` puts one in front, `popstr()` takes one from the front, `send()` and `recv()` talk to a socket. The program sends `header` and `body` and reads them back in that order.

## Step 3: Read the envelope of a request

Find `checkRequestEnvelope()`. A REQ socket sends one frame, `ping`, to a ROUTER socket. The REQ socket adds an *empty delimiter frame* in front of the body. The ROUTER socket adds a *routing id frame* in front of that, the identity of the connection. The router therefore receives three frames: routing id, empty delimiter, body. The routing id of a connection that chose none is generated: 5 bytes, a zero byte and four more. The program checks the size and the first byte, and does not print the bytes, because they depend on the C library and on the `rand()` calls before the ROUTER (with glibc this example shows `00 6B 8B 45 67` in every run).

The router answers with the same envelope: a copy of the routing id frame, an empty frame and the body `pong`. The ROUTER socket uses the first frame to find the connection and removes it. The REQ socket removes the empty delimiter and delivers only the body to the application: one frame, `pong`.

## Step 4: Read the routing id

Find `checkRoutingId()`. A DEALER socket chooses its routing id before it connects: `set(zmq::sockopt::routing_id, "client-A")`. A DEALER adds no delimiter, so the router sees two frames: the chosen id and the body. A routing id has 1 to 255 bytes. The program sets an id of 0 bytes and an id of 256 bytes through the C API and checks that libzmq refuses both with `EINVAL`. A routing id that starts with a zero byte is reserved for the ids that ZeroMQ generates, so choose text.

## Step 5: Read the frame limit

Find `checkFrameLimit()`. The `Socket` of netcom refuses a message of more than `Settings::MaximumFrameCount` frames with `TOO_MANY_FRAMES`, before anything is sent. The limit is a build value (8 in the default build), so a program can not be made to receive a message of thousands of tiny frames. The program sends a vector of 8 empty frames, which is allowed, and a vector of 9, which is refused. A refused message stays untouched in the vector, and the program checks that all 9 frames are still there. A successful send moves the content out of every frame and leaves the frames empty.

## Step 6: Run the program

Run `build/netcom_example_06_multipart_envelopes`. You get:

```
receiver sees nothing before the last frame: yes
received with the rcvmore loop, frame count 3
  frame 0, 6 bytes: 68 65 61 64 65 72
  frame 1, 4 bytes: 62 6F 64 79
  frame 2, 7 bytes: 74 72 61 69 6C 65 72
three frames arrived in order: yes
next receive returned the second frame of the same message: yes
received with recv_multipart, frame count 3
  frame 0, 5 bytes: 61 6C 70 68 61
  frame 1, 4 bytes: 62 65 74 61
  frame 2, 5 bytes: 67 61 6D 6D 61
send_multipart and recv_multipart moved three frames: yes
multipart_t sent header and body and popstr read them in order: yes
frame 0 is a generated routing id of 5 bytes that starts with 00: yes
frame 1 is the empty delimiter: yes
frame 2 is the body that the request socket sent: yes
frames of the request at the router: routing id, delimiter, body
frames of the answer at the request socket, frame count 1
  frame 0, 4 bytes: 70 6F 6E 67
request socket got the body without an envelope: yes
frames of the dealer message at the router, frame count 2
  frame 0, 8 bytes: 63 6C 69 65 6E 74 2D 41
  frame 1, 5 bytes: 68 65 6C 6C 6F
router sees the chosen id and the body, no delimiter: yes
routing ids of 0 and of 256 bytes are refused with EINVAL: yes
send of 8 frames: SENT
send of 9 frames: TOO_MANY_FRAMES
frame limit of this build is enforced by the Socket: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 7: Understand the output

- `receiver sees nothing before the last frame: yes` is the atomic delivery.
- Each frame of the three-frame message has its number, its size and its bytes: `68 65 61 64 65 72` is `header`, `62 6F 64 79` is `body`.
- `next receive returned the second frame of the same message: yes` is the trap of the loop that stops early.
- `frames of the request at the router: routing id, delimiter, body` is the envelope of a REQ socket. The three checks above it are the sizes and the first byte of the frames.
- `frames of the answer at the request socket, frame count 1` shows that the REQ socket removed the envelope again.
- `router sees the chosen id and the body, no delimiter: yes` is the DEALER. The bytes `63 6C 69 65 6E 74 2D 41` are `client-A`.
- The last lines come from the `Socket`: eight frames are sent, nine frames are refused with `TOO_MANY_FRAMES` and a warning on standard error.

## Step 8: Ask for the usage

Run `build/netcom_example_06_multipart_envelopes --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_06_multipart_envelopes [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_06_multipart_envelopes --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Print the generated id. In `checkRequestEnvelope()` add `printFrames("request at the router", requestFrames);` before the checks. The first frame shows five bytes that start with `00`. The four bytes after the zero depend on the C library and on the `rand()` calls before the ROUTER; with glibc this example shows `00 6B 8B 45 67` in every run.
2. Add a delimiter to the DEALER. Send an empty frame before the body in `checkRoutingId()`, with `zmq::send_flags::sndmore`. The router now sees three frames, the same shape as the REQ socket produces, so the line `router sees the chosen id and the body, no delimiter` says `no` and the program ends with 1. That shape is why a DEALER with a delimiter can talk to a REP socket, which expects it.
3. Leave out the delimiter in the reply. In `checkRequestEnvelope()` remove the line `replyFrames.emplace_back();`. The REQ socket drops a message without the delimiter, the receive ends empty after `Settings::REQUEST_TIMEOUT_MSEC` and the program ends with 1.
4. Change the limit. In `CMakeLists.txt` change `set(MAXIMUM_FRAME_COUNT 8)` to `set(MAXIMUM_FRAME_COUNT 4)`, then build and run the example again. The frame limit is 4 now, and the lines say `send of 4 frames: SENT` and `send of 5 frames: TOO_MANY_FRAMES`.
5. Choose a longer id. Set the routing id to a text of 255 characters and the DEALER is accepted, with 256 characters libzmq refuses it.

## Where this is used

- `core/src/Utils.cpp`: `getHexText()`, the one function that prints bytes in hex.
- `transport/src/Socket.cpp`: sends and receives a `std::vector<zmq::message_t>` and enforces `Settings::MaximumFrameCount`.
- `message/src/Envelope.cpp`: the envelope of netcom messages, which comes after the frames of this example in the payload.
- `tests/test_ApiMultipart.cpp`: atomicity, the rcvmore loop and `multipart_t` as tests.
- Lectures: L014 (this example), L015 (REQ and REP) and L016 (DEALER and ROUTER).
