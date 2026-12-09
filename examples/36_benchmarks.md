# 36 Benchmarks

This example measures three things and prints one comma separated row per measurement: the *latency* of a request and its reply, the *throughput* of a pipeline, and the *cost of the codec* that packs and unpacks a message. It counts the allocations of every measurement with a replacement of the global `operator new`. The default sizes and counts are small, so the program runs in a fraction of a second and the examples runner can start it; the options make it a real benchmark when you build in Release mode.

## What you will learn

- How to measure latency honestly: a warm-up, many round trips, and percentiles (p50, p99, the largest) instead of one average.
- How to measure throughput: the time from the first message to the last, so that the start of the connection is not counted.
- What the transport costs: the same program over inproc, ipc and tcp, and why ipc has no row on Windows.
- How to count allocations with a counting `operator new`, and what such a counter does not see.
- What reusing a `MessageWriter`, a `MessageReader` or a `msgpack::zone` saves, in nanoseconds and in allocations.

## Before you start

1. Watch lecture L055 "Scaling and honest benchmarks: I/O threads, HWM budgets and codec cost" (section S013).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_36_benchmarks`.

To build only this example, run `cmake --build build --target netcom_example_36_benchmarks`.

For numbers that mean something build a second tree in Release mode: `cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release` and `cmake --build build-release`. A Debug build runs the code without optimization and its numbers are several times too high; the first line of the output says which kind of build you run.

The program writes its rows to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the rows only.

## Step 1: Read the counting operator new

Open `examples/36_benchmarks.cpp`. Near the top the program replaces the global `operator new` and `operator delete`, in all ten forms: plain and array, with a size, and the forms with `std::nothrow` that libzmq uses for its pipes. Every form takes its memory from `allocateCounted()`, which adds one to an atomic counter and calls `std::malloc`, and every `operator delete` gives it back with `std::free`. One source of memory for all forms matters: memory from one form is freed by another, and AddressSanitizer reports a mismatch when they differ. `getAllocationCounter()` holds the counter in a local static, so it exists before the first allocation. A benchmark reads the counter before and after the measured loop and divides the difference by the number of messages. The aligned forms of C++17 keep their default, because no type of the benchmarks is over-aligned.

The runtime of ThreadSanitizer brings operators new and delete of its own, and a second definition does not link. Find `NETCOM_EXAMPLE_COUNTS_ALLOCATIONS`: a ThreadSanitizer build leaves the replacement out, prints the comment row `# allocations are not counted`, and its allocation columns show 0.0.

What it does *not* see: memory that C code takes with `malloc` directly. libzmq allocates the data of a message with `malloc`, and `msgpack::sbuffer` grows with `realloc`. So the row `pack_new_writer` shows 0.0 allocations although the buffer grows, and a `zmq::message_t` costs nothing in the counter. The counter measures the C++ side: vectors, strings, the zone of an unpacked object.

## Step 2: Read the latency benchmark

Find `runLatency`. A REQ socket binds the endpoint of the transport and a thread with a REP socket connects to it and echoes every message (`runEcho`). `runRoundTrip()` sends a message of the given size, waits for the reply and measures the time with `std::chrono::steady_clock`, in nanoseconds. The clock of the library counts milliseconds only, which is too coarse for a round trip of 20 microseconds.

Every wait has a deadline. `sendWithin()` and `receiveWithin()` first try without waiting and then poll the socket until the deadline, so a lost peer ends the benchmark with a warning instead of a hang. The pollers are made once per benchmark, before the measured loop, so that a round trip allocates only what the sockets allocate. `getBenchmarkOptions()` raises the largest incoming frame to the size of the message: a frame above that limit makes libzmq drop a tcp or ipc connection. The ipc endpoint is the wildcard `ipc://*`: libzmq makes a fresh socket file in a new directory, in `TMPDIR` (or `TEMPDIR` or `TMP`) or else in the working directory, and removes both when the socket closes, so two runs at the same time never share a file.

