# 01 Hello C API

This example puts a REQ socket and a REP socket in one process and lets them say hello three times through the libzmq C API. Every call that can fail is checked: the C API reports a failure as `-1` or a null pointer and `zmq_errno()` tells why. The first lines of the program are the whole C API of a request-reply pair, and the rest of the course builds on them.

## What you will learn

- How a ZeroMQ *context* owns *sockets* and why the context is created first and terminated last.
- How `zmq_bind()` and `zmq_connect()` join two sockets, and how a wildcard port that the system picks is read back with `ZMQ_LAST_ENDPOINT`.
- How `zmq_send()` and `zmq_recv()` return a size or `-1`, and why a returned size above your buffer means that the message was cut.
- How the lock step of REQ and REP lets a request and its reply alternate.
- How to turn a `-1` into a text with `zmq_strerror(zmq_errno())`.

## Before you start

1. Watch lecture L010 "What ZeroMQ is, and hello world in the C API and in cppzmq" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_01_hello_c_api`.

To build only this example, run `cmake --build build --target netcom_example_01_hello_c_api`.

## Step 1: Read the helpers

Open `examples/01_hello_c_api.cpp`. The functions above `main()` are small wrappers that make every check one line long. `warnZmqError()` builds the text of a failed call from the name of the call, `zmq_errno()` and `zmq_strerror()` and writes it as a warning to standard error. `setIntegerOption()` and `getLastEndpoint()` wrap `zmq_setsockopt()` and `zmq_getsockopt()`. `sendText()` and `receiveText()` wrap `zmq_send()` and `zmq_recv()`.

Look at `receiveText()`. `zmq_recv()` returns the *full* size of the message, even when the buffer was smaller and the message was cut. The function compares the returned size with the size of its buffer and refuses a message that did not fit. Without that guard a cut message looks like a good one.

## Step 2: Read how main() builds the pair

Find `// create the context, which owns every socket of this process`. `zmq_ctx_new()` returns a `void *`, which is compared with `nullptr`. `runHello()` creates the two sockets with `zmq_socket(context, ZMQ_REQ)` and `zmq_socket(context, ZMQ_REP)`. When the second socket can not be created, the first one is closed again before the function returns, so no path leaks a socket.

Find `// set the linger and the receive timeout, so no call waits forever`. The linger is the time that `zmq_close()` lets unsent messages wait. It comes from `Settings::SOCKET_LINGER_TIMEOUT_MSEC`, and it is never infinite. The receive timeout `ZMQ_RCVTIMEO` comes from `Settings::REQUEST_TIMEOUT_MSEC`. When no reply comes, `zmq_recv()` returns `-1` with `EAGAIN` after that time and the program ends with the exit code `1`, instead of waiting forever.

## Step 3: Read the three rounds

Find `// reply socket binds to a port that the system picks, request socket connects to it`. The program asks for `tcp://127.0.0.1:*`, built by `Endpoint::getTcpWildcardEndpoint()` from `Settings::LOOPBACK_ADDRESS`. The `*` makes the system pick a free port, and `getLastEndpoint()` reads the real endpoint back, so the example never collides with another program.

Find `// keep three rounds in lock step`. In every round the request socket sends `Hello`, the reply socket receives it and sends `World`, and the request socket receives that. A REQ socket allows exactly this order: send, receive, send, receive. Example 07 shows what happens when you break it.

## Step 4: Read the end

Find `// close both sockets before the context is terminated`. `zmq_close()` is called for both sockets and `zmq_ctx_term()` for the context. The order matters: `zmq_ctx_term()` waits until every socket of the context is closed. Example 03 shows the hang of the default linger, and its "Try it yourself" the hang of a wrong order.

## Step 5: Run the program

Run `build/netcom_example_01_hello_c_api`. You get:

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
sockets closed
context terminated
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 6: Understand the output

- `context created` and `context terminated` frame the life of the context.
- `REQ and REP sockets created` and `reply socket bound, request socket connected` are the setup. The port is not printed, because it is different in every run.
- Every round has four lines in the same order: `REQ sent Hello`, `REP received Hello`, `REP sent World`, `REQ received World`. The REP socket can only receive before it sends, and the REQ socket can only send before it receives.
- `sockets closed` comes before `context terminated`. That is the order in the program too.

The program prints only on standard output. A failed call writes `WARNING` and the text of the error to standard error.

## Step 7: Ask for the usage

Run `build/netcom_example_01_hello_c_api --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_01_hello_c_api [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_01_hello_c_api --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Break the lock step. In `runRounds()` call `sendText(requestSocket, "Hello")` twice in a row. Inside the second call `zmq_send()` returns `-1` with `EFSM` ("Operation cannot be accomplished in current state"), standard error shows the warning `zmq_send failed with 156384763 (Operation cannot be accomplished in current state)` and the exit code is `1`.
2. Connect to nowhere. In `runRounds()` connect the request socket to `Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, 1)` instead of `endpoint`. Nothing listens on port 1, so the reply socket never receives the question. After `Settings::REQUEST_TIMEOUT_MSEC` the `zmq_recv()` of the reply socket returns `-1` with `EAGAIN`, standard error shows the warning `zmq_recv failed with 11 (Resource temporarily unavailable)` and the exit code is `1`.
3. See the port. In `runRounds()` add `Utils::printLine(endpoint);` after `getLastEndpoint()`. The program prints `tcp://127.0.0.1:` and a port that the system picked, a different one in every run. A fixed port such as 5555 would fail with `Address already in use` whenever another program holds it, which is the reason that this example uses the wildcard.
4. Shrink the buffer. Set `receiveBufferSize` in `receiveText()` to 3. `zmq_recv()` returns 5, which is larger than the buffer, and the program warns that the message was cut.

## Where this is used

- `tests/test_ApiUtilities.cpp`: the C API calls of this lecture with explicit `-1` checks.
- `tests/test_ApiRequestReply.cpp`: the lock step of REQ and REP in detail.
- `docs/ZEROMQ-API.md`: one row per API item with its test tag, its lecture and its example.
- Lectures: L010 (this example), L011 (the context and the lifecycle in detail) and L015 (REQ and REP).
