# 04 Messages and Buffers

This example takes a ZeroMQ message apart: how a `zmq::message_t` is built and which constructors copy, what the results of `send()` and `recv()` mean, how a receive into a small buffer reports that it cut the message, how a buffer travels without a copy and when libzmq gives it back. The last part uses the `Socket` class of netcom, the boundary where every exception of cppzmq ends and the caller gets a status.

## What you will learn

- Which `zmq::message_t` constructors copy their bytes (a size, a string, data and size, a range) and how `move()` and `copy()` differ.
- Why a copy of a large message shares its bytes by reference counting and a copy of a small message does not.
- How `send_result_t`, `recv_result_t` and `recv_buffer_result_t` report a size, an empty result (`EAGAIN`) or a truncation.
- How a message of your own buffer travels without a copy, when the free function is called, and what `zmq_send_const()` is for.
- How `Socket` turns `EAGAIN`, `EFSM`, a foreign thread and a shut down context into `WOULD_BLOCK`, `WRONG_STATE`, `WRONG_THREAD` and `TERMINATED`.

## Before you start

1. Watch lecture L012 "Messages and buffers: message_t, results, zero-copy and the Socket boundary" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_04_messages_buffers`.

To build only this example, run `cmake --build build --target netcom_example_04_messages_buffers`.

## Step 1: Read the constructors

Open `examples/04_messages_buffers.cpp` and find `checkConstructors()`. A message without arguments is empty. `zmq::message_t sizedMessage(5)` holds five bytes that the caller fills, here with `std::fill_n`. `zmq::message_t textMessage(source)` copies a `std::string`: the program changes `source` afterwards and the message keeps the old text. The constructors of data and size and of a range (`begin`, `end`) copy as well. The message owns its bytes in all of them, and none of them can fail without the memory of the computer being gone.

`printAnswer()` prints a question with `yes` or `no` and returns the answer, so every line of the output is also a check of the program.

## Step 2: Read move and copy

Find `checkMoveAndCopy()`. A message can not be copied by `=`, its copy constructor is deleted. `moved.move(original)` hands the content over and leaves `original` empty, which is what the move constructor does too. `largeCopy.copy(largeMessage)` makes a second message that refers to the same bytes, counted by a reference counter inside libzmq. For a large message (100 bytes) the two `data()` pointers are equal. A small message (up to 33 bytes) is stored inside the message object itself, so its copy has its own bytes and a different pointer. Treat the data of a message as read-only whenever the message was copied.

## Step 3: Read the results

Find `checkResults()`. `joinPair()` joins two PAIR sockets on inproc: it sets the linger of both and a receive timeout on the bound one, then calls `zmq_bind()` and `zmq_connect()` through `handle()` and checks each for `-1`, so the bind and the connect cannot throw. `recv()` with `zmq::recv_flags::dontwait` on an idle socket returns an *empty* result: nothing is wrong, nothing arrived. `send()` returns the number of bytes that were queued. `recv()` into a `zmq::message_t` returns the size of the message.

The last part receives a message of 10 bytes into a buffer of 4 bytes with `recv(zmq::buffer(smallBuffer))`. The result is a `recv_buffer_size` with two numbers: `size` is what was written (4) and `untruncated_size` is what the message had (10). `truncated()` is true. The 6 bytes that did not fit are lost. Use a buffer receive only when you know the size limit, and check `truncated()` every time.

## Step 4: Read the zero-copy send

Find `checkZeroCopy()`. `zmq::message_t(data, size, countFreedBuffer, &freedCount)` makes a message from a buffer of the program without a copy. libzmq calls the free function `countFreedBuffer()` exactly once, when the last message that refers to the buffer is closed. The program counts the calls in a `std::atomic`, because libzmq may call the function from another thread.

The check has a context of its own, and it is declared after `payload` and `freedCount`. Local objects are destroyed in reverse order, so the sockets and the context go first. If a message is still queued when the check ends, the termination of the context closes it and calls the free function while the buffer and the counter still exist.

The program checks the three facts of the rule: the free function was not called by the send, the receiver sees the very same bytes (`receivedMessage.data() == payload.data()`, which is true on inproc and not on tcp), and the free function is called once after `receivedMessage.rebuild()` closed the message. The buffer must stay valid and unchanged until that call.

`zmq_send_const()` is the C call for a buffer that lives as long as the program, such as a string literal. It has no free function, so libzmq never copies it and never frees it.

## Step 5: Read the Socket boundary

Find `checkSocketBoundary()`. `Context::Context` and `Socket::Socket` are the classes of the transport library. The context is declared first, then the sockets, so the sockets are destroyed first. `open()` creates the socket in the calling thread, `bind()` and `connect()` take the endpoint, `send()` and `receive()` take a `std::vector<zmq::message_t>` of frames and a flag that says whether the call may block.

The program then makes the statuses appear one by one. `receive()` on an idle reply socket is `WOULD_BLOCK`. A second `send()` of the request socket is `WRONG_STATE`, the `EFSM` of example 07. `receive()` from another thread is `WRONG_THREAD`, because only the thread that opened a socket may use it. After `context.shutdown()` a receive is `TERMINATED`, the `ETERM` of example 03. The helper `receiveWithin()` tries without blocking until the message arrives or `Settings::REQUEST_TIMEOUT_MSEC` is over.

Nothing in this part throws. `Socket` catches `zmq::error_t` in its own methods, writes one warning to standard error that names the socket and returns the status.

## Step 6: Run the program

Run `build/netcom_example_04_messages_buffers`. You get:

```
empty message: 0 bytes ""
message of a size: 5 bytes "aaaaa"
message of a string: 8 bytes "original"
message of data and size: 5 bytes "bytes"
message of a range: 5 bytes "bytes"
empty message is empty: yes
message of a size has its size: yes
message of a string kept the old text: yes
data and range messages are equal: yes
moved message: 10 bytes "moved text"
message after the move: 0 bytes ""
source is empty after the move: yes
copy of a large message shares its bytes: yes
copy of a small message has its own bytes: yes
receive without a message is an empty result: yes
send result holds the size of the message: yes
received message: 10 bytes "0123456789"
receive result holds the size of the message: yes
receive into a buffer of 4 bytes cut a message of 10 bytes
receive into a small buffer reports the truncation: yes
send of the zero-copy message queued it: yes
free function was not called by the send: yes
received message: 34 bytes "this buffer is sent without a copy"
receiver sees the buffer of the sender: yes
free function was called once after the close: yes
received constant: 13 bytes "constant text"
receiver sees the constant buffer: yes
sockets opened, bound and connected
receive on an idle reply socket: WOULD_BLOCK
first send of the request socket: SENT
second send of the request socket: WRONG_STATE
receive of the reply socket: RECEIVED
reply socket received "status?"
send of the reply socket: SENT
receive of the request socket: RECEIVED
request socket received "ok"
receive in another thread: WRONG_THREAD
receive after the shutdown: TERMINATED
request socket counted one sent and one received message: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 7: Understand the output

