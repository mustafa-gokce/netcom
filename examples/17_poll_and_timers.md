# 17 Poll and Timers

This example is an event loop of the plain ZeroMQ kind: one thread, two PULL sockets watched by `zmq_poll`, three timers of `zmq::timers` and a clean stop on Ctrl-C. Two timers feed the sockets with messages, the third prints a report and changes the other two (it speeds one up and cancels the other). The loop sleeps in the poll until the next timer is due, drains every socket that is readable and counts the messages, so the program can check that none was lost.

## What you will learn

- How `zmq_poll` waits for several sockets at once, and why one wait replaces a loop that asks each socket in turn.
- Why a readable socket is drained until it says `WOULD_BLOCK` (`EAGAIN`): the signal means "at least one message", not "exactly one".
- How `zmq::timers` runs periodic work in the same thread: `add`, `set_interval`, `cancel`, `timeout` and `execute`.
- How the poll time and the next timer fit together: the loop never sleeps longer than the earliest timer.
- How a program stops on Ctrl-C: the handler of `Utils::installStopHandlers()` clears one flag, the loop reads it with `Utils::getRunning()`, and an `EINTR` of the poll is an event, not an error.

## Before you start

1. Watch lecture L025 "Event loops: zmq::poll, zmq::timers, ZMQ_FD and a clean stop on Ctrl-C" (section S007).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_17_poll_and_timers`.

To build only this example, run `cmake --build build --target netcom_example_17_poll_and_timers`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the poll items

Open `examples/17_poll_and_timers.cpp` and find `// the poll items name the sockets`. A `zmq_pollitem_t` names a socket by its libzmq handle, which `Socket::getHandle()` gives to the thread that owns the socket, and the events to wait for. `ZMQ_POLLIN` means "a message can be received". The `revents` field of the item tells after the poll which events happened.

The example calls the C function `zmq_poll`, and the loop checks its result by hand. The cppzmq function `zmq::poll` does the same call, but it *throws* `zmq::error_t` when the call returns -1, and an interrupted poll (`EINTR`) is such a result. netcom does not throw; its code reads the result and the error number, so this loop does too.

## Step 2: Read the timers

Find `// three timers`. `zmq::timers` is a set of timers that you run yourself: it calls nothing on its own. `add(interval, function, argument)` returns the id of the timer, and the function that it calls is `onTimer`, which adds one to the counter that its argument points to. Keep the work of a timer function small. The loop reacts to the counters after `timers.execute()`: for every new tick of a feeding timer it sends a message, which is simpler than sending from inside the function, where the sockets are not at hand.

## Step 3: Read the loop

Find `while (!loopFailed && Utils::getRunning()`. Each round does five things:

1. `timers.timeout()` says how long until the next timer is due. The loop waits that long, but never longer than a poll period (100 ms), so it looks at the stop flag ten times a second.
2. `zmq_poll` waits for either socket or for that time. A result of -1 with `EINTR` means a signal arrived: the loop goes round again and the condition of the `while` sees the cleared flag. Any other error ends the loop with a warning.
3. For every item with `ZMQ_POLLIN` in `revents`, `drainSocket()` reads until `WOULD_BLOCK`. Reading only one message per poll leaves the others in the queue for the next polls.
4. `timers.execute()` runs the timers that are due.
5. The new ticks send messages, and every tick of the report timer prints the counters and changes the timers: `set_interval` makes the first timer tick every 50 ms and `cancel` removes the second.

## Step 4: Read the stop

`Utils::installStopHandlers()` sets a handler for SIGINT (and SIGTERM where it exists) with `std::signal`. The handler only writes a lock-free flag, which is safe in a handler. The loop reads the flag with `Utils::getRunning()`. After the loop the program drains the sockets once more, at most for a poll period, so that messages that were sent in the last round are counted, and compares sent and received. Then it prints `Closing the sockets`, closes the four sockets in the thread that opened them, and prints `Closed the sockets`. The context terminates when `main` returns.

## Step 5: Run the program

Run `build/netcom_example_17_poll_and_timers 2>/dev/null`. It runs for three seconds and prints these lines (the counts vary by one or two):

```
polling two sockets with three timers, press Ctrl-C to stop
report 1: 9 from the first socket, 3 from the second socket
the first timer now ticks every 50 ms
report 2: 29 from the first socket, 7 from the second socket
the second timer is cancelled
report 3: 49 from the first socket, 8 from the second socket
the time is over
the first socket got 49 of 49 messages, the second socket 8 of 8
Closing the sockets
Closed the sockets
```

Run `echo $?`. It prints `0`. Now run `build/netcom_example_17_poll_and_timers --seconds 0` and press Ctrl-C after a few seconds. `--seconds 0` runs until a signal. The last lines are `stop signal received`, the count of the messages, `Closing the sockets` and `Closed the sockets`; without `2>/dev/null` the log lines of the four sockets stand between the last two. The exit code is `0`.

## Step 6: Understand the output

- Report 1 shows 9 and 3 messages, although one second holds 10 intervals of 100 ms and 4 of 250 ms: `zmq::timers` starts an interval again from the time of the `execute()` that ran the callback, so the ticks drift a little, and a message sent in the round of the report is received in a later round. After the first report the first timer ticks every 50 ms, so the count of the first socket grows by about 20 per report.
- After report 2 the second timer is cancelled and its count stops at 8.
- `49 of 49`: every message that was sent was received. The line is the check of the program.
- The option `--seconds N` sets the run time, `0` means until Ctrl-C. A wrong value, as in `--seconds x`, prints its reason, `option --seconds needs a number, got x`, and the usage text and ends with the exit code `64`.

## Step 7: Ask for the usage

Run `build/netcom_example_17_poll_and_timers --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_17_poll_and_timers [options]
  --help       print this usage text and exit
  --seconds N  run time in seconds, 0 runs until Ctrl-C (0 to 86400, default 3)
  It polls two sockets and runs three timers.
```

An unknown option or argument, such as `build/netcom_example_17_poll_and_timers --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Stop reading in a loop: in `drainSocket()`, replace the `while` by an `if`. The loop then reads one message per readable socket and poll, so it needs one poll round for every message: `zmq_poll` reports a socket again while it holds messages, and at this message rate the counts do not show the difference. With the edge-triggered descriptor of `ZMQ_FD` the rest would wait for the next change.
2. Add a fourth timer that ticks every 400 ms and prints `tick` when its counter changes. The call is `timers.add(400ms, onTimer, &fourthTicks);`, and a `while` like the ones of the feeding timers prints the new ticks.
3. Remove the `EINTR` check: change `readyCount == -1 && zmq_errno() != EINTR` to `readyCount == -1`. Run with `--seconds 0` and press Ctrl-C. A poll that a signal interrupts now ends the loop with the warnings `The poll failed (Interrupted system call)` and `The loop failed or lost messages` and the exit code `1`, although nothing is wrong.
4. Use `timers.reset(firstTimer)` in the report: it restarts the interval of the timer from now.

## Where this is used

- `tests/test_ApiPoll.cpp`: `zmq::poll` with `pollitem_t`, the drain loop, `ZMQ_EVENTS` and every call of `zmq::timers`.
- `tests/test_Utils.cpp`: the stop flag of `Utils::installStopHandlers()` and `Utils::getRunning()`.
- The `Poller` and the `Reactor` of netcom (example 18) are this loop as a class, with a fixed poll period instead of a timeout from the next timer and the interrupted poll as a status instead of an error number. The `Reactor` leaves the timers to its handler.
- Lectures: L025 (this example) and L026 (the reactor).
