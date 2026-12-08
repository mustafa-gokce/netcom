# 30 Request Client

This example shows the `RequestClient`, the client half of a request and reply conversation. It sends a request, waits for the answer with a deadline, sends it again with the same request id when the deadline passes, moves to the next server of a list and gives up with a report after a fixed number of tries. The program runs three scenarios in one process on a simulated clock, so seconds of timeouts pass in milliseconds and the output is the same on every run. It ends with the exit code `1` when a scenario has another outcome than the expected one.

## What you will learn

- Why a request needs a deadline, and how `REQUEST_TIMEOUT_MSEC` and the pending cap `MaximumPendingRequests` bound the work of a client.
- How a `RetryPolicy` with a fixed seed draws the delay before every new try (exponential ceiling, random jitter) and why the seed comes only from the caller.
- Why a request is sent again with the same request id, and what the server does with a duplicate.
- Lazy Pirate: after a timeout the client closes its socket and opens a new one, because a socket may hold a dead connection.
- Failover: the client has a list of endpoints and takes the next one after every timeout.
- What the `RetryReport` tells you when the tries are used up.

## Before you start

1. Watch lecture L043 "RequestClient: timeouts, bounded retries with backoff, failover and a report" (section S011).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_30_request_client`.

To build only this example, run `cmake --build build --target netcom_example_30_request_client`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Print the schedule

Run `build/netcom_example_30_request_client --schedule 2>/dev/null`. The program prints the delays that a `RetryPolicy` with the seed 3 draws and the times of the attempts that follow. With the settings of netcom (timeout 2500 ms, base delay 250 ms, maximum delay 4000 ms, 4 retries) you get:

```
retry schedule of seed 3: timeout 2500 ms, base delay 250 ms, maximum delay 4000 ms, 4 retries
  attempt 1 is sent at 0 ms
  attempt 1 times out, delay 138 ms of at most 250 ms, attempt 2 is sent at 2638 ms
  attempt 2 times out, delay 35 ms of at most 500 ms, attempt 3 is sent at 5173 ms
  attempt 3 times out, delay 708 ms of at most 1000 ms, attempt 4 is sent at 8381 ms
  attempt 4 times out, delay 1680 ms of at most 2000 ms, attempt 5 is sent at 12561 ms
  attempt 5 times out at 15061 ms and the request is exhausted
```

The ceiling doubles with every attempt (250, 500, 1000, 2000 ms, never above the maximum). The delay is drawn evenly from zero up to the ceiling. This is jitter: many clients that lose the same server must not all come back at the same moment. Add `--seed 7` and the numbers change, but the same seed always gives the same numbers on every platform. The library never takes a seed from the clock; the caller decides, so a test can check the exact schedule.

## Step 2: Read the scenario helper

Open `examples/30_request_client.cpp` and find `runScenario`. It binds one ROUTER socket per entry of `dropCounts` on an inproc endpoint, creates a `RequestClient` with the list of these endpoints and the `MockManualClock`, and sends one request with `sendRequest()`. It returns `UNKNOWN`, which here means "accepted and in flight": the outcome comes later to the handler. The loop then moves the clock forward in steps of one millisecond and calls `client.maintain()`, the one function that looks at the deadlines. After every send the loop lets the server of the current endpoint look at its socket (`serveClient`). At the end the scenario prints its outcome: the status of the request and the number of attempts, which is the number of messages the socket of the client sent.

The handler is `MockPrintHandler`. `onReceivedResponse` gets every response, also an `ErrorResponse` of a server that refused the request (its message type says which), and `onReceivedRetryReport` gets the report of a request that ended without a response.

A real program calls `maintain()` from its reactor, once per turn, with the time of a `HostClock`. Here the clock is a mock that stands still until the example moves it. This is the only reason the three scenarios take a few milliseconds.

## Step 3: Scenario 1, a server that drops replies

The server drops the replies of the first two attempts. Look at what the client does: at 2500 ms the deadline passes, the client closes its socket, opens a new one on the next endpoint (the list has one entry, so it is the same) and waits the drawn delay of 138 ms. It sends request 1 again, with the same id. The server sees request 1 twice, so a server must be able to receive a duplicate, and an operation that is not safe to repeat needs its own check. The third attempt is answered at 5173 ms.

```
scenario 1: a server drops the replies of the first two attempts
  t=0 ms client sends request 1 to inproc://example30.1.server0
  t=0 ms server0 got request 1 and drops the reply
  t=2500 ms the deadline passed, client reopened its socket on inproc://example30.1.server0
  t=2638 ms server0 got request 1 and drops the reply
  t=5138 ms the deadline passed, client reopened its socket on inproc://example30.1.server0
  t=5173 ms server0 got request 1 and answers it
  t=5173 ms client got the response to request 1 with 3 body bytes
  outcome: request 1 ANSWERED after 3 attempts, 2 reopens
```

The times 2638 and 5173 are the ones of step 1: the schedule is not a guess, the client follows it.

## Step 4: Scenario 2, a server that never answers

The server never answers. The client tries five times (the first send and four retries) and then calls `onReceivedRetryReport` of the handler with the status `EXHAUSTED`, the number of attempts, the time it spent and the endpoints it used. The client logs the same report as one warning. The request is removed from the pending list, so it cannot stay for ever and fill the cap. The last attempt ends at 15061 ms, as step 1 printed:

```
  t=15061 ms client reports: request 1 EXHAUSTED after 5 attempts in 15061 ms, endpoints: inproc://example30.2.server0, inproc://example30.2.server0, inproc://example30.2.server0, inproc://example30.2.server0, inproc://example30.2.server0
  t=15061 ms the deadline passed, client reopened its socket on inproc://example30.2.server0
  outcome: request 1 EXHAUSTED after 5 attempts, 5 reopens
