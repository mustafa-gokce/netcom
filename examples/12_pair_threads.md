# 12 PAIR Threads

This example joins threads with inproc PAIR sockets, the one socket type made for it. Part 1 is a relay race: three threads pass a baton, a text that every runner extends, over three legs, each a pair of PAIR sockets (six sockets). Part 2 uses the `ThreadPipe` of netcom, a PAIR with a typed command (`STOP` and `STATUS`), between the main thread and a worker thread. The program checks every result and ends with the exit code `1` when one differs.

## What you will learn

- What a PAIR socket is: an exclusive connection between exactly two sockets, in both directions, without envelopes or routing.
- Why inproc is the transport between threads, and why this example lets every thread *bind* before any thread *connects*, although libzmq allows the other order.
- The rule that a socket belongs to the thread that opened it, and what netcom answers when another thread uses it (`WRONG_THREAD`).
- How `ThreadPipe` carries one command in one frame: `STOP` ends a thread, `STATUS` asks it to report that it is alive.
- How a thread waits for a message for a limited time, with a `Poller` and a deadline, so that no wait lasts for ever.

## Before you start

1. Watch lecture L018 "Pipelines and threads: PUSH, PULL, PAIR, kill signals and the ThreadPipe" (section S005).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_12_pair_threads`.

To build only this example, run `cmake --build build --target netcom_example_12_pair_threads`.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the relay race

Open `examples/12_pair_threads.cpp` and find `runRelay`. The three legs of the race are the inproc endpoints `relay.first`, `relay.second` and `relay.third`. Each leg is a PAIR with a thread on each end. The rule of the example: the thread that *sends* on a leg binds it, the thread that receives connects. Main binds the first leg and connects the third, runner one connects the first and binds the second, runner two connects the second and binds the third.

Look at the order of the calls. libzmq allows an inproc connect before the bind since version 4.0.0, and `ThreadPipe` relies on it. This example does not: every thread first binds the leg that it sends on and adds one to `boundCounter`, then waits (`waitForBoundLegs()`) until all three legs are bound, and only then connects the leg that it receives from. The reason is ThreadSanitizer. A thread that polls a socket whose connect still waits for its bind reads the queue limits of the pipe at the very moment the binding thread writes them, and ThreadSanitizer reports a data race inside libzmq 4.3.5. Binding first keeps the example free of it, and costs one counter.

A runner may still be ready before its neighbour has connected, and a send on a PAIR without a peer would block. So `sendTextWithin()` sends without waiting, gets `WOULD_BLOCK` and polls until the peer is there or the deadline passes.

## Step 2: Read a runner

Find `runRunner`. A runner opens its sockets in its own thread, because a socket may be used only by the thread that opened it (rule R-257). It takes the baton from the leg behind it, prints `holds the baton`, appends its name and sends the baton on the leg in front of it. The `passed` flag tells main that the runner did its part. Apart from the context, `runRelay` gives its threads only the `passed` flags and `boundCounter` to share, all atomic: the relay needs no lock of its own, and the baton travels only as messages.

## Step 3: Read the thread pipe

Find `runThreadPipe`. `ThreadPipe` is one end of an inproc PAIR. Main creates both ends, the bound `ownerPipe` and the connected `workerPipe`, but only *opens* its own end. The worker thread opens the other one, in `runPipeWorker`. This detail matters: `open()` makes the calling thread the owner of the socket, so the worker pipe belongs to the worker even though the object lives in the stack frame of main.

The worker waits for a command, answers `STATUS` with `STATUS` and ends its loop on `STOP`. Main asks for the status three times, and every answer proves that the worker is alive and running its loop. `sendCommandWithin()` and `receiveCommandWithin()` poll the pipe until the deadline of the example, so a worker that never gets its `STOP` still ends, and main never waits forever for an answer.

## Step 4: Read the three refusals

Find `// the command UNKNOWN is never sent`. `sendCommand(ThreadCommandType::UNKNOWN)` returns `SEND_FAILED`: the value 0 means "no command" and must not travel. Find `// the end of the worker belongs to the worker thread`. Main calls `workerPipe.sendCommand()` and gets `WRONG_THREAD`; netcom writes a warning to standard error and does not touch the libzmq socket, which would be undefined behaviour. Find `// stop the worker`: the `STOP` command is sent, the thread closes its end and ends, `join()` returns and main closes its own end.

## Step 5: Run the program

Run `build/netcom_example_12_pair_threads 2>/dev/null`. You get these lines:

```
part 1: a relay race over PAIR sockets
runner one holds the baton "main"
runner two holds the baton "main > runner one"
main got the baton back: "main > runner one > runner two"
part 2: commands over a thread pipe
status 1 answered by the worker
status 2 answered by the worker
status 3 answered by the worker
sending UNKNOWN gives SEND_FAILED
using the worker end in this thread gives WRONG_THREAD
the worker answered 3 status commands and stopped
```

Run `echo $?`. It prints `0`. Without `2>/dev/null` you also see two warnings, one for the unknown command and one for the `WRONG_THREAD` line. The second says that the socket "refused a call from a thread that does not own it".

## Step 6: Understand the output

- The order of the three `holds the baton` lines is fixed because the baton can be in one place only. That is the point of a PAIR: it gives order without locks.
- `status 1 answered by the worker`: a command and its answer, both of one frame. The pipe has no request id, because a thread pipe is a conversation of two and the commands are few.
- `WRONG_THREAD` is a status, not an exception and not a crash. Every failure of netcom is a status value that the caller can print and test.

## Step 7: Ask for the usage

Run `build/netcom_example_12_pair_threads --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_12_pair_threads [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_12_pair_threads --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Add a fourth runner. Add the endpoint `relay.fourth`, a `runRunner` thread between the second and the third, and let main connect to the fourth leg. The baton shows `main > runner one > runner two > runner three`, and you must change the text that the last line of `runRelay` compares with.
2. Send a command that nobody reads. Send `STATUS` after the worker has stopped: print the result of `ownerPipe.sendCommand(Definitions::ThreadCommandType::STATUS)` right after `workerThread.join()`. Right after the join the result is usually `SENT`, although the worker end is closed: the command went into the queue of the inproc pipe, and it is dropped when main closes its end. The close reaches the end of main asynchronously, so a moment later the same send can get `WOULD_BLOCK`. `SENT` says that the queue took a message, never that a peer read it; only an answer proves that.
3. Let the worker send `STOP` to main instead of waiting for it. Both ends of a PAIR can send, so a worker that finishes its work can say so.

## Where this is used

- `tests/test_ThreadPipe.cpp`: every status of `ThreadPipe`, both ends and the thread rule.
- `tests/test_ApiPipeline.cpp`: PAIR and the other pipeline sockets through the libzmq API.
- `GenericWorker` (example 18) holds both ends of a `ThreadPipe`: the thread that calls `start()` binds the owner end, the worker thread connects the other.
- Lectures: L018 (this example) and L026 (the reactor that stops on the `STOP` of its pipe).
