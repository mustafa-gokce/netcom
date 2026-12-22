# 55 Legacy API

This example is a clinic for inherited ZeroMQ code: it runs every deprecated call of the libzmq C API once and prints
the call that replaces it. The calls are `zmq_init`, `zmq_term` and `zmq_ctx_destroy`; `zmq_device` with `ZMQ_QUEUE`,
`ZMQ_FORWARDER` and `ZMQ_STREAMER`; `zmq_sendmsg`, `zmq_recvmsg`, `zmq_sendiov` and `zmq_recviov`; and the message
property `ZMQ_SRCFD`. libzmq 4.3.5 still declares them all in its stable `zmq.h`, so the example is built in every
build. Like example 01 it calls the C API from C++. The program checks itself: every `PASS` line is a step that behaved
as expected, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`.

## What you will learn

- Which current call replaces each deprecated one, and that most of them are old names of the same function.
- How `zmq_device` became `zmq_proxy`, and which socket types each device type expects.
- What `zmq_sendiov` really sends: one message per vector, or the parts of one message with `ZMQ_SNDMORE`.
- Why to stop using `ZMQ_SRCFD`: the descriptor of a connection is a detail of the engine of libzmq.

## Before you start

1. Watch lecture L131 "Legacy code clinic: deprecated libzmq and cppzmq calls run, then ported" (section S025).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_55_legacy_api`.

## Step 1: Run the example

Run `build/netcom_example_55_legacy_api`:

```
PASS zmq_init(1) and zmq_term: port to zmq_ctx_new and zmq_ctx_term
PASS zmq_ctx_destroy: port to zmq_ctx_term
PASS zmq_device(ZMQ_QUEUE) passed job and ended with Context was terminated: port to zmq_proxy
PASS zmq_device(ZMQ_FORWARDER) passed job and ended with Context was terminated: port to zmq_proxy
PASS zmq_device(ZMQ_STREAMER) passed job and ended with Context was terminated: port to zmq_proxy
PASS zmq_sendmsg and zmq_recvmsg: 3 and 3 bytes of abc: port to zmq_msg_send and zmq_msg_recv
PASS zmq_sendiov with ZMQ_SNDMORE gave 4, the size of the last part, zmq_recviov read 2 parts: head/body: port to zmq_msg_send with ZMQ_SNDMORE
PASS ZMQ_SRCFD 12, the property __fd "12": the descriptor is a detail of the engine, port to the Peer-Address property
every step behaved as expected
```

The number after `ZMQ_SRCFD` is the descriptor of the connection in this process, so it may differ on another machine.

## Step 2: Contexts

Open `examples/55_legacy_api.cpp` and find `// zmq_init takes the I/O threads`. `zmq_init(1)` is `zmq_ctx_new`
followed by the option `ZMQ_IO_THREADS`; `zmq_term` and `zmq_ctx_destroy` are both `zmq_ctx_term`. A port only renames
the calls and moves the thread count into `zmq_ctx_set`.

## Step 3: Devices

Find `// the device runs in its thread until the context terminates`. `zmq_device` takes a device type and two sockets
and runs until its context terminates, then returns `-1` with `ETERM`. The type only documents the intent: `ZMQ_QUEUE`
joins a `ROUTER` and a `DEALER` for requests, `ZMQ_FORWARDER` an `XSUB` and an `XPUB` for publications, `ZMQ_STREAMER`
a `PULL` and a `PUSH` for a pipeline. `zmq_proxy(front, back, nullptr)` does the same for all three, and netcom's `Proxy`
(L045) adds a way to stop it.

## Step 4: Messages and vectors

Find `// zmq_sendmsg and zmq_recvmsg`. They are `zmq_msg_send` and `zmq_msg_recv` with the socket as the first argument.
`zmq_sendiov` copies each vector into a message part. With the flag `ZMQ_SNDMORE` the vectors become the parts of one
message; without it every vector is a message of its own. Either way the result is the size of the last part, not the
count of the parts: `4` here. `zmq_recviov` reads the parts of one message and allocates each with `malloc`, so the
caller frees them. `struct iovec` comes from `sys/uio.h` on Linux and is only declared by `zmq.h`; the example passes
its own struct of the same layout, so the same code builds on Windows.

## Step 5: The source descriptor

Find `// a message that came over TCP carries the descriptor of its connection`. `zmq_msg_get` with `ZMQ_SRCFD`
reads the private property `__fd` that the stream engines (tcp and ipc among them) attach to a message and turns it
into a number; over inproc there is none and the call gives `-1`. Code that used it to find the peer now reads the
`Peer-Address` property (L012).

## Step 6: Ask for the usage

Run `build/netcom_example_55_legacy_api --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_55_legacy_api [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Send the two vectors without `ZMQ_SNDMORE` and call `zmq_recviov` twice: how many parts does each call read?
2. Replace `zmq_device(ZMQ_QUEUE, ...)` by `zmq_proxy(front, back, nullptr)`: what else has to change?
3. Read `ZMQ_SRCFD` from a message that came over `ipc://`: is there a descriptor?

## Where this is used

- `tests/test_ApiDeprecated.cpp`: the same calls as assertions, and the deprecated forms of cppzmq with the warning
  silenced in that file only.
- Lecture: L131 (the legacy code clinic).