The first 50 round trips are a warm-up and are not counted: the first messages open connections, fill caches and start the I/O thread. The next `count` round trips are sorted, and the row shows the median (p50), the 99th percentile (p99) and the largest value, in microseconds. The mean hides the outliers that a user notices, so the program does not print it. After the loop `context.shutdown()` ends the poll of the echo thread, and the thread ends. The echo thread stops the context itself when it ends early, so the requester never waits for an echo that is gone.

## Step 3: Read the throughput benchmark

Find `runThroughput`. A PULL socket receives in the main thread and a sender thread with a PUSH socket sends `count` messages as fast as the queues take them (`runSender`). The timer and the allocation counter start when the *first* message arrives and stop at the last, so the row says how many messages per second a connection that is up can carry, in messages per second and in megabytes per second (1 MB = 1,000,000 bytes). The allocations per message include the sender and the receiver, because the counter is global. The sender keeps its socket open until the receiver has every message and stops the context: a socket that closes with messages in its queue leaves them to the linger time, and on a busy machine the linger time of 1 second can pass before the queue is empty.

## Step 4: Read the codec benchmark

Find `runCodec`. The sample message is an array of an id, a name and a blob of the given size, written by `writeSample()` with a `MessageWriter`. Six variants run on it:

- `pack_new_writer`: a new `MessageWriter` for every message.
- `pack_reused_writer`: one writer, emptied with `clear()`, which keeps the memory of its buffer.
- `unpack_new_reader` and `unpack_reused_reader`: the library reader, new for every message or kept (its zone keeps its first chunk after `close()`).
- `unpack_new_zone`: `msgpack::unpack()` from msgpack-c directly, which makes a new zone for every call.
- `unpack_reused_zone`: `msgpack::unpack()` into one `msgpack::zone` that `clear()` empties.

The last two call msgpack-c outside the `MessageReader` boundary, which is the only reason that the file has a teaching exception in `tools/analysis/style_exceptions.txt`: the library reader inspects the bytes first and catches the exceptions of msgpack-c, and this example wants to measure the zone alone. msgpack-c reports broken bytes with an exception, so `unpackNewZone()` and `unpackReusedZone()` are the boundary of the example: they catch `msgpack::unpack_error` and `std::bad_alloc` and return false, the way `MessageReader` returns a status. A `try` costs nothing while nothing is thrown, so the measurement does not change. Production code uses the library reader.

`measureCodec()` runs a warm-up of 20 steps, then the measured steps, and prints the time and the allocations per message.

## Step 5: Run the program

Run `build/netcom_example_36_benchmarks 2>/dev/null`. It runs the three modes with their default sizes, and you get rows like these (the numbers depend on your machine and your build):

```
# debug build, run a release build for real numbers, libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0, 20 hardware threads, 1 I/O threads
mode,transport,size,count,p50_us,p99_us,max_us,allocations_per_round_trip
latency,inproc,64,300,7.1,10.1,15.0,1.0
latency,inproc,4096,300,7.1,10.0,12.6,1.0
latency,tcp,64,300,20.4,23.3,31.4,1.0
...
mode,transport,size,count,messages_per_second,megabytes_per_second,allocations_per_message
throughput,inproc,64,3000,2293259,146.8,0.0
throughput,tcp,4096,3000,312283,1279.1,0.0
...
mode,variant,size,count,nanoseconds_per_message,allocations_per_message
codec,pack_new_writer,16,200,137,0.0
codec,pack_reused_writer,16,200,97,0.0
codec,unpack_new_reader,16,200,1131,3.0
codec,unpack_reused_reader,16,200,1021,3.0
codec,unpack_new_zone,16,200,787,2.0
codec,unpack_reused_zone,16,200,562,2.0
...
```

