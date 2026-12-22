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
`tipc=0`. The capability test prints the value and does not assert it; the TIPC cases of `tests/test_TransportVm.cpp`
and example 49 skip with a line where the build has no tipc or the kernel has no `tipc` module.

The draft API is off by default. The CMake of libzmq turns drafts on when the top project is a git checkout, unless
the CMake line `ENABLE_DRAFTS` says otherwise, and the capability test is the guard against that.

## Transports per platform

| Transport | Endpoint | Linux | Windows (MinGW 7.3.0) |
|---|---|---|---|
| in-process | `inproc://name` | yes | yes |
| TCP | `tcp://127.0.0.1:*` | yes, the wildcard port is read back from `last_endpoint` | yes |
| TCP over IPv6 | `tcp://[::1]:*` with the `ipv6` option | yes where the host has `::1` | yes where the host has `::1` |
| inter-process | `ipc:///path` | yes, see the path limit below | no, `zmq_has("ipc")` is 0 and bind or connect fails with `EPROTONOSUPPORT` |
| UDP, `RADIO` and `DISH` of the draft API | `udp://127.0.0.1:PORT` | only in the draft API build, measured; a star port binds but its number cannot be read back, so a program tries ports | only in the draft API build, measured: the unicast cases of `tests/test_DraftApi.cpp` and example 42 pass in the draft API job of Windows |
| PGM, NORM | | not used by netcom | not used by netcom |
| UDP multicast, `RADIO` and `DISH` | `udp://127.0.0.1;239.192.20.1:5540` | only in the draft API build; a group without an interface needs a multicast route, the multicast lab has one (docs/MULTICAST.md); `netcom_arena_lanfeed`, `netcom_arena_lanview` and `tests/e2e/arena_lanfeed_test.sh` of the LAN spectator feed, measured | the same on the loopback interface in the draft API job of Windows, measured by `tests/test_DraftMulticast.cpp` and example 43 |
| UDP, `DGRAM` of the draft API | `udp://127.0.0.1:5541` | only in the draft API build, measured: the address frame is `IP:port` with a zero byte, a body above 1472 bytes gives `SEND_FAILED` | the same in the draft API job of Windows, measured by `tests/test_DraftDgram.cpp` and example 44 |
| EPGM, PGM inside UDP | `epgm://127.0.0.1;239.192.20.3:5546` | only in the PGM test build of `tools/run_pgm_test.sh`, measured; the interface by its address, `lo` by name fails with `EINVAL`; `netcom_fleet_floor` and `tests/e2e/fleet_floor_test.sh` of the plant floor, measured | not built: the PGM test build is Linux only, OpenPGM builds with autotools |
| PGM as an IP protocol | `pgm://10.9.0.1;239.192.20.3:5546` | only in the PGM test build and only with `CAP_NET_RAW`, measured: without it the process aborts with exit status 134 | not built |
| NORM | `norm://7,lo;239.192.20.4:5547` | only in the NORM test build of `tools/run_norm_test.sh`, which has the draft API for the NORM options, measured | not built: the NORM test build is Linux only |
| WebSocket | `ws://127.0.0.1:5549/netcom` | only in the WebSocket test build of `tools/run_websocket_test.sh` (`ENABLE_WS`, stable API), measured: `zmq_has("WS")` is 1 and `"ws"` 0, the server reads no path, a bind without a path reports `/`; `netcom_fleet_web` and `tests/e2e/fleet_web_test.sh` of the browser dashboard, measured | the same build by `tools/run_websocket_test.ps1` and `tests/e2e/fleet_web_test.ps1` in the scheduled `windows` job; `netcom_fleet_web` has no connection limit there: the shutdown of a connection aborts the process, libzmq 4.3.5 asserts when `recv` fails with `WSAESHUTDOWN` (`tcp.cpp:263`, exit status 0x40000015, measured), so a browser above `--max-connections` stays connected with a warning and `[WebRelay][testConnectionLimit]` skips; limit the connections in front of the relay |
| WebSocket over TLS | `wss://localhost:5551/netcom` | only in the TLS test build of `tools/run_websocket_test.sh --tls` (`WITH_TLS`, GnuTLS 3.6.7 or later, draft API), measured with GnuTLS 3.6.13; every other build fails a wss endpoint with `EPROTONOSUPPORT`; a server without its key aborts with exit status 134 | not built: the TLS test build is Linux only |
| VMCI over AF_VSOCK | `vmci://*:5552` to bind, `vmci://1:5552` to connect | only in the VMCI test build of `tools/run_vmci_test.sh`, measured with the modules `vsock`, `vsock_loopback` and `vmw_vsock_vmci_transport` loaded (the VMware header finds the family by a datagram socket, which `vsock_loopback` alone refuses: the CI runner gets `EAFNOSUPPORT` and the cases skip): context id 1 is the local host, a bind of port `*` gets a port of 32 bits, a message has no `Peer-Address`, the four VMCI options are write-only | not built: the VMCI test build is Linux only |
| TIPC | `tipc://{5552,0,0}` to bind, `tipc://{5552,0}@0.0.0` to connect | in every build whose build host has `linux/tipc.h` (`tipc=1` above), used by example 49 and `tests/test_TransportVm.cpp`; needs the `tipc` module, then a plain user binds, measured; without it the bind fails with `EAFNOSUPPORT`; without `@0.0.0` a client looks in the domain 1.0.0 and retries forever | not built |

