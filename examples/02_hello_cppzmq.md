# 02 Hello cppzmq

This example does the same round trip as example 01 with cppzmq, the C++ header library on top of libzmq. The code is much shorter, because objects close themselves and a failed call throws `zmq::error_t`. The example also shows the one place where cppzmq does not throw, the empty result of a call that would block, and it builds the error object that a failed `connect()` would throw.

## What you will learn

- How `zmq::context_t`, `zmq::socket_t` and `zmq::message_t` replace the handles of the C API, and why their destructors close in the right order.
- How `send()` and `recv()` return `zmq::send_result_t` and `zmq::recv_result_t`, which are `std::optional<size_t>`: a value is a size, an empty result is `EAGAIN`.
- Which failures throw: every other error becomes a `zmq::error_t` with the errno of libzmq.
- How `socket.handle()` gives the C API handle, so a C call can show an error without an exception.
- Why netcom wraps cppzmq in `Socket`, which is the subject of example 04.

## Before you start

1. Watch lecture L010 "What ZeroMQ is, and hello world in the C API and in cppzmq" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_02_hello_cppzmq`.

To build only this example, run `cmake --build build --target netcom_example_02_hello_cppzmq`.

## Step 1: Compare the setup with example 01

Open `examples/02_hello_cppzmq.cpp`. `main()` creates a `zmq::context_t` with `Settings::IO_THREAD_COUNT` I/O threads. There is no `zmq_ctx_term()`: the destructor of the context does it when `main()` returns. `runHello()` creates the two sockets as local objects, after the context was created. C++ destroys objects in the reverse order of their creation, so the sockets are closed first and the context is terminated last, which is the order that example 01 had to write by hand.

Find `// set the linger and the receive timeout`. `socket.set(zmq::sockopt::linger, ...)` replaces `zmq_setsockopt()`. The option names are types of `zmq::sockopt`, so a wrong type of value does not compile.

## Step 2: Read the send and receive results

Find `sendText()` and `receiveText()`. `socket.send(zmq::buffer(text), zmq::send_flags::none)` returns a `zmq::send_result_t`. The result is empty only when the call would block (`EAGAIN`) and every other error throws. The program checks `has_value()` anyway, because a result that nobody reads is a bug waiting for a day when the flag is `dontwait`. `socket.recv(message, zmq::recv_flags::none)` works the same way.

The names of the flags are `zmq::send_flags::none`, `zmq::send_flags::dontwait` and `zmq::send_flags::sndmore`, and `zmq::recv_flags::none` and `zmq::recv_flags::dontwait`. They are scoped enumerations that combine with `|`.

## Step 3: Read the empty result

Find `checkEmptyReceive()`. After the three rounds the reply socket has nothing to receive. `recv()` with `zmq::recv_flags::dontwait` returns an empty result, and the program prints `receive without waiting returned an empty result`. No exception was thrown, because "nothing there yet" is not an error of ZeroMQ.

## Step 4: Read the error that would be thrown

Find `checkFailedCall()`. A failing `connect()` of cppzmq throws a `zmq::error_t`, and this course does not catch exceptions in its examples. The example shows the same failure through the C API, on the handle of the same socket: `zmq_connect(socket.handle(), "no-such-transport://nowhere")` returns `-1`. The line `const zmq::error_t error;` builds the exception object without throwing it, which reads `zmq_errno()` into `error.num()` and the text into `error.what()`. That is exactly what the exception of a failed `connect()` would carry: error 93 (`EPROTONOSUPPORT`, "Protocol not supported") on Linux.

Calls such as `socket_t(context, type)`, `bind()`, `connect()` and `set()` throw when libzmq refuses them. This example does not catch them: an uncaught `zmq::error_t` ends the program with `std::terminate`. The `Socket` class of example 04 catches them in one place and gives the caller a status instead.

## Step 5: Run the program

Run `build/netcom_example_02_hello_cppzmq`. You get:

```
context created
REQ and REP sockets created
reply socket bound, request socket connected
round 1: REQ sent Hello
round 1: REP received Hello
round 1: REP sent World
round 1: REQ received World
round 2: REQ sent Hello
round 2: REP received Hello
round 2: REP sent World
round 2: REQ received World
round 3: REQ sent Hello
round 3: REP received Hello
round 3: REP sent World
round 3: REQ received World
receive without waiting returned an empty result
a failed connect() throws zmq::error_t 93 (Protocol not supported)
closing the sockets
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 6: Understand the output

- The first 15 lines are the lines of example 01 with the same meaning: the setup, then three rounds of four lines.
- `receive without waiting returned an empty result` is the `EAGAIN` path of cppzmq: an empty `std::optional`, no exception.
- `a failed connect() throws zmq::error_t 93 (Protocol not supported)` shows the number and the text of the exception that a failed `connect()` would throw. The number is the errno of the platform, it differs on Windows.
- `closing the sockets` is printed when `runHello()` is about to return. The destructors of the two sockets close them right after this line, and the context is terminated when `main()` returns.

## Step 7: Ask for the usage

Run `build/netcom_example_02_hello_cppzmq --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_02_hello_cppzmq [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_02_hello_cppzmq --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Provoke the exception. In `runRounds()` replace `requestSocket.connect(endpoint);` by `requestSocket.connect("no-such-transport://nowhere");`. The program ends with `terminate called after throwing an instance of 'zmq::error_t'` and `what():  Protocol not supported`, and on Linux the shell shows the exit code 134 (abort). Put the line back.
2. Look at the size. Print `sentSize.value()` in `sendText()` with `Utils::printLine()`. It is 5 for `Hello`, the number of bytes that were queued.
3. Send without waiting. Change `zmq::send_flags::none` to `zmq::send_flags::dontwait` in `sendText()`. On an inproc or tcp pipe with room the result is the same, because the send does not need to wait. A full queue would return an empty result and the program would print the warning `The send returned an empty result`.
4. Compare the code with example 01: count the lines of `runHello()` of both files.

## Where this is used

- `transport/src/Socket.cpp`: the only place of netcom that catches `zmq::error_t`, example 04 shows its statuses.
- `tests/test_ApiMessage.cpp`: the results of `send()` and `recv()` in detail.
- Lectures: L010 (this example), L012 (messages, results and the Socket boundary).
