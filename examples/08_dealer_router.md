# 08 DEALER and ROUTER

This example drops the lock step. Several DEALER sockets send two requests each without waiting for an answer, a ROUTER socket receives all of them with the routing id of the sender in front and answers in the reverse order, and each DEALER gets its own answers. The second part shows what a ROUTER does with a message for a peer that does not exist, with and without the option `router_mandatory`. It takes the optional command line `clients N`.

## What you will learn

- How a DEALER keeps several requests in flight and why the application must match the answers to the requests by itself.
- How a ROUTER finds a peer by its routing id, the first frame of every message, and why a reply must start with that frame.
- That a ROUTER drops a message for an unknown routing id without an error, unless `router_mandatory` is set.
- How `router_mandatory` turns that silence into `EHOSTUNREACH`, and the `UNROUTABLE` status of the `Socket` class.
- How to choose a routing id for every client so that it is the same after a reconnect.

## Before you start

1. Watch lecture L016 "DEALER and ROUTER: asynchronous request-reply and routing by identity" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_08_dealer_router`.

To build only this example, run `cmake --build build --target netcom_example_08_dealer_router`.

## Step 1: Read the setup

Open `examples/08_dealer_router.cpp`. `parseArguments()` accepts no argument or `clients N`, with N from 1 to 16, and 3 clients are the default. Every other command line prints its reason and the usage text and ends with the exit code 64. Find `checkRequestsInFlight()`. It binds a ROUTER socket on inproc and connects one DEALER socket for each client. Each DEALER sets its routing id to `client-0`, `client-1` and so on *before* it connects. Without a chosen id the ROUTER generates one for every connection, and a client that reconnects would be a different peer.

## Step 2: Read the requests in flight

Find `// every dealer sends two requests without waiting for an answer`. Each DEALER sends `request 0-0` and `request 0-1` (client number, request number) and does not wait. A REQ socket could not do this, its second send would return `EFSM`. The text of a request carries its identity, here the client and the request number. A real protocol carries a request id in its envelope, so the client can match an answer to its request, because answers may come in any order.

## Step 3: Read the router

Find `// the router receives every request with the routing id of its sender in front`. `std::all_of()` runs the lambda `receiveRequest` once for every expected request, and `zmq::recv_multipart()` collects the frames of each message: the first frame is the routing id of the connection, the second is the body. The ROUTER socket fair-queues its peers, so the order of the arrivals is not defined, and the program does not print it.

Find `// the router answers in the reverse order of the arrival`. The lambda `answerRequest` sends a message of two frames per answer: a copy of the routing id of the request and the body `answer to ...`. The ROUTER socket removes the first frame again to find the peer. `std::all_of()` walks the requests from `crbegin()` to `crend()`, so the answers go out in the reverse order of the arrival, so every client sees its second request answered first, which a lock-step socket would never allow.

## Step 4: Read the router mandatory option

Find `checkRouterMandatory()`. A ROUTER socket sends a first frame `nobody` with `ZMQ_SNDMORE | ZMQ_DONTWAIT`, an id that no peer has, and then the body `hello`. Without options both `zmq_send()` calls report success and the message is dropped, no one is told. That is the default of a ROUTER, because a peer may be gone for a moment. With `zmq::sockopt::router_mandatory` set, the call for the first frame returns `-1` with `EHOSTUNREACH` ("Host unreachable"). A refused first frame starts no message, so the socket is ready for the next one at once. The same socket still sends to the id `known`, a DEALER that is connected, and the DEALER receives the answer.

The call is made through the C API on purpose: cppzmq would turn the `-1` into a `zmq::error_t` that this example must not catch.

## Step 5: Read the Socket status

Find `checkUnroutableStatus()`. The `Socket` class of netcom sets `routerMandatory` in its `SocketOptions` and returns the status `UNROUTABLE` for the same refused message, with one warning on standard error. The frames stay in the vector, so the caller can decide whether to retry or to drop.

## Step 6: Run the program

Run `build/netcom_example_08_dealer_router`. You get:

```
dealer count 3, all connected to one router
requests in flight: 6, no dealer has waited for an answer
client-0 received "answer to request 0-1" and "answer to request 0-0"
client-1 received "answer to request 1-1" and "answer to request 1-0"
client-2 received "answer to request 2-1" and "answer to request 2-0"
every dealer got the answers to its own requests, matched by their text: yes
router without router_mandatory reports success and drops: yes
send to "nobody" failed with "Host unreachable"
router with router_mandatory refuses with EHOSTUNREACH: yes
router with router_mandatory sends to a known routing id: yes
send to an unknown routing id: UNROUTABLE
Socket reports UNROUTABLE: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 7: Understand the output

- `dealer count 3, all connected to one router` and `requests in flight: 6` are the setup. Six requests went out before the first answer came.
- Every client prints its two answers in the reverse order of its requests: `answer to request 0-1` first, then `answer to request 0-0`. The text of the answer holds the text of the request, so the match is by text and not by position.
- `router without router_mandatory reports success and drops: yes` is the silent drop, and `router with router_mandatory refuses with EHOSTUNREACH: yes` is the error.
- `send to an unknown routing id: UNROUTABLE` is the status of the `Socket` class. The line `WARNING Socket router can not send (Host unreachable)` that stands above it goes to standard error.

## Step 8: Ask for the usage

Run `build/netcom_example_08_dealer_router --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_08_dealer_router [options] [clients COUNT]
  --help  print this usage text and exit
  clients COUNT connects 1 to 16 DEALER sockets to one ROUTER socket, 3 by default.
```

An unknown option or argument, such as `build/netcom_example_08_dealer_router --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run with more clients: `build/netcom_example_08_dealer_router clients 5`. The five clients print their answers, each in reverse order.
2. Use generated ids. Remove the line in `checkRequestsInFlight()` that sets `zmq::sockopt::routing_id` of the client dealers. The router now sees a generated id of 5 bytes in front of the requests, the reply is still sent to it and everything works, because the example copies the id of the request. A client that wants the same identity after a reconnect must choose its id.
3. Drop without a word. In `checkUnroutableStatus()` set `socketOptions.routerMandatory` to `false`. The send to `nobody` now reports `SENT`, the message is gone and nobody is told, the line `Socket reports UNROUTABLE` says `no` and the exit code is `1`. That is why netcom's `RouterServer` sets the option.
4. Make the order the same. Let `std::all_of()` walk the requests from `cbegin()` to `cend()` instead of `crbegin()` to `crend()`. Each client now receives its answers in the order of its requests, so the check that expects the reverse order says `no` and the exit code is `1`.
5. Try `clients 0` and `clients 17`. Both print the reason `the client count must be a number from 1 to 16` and the usage text and end with the exit code `64`.

## Where this is used

- `tests/test_ApiDealerRouter.cpp`: requests in flight, `EHOSTUNREACH`, handover and the probe message as tests.
- `patterns/src/RouterServer.cpp` and `patterns/src/WorkerPool.cpp`: a ROUTER server with peer limits and a pool of worker threads behind it.
- `message/src/Envelope.cpp`: the request id that matches an answer to its request in a real protocol.
- Lectures: L016 (this example), L044 (the router server) and L058 onward (the case studies).