- The first nine lines show the constructors. `message of a string: 8 bytes "original"` proves that the message kept the old text after the string changed.
- `copy of a large message shares its bytes` and `copy of a small message has its own bytes` are the two storage forms of a message.
- `receive into a buffer of 4 bytes cut a message of 10 bytes` is the truncation: the first number is `size`, the second `untruncated_size`.
- `received message: 34 bytes ...` and `receiver sees the buffer of the sender: yes` are the zero-copy part. `free function was called once after the close` is the end of the lifetime of the buffer.
- The lines with the status names come from `Socket`. The lines that start with the time in brackets and `WARNING` or `Starting the socket` go to standard error, they are the log of the `Socket`. The warning `Socket request can not send (Operation cannot be accomplished in current state)` belongs to `WRONG_STATE`, the warning about the thread belongs to `WRONG_THREAD`.
- The last line says that the request socket counted one sent and one received message, even though a second send was tried and refused. The counters count messages that went through, not tries.

## Step 8: Ask for the usage

Run `build/netcom_example_04_messages_buffers --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_04_messages_buffers [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_04_messages_buffers --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Break the lifetime rule. In `checkZeroCopy()` add `payload.at(0) = 'T';` right after `connectSocket.send(sentMessage, ...)`. The program still ends with 0, but the line `received message` now shows `"This buffer is sent without a copy"`: the receiver looks at bytes that the sender changed after the send. Never change a buffer before its free function was called.
2. Count without the close. Delete the line `receivedMessage.rebuild();`. The line `free function was called once after the close` now says `no` and the program ends with 1. The message is closed later, when `receivedMessage` is reused for the constant text.
3. Cut a message at 10 bytes. Change `smallBufferSize` to 10. `truncated()` is false, the line `receive into a small buffer reports the truncation` says `no` and the program ends with 1.
4. Add a status. In `checkSocketBoundary()` send `answerFrames` a second time right after the first send and print the status: `static_cast<void>(printStatus("second send of the reply socket", replySocket.send(answerFrames, false), Definitions::SocketStatusType::WRONG_STATE));`. The reply socket has already answered, so the line says `WRONG_STATE` again.
5. Try the deprecated call. Add `const int value = 0; bindSocket.setsockopt(ZMQ_LINGER, &value, sizeof(value));` to `checkResults()` in a scratch copy. The build stops with a deprecation error, because the compiler flags of netcom make every warning an error: use `socket.set(zmq::sockopt::linger, 0)`.

## Where this is used

- `transport/src/Socket.cpp`: `Socket::send()`, `Socket::receive()` and the table that maps every errno to a status.
- `core/src/Definitions.cpp`: `fromSocketStatusType()` and `toSocketStatusType()`.
- `tests/test_ApiMessage.cpp`: copies, moves, truncation and the free function in detail. `tests/test_Socket.cpp`: the statuses of the calls, `tests/test_Context.cpp`: `TERMINATED`.
- Lectures: L012 (this example), L014 (frames of one message) and L018 (one socket per thread).