Run `echo $?`. It prints `0`. The line that starts with `#` is a comment: it names the build and the machine, because a number without them says little. The rows of a mode follow their header line, so a script can split the output at the headers.

## Step 6: Choose the work with the command line

The options select a mode, a transport and the sizes:

```
build-release/netcom_example_36_benchmarks latency tcp --size 64 --count 100000
build-release/netcom_example_36_benchmarks throughput inproc --sizes 64,1024,65536 --count 200000
build-release/netcom_example_36_benchmarks codec --sizes 16,1024,1048576 > build/codec.csv
```

`--io-threads <count>` sets the I/O threads of the context for the latency and throughput rows, from 1 to 64. A size goes from 1 byte to 16 MiB (16777216 bytes), and `--count` from 2 to 10,000,000. A transport that the build does not have, such as ipc on Windows, prints a line that starts with `#` and says it was skipped. A wrong command line prints its reason and the usage text and ends with the exit code `64`. For comparison with JSON, run `python3 -m timeit -s "import json" "json.dumps({'id': 300, 'name': 'Ada'})"` and compare the microseconds with the rows of the codec mode, keeping the build type and the machine in mind.

## Step 7: Understand the output

- inproc is the fastest transport because no byte leaves the process; tcp over the loopback interface adds the kernel and the I/O thread; ipc is in between on Linux.
- A larger message is not slower to send over inproc: the data is not copied for a message that fits one frame, so the latency of 64 and 4096 bytes is the same.
- `allocations_per_round_trip 1.0` in the latency rows is the `std::vector` of frames that `runRoundTrip()` makes for each request. The throughput rows show 0.0, because the sender and the receiver keep one vector each and `clear()` keeps its memory. The message data itself is allocated by libzmq with `malloc` and is not counted.
- The codec rows show that packing is cheap (the `sbuffer` appends) and unpacking costs more (the zone and the objects). A reused zone saves a fifth to a third of the time of a small message, while the allocation column does not change, because a zone takes its chunks with `malloc`, which the counter does not see.
- With a blob of 1 MB the time is the cost of one copy, and all variants meet.

## Step 8: Ask for the usage

Run `build/netcom_example_36_benchmarks --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_36_benchmarks [options] [latency | throughput | codec] [inproc | ipc | tcp]
  --help              print this usage text and exit
  --size BYTES        one size from 1 to 16777216 bytes
  --sizes LIST        sizes separated by commas
  --count MESSAGES    messages per measurement from 2 to 10000000
  --io-threads COUNT  I/O threads from 1 to 64
  Without arguments every mode runs with small sizes and counts.
```

An unknown option or argument, such as `build/netcom_example_36_benchmarks --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Compare Debug and Release: run `build/netcom_example_36_benchmarks codec --size 1024` and `build-release/netcom_example_36_benchmarks codec --size 1024`. The Release numbers are several times lower.
2. Add a warm-up that is too short: change `warmUpCount = 50` in `runLatency` to `0`. The largest value usually grows, because the first round trip includes the connection setup.
3. Add I/O threads: run `throughput tcp --size 4096 --count 20000 --io-threads 1` and then with `--io-threads 4`. Each end of a connection is served by one I/O thread, and this program holds both ends, so a second thread can serve the other end. Repeat the runs before you read anything into a difference; more I/O threads can help with many busy connections.
4. Make the numbers steadier. A CPU changes its clock with the load, and the first round trips after a pause may run on a slow clock. Run a long count, such as `--count 100000`, repeat each run three times and compare the medians; on Linux, the performance governor of the CPU (`cpupower frequency-set -g performance`, as root) keeps the clock high.

## Where this is used

- `tests/test_ApiMessagePackUnpack.cpp` and `tests/test_MessageReader.cpp`: the zone and the limits of unpacking, which this example measures.
- `tests/test_MessageWriter.cpp`: the writer, its `clear()` and its limits.
- Lectures: L055 (this example) and L079 (zero-copy decoding for large results).
