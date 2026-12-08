# Platforms

netcom builds and passes its tests on two platforms with four toolchains. Every file is plain C++17 and CMake, with no
platform branch in a header and no Qt.

Each fact below is marked as measured or expected. A measured fact was observed in a run. An expected fact was
not observed yet, and the first run that shows it turns it into a measured one.

## Toolchains

| Platform | Compiler | Role | Notes |
|---|---|---|---|
| Linux | GCC 7.5.0 | floor of the language and of the library headers | measured: `g++-7 (Ubuntu 7.5.0-6ubuntu2)`, builds with `-Werror` and the house warning set |
| Linux | current GCC | newest compiler of the CI job `linux (gcc)` | the house warning set stays on, so a new warning is a failure |
| Linux | Clang 18 | second front end, sanitizers, clang-tidy and clang-format 18 | measured: `clang version 18.1.8` |
| Windows | MinGW 7.3.0 (x86-64, posix threads) | floor of the Windows build, the compiler that ships with Qt 5.12.12 | measured: the job `windows (mingw 7.3)` builds Debug and Release and passes the tests |

CMake 3.16 is the lowest version that configures the project, Ninja builds it, and Catch2 3.7.1 runs the tests.
The Windows programs link with `-static`, so they run without the MinGW directory on the `PATH`.

## Capability table

The linked libzmq is 4.3.5 on every platform, built from `dep/libzmq` with libsodium for CURVE. Capabilities that the
build decides are checked against the table below by `tests/test_Capability.cpp`; the CMake of the test passes the two
expected values in as `NETCOM_TEST_EXPECTED_IPC` and `NETCOM_TEST_EXPECTED_DRAFT`.

`Capability::getCapabilityText` prints the capabilities of the linked library in one line, in this order:

```
libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
```

| Capability | `zmq_has` name | Linux (GCC 7, GCC, Clang 18) | Windows (MinGW 7.3.0) | What the test demands |
|---|---|---|---|---|
| CURVE mechanism | `curve` | 1, measured | 1, measured | 1 everywhere; a build without it fails the test |
| inter-process transport | `ipc` | 1, measured | 0, measured | `NETCOM_TEST_EXPECTED_IPC`: 1 on Linux, 0 on Windows |
| draft API | `draft` | 0, measured | 0, measured | `NETCOM_TEST_EXPECTED_DRAFT`: 1 only in the draft API build |
| TIPC transport | `tipc` | 1 in the local build (measured), follows the build host | 0, measured | not asserted, the build host decides |
| PGM multicast | `pgm` | 0, measured | 0, measured | 0 everywhere |
| NORM multicast | `norm` | 0, measured | 0, measured | 0 everywhere |
| GSSAPI mechanism | `gssapi` | 0, measured | 0, measured | 0 everywhere |

The same run reports libsodium 1.0.20 with the `sysrandom` generator on Linux (measured).

The CMake of libzmq turns TIPC on when a small program with `linux/tipc.h` compiles and runs on the build host. The
result is fixed at configure time, not read from the kernel at run time, so a build host without that header reports
`tipc=0`. netcom uses no TIPC endpoint, so the test prints the value and does not assert it.

The draft API is off by default. The CMake of libzmq turns drafts on when the top project is a git checkout, unless
the CMake line `ENABLE_DRAFTS` says otherwise, and the capability test is the guard against that.

## Transports per platform

| Transport | Endpoint | Linux | Windows (MinGW 7.3.0) |
|---|---|---|---|
| in-process | `inproc://name` | yes | yes |
| TCP | `tcp://127.0.0.1:*` | yes, the wildcard port is read back from `last_endpoint` | yes |
| TCP over IPv6 | `tcp://[::1]:*` with the `ipv6` option | yes where the host has `::1` | yes where the host has `::1` |
| inter-process | `ipc:///path` | yes, see the path limit below | no, `zmq_has("ipc")` is 0 and bind or connect fails with `EPROTONOSUPPORT` |
| TIPC, PGM, NORM, VMCI | | not used by netcom | not used by netcom |

A Linux host that offers no `::1`, such as a minimal container, skips the IPv6 cases of `tests/test_ApiTransport.cpp`.
Each such case reports its skip with the reason.

### Inter-process paths

- The path of an `ipc://` endpoint must fit `sun_path`, 108 bytes on Linux including the terminating zero.
- A name that starts with `@` is a Linux abstract socket and leaves no file behind.
- libzmq 4.3.5 deletes the file on the path before a bind (unless `ZMQ_USE_FD` is set), so a leftover socket file does
  not block a restart, and a second program that binds the same path takes it over without an error. Give every server a
  path of its own, or an abstract name.

## Windows notes

- With MinGW 7.3.0 libzmq is built without `ipc` (measured): its CMake builds `ipc` on Windows only when it can include
  `afunix.h`. A program that wants an ipc endpoint asks `Capability::getCapabilityReport()` first and falls back to
  `tcp://127.0.0.1:*` or to `inproc://`, and the tests of the ipc cases follow `NETCOM_TEST_EXPECTED_IPC`.
- Windows has no `SIGTERM` that another process can send. `Utils::installStopHandlers` installs the handler for `SIGINT`
  (Ctrl-C in a console) and still asks for `SIGTERM`, which only a program of its own raises there. A service or a
  script stops a netcom program with Ctrl-C or with its own control endpoint, never with a terminate signal.
- The signal handler of netcom only clears the flag that `Utils::getRunning` reads, a lock-free write. The `Reactor`
  polls for the poll period of `Settings` and reads the flag after every poll, so a stop request is seen within that
  period.
- `Poller::getPollStatusType` maps `EINTR` to `INTERRUPTED` and `ETERM` to `TERMINATED` on both platforms, so a loop
  polls again after a signal and ends when the context shuts down. `tests/test_Poller.cpp` tests the mapping without a
  signal.
- `std::random_device` of libstdc++ with MinGW 7.3.0 may repeat its sequence (libstdc++ bug 85494), so a value that must
  be random comes from libsodium.
- The static programs import no libraries but `ADVAPI32`, `IPHLPAPI`, `KERNEL32`, `msvcrt` and `WS2_32` (measured with
  `objdump -p` on the Release programs of the CI job `windows (mingw 7.3)`).
- The source files use LF line ends on both platforms.

## Threads on both platforms

- One socket belongs to one thread. `Socket` remembers the thread that opened it. A call that uses the ZeroMQ socket is
  refused in any other thread, with `WRONG_THREAD` where the call returns a status.
- The `Context` is the only object that threads share. Threads talk through `inproc://` only, in a `ThreadPipe` or in
  the inproc DEALER and ROUTER pair of the worker pool.
- A `GenericWorker` takes the name `inproc://<name>.pipe` for its thread pipe, so every worker needs a name that is
  unique in its context. A leaf class calls `stop()` in its own destructor, because its members are gone when the
  destructor of the base class runs.
- libzmq frees the endpoint of a closed socket a moment after the close, in its reaper thread. `Socket::unbind`
  frees an inproc endpoint at once, so `ThreadPipe::close` unbinds a bound end first and a stopped `GenericWorker`
  starts again right away. A program that closes a bound socket without the unbind and binds the same endpoint again
  retries for a short time.
