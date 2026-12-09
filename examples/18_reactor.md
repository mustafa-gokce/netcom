# 18 Reactor

This example runs two `GenericWorker` threads with the netcom `Reactor` and lets them talk only over inproc. The ticker worker sends a tick on a PUSH socket once every 200 ms of the `Clock`. The echo worker sends every tick back on another PUSH socket. The ticker measures the round trip of each tick. Each worker opens its sockets in its own thread, and the main thread only starts and stops them. The run time comes from `--seconds N`.

## What you will learn

- What a `GenericWorker` is: a thread that opens its own sockets, runs a `Reactor` over them and stops when it gets `STOP` on its thread pipe.
- What a `Reactor` does in each round: it polls its sockets, hands every received message to `onReceivedMessage()`, and then calls `maintain()` with the time of the `Clock`.
- How a timer on the clock works: `maintain()` compares the current time with the time of the last tick, with no timer object and no sleep.
- Why a leaf worker calls `stop()` in its own destructor.
- How two threads cooperate without a shared variable: each one binds one inproc endpoint and connects to the other.

## Before you start

1. Watch lecture L026 "The netcom Reactor: Poller, Clock, GenericWorker and one socket per thread" (section S007).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_18_reactor`.

To build only this example, run `cmake --build build --target netcom_example_18_reactor`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the echo worker

Open `examples/18_reactor.cpp`. The two classes at the top are workers; their names start with `Mock` because they exist for the example only. Find `MockEchoWorker`. It derives from `GenericWorker` and fills the gaps that the base class leaves open:

- `openSockets(reactor)` runs in the *new thread*. It opens a PULL socket for the ticks and binds it, opens a PUSH socket for the acknowledgements and connects it, and gives the PULL socket to the reactor with `reactor.addSocket()`. A socket that is opened here belongs to the thread of the worker.
- `onReceivedMessage(index, frames)` runs in the same thread for every message of a watched socket. The echo worker counts the tick and sends the same frames back.
- `maintain(time)` runs after every poll that did not terminate. The echo worker has no timer, so it does nothing.
- `closeSockets()` runs in the thread after the loop ended.

The destructor calls `stop()`. The thread uses the members of the class, so it must end before the members are destroyed, and the destructor of the base class runs too late for that.

## Step 2: Read the ticker worker and its timer

Find `MockTickerWorker`. It does the opposite: it connects its PUSH socket to the endpoint that the echo worker bound, and it binds the PULL socket for the acknowledgements. Inproc allows a connect before the bind, so the start order of the workers does not matter.

Find `maintain`. The reactor calls it after every poll that did not terminate, with the current time of the `Clock`. When `currentTime - lastTickTime` is at least the tick period of 200 ms, the worker sends the next tick and remembers the time. This is the pattern of the whole library: a timer is a number and a comparison, so a test can drive it with a `MockClock` and no sleep. The reactor polls for at most 100 ms (`Settings::POLL_PERIOD_MSEC`), so a tick can be late by up to one poll period.

A send that returns `WOULD_BLOCK` means that the queue is full. `maintain()` returns without changing `lastTickTime`, so the next call tries again.

## Step 3: Read the main thread

Find `main`. It reads `--seconds` through the `CommandLine` of `apps/common`, which refuses a value that is no number from 0 to 86400, installs the stop handlers and creates the context and the clock. Find `// two workers that talk only over inproc`. Both workers get the same two endpoint names, and `start()` returns when the thread has opened its sockets. The main thread then waits for the run time in a loop that also reads `Utils::getRunning()`, so Ctrl-C ends the wait early.

Find `// stop the ticks`. `stopTicking()` asks the ticker to stop. The request is a flag, and the ticker may be inside `maintain()` at that very moment, about to send one more tick. So the ticker confirms the stop in its own thread, at its next `maintain()`, and `getTickingStopped()` tells main that no tick follows. Main waits up to two seconds until the ticker has confirmed and the number of acknowledgements equals the number of ticks, because the last tick may still be on its way. Only then `stop()` is called on both workers: it sends `STOP` through the thread pipe, and the worker thread leaves its loop, closes its sockets and ends. `stop()` joins the thread.

A stop signal takes another path. The reactor of each worker stops by itself when the process stop flag clears, so after Ctrl-C main does not wait for the confirmation of the ticker or the acknowledgements. Find `// after a stop signal main does not wait`: the check allows the last tick to be lost on its way.

## Step 4: Run the program

Run `build/netcom_example_18_reactor --seconds 2 2>/dev/null`. You get these lines:

```
Started the workers echo and ticker
tick 1 was echoed by the other thread after 0 ms
tick 2 was echoed by the other thread after 0 ms
tick 3 was echoed by the other thread after 0 ms
tick 4 was echoed by the other thread after 0 ms
tick 5 was echoed by the other thread after 0 ms
tick 6 was echoed by the other thread after 0 ms
tick 7 was echoed by the other thread after 0 ms
tick 8 was echoed by the other thread after 0 ms
tick 9 was echoed by the other thread after 0 ms
Stopped the Reactors of both workers
9 ticks sent, 9 echoed, 9 acknowledged
```

Run `echo $?`. It prints `0`. Without `--seconds` the program runs for three seconds. With `--seconds 0` it runs until you press Ctrl-C, and ends the same way.

## Step 5: Understand the output

- The ticker sends four or five ticks per second, not five: a tick is due after 200 ms, but `maintain()` is called once per poll, every 100 ms when nothing arrives, so a tick waits for the next call after its due time.
- `after 0 ms` is the round trip on inproc, measured on the millisecond clock of the library. It is below the resolution. Example 36 measures round trips in microseconds.
- The last line has three equal numbers. The program ends with the exit code `1` when they differ, or when no tick was sent in a run that ended by time. After Ctrl-C one tick may be missing from the acknowledgements, and the program accepts that one.
- A wrong value, such as `--seconds many`, prints its reason, `option --seconds needs a number, got many`, and the usage text and ends with the exit code `64`.

## Step 6: Ask for the usage

Run `build/netcom_example_18_reactor --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_18_reactor [options]
  --help       print this usage text and exit
  --seconds N  run time in seconds, 0 runs until Ctrl-C (0 to 86400, default 3)
  It runs two workers, each on its own reactor.
```

An unknown option or argument, such as `build/netcom_example_18_reactor --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change `tickPeriod = 200ms` in `main` to `50ms` and build again. The ticks come about ten times per second, one per poll period, not twenty: a timer on the clock cannot be finer than the poll period of the reactor.
2. Print the thread id in `openSockets()` and in `onReceivedMessage()` with `std::this_thread::get_id()`. Both lines show the thread of the worker, not the main thread.
3. Call `echoWorker.stop()` twice. The second call does nothing: a worker that has stopped ignores it.

## Where this is used

- `tests/test_Reactor.cpp`: the loop and the `STOP` of the thread pipe, with a `MockClock` instead of the time; `tests/test_Poller.cpp`: the poll status.
- `tests/test_GenericWorker.cpp`: a worker that opens its sockets in its thread and refuses the main thread.
- `tests/MockClock.h`: the clock of the tests, which only moves when a test advances it.
- The workers of `WorkerPool` (example 31) and the `ControlServer` (example 33) are `GenericWorker` classes.
- Lectures: L026 (this example) and L044 (the router server).
