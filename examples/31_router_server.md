# 31 Router Server

This example shows the `RouterServer`, the server half of a request and reply conversation, and the `WorkerPool`, which puts a group of worker threads behind it. Part 1 drives a `RouterServer` from the main thread and shows its limits for every peer: a rate limit, a pending cap, the counting of answers that nobody can receive and the error response to a malformed request. Part 2 runs a pool of four workers under every selection strategy and prints how the requests spread. The program checks the main results and ends with the exit code `1` when one of them differs.

## What you will learn

- What a ROUTER socket does: it prefixes every message with the routing id of the peer and sends a reply to the peer that the first frame names.
- Which two shapes of request the server accepts (`[routingId, envelope]` from a DEALER and `[routingId, empty, envelope]` from a REQ) and why it answers in the same shape.
- How every peer gets its own token bucket (`RateLimiter`) and its own pending cap, and why a refused request gets an `ErrorResponse` with the status `BUSY` instead of silence.
- How a handler answers later with `sendResponse()` when its result is not ready, and why the server counts a response to a peer that has left (router mandatory).
- Why a malformed request gets an `ErrorResponse` with the status of the reader, and how the socket counts the traffic.
- How a `WorkerPool` shares requests over worker threads with credits, and how the strategies (`ROUND_ROBIN`, `LEAST_RECENTLY_USED`, `LEAST_LOADED`, `POWER_OF_TWO_CHOICES`, `STICKY_KEY`) differ.

## Before you start

1. Watch lecture L044 "RouterServer and WorkerPool: a ROUTER front end and in-process load balancing" (section S011).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_31_router_server`.

To build only this example, run `cmake --build build --target netcom_example_31_router_server`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the server of part 1

Open `examples/31_router_server.cpp` and find `runPeerLimits`. A `RouterServer` has no thread of its own: the program receives the messages of its socket and hands them to `onReceivedMessage()`, which is what `serveRequests` does. In a real program a reactor does this. The handler is `MockLaterHandler`: it echoes a request, or keeps it when `setAnswerLater(true)` was called. The clock is a `MockManualClock` that stands still, so the refill of the rate limit happens only when the program says so.

## Step 2: Read the rate limit

A DEALER sends 101 requests at once. The bucket of a peer holds `MAXIMUM_PEER_BURST_COUNT` (100) tokens and refills one token every `PEER_REFILL_PERIOD_MSEC` (10 ms). The clock stands still, so 100 requests are answered and the 101st gets `BUSY`. The `ErrorResponse` carries the id of the refused request, so the client knows which one it was. After 10 ms the bucket has one token again, and the next request is answered.

## Step 3: Read the pending cap

The handler now keeps its requests. A second DEALER sends 65 of them. A peer may have `MaximumPendingRequests` (64) requests that wait for an answer. The 65th is refused with `BUSY`, and the other 64 stay with the handler, which answers them later with `routerServer.sendResponse()` and frees the places of the peer.

## Step 4: Read the unroutable answer and the malformed request

The program calls `sendResponse()` with a routing id that no peer has. The socket is a ROUTER with the option router mandatory, so libzmq does not drop the message in silence: the call returns `UNROUTABLE` and the server counts it.

Then a third DEALER sends one byte that is no envelope. The server does not hand it to the handler: it logs a warning and answers with an `ErrorResponse` that carries the status of the reader, here `MALFORMED_PAYLOAD`, and the request id 0, because a request id that cannot be read is unknown. The garbage takes a token of the bucket like every other message, so a peer cannot flood the server with it. The socket counts every message that it received and sent; the unroutable response never left, so it is missing from the sent count.

At the end the program advances the clock by `PEER_DEACTIVATION_PERIOD_MSEC` (5000 ms) and calls `maintain()`: the server forgets every peer that is silent for that long and has nothing pending.

## Step 5: Read the pool of part 2

Find `runStrategies`. A `WorkerPool` is a `ServerHandler` with a `RouterServer` in front. Behind it is an inproc ROUTER, and every `PoolWorker` is a DEALER that sends `READY` with its credit when it starts. The broker sends a request to a worker only when the worker has a credit, and every response gives the credit back. So a slow worker is never given more work than it said it can take, and the requests wait in the queue of the broker (also capped, with `BUSY` beyond the cap).

The handler of this part is `MockBarrierHandler`. The first four requests wait for each other, so each one must be in a different worker at the same moment: the count of threads printed at the end of every line is 4 only when the pool really worked in parallel. Then 20 requests follow one after another.

## Step 6: Run the program

Run `build/netcom_example_31_router_server 2>/dev/null`. You get these lines:

```
part 1: a router server with limits for every peer
  server listens on inproc://example31.router
  rate limit: a burst of 101 requests, 100 answered, 1 refused with BUSY
  after 10 ms the peer got one request back, the server counts 101 handled and 1 refused
  pending cap: 64 requests wait for an answer, request 65 was refused with BUSY
  answered later through sendResponse: 64 responses
  router mandatory: the response to an unknown peer is counted, unroutable 1
  malformed request: the peer got an error response with MALFORMED_PAYLOAD
  traffic: the server socket received 168 messages and sent 168
  after 5000 ms of silence the server knows 0 peers
