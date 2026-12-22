# 52 I/O Tuning

This example shows the knobs of libzmq that tune the I/O path of a host: the CPU affinity and the names of the I/O
threads, `ZMQ_AFFINITY` that pins a socket to one I/O thread, the thread priority and scheduling policy that a plain
user can set but not use, and in a build with the draft API the batches of the engine, the busy poll of the kernel,
zero-copy receive and a text prefix of the thread names. Before any knob, measure: `tools/run_libzmq_perf.sh` builds
libzmq's own perf tools and prints the baseline of the host, and `tools/LOAD.md` keeps the numbers. The program checks
itself: every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is
`1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every build, `tests/e2e/io_tuning_test.sh`
runs its aborting priority mode and reads the busy poll with `strace`.

## What you will learn

- How to measure the latency and the throughput of tcp, ipc and inproc with libzmq's perf tools before tuning.
- How `ZMQ_THREAD_AFFINITY_CPU_ADD`, `ZMQ_THREAD_NAME_PREFIX` and `ZMQ_AFFINITY` place the I/O threads and sockets.
- Why `zmq_ctx_set` accepts a thread priority that later aborts the process without `CAP_SYS_NICE`.
- What `ZMQ_IN_BATCH_SIZE`, `ZMQ_OUT_BATCH_SIZE`, `ZMQ_BUSY_POLL`, `ZMQ_ZERO_COPY_RECV` and `ZMQ_LOOPBACK_FASTPATH`
  do, and which of them a stable libzmq accepts by number.

## Before you start

1. Watch lecture L124 "Tuning the I/O path with libzmq's perf tools: affinity, batches, busy poll" (section S023).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git curl strace`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure and build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug && cmake --build build`
6. The program of this example is `build/netcom_example_52_io_tuning`. The draft steps need the draft API, build it
   with `tools/run_draft_api_test.sh --build-dir build-drafts`.

## Step 1: Measure the baseline

Run `tools/run_libzmq_perf.sh --build-dir build-perf --runs 3`. It configures `dep/libzmq` alone in
`build-perf/libzmq` (Release, shared, `WITH_PERF_TOOL`), never inside the submodule, and runs `local_lat` with
`remote_lat` and `local_thr` with `remote_thr`: 64 bytes, 10,000 round trips, 1,000,000 messages. `ENDPOINT` picks the
transport, `ipc://` runs the same tools over a Unix domain socket and `inproc://` runs `inproc_lat` and `inproc_thr`.
One host at a load average of 1.3 printed these medians of three runs:

| ENDPOINT | median latency | median throughput |
|----------|----------------|-------------------|
| `tcp://127.0.0.1:5555`, the default | 17.789 us | 5,800,968 msg/s |
| `ipc://build-perf/netcom-perf.ipc` | 9.004 us | 5,456,698 msg/s |
| `inproc://netcom-perf` | 2.546 us | 5,602,931 msg/s |

The latency of libzmq is half a round trip. Every CSV line carries the host name and the load average, because a busy
host doubles the numbers; two machines are never compared.

## Step 2: Run the example

Run `build/netcom_example_52_io_tuning`:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
PASS ZMQ_THREAD_AFFINITY_CPU_ADD -1 and a REMOVE of a CPU outside the set fail with EINVAL
PASS ZMQ_THREAD_AFFINITY_CPU_ADD 0 pins the threads that the first socket starts
PASS ZMQ_THREAD_NAME_PREFIX 7 reads back as a number
PASS ZMQ_AFFINITY is 0 by default and reads back as 2 after the set
PASS ZMQ_AFFINITY refuses the size of an int with EINVAL
PASS a message over tcp travels on the pinned I/O thread
the threads of this context are named 7/ZMQbg/Reaper, 7/ZMQbg/IO/0 and 7/ZMQbg/IO/1
PASS ZMQ_THREAD_PRIORITY 10 and SCHED_FIFO return 0 on a context without sockets
PASS the context option 10, ZMQ_ZERO_COPY_RECV, reads 1 in every build
PASS the option 94, ZMQ_LOOPBACK_FASTPATH, is set to 1 and reads back in every build
PASS the options 101 and 113 fail with EINVAL in a stable build
skip the batches, ZMQ_BUSY_POLL 50 and the text prefix: they need the draft API
every step behaved as expected
```

## Step 3: Place the threads and the sockets

Open `examples/52_io_tuning.cpp` and find `// a CPU that the set does not hold can not be removed`. The CPU affinity
is a set of CPUs for every thread that the context starts; an unprivileged user may pin them. `ZMQ_THREAD_NAME_PREFIX`
puts a number before the names of the threads, which `top -H` and `/proc/self/task/*/comm` show: `7/ZMQbg/IO/0`,
`7/ZMQbg/IO/1` and `7/ZMQbg/Reaper`. A new thread names itself after it starts, so
`tests/test_ApiContextTuning.cpp` reads `/proc` until the names are there.
`ZMQ_AFFINITY` is a mask of I/O threads, a `uint64_t`; bit 1 puts the PUSH on the second I/O thread, and the size of an
`int` is refused with `EINVAL`.

