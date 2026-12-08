# 03 Context Lifecycle

This example walks through the life of a ZeroMQ context and its sockets: the right order of bind, connect, close and terminate, the `EADDRINUSE` of a second bind, what the linger decides at close, and the `ETERM` that ends a blocked call. It uses the libzmq C API, because every step is one call with one return value. With the argument `hang` it also shows the classic hang of context termination, which only Ctrl-C ends.

## What you will learn

- Why `zmq_ctx_term()` must come after the `zmq_close()` of every socket, and what it waits for.
- What the *linger* of a socket is, why libzmq 4.3.5 has the default `-1` (wait forever) and why netcom always sets a finite value.
- What `zmq_bind()` returns for an endpoint that is taken (`EADDRINUSE`) and how `zmq_unbind()` frees an inproc endpoint at once.
- How `zmq_ctx_shutdown()` makes every blocked call of every thread return `-1` with `ETERM`, and why a socket belongs to the thread that created it.
- Why the classic hang happens and how the close order and a finite linger prevent it.

## Before you start

1. Watch lecture L011 "The context and the socket lifecycle: bind, connect, close, linger, ETERM" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_03_context_lifecycle`.

To build only this example, run `cmake --build build --target netcom_example_03_context_lifecycle`.

## Step 1: Read main() and the helpers

Open `examples/03_context_lifecycle.cpp`. `parseArguments()` accepts no argument or the single argument `hang` from the arguments that the `CommandLine` of `apps/common` left outside the options. Every other command line prints its reason and the usage text on the standard error and ends with the exit code 64. In the default mode `main()` runs four checks, and each check creates, uses and terminates a context of its own, so one check can not disturb the next.

Every check ends with `closeAndTerminate()`. It closes every socket that the check created with `zmq_close()`, and only then calls `zmq_ctx_term()`. A socket that could not be created is a null pointer in the list and is skipped. Because the work of a check sits in a function of its own (`exchangeMessage()`, `bindTwice()`, `queueUnsentMessage()`), a failure in the middle returns early and the check still closes and terminates in the right order.

## Step 2: Read the clean order

Find `checkCleanOrder()`. It creates the context, then a REP and a REQ socket with `createSocket()`, which warns when `zmq_socket()` returns null. `exchangeMessage()` reads the default linger of a new socket with `zmq_getsockopt(ZMQ_LINGER)` and prints it: `-1`, which means "wait forever". It then sets the linger of both sockets to `Settings::SOCKET_LINGER_TIMEOUT_MSEC`, binds the reply socket, connects the request socket and sends one message over an inproc endpoint. Every call has its own `-1` check. Back in `checkCleanOrder()`, `closeAndTerminate()` closes both sockets and then terminates the context. That is the only order that always ends.

## Step 3: Read the address in use

Find `bindTwice()`. Two REP sockets bind the same inproc endpoint. The second `zmq_bind()` returns `-1` and `zmq_errno()` is `EADDRINUSE`. The helper `isExpectedError()` prints the text of the error and checks the number. Then `zmq_unbind()` of the first socket frees the endpoint at once, because inproc endpoints live in the context, and the second `zmq_bind()` works. On tcp the port is freed a moment later, by the I/O thread of the context.

## Step 4: Read the linger

Find `queueUnsentMessage()`. A PUSH socket connects to `tcp://127.0.0.1:1`, where nobody listens: port 1 is privileged by default on Linux, so no ordinary program listens on it. The socket sends one message with `ZMQ_DONTWAIT`. The send works, because the pipe to the peer exists as soon as the socket connects, even while the connection does not. The message now waits in the pipe for a peer that never comes. `measureTermination()` sets the linger of the socket first, queues the message, then closes the socket, terminates the context and measures how long that took.

Find `checkLinger()`. With linger 0 the termination does not wait: the unsent message is dropped as soon as the closed socket ends. With the linger of `Settings`, 1000 milliseconds, the termination waits for that time, give or take a few milliseconds of the timer of libzmq, and then gives the message up. With the default `-1` it would wait forever, and that is the hang of `hang` mode. The program prints only `yes` or `no`, never the measured time, so the output is the same wherever both measurements pass.

## Step 5: Read the ETERM