part 2: a pool of four workers under every selection strategy
  ROUND_ROBIN: answered [6, 6, 6, 6] by 4 threads
  LEAST_RECENTLY_USED: answered [6, 6, 6, 6] by 4 threads
  LEAST_LOADED: answered [21, 1, 1, 1] by 4 threads
  POWER_OF_TWO_CHOICES: answered [7, 6, 7, 4] by 4 threads
  STICKY_KEY: answered [6, 6, 6, 6] by 4 threads
```

Run `echo $?`. It prints `0`.

## Step 7: Understand the output

- `101 handled and 1 refused`: a refused request is counted, so the server shows how much it turns away.
- `received 168 messages and sent 168`: 102 requests of the rate limit, 65 of the pending cap and the garbage came in, and each of them got one response: 101 answers and a `BUSY` for the rate limit, 64 later answers and a `BUSY` for the pending cap, and the error response. The unroutable response is not among them, because it never left.
- `ROUND_ROBIN` and `LEAST_RECENTLY_USED` give every worker the same share when the requests arrive one by one.
- `LEAST_LOADED` gives the work to the worker with the fewest requests in flight. With requests one after another all workers are idle, so the first one always wins: `[21, 1, 1, 1]`. The strategy shows its value under load, not in a queue of one.
- `POWER_OF_TWO_CHOICES` draws two workers from the seed 3 and takes the less loaded one. The spread is not even but close, and the same seed gives the same numbers on every run.
- `STICKY_KEY` takes the request id as the key, so ids that follow each other go to different workers, and the same key always reaches the same worker.

## Step 8: Serve a client

Run the server mode in a terminal: `build/netcom_example_31_router_server --serve tcp://127.0.0.1:5555 --workers 4 --requests 100 2>/dev/null`. It prints `listening on tcp://127.0.0.1:5555 with 4 workers, strategy LEAST_RECENTLY_USED` and runs until 100 requests are answered or you press Ctrl-C. In another terminal run `build/netcom_example_30_request_client --endpoint tcp://127.0.0.1:5555 --count 100 2>/dev/null`. The client ends with `answered 100 of 100 requests with 100 sends, 0 refused, 0 reports, 0 reopens`, the server with a line such as `answered 100 requests, per worker [35, 20, 31, 14]`. The share differs from run to run, because it depends on which worker is free first. The options `--workers`, `--requests` and `--strategy` belong to the server mode: without `--serve` the program prints the reason `the options --workers, --requests and --strategy need --serve` and the usage text and ends with the code `64`.

## Step 9: Ask for the usage

Run `build/netcom_example_31_router_server --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_31_router_server [options]
  --help            print this usage text and exit
  --serve ENDPOINT  bind the endpoint with a pool that echoes every request
  --workers COUNT   workers of the pool, 4 by default
  --requests COUNT  end the server after that many answers, else Ctrl-C ends it
  --strategy NAME   ROUND_ROBIN, LEAST_RECENTLY_USED (default), LEAST_LOADED, POWER_OF_TWO_CHOICES or STICKY_KEY
  Without arguments it runs the peer limits and every selection strategy in this process.
```

An unknown option or argument, such as `build/netcom_example_31_router_server --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Send 150 requests instead of 101 in the burst of part 1 and predict the counts before you run it. The program then ends with the code `1`, because it checks the counts of 101 requests.
2. Give the pool two workers instead of four. The barrier of `MockBarrierHandler` waits for four parties and ends after its timeout of five seconds. What changes in the counts, and why must the barrier match the worker count?
3. Start the server of step 8 with `--strategy STICKY_KEY` and look at the share of every worker.

## Where this is used

- `tests/test_RouterServer.cpp`: both request shapes, the limits, malformed envelopes, answers later and the user id of a ZAP connection.
- `tests/test_WorkerPool.cpp`: every strategy, the queue cap, the credit protocol and restarts.
- Example 30 is the client side of the same conversation.
- Lectures: L044 (this example) and L078, which measures the selection strategies under load.