## Step 4: See the priority abort

Find `// the values are stored, only the start of the threads applies them`. `zmq_ctx_set` returns 0 for
`ZMQ_THREAD_PRIORITY 10` and for `ZMQ_THREAD_SCHED_POLICY` 1, `SCHED_FIFO`; it only refuses a negative value. Run
`build/netcom_example_52_io_tuning --thread-priority 10`: the first socket starts the threads of the context, first the
reaper and then the I/O threads. Each applies the priority itself, and the kernel refuses the reaper of a user without
`CAP_SYS_NICE`:

```
zmq_ctx_set returned 0 for ZMQ_THREAD_PRIORITY 10
the first socket starts the threads of the context, which abort without CAP_SYS_NICE
Operation not permitted (/home/user/netcom/dep/libzmq/src/thread.cpp:326)
```

The exit code is `134`, the signal `SIGABRT`. With `--fifo` too the abort comes from `thread.cpp:315`. A process that
must raise its threads runs with `CAP_SYS_NICE` (`setcap cap_sys_nice+ep`) or under a service manager that grants it;
netcom leaves both options at their defaults.

## Step 5: Try the draft knobs

Run `build-drafts/netcom_example_52_io_tuning`. The batches are 8192 bytes by default, the number of bytes that one
read or write of the engine moves; 0 is refused and 65536 reads back. Keep a larger batch only when a measurement of
Step 1 supports it. `ZMQ_ZERO_COPY_RECV` of the context is 1: a received message points into the buffer of the
engine. `zmq_ctx_set_ext` sets a text prefix of up to 16 bytes, `zmq_ctx_get_ext` reads it back without a zero byte,
and libzmq cuts a thread name at 15 characters: `netcom/ZMQbg/IO` and `netcom/ZMQbg/Re`, which
`tests/test_DraftTuning.cpp` reads.

```
PASS ZMQ_BUSY_POLL 50 is set and its read fails with EINVAL
PASS a message over tcp arrives whatever the kernel answered to SO_BUSY_POLL
```

libzmq stores `ZMQ_BUSY_POLL` but its read writes the value and misses the `return 0`, so the read fails. Run
`strace -f -e trace=setsockopt build-drafts/netcom_example_52_io_tuning --busy-poll 50`: the kernel refuses
`SO_BUSY_POLL` without `CAP_NET_ADMIN` and libzmq goes on without it:

```
setsockopt(11, SOL_SOCKET, SO_BUSY_POLL, [50], 4) = -1 EPERM (Operation not permitted)
```

Busy polling pays on a host where the process may set it and the NIC driver supports it. `ZMQ_LOOPBACK_FASTPATH`
asks Windows for `SIO_LOOPBACK_FAST_PATH`; other platforms store the flag and change nothing. A stable libzmq accepts
the numbers of `ZMQ_ZERO_COPY_RECV` (10) and `ZMQ_LOOPBACK_FASTPATH` (94), which sit outside its draft guards, and
refuses `ZMQ_IN_BATCH_SIZE` (101) and `ZMQ_BUSY_POLL` (113) with `EINVAL`.

## Step 6: Ask for the usage

Run `build/netcom_example_52_io_tuning --help`. It prints the usage on the standard output and ends with the exit code
`0`:

```
usage: netcom_example_52_io_tuning [options]
  --help                    print this usage text and exit
  --busy-poll MICROSECONDS  ZMQ_BUSY_POLL of the draft step (1 to 1000000, default 50)
  --thread-priority N       ZMQ_THREAD_PRIORITY for one socket instead of the checks, aborts without CAP_SYS_NICE (1 to 99, default 10)
  --fifo                    with --thread-priority: ZMQ_THREAD_SCHED_POLICY SCHED_FIFO too
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Run `tools/run_libzmq_perf.sh` while another build runs: how far do the latency and the load average move?
2. Set `MESSAGE_SIZE=65536` and compare the throughput in Mb/s of tcp and ipc.
3. Pin the I/O threads to one CPU with `taskset -c 0` and run Step 1 again: what changes for inproc?

## Where this is used

- `tests/test_ApiContextTuning.cpp`: the CPU set, `ZMQ_AFFINITY` with two I/O threads, the thread names, the stored
  priority and the numbers of the draft options in a stable build.
- `tests/test_DraftTuning.cpp`: the batches, zero-copy receive, the busy poll and its failing read, the loopback fast
  path and the text prefix of the thread names.
- `tests/e2e/io_tuning_test.sh`: the two aborts and the `SO_BUSY_POLL` of the kernel.
- `tools/LOAD.md`: the table "libzmq perf tools".
- Lecture: L124 (tuning the I/O path with libzmq's perf tools).