```

The last timeout reopens the socket too, so the next request starts on a fresh connection. When several requests are in flight, a reopen sends all of them again, because the old socket took their messages with it. A request whose last attempt goes down this way gets its report at once instead of a sixth send.

## Step 5: Scenario 3, failover

The list has two servers and the first never answers. After the first timeout the client opens its socket on the second endpoint, and the second server answers at once (after the delay of 138 ms). This is Lazy Pirate (close the socket, open a new one) together with Freelance (a list of servers).

```
scenario 3: failover from a server that never answers to a second one
  t=0 ms client sends request 1 to inproc://example30.3.server0
  t=0 ms server0 got request 1 and drops the reply
  t=2500 ms the deadline passed, client reopened its socket on inproc://example30.3.server1
  t=2638 ms server1 got request 1 and answers it
  t=2638 ms client got the response to request 1 with 3 body bytes
  outcome: request 1 ANSWERED after 2 attempts, 1 reopens
```

## Step 6: Run the program

Run `build/netcom_example_30_request_client 2>/dev/null`. You see the schedule of step 1, then the three scenarios of steps 3 to 5 (scenario 2 prints one line per attempt and the report line at 15061 ms). Run `echo $?`. It prints `0`. A wrong command line ends with the code `64` and the usage text.

## Step 7: Talk to a real server

Start example 31 as a server in a second terminal: `build/netcom_example_31_router_server --serve tcp://127.0.0.1:5555 --workers 4 --requests 100 2>/dev/null`. Then run `build/netcom_example_30_request_client --endpoint tcp://127.0.0.1:5555 --count 100 2>/dev/null`. The client keeps up to `MaximumPendingRequests` (64) requests in flight and sends the next one whenever an outcome arrives. This mode uses the clock of the host, so the times differ from run to run. The last line of the client is

```
answered 100 of 100 requests with 100 sends, 0 refused, 0 reports, 0 reopens
```

and the server ends with a line such as `answered 100 requests, per worker [35, 20, 31, 14]`. The server lets one peer send a burst of 100 requests and one more every 10 ms. With a count far above 100 the client sends faster than that, and the server refuses the surplus with `BUSY`: the client prints each refusal, counts it under "refused" and ends with the exit code `1`.

## Step 8: Through a black hole

`tools/hostile_relay.py` sits between client and server and spoils the connection on purpose. Its profile `blackhole` swallows every byte and closes nothing, which is what a dead router on the way does. Start the server of step 7 without `--requests`, so that it runs until Ctrl-C, then start the relay in a third terminal and point the client at it:

```
python3 tools/hostile_relay.py --target 127.0.0.1:5555 --listen 127.0.0.1:5556 --profile blackhole --seed 3
build/netcom_example_30_request_client --endpoint tcp://127.0.0.1:5556 2>/dev/null
```

After about 15 seconds the client prints the report of its one request and ends with the exit code `1`:

```
  t=15230 ms client reports: request 1 EXHAUSTED after 5 attempts in 15230 ms, endpoints: tcp://127.0.0.1:5556, tcp://127.0.0.1:5556, tcp://127.0.0.1:5556, tcp://127.0.0.1:5556, tcp://127.0.0.1:5556
answered 0 of 1 requests with 5 sends, 0 refused, 1 reports, 5 reopens
```

The times are a few milliseconds above the schedule of step 1, because the host clock moves on while the program works. The profile `flaky` resets every connection after a few seconds instead; ZeroMQ connects again by itself, and a request whose reply went down with a connection is answered by a later attempt.

## Step 9: Ask for the usage

Run `build/netcom_example_30_request_client --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_30_request_client [options]
  --help               print this usage text and exit
  --schedule           print the retry delays of the seed and end
  --seed SEED          seed of the delays, 3 by default
  --endpoint ENDPOINT  real server, the next ones are its failover list
  --count COUNT        requests to the real servers, 1 by default
  Without arguments it runs three scenarios in this process on simulated time.
```

An unknown option or argument, such as `build/netcom_example_30_request_client --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change the seed with `--seed 7` and compare the schedule. Which attempt times differ and why do the ceilings stay the same?
2. In `main` give scenario 2 a server list of two silent endpoints. The report then names both endpoints, and the client alternates between them.
3. Let the server of scenario 1 drop three replies instead of two. The fourth attempt answers, at the time that step 1 printed for attempt 4. Let it drop five: the report appears.
4. Give the client of step 8 two endpoints, `--endpoint tcp://127.0.0.1:5556 --endpoint tcp://127.0.0.1:5555`: the relay as the first server and the real one as the second. The first timeout moves the client to the second server, which answers.

## Where this is used

- `tests/test_RequestClient.cpp`: the exact schedule, resend with the same id, exhaustion, failover, the pending cap, the last attempt lost with a reopened socket and the responses that are dropped.
- `RetryPolicy` and `RetryReport` (core) are the parts that the client combines.
- Example 31 is the server side of the same conversation.
- Lectures: L043 (this example) and L044 (the server that answers it).
