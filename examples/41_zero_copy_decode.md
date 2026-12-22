# 41 Zero-Copy Decode

This example sends a large result in chunks under a credit window and decodes every chunk by reference, straight from the `zmq::message_t` that carries it. The header of a chunk is packed into a `msgpack::vrefbuffer` together with a reference to the body, every piece of the vrefbuffer becomes one frame, and the body frame is the buffer of the sender itself, sent without a copy. The receiver grants more credit as it consumes the chunks. With `--hwm-only` there is no credit, and only the default high-water marks stop the sender.

## What you will learn

- How a credit window granted by the receiver keeps the memory of a large transfer flat, and how the memory grows when only the high-water mark stops the sender.
- How a `msgpack::vrefbuffer` holds a copied header and a referenced body side by side, and how its pieces become the frames of one multipart message.
- How a `zmq::message_t` with a free function sends a buffer without a copy, and who frees it when.
- How `msgpack::unpack` with a reference function decodes a chunk by reference, and why the views must not outlive the message.
- Why the library copies by default: `MessageReader` copies strings and binaries into its zone, so no view outlives its frame. This example calls `msgpack::unpack` outside that boundary, which is its teaching exception in `tools/analysis/style_exceptions.txt`.

## Before you start

1. Watch lecture L079 "Large results: chunks, credit-based flow control and zero-copy sends" (section S016).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_41_zero_copy_decode`.

To build only this example, run `cmake --build build --target netcom_example_41_zero_copy_decode`.

## Run it

```
./build/netcom_example_41_zero_copy_decode
./build/netcom_example_41_zero_copy_decode --chunks 1000 --chunk-size 65536 --hwm-only
```

Add `2>/dev/null` to hide the log lines of the sockets, as the steps below do.

## Step 1: Run the credit window

Run `build/netcom_example_41_zero_copy_decode 2>/dev/null`. The receiver gets 16 chunks of 4096 bytes. The sender may have 8 chunks in flight and the receiver grants 4 more after every 4 chunks it consumed:

```
chunks 16 of 4096 bytes, credit window 8
sent 16, received 16, sends refused 0
most chunks outstanding 8, buffers allocated 8, credit messages 4
headers decoded by reference 16, chunks with a wrong CRC32 0
all chunks arrived, never more than the credit in flight
```

Read the numbers. "Most chunks outstanding" is the largest number of chunks that were sent and not yet consumed, and it never goes above the window. "Buffers allocated" is the memory of the sender: eight buffers of 4096 bytes, whatever the size of the result. With credit the example turns the high-water marks off, so only the credit stops the sender and no send is ever refused. A small queue would not do as a second limit here: libzmq tells the sending side about the reads of the other side only in batches, so a queue just above the window can refuse a send although the receiver took every chunk.

## Step 2: Read how a chunk is built

Open `examples/41_zero_copy_decode.cpp` and find `sendChunk`. It packs the header, a small msgpack array of the index, the chunk count, the size of the body, its CRC32 and the label `chunk`, into a `msgpack::vrefbuffer`. A vrefbuffer copies small writes into its own memory and only keeps a pointer to large ones. The header consists of small writes, so it ends up as one copied piece. Then `append_ref` adds the body as a reference, a pointer and a size, without touching its bytes. `vector()` now holds two pieces: the header and the body in place.

Every piece becomes one frame of a multipart message. The header frame is a copy of about 20 bytes. The body frame is built with `zmq::message_t(data, size, releaseSlot, hint)` on the pointer of the second piece, so libzmq sends the buffer of the sender without copying it and calls `releaseSlot` when the message is gone. Until then the buffer must stay untouched. Every buffer has a flag in `Flags` that the free function clears, and `getFreeSlot` reuses only a buffer whose flag is clear. The free function can run in another thread, which is why the flags are atomic. The buffers and the flags live in `std::deque` containers, which never move an element when they grow, so the pointers that a message holds to a buffer and to its flag stay valid.

A failed send does not leak the buffer. When libzmq refuses a message, destroying it calls the free function as well. The vrefbuffer itself may go at the end of `sendChunk`: the header frame holds its own copy, and the body frame points at the buffer of the sender, not into the vrefbuffer.

Every frame is limited on its own. `ZMQ_MAXMSGSIZE`, the `maximumMessageSize` of `SocketOptions`, is checked per frame by the receiving side of a TCP or IPC connection, so a result of any size passes as long as every chunk fits. Over inproc nothing decodes the frames, so the example keeps the limit itself: `--chunk-size` stops at the maximum message size, and the receiver counts a larger body frame as wrong.

## Step 3: Read how a chunk is decoded

Find `receiveChunk`. It calls `msgpack::unpack` with the function `referenceInFrame`, which answers yes for every string and binary. The label of the header is then not copied into a zone: its pointer lies inside the frame. The example checks the type of every field before it reads a value, compares the pointer of the label with the range of the frame, and counts the chunks where it lies inside ("headers decoded by reference 16"). Then it checks the body against the CRC32 of its header and folds it into the CRC32 of the whole result.

The price is a rule you must keep: the `msgpack::object` points into the frame, so it is valid only while the `zmq::message_t` lives. Use it before the frame goes out of scope, copy what you need to keep, and never store the pointer. An AddressSanitizer build reports a read through such a pointer after the frame is gone. This is why the library does not do it by default. `MessageReader` copies strings and binaries into its zone, which makes a decoded message independent of its frame. The call without a reference function would do the same here. The example is the one place that breaks this on purpose, for about 20 bytes of header, and the exception is written down in `tools/analysis/style_exceptions.txt`.

## Step 4: See what the credit window does

Run `build/netcom_example_41_zero_copy_decode --chunks 200 --chunk-size 65536 --credit 1 2>/dev/null`. With a window of one chunk the sender waits for a credit message after every chunk:

```
chunks 200 of 65536 bytes, credit window 1
sent 200, received 200, sends refused 0
most chunks outstanding 1, buffers allocated 1, credit messages 200
headers decoded by reference 200, chunks with a wrong CRC32 0
all chunks arrived, never more than the credit in flight
```

It is slow, but the sender needs one buffer of 64 KiB for the whole transfer of 12.5 MiB. Run it again with `--credit 64`: 64 buffers, and 6 credit messages instead of 200. This is the knob that a real service tunes, memory against round trips.

## Step 5: Without credit, only the high-water mark

Run `build/netcom_example_41_zero_copy_decode --chunks 1000 --chunk-size 65536 --hwm-only 2>/dev/null`. The sockets keep their default high-water marks of 1000 messages, and nobody tells the sender to wait:

```
chunks 1000 of 65536 bytes, no credit, high-water mark only
sent 1000, received 1000, sends refused 0
most chunks outstanding 1000, buffers allocated 1000, credit messages 0
headers decoded by reference 1000, chunks with a wrong CRC32 0
all chunks arrived, the whole result waited in the queue at once
```

The whole result of 62.5 MiB sat in the queue before the receiver read the first chunk, and the sender holds a buffer for every chunk. Measure it: on Linux, `/usr/bin/time -f "%M KB" build/netcom_example_41_zero_copy_decode --chunks 1000 --chunk-size 65536 --hwm-only 2>&1 >/dev/null | tail -1` prints a peak resident memory of about 69000 KB, and the same command without `--hwm-only` prints about 5600 KB. With `--chunks 5000` the high-water mark finally stops the sender:

```
chunks 5000 of 65536 bytes, no credit, high-water mark only
sent 5000, received 5000, sends refused 2
most chunks outstanding 2000, buffers allocated 2001, credit messages 0
headers decoded by reference 5000, chunks with a wrong CRC32 0
all chunks arrived, only the full queue stopped the sender
```

Over inproc the queue of a pipe holds the send high-water mark of one side plus the receive high-water mark of the other, 2000 messages here, which are 125 MiB of chunks per peer, and the peak resident memory grows to about 134000 KB. The chunks did arrive, because ZeroMQ does not drop on a DEALER, but only the queue limit of the library kept the sender in check, and the sender knew nothing about the state of the receiver. Every refused send is a place where a real sender would block: a blocking send stops its whole thread, and in a reactor that means every other socket stops too. Credit gives the receiver the control: it says how many chunks it can take, the memory stays at the window, and the sender never blocks.

## Step 6: Check the exit code and the usage

Run `echo $?` after any run above. The program prints `0` when every chunk arrived, every CRC32 matched, all headers were decoded by reference and the flow behaved: with credit, no send was refused and never more than the window was in flight; with `--hwm-only`, either the whole result was queued at once or a full queue refused a send. It prints a warning and ends with `1` otherwise. A wrong command line, such as `--chunk-size 0`, prints its reason and the usage and ends with `64`. `--help` prints the usage and ends with `0`.

## Try it yourself

1. Run with `--chunk-size 65536`, the largest chunk, and `--chunk-size 65537`: the second is refused by the command line, because a chunk must fit a message.
2. Change `referenceInFrame` to return `false` and run again. Everything still works, but "headers decoded by reference" is 0 and the program ends with `1`: the label is now copied into the zone of the handle.
3. In `sendChunk` add one to `chunkChecksum` before it is packed. The receiver counts every chunk as wrong and the program ends with `1`.
4. Give `--credit 1024 --chunks 100000 --chunk-size 1`. How many buffers does the sender allocate, and how many credit messages go back?
5. Replace `append_ref` with `chunkBuffer.write(...)` and run with `--chunk-size 16`. `write` copies everything below the reference size of 32 bytes, so the body joins the copied header, the vrefbuffer holds one piece, and `sendChunk` refuses the chunk. With the default chunk size `write` references the body again.

## Where this is used

- `Worker` (apps/jobq) sends the chunks of a render result under the credit of the client, each body built in its message without a copy.
- `JobClient` (apps/jobq) hands every chunk to its handler as a pointer and a size, never buffers a whole result, grants credit after every few chunks, and starts the result again when a newer attempt of the job begins.
- `tests/test_JobqLargeResult.cpp`: a render of 64 MiB through a mock broker with never more than the window on its way, the credit window with no credit, a job that moves to another worker in the middle of its stream, and a chunk that changes on its way.
- Example 15 is the high-water mark in isolation, example 22 sends a vrefbuffer as a multipart message, example 23 is `msgpack::unpack` without the reference function.
- Lecture: L079.