Find `checkBlockedCall()`. A thread creates a REP socket, sets its linger and calls `zmq_recv()` without a timeout, which blocks. The main thread calls `zmq_ctx_shutdown()`. The blocked `zmq_recv()` returns `-1` with `ETERM`, the thread closes its socket and ends. The main thread then sees that `zmq_socket()` in the shut down context also fails with `ETERM`, and finally terminates the context. The main thread never touches the socket of the other thread: a socket belongs to the thread that created it, and `zmq_ctx_shutdown()` is a call of the context, which every thread may make.

The thread tells the main thread that it is ready through a `std::promise`. The check does not depend on the order: if the shutdown comes before the receive, the receive fails with `ETERM` at once.

## Step 6: Read the hang mode

Find `runHang()`. It does the same as `measureTermination()`, but it keeps the default linger: the socket is closed, and `zmq_ctx_term()` waits for the message that nobody takes. The program prints `closing the socket and terminating the context, press Ctrl-C to stop` and does not end.

## Step 7: Run the program

Run `build/netcom_example_03_context_lifecycle`. You get:

```
default linger of a socket: -1
bound, connected and exchanged one message on inproc://lifecycle-order
closing the sockets, then terminating the context
context terminated
second zmq_bind returned -1 with the error "Address already in use"
after zmq_unbind the second zmq_bind took the endpoint
linger 0 terminated before the linger timeout: yes
linger 1000 waited for the linger timeout: yes
context shut down
blocked zmq_recv returned -1 with the error "Context was terminated"
zmq_socket after the shutdown returned null with the error "Context was terminated"
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 8: Understand the output

- `default linger of a socket: -1` is the default of libzmq 4.3.5 for a new socket.
- The first four lines are the clean order. The context is terminated after the sockets are closed, and the call returns at once.
- `second zmq_bind returned -1 with the error "Address already in use"` is `EADDRINUSE`. After `zmq_unbind` the second bind takes the endpoint.
- The two `linger` lines compare the termination with linger 0 and with the linger of `Settings`. The second one is the reason that the whole program takes about one second.
- `context shut down` and the two `Context was terminated` lines are `ETERM`: once for the blocked receive of the thread, once for the socket that the main thread tried to create after the shutdown.

The hang mode prints this and then waits:

```
default linger of a socket: -1
one message waits for a peer that never comes
closing the socket and terminating the context, press Ctrl-C to stop
```

Press Ctrl-C. The process ends because nobody catches the signal. Run `build/netcom_example_03_context_lifecycle hang` once on purpose, so you recognise the symptom later: no crash, no message, a program that does not end.

## Step 9: Ask for the usage

Run `build/netcom_example_03_context_lifecycle --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_03_context_lifecycle [options] [hang]
  --help  print this usage text and exit
  Without arguments the lifecycle checks run and end by themselves.
  hang shows the hang of the default linger, which waits for Ctrl-C.
```

An unknown option or argument, such as `build/netcom_example_03_context_lifecycle --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Wait forever on purpose. In `checkLinger()` pass `-1` instead of `lingerTimeout` to the second `measureTermination()`. The program hangs at that check like `hang` mode. Never set the linger to `-1` in netcom.
2. Terminate before closing. In `closeAndTerminate()` move the block of `zmq_ctx_term()` above the `std::for_each()` that closes the sockets. `zmq_ctx_term()` blocks until every socket is closed, and the sockets are closed only after it returns, so the program hangs in the first check. The sockets must always be closed first.
3. Forget the shutdown. In `checkBlockedCall()` remove the `zmq_ctx_shutdown()` call. The receive of the thread blocks and `blockedThread.join()` hangs, which is the reason that a real program always has a stop path through `zmq_ctx_shutdown()`.
4. Use the context option. In `checkCleanOrder()` add `zmq_ctx_set(context, ZMQ_BLOCKY, 0);` after `zmq_ctx_new()`. New sockets of this context now have linger 0 by default, and `default linger of a socket` prints `0`.
5. Ask for help. Run `build/netcom_example_03_context_lifecycle stop`. The program prints `netcom_example_03_context_lifecycle: expected no argument or hang` and the usage text and ends with the exit code `64`.

## Where this is used

- `transport/src/Context.cpp`: the `Context` class applies the I/O thread count and the socket count, and `shutdown()` is `zmq_ctx_shutdown()`.
- `transport/src/Socket.cpp`: `Socket::close()` and the destructor close in the right order, and `TERMINATED` is the `ETERM` of a send or a receive.
- `tests/test_ApiContext.cpp` and `tests/test_Context.cpp`: the same rules as tests.
- Lectures: L011 (this example), L012 (the Socket boundary) and L018 (one socket per thread).
