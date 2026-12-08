# 11 Pipeline

This example builds the classic divide-and-conquer pipeline of ZeroMQ in one process. A ventilator sends 24 tasks on a PUSH socket, several worker threads take them from PULL sockets and send the results on PUSH sockets to a sink, and the sink ends the work with a kill signal on a PUB socket. Every task is the number to square, so the program can check every square and that every task was done exactly once.

## What you will learn

- How PUSH deals messages to its connected peers in turn (round robin) and how a PULL socket takes the messages of many senders in turn (fair queueing).
- Why a ventilator must wait until its workers have connected, or the first worker that connects gets every task sent before the others connect.
- How a worker watches two sockets at once, the task socket and the kill socket, with the `Poller` of netcom.
- How a kill signal on PUB and SUB stops the workers, and why the sink publishes it again until every worker has said goodbye.
- Why every worker thread opens its own sockets: a socket belongs to the thread that opened it.

## Before you start

1. Watch lecture L018 "Pipelines and threads: PUSH, PULL, PAIR, kill signals and the ThreadPipe" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_11_pipeline`.

To build only this example, run `cmake --build build --target netcom_example_11_pipeline`.

The program writes its result lines to standard output and the log lines of the sockets, with their time, to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the three sockets of the main thread

Open `examples/11_pipeline.cpp` and find `// open the three sockets of the ventilator and the sink`. The main thread plays the ventilator and the sink, so it owns three sockets that all *bind*: a PUSH socket for the tasks, a PULL socket for the results and a PUB socket for the kill signal. Each binds `tcp://127.0.0.1:*`, the wildcard port, and `getLastEndpoint()` tells which port the system picked. The stable part of a pipeline binds, the part that comes and goes (the workers) connects.

## Step 2: Read the workers

Find `runWorker`. Each worker thread opens three sockets of its own and connects them: a PULL to the ventilator, a PUSH to the sink and a SUB to the kill signal. `killSocket.subscribe("")` subscribes to every message, because the kill signal is the only message on that socket. The worker watches the task socket and the kill socket with one `Poller` and wraps up the work in a loop. Find `// the kill signal wins over the tasks that wait`: when both sockets are readable the worker looks at the kill socket first.

A task is one frame with a number. The worker sleeps 3 milliseconds to play the part of real work, sends `RESULT`, the number and its square to the sink, and counts the task. A message of the pipeline is a multipart message: its first frame says what it is (`READY`, `RESULT` or `DONE`) and the other frames carry the numbers.

## Step 3: Read the start

Find `// wait until every worker said READY`. The workers connect and then send `READY` to the sink. PUSH sends only to the peers that are connected, so a ventilator that starts at once may hand every task to the first worker that connected. The program waits for one `READY` per worker, and only then sends the tasks. The `READY` of a worker travels after its connect calls, which is a good sign that its sockets are ready, not a proof: it travels over the result connection, not over the task connection.

## Step 4: Read the work and the end

Find `// ventilate the tasks`. `sendTexts()` first tries to send without waiting. A socket whose queue is full, or that has no peer yet, answers `WOULD_BLOCK`; then `sendTexts()` polls the socket as writable and tries again, until the deadline of the pipeline passes. Every wait of the program has such a deadline, so a broken pipeline ends with a warning instead of hanging. Find `collectResults`. The sink reads 24 results from the PULL socket and checks each one: the task number must be one that was sent, it must come only once, and the square must be right. Then it adds up the squares, which `main` prints.

Find `stopWorkers`. The sink publishes `KILL` and then waits up to a poll period for the `DONE` messages of the workers. A PUB socket does not wait for anyone, and a subscription needs a moment to travel, so a signal that was published too early is lost. That is why the loop publishes the kill signal again after every wait until all workers have said `DONE`, or until the deadline passes. A `DONE` carries the worker number and its task count, so the main thread learns how the tasks were shared.

## Step 5: Run the program

Run `build/netcom_example_11_pipeline 2>/dev/null`. You get these lines (the ports and the time vary):

```
Started the ventilator on tcp://127.0.0.1:42523, the sink on tcp://127.0.0.1:36665 and the kill signal on tcp://127.0.0.1:44203
3 workers are ready
ventilator sent 24 tasks
sink collected 24 results, the sum of the squares is 4900
worker 0 processed 8 tasks
worker 1 processed 8 tasks
worker 2 processed 8 tasks
elapsed 25 ms
every task was done once, the kill signal stopped every worker
```

Run `echo $?`. It prints `0`.

## Step 6: Understand the output

- `the sum of the squares is 4900` is 1 + 4 + 9 + ... + 24 squared. A wrong, unknown or repeated result ends the run with a warning and the exit code `1`.
- `worker 0 processed 8 tasks` and its two lines: the three workers shared the 24 tasks. PUSH deals in turn, so each gets 8 when they are equally fast. With uneven workers the numbers differ, but they always add up to 24.
- `elapsed 25 ms` is the time from the first task to the last result. Tasks take 3 milliseconds each, so one worker needs about 72 milliseconds and three workers about a third of that.
- A wrong command line, such as `workers 0`, prints its reason, `the worker count must be a number from 1 to 16`, and the usage text and ends with the exit code `64`.

## Step 7: Ask for the usage

Run `build/netcom_example_11_pipeline --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_11_pipeline [options] [workers COUNT]
  --help  print this usage text and exit
  workers COUNT sets the number of workers of the pipeline.
```

An unknown option or argument, such as `build/netcom_example_11_pipeline --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Compare the time of one worker and of four workers: `build/netcom_example_11_pipeline workers 1 2>/dev/null | tail -2` and `build/netcom_example_11_pipeline workers 4 2>/dev/null | tail -2`. The elapsed time drops from about 75 ms to about 20 ms, and with one worker the line `worker 0 processed 24 tasks` shows who did the work.
2. Make the work slower. Change `taskDuration = 3ms` in `runWorker` to `taskDuration = 20ms` and build again. Three workers now need about 24 x 20 / 3 = 160 ms.
3. Send more tasks. Change `taskCount = 24` in `main` to `240`. The sum of the squares and the shares of the workers grow, and the program still ends with the exit code `0`.
4. Break the kill signal on purpose. Change `killSocket.subscribe("")` to `killSocket.subscribe("X")`. A subscription is a prefix filter, and `KILL` does not start with `X`, so no worker ever gets the signal. `stopWorkers` publishes the signal again and again until the pipeline timeout of 10 seconds has passed. Then the program warns `The pipeline did not finish`, ends with the exit code `1`, and the `abortRequested` flag lets the workers leave anyway.

## Where this is used

- `tests/test_ApiPipeline.cpp`: PUSH, PULL and PAIR as tests of the same ZeroMQ calls.
- `tests/test_ThreadPipe.cpp`: the `ThreadPipe` of netcom that the next example uses.
- Example 12 (PAIR threads) and example 13 (threaded server) continue lecture L018.
- Lectures: L018 (this example), L023 (what PUSH does at the high-water mark) and L056 (the pitfall clinic).