The draft API job of Windows runs the unicast udp cases of `tests/test_DraftApi.cpp` and example 42 with the same
results as Linux, so the first UDP row holds on Windows as well (measured).

A Linux host that offers no `::1`, such as a minimal container, skips the IPv6 cases of `tests/test_ApiTransport.cpp`.
Each such case reports its skip with the reason.

The row "not used by netcom" holds for every build but the PGM and the NORM test builds: since L114 and L116 those two
builds run PGM, EPGM and NORM in `tests/test_TransportPgm.cpp`, `tests/test_DraftNorm.cpp` and the examples 45 and 46.
Neither script has a PowerShell twin, and the scheduled `transports` job of CI runs both on Linux with GCC. The PGM
test build needs GCC: the headers of OpenPGM 5.3.128 leave `restrict` undefined for clang++, and libzmq fails to
compile against them with Clang 18 (measured).

### The multicast lab

`tools/multicast_lab.sh` and the tests that run in it are Linux only and have no PowerShell twin: the lab is a user and
network namespace with a dummy device and netem, which Windows does not have. `tools/lab_sniffer.py` needs the
`AF_PACKET` sockets of Linux. The multicast cases of the unit tests use the loopback interface and run on both
platforms. docs/MULTICAST.md describes the lab.

### Options of Linux sockets

The device of `ZMQ_BINDTODEVICE`, the type of service of `ZMQ_TOS` on a connection, the draft `ZMQ_PRIORITY`, a bind
of an interface by name, abstract ipc names and the ipc filters of `ZMQ_IPC_FILTER_UID`, `_GID` and `_PID` are features
of Linux sockets. `NETCOM_TEST_EXPECTED_LINUX_OPTIONS` and `NETCOM_EXAMPLE_LINUX_OPTIONS` are 1 on Linux only: there
`tests/test_ApiTcpExtras.cpp` and the examples 50 and 51 run those steps, on Windows they skip them with a reason. A
source address, `ZMQ_TCP_ACCEPT_FILTER`, `ZMQ_USE_FD` with the `ListeningSocket` of `apps/common` (Winsock on Windows)
and `ZMQ_SOCKS_PROXY` run on both platforms. A priority above 6 needs `CAP_NET_ADMIN` on Linux, and libzmq aborts the
process without it (measured, exit status 134), so netcom refuses it. `tests/e2e/socks_proxy_test.sh` has no
PowerShell twin: it passes a descriptor as number 3 to a child, which Windows does not do.

### Inter-process paths

- The path of an `ipc://` endpoint must fit `sun_path`, 108 bytes on Linux including the terminating zero.
- A name that starts with `@` is a Linux abstract socket and leaves no file behind, measured by example 51; its
  `Peer-Address` is `localhost:UID:GID:PID` of the client.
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
- A TCP connect to a port that nobody listens on is refused at once on Linux; Windows tries the connect again
  before it reports the refusal, and the draft API job of Windows saw neither `ZMQ_EVENT_CLOSED` nor
  `ZMQ_EVENT_CONNECT_RETRIED` within 600 ms. `tests/test_DraftPresence.cpp` therefore waits for the refusals, and
  the runners give example 53 a window of 5000 ms.
- `CMakeLists.txt` builds SQLite with `_WIN32_WINNT=0x0A00` on Windows: SQLite calls the SRW locks and
  `GetTickCount64`, which the MinGW headers do not declare for their default target (measured with a MinGW 9.3 cross
  compiler).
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

## MessagePack in depth on both platforms

The lectures L132 to L137 add these platform facts. The wire never depends on the host: MessagePack is big-endian
everywhere and netcom packs fixed-width integers only.

| Fact | Linux | Windows (MinGW 7.3.0) | Where it is checked |
|---|---|---|---|
| sign of a plain `char` | signed on x86 (measured, GCC 9.4 and Clang 18); unsigned on ARM, built here with `-funsigned-char`: `tools/run_char_sign_test.sh` builds `netcom_test` and passes `[ApiMessagePackTuning]` (measured 2026-12-15, GCC 9.4) | signed, expected | `[ApiMessagePackTuning]` packs `char` 0xFF as `FF` or `CC FF` by `std::numeric_limits<char>::is_signed` |
| width of `wchar_t` | 4 bytes, measured: an emoji is one integer | 2 bytes, expected: an emoji is a surrogate pair | `[ApiMessagePackCatalogue]` picks its golden file by `sizeof(wchar_t)` |
| counting `malloc` in examples 59 and 60 | the GNU linker wraps `malloc` and `realloc`, in example 60 also `free` (measured) | exception: the examples are not linked with `--wrap` there and print a skip line | the self-checks of examples 59 and 60 |
| zlib 1.4 from `dep/zlib` | built and tested with GCC 9.4 (measured 2026-12-15) | expected: the same sources, `unistd.h` and `fseeko` are checked at configure time | `[Compression]`, `[ApiMessagePackCompression]`, example 61 |
| the fuzz harness of msgpack-c | Clang 18 with libFuzzer through `fuzz/run_fuzzers.sh` (measured 2026-12-15) | exception: no fuzz build | the fuzz job |
| the Boost adaptors and x3 of msgpack-c | a course asset outside the repository, built with GCC 9.4 and Clang 18 against Boost 1.71 (measured) | not built | none: netcom is Boost-free |
