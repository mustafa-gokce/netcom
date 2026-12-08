# 07 REQ and REP

This example shows the lock step of the REQ and REP sockets, the `EFSM` that every out-of-order call gets, the request that stays stuck when a server dies before it answers, and the two ways out: a new socket, or the options `req_relaxed` and `req_correlate`. The last part connects one REQ socket to several REP sockets and watches the requests go round in turn. It takes the optional command line `servers N`.

## What you will learn

- The states of a REQ socket (send, then receive) and of a REP socket (receive, then send), and the `EFSM` that a call in the wrong state returns.
- What a request socket does when its reply never comes, and why it is stuck afterwards.
- How to recover: close the socket and create a new one, never reuse the stuck one.
- What `req_relaxed` and `req_correlate` change: a second request before the reply, and the drop of a late reply.
- How a REQ socket spreads requests over several REP sockets in turn (round-robin) and what it does not do (no health check).

## Before you start

1. Watch lecture L015 "Request-reply with REQ and REP: the lock-step state machine and its traps" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_07_req_rep`.

To build only this example, run `cmake --build build --target netcom_example_07_req_rep`.

## Step 1: Read the helpers

Open `examples/07_req_rep.cpp`. `failsWithStateError()` tries one call without waiting through the C API: `zmq_send()` or `zmq_recv()` on the handle of the socket. The lock step is checked before anything else, so a call in the wrong state returns `-1` with `EFSM` at once and sends or receives nothing. The function returns true when exactly that happened.

`parseArguments()` accepts no argument or `servers N`, with N from 1 to 16, and 3 servers are the default. Every other command line prints its reason and the usage text on the standard error and ends with the exit code 64.

## Step 2: Read the lock step

Find `checkLockStep()`. A request socket and a reply socket are joined on inproc. The program tries four calls in the wrong order and each one gets `EFSM`:

- a receive on the request socket before any send,
- a send on the reply socket before any receive,
- a second send on the request socket before the reply came,
- a second receive on the reply socket before it answered.

After that the request is answered in the right order, and a second round works. REQ and REP are two small state machines that mirror each other: REQ goes send, receive, send, receive. REP goes receive, send, receive, send.

## Step 3: Read the timeout recovery

Find `checkTimeoutRecovery()`. The reply socket receives a request and then closes without an answer. That is a server that crashed in the middle of its work. The request socket waits for the reply with a receive timeout of `Settings::POLL_PERIOD_MSEC`, and `recv()` returns an *empty result*, the `EAGAIN` of the timeout. The state of the request socket has not changed: it still waits for a reply, and a send gets `EFSM`. Without a timeout it would wait for ever.

The only recovery that always works is to throw the stuck socket away: set its linger to 0, close it and create a new one. The program connects the new request socket to a healthy reply socket and gets the answer.

## Step 4: Read relaxed and correlate

Find `checkRelaxedCorrelate()`. With `zmq::sockopt::req_relaxed` a request socket may send again before the reply came: it forgets the first request. With `req_correlate` it puts a request id in front of every request and drops every reply whose id is not the one of the latest request. The reply socket answers the *first* request late, then the second one, and the request socket delivers only the answer to the second request. Without `req_correlate` the late answer to the first request would be delivered as the answer to the second.

## Step 5: Read the round-robin

Find `checkRoundRobin()`. The program binds one REP socket per server and connects a single REQ socket to all of them. For each request `answerRequest()` tries a receive with `zmq::recv_flags::dontwait` on one server socket after the other, with `std::find_if()`. On inproc the request is already in the pipe of the server that it went to, so that receive gets it and every other server gives an empty result at once. That server answers with its name, and the program prints it. REQ sends the first request to the first connected server, the next one to the next, and so on, round and round. The request socket does not know whether a server is alive: a request that goes to a dead server waits for the timeout, then the stuck socket has to be replaced as in step 3.

## Step 6: Run the program

Run `build/netcom_example_07_req_rep`. You get:

```
receive of a request socket before a send gives EFSM: yes
send of a reply socket before a receive gives EFSM: yes
second send of a request socket gives EFSM: yes
second receive of a reply socket gives EFSM: yes
after the reply the next round works: yes
server received the request and crashed
receive ended with an empty result at the timeout: yes
the request socket is stuck, a send gives EFSM: yes
new request socket got an answer from a healthy server: yes
second send before the reply works with req_relaxed: yes
request socket kept only the answer to the second request: yes
one request socket is connected to the reply sockets, reply socket count 3
request 1 was answered by server 0
request 2 was answered by server 1
request 3 was answered by server 2
request 4 was answered by server 0
request 5 was answered by server 1
request 6 was answered by server 2
request 7 was answered by server 0
request 8 was answered by server 1
request 9 was answered by server 2
every server answered 3 requests: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 7: Understand the output

- The first five lines are the four `EFSM` checks and the next round that works.
- `server received the request and crashed`, then the empty result at the timeout, `the request socket is stuck, a send gives EFSM` and the recovery with a new socket are the lost reply.
- The two lines of `req_relaxed` and `req_correlate` say that the second request was accepted and that only the answer to the second request was delivered.
- The nine lines of `request N was answered by server K` show the round-robin: servers 0, 1 and 2 in turn, three requests each. With `servers 2` the lines go 0, 1, 0, 1 and each server answers three requests too.
- The last line says that every server answered the same number of requests.

## Step 8: Ask for the usage

Run `build/netcom_example_07_req_rep --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_07_req_rep [options] [servers COUNT]
  --help  print this usage text and exit
  servers COUNT connects one REQ socket to 1 to 16 REP sockets, 3 by default.
```

An unknown option or argument, such as `build/netcom_example_07_req_rep --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run with more servers: `build/netcom_example_07_req_rep servers 5`. The first five requests go to servers 0 to 4 and then the cycle begins again.
2. Wrong command line: `build/netcom_example_07_req_rep servers 0` and `build/netcom_example_07_req_rep servers 17` print the reason `the server count must be a number from 1 to 16` and the usage text and the exit code is `64`.
3. Remove the correlation. Delete the line that sets `zmq::sockopt::req_correlate`. The request socket now delivers the late `answer to first` as the answer of the second request, `request socket kept only the answer to the second request` says `no` and the exit code is `1`.
4. Wait longer. In `checkTimeoutRecovery()` give the request socket `Settings::REQUEST_TIMEOUT_MSEC` instead of `Settings::POLL_PERIOD_MSEC`. The output is the same and the program takes 2.4 seconds longer. Choose the timeout from what your server needs, then retry on a new socket.
5. Run with one server: `build/netcom_example_07_req_rep servers 1`. All three requests go to server 0 and the last line says that it answered 3 requests.

## Where this is used

- `tests/test_ApiRequestReply.cpp`: `EFSM`, the timeout recovery, `req_relaxed` with `req_correlate` and the round-robin as tests.
- `patterns/src/RequestClient.cpp`: a request client that recreates its socket after a timeout and retries with delays.
- Lectures: L015 (this example), L016 (DEALER and ROUTER, which have no lock step) and L043 (the request client).
