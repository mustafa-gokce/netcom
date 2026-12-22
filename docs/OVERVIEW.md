# netcom overview

This document is the map of the repository: which module holds what, who may include whom, where the exceptions of
the library are caught, which thread owns a socket, how much of every module the tests must cover and which port every
example and program uses by default. The commands for building and running are in [README.md](../README.md), the
facts about the compilers and the capabilities of libzmq are in [PLATFORMS.md](PLATFORMS.md), the wire format is in
[PROTOCOL.md](PROTOCOL.md) and the rules of the code are in [STYLE.md](STYLE.md).

## Layout

| Directory | What it holds |
|---|---|
| `core/` | Standard library only: settings, wire facts, clocks, logging, endpoints, retry rules, rate limits, CRC32 |
| `message/` | MessagePack only: writer, reader, envelope, generic messages, journal, msgpack-rpc |
| `transport/` | ZeroMQ: context, socket, poller, reactor, thread pipe, worker base, monitor, proxy, capability report |
| `security/` | CURVE keys and key files, ZAP handler, access policy, libsodium boundary, tokens |
| `patterns/` | Request client, router server, worker pool, heartbeats, publisher and subscriber, last value cache, control server |
| `apps/` | `common` (command line, terminal, program runner, `netcom_cli`) and one directory for each case study |
| `tests/` | One `test_<Feature>.cpp` for each class, `test_Api<Area>.cpp` for the stable API, `TestSupport` and `MockClock` |
| `examples/` | One short program with a guide for each lecture that has a demo, listed in `examples/README.md` |
| `tools/` | Scripts of the gates and the runners, `analysis/` for the style and format checks |
| `docs/` | This document and its neighbours |
| `dep/` | Git submodules, never modified |

Every library directory has `include/` and `src/`. File names are the PascalCase names of their class, and a stem is
used once in the whole repository. The only build file of the library and its programs is `CMakeLists.txt` at the top,
the consumer projects under `examples/` bring their own.

## Modules and the include graph

An arrow means "may include". Nothing includes a module above it, and `tools/analysis/check_style.py` checks the
`#include` lines of the five modules and of `apps/` against this graph.

```
 apps/<study>  ->  apps/common  ->  patterns  ->  security  ->  transport  ->  message  ->  core
                                       |             |              |             |
                                       +-------------+--------------+-------------+------------>  core
```

| Module | CMake target | Alias | May include | Third-party headers |
|---|---|---|---|---|
| core | `netcom_core_lib` | `netcom::core` | the standard library | none |
| message | `netcom_message_lib` | `netcom::message` | core | msgpack-c |
| message (compression) | `netcom_compression_lib` | `netcom::compression` | core | zlib |
| transport | `netcom_transport_lib` | `netcom::transport` | core, message | libzmq, cppzmq |
| security | `netcom_security_lib` | `netcom::security` | core, transport | libzmq, cppzmq, libsodium |
| patterns | `netcom_patterns_lib` | `netcom::patterns` | core, message, transport, security | libzmq, cppzmq, msgpack-c |
| apps/common | `netcom_common_lib` | | every library module | libzmq, cppzmq, msgpack-c, libsodium |
| apps/`<study>` | `netcom_<study>_lib` | | every library module and apps/common | the same, the ledger adds SQLite |

The tests, the examples and the fuzz targets may include every module. A header never includes a header of a module
above its own, and a `.cpp` includes its own header first.

The classes of the transport module and their one-line jobs:

| Class | Job |
|---|---|
| `Context` | The one object that every thread gets by reference, applies the I/O thread count and the socket limit |
| `Socket` | One socket of one thread, the only place that catches `zmq::error_t`, every failure is a status |
| `SocketOptions` | Every stable option of a socket, applied in `Socket::open()` before the socket binds or connects |
| `Poller` | `zmq_poll` over the sockets of the calling thread, through the C API with an explicit check |
| `Reactor` | The loop of a socket owner: poll, hand over the messages, call `maintain()` with the time of the clock |
| `ThreadPipe` | An inproc `PAIR` between two threads that carries `STOP` and `STATUS` |
| `GenericWorker` | The base of a thread that owns sockets and runs a reactor over them |
| `Monitor` | `zmq_socket_monitor` of one socket into an inproc `PAIR` that the owner thread reads through its reactor |
| `Proxy` | `zmq_proxy_steerable` in its own worker with an optional capture and control socket |
| `Capability` | The version and the capabilities of the linked libzmq |

## Boundaries

Netcom has no exceptions of its own. A failure is a `bool`, an empty value or a status type whose zero value is
`UNKNOWN`. The constructor of `Context` does not catch the `zmq::error_t` of a libzmq context that cannot be created.
A throwing facility has exactly one boundary, a file that catches its exception and turns it into a status (rule R-258):

| Facility | Boundary | What it catches |
|---|---|---|
| cppzmq (`zmq::error_t`) | `transport/src/Socket.cpp` | every error of `open`, `bind`, `connect`, `send`, `receive` and the options |
| msgpack-c (`unpack_error`, `parse_error`, `insufficient_bytes`, the size overflow family) | `message/src/MessageReader.cpp` and `message/src/MessageStreamReader.cpp` | every error of unpacking and `std::bad_alloc` from unpacking, the readers check the type of an object before they read it and never call `as<T>()` |

Every other ZeroMQ call goes through the C API on the handle of the socket, with an explicit check of `-1`:
`zmq_poll` in `Poller`, `zmq_socket_monitor` in `Monitor`, `zmq_proxy_steerable` in `Proxy`, `zmq_ctx_set` in
`Context`, the key functions in `CurveKeys`, `zmq_has` and `zmq_version` in `Capability`. libsodium (`Crypto`) and
SQLite (`LedgerDatabase`) are called the same way. `try` and `catch` stand in the boundary files only, and
`check_style.py` holds the list. The examples that teach a throwing API are the listed exceptions of
`tools/analysis/style_exceptions.txt`.

## Thread rules

These rules hold for every class of the library (rule R-257):

1. **One socket, one thread.** A `Socket` remembers the thread that opened it. Every call from another thread that uses
   the ZeroMQ socket is refused with one warning, with `WRONG_THREAD` where the call returns a status, and `getHandle()`
   of such a thread is null. Any thread may open a closed socket, and the thread that opens it becomes its owner.
2. **Threads talk through inproc only.** `ThreadPipe` joins an owner thread and its worker, the worker pool of the
   patterns module joins its threads through an inproc `DEALER` and `ROUTER`. No socket travels through a queue,
   a lock or a lambda capture.
3. **The context is the only shared object.** `Context` is created once and handed to everything by reference. Every
   socket is closed before the context is destroyed, because its destructor waits for them.
4. **Sockets are created in `open()`,** never in an initializer list or a constructor, so a failure is a status and the
   thread that calls `open()` is the owner on purpose. A worker opens its sockets in its own thread.
5. **Events are read where the socket lives.** A `Monitor` starts in the thread that owns the monitored socket, and
   the reactor of that thread reads the events from its `PAIR` socket and hands them to a `MonitorHandler`. libzmq
   sends every event with a blocking send, so the reactor keeps reading, and the monitor is closed before the monitored
   socket.
6. **A lock guards pure state only.** No lock is held across a socket call, and a handler is always called in the
   thread that runs the reactor.
7. **A thread is joined before the objects that it uses are destroyed.** `GenericWorker::stop()` sends `STOP` through
   the thread pipe and joins, and a leaf class calls it in its own destructor.
8. **Linger is finite.** `SocketOptions::lingerTimeout` defaults to `Settings::SOCKET_LINGER_TIMEOUT_MSEC`, the value
   `-1` that libzmq reads as "wait for ever" is refused with `OPTION_FAILED`, and a test sets it to zero.
9. **Tests wait for conditions.** A test never sleeps for a guessed time. It waits with `TestSupport::waitFor` up to
   `Settings::TEST_WAIT_TIMEOUT_MSEC`, or it moves a `MockClock`. An inproc or ipc address that a test binds is a
   unique name, a TCP or WebSocket address has a wildcard port, and only tests of other transports bind fixed numbers.
   A test that needs a TCP port twice or before its bind takes the number from a wildcard bind and binds it again, and
   another process can take the port in between.

## Build values

The values above the `DO NOT EDIT BELOW` banner of `CMakeLists.txt` are the limits of every message and the switch of
the draft API. Both ends of a link must build with the same values, because they are the contract with the peer.

| Value | Default | Meaning |
|---|---|---|
| `MAXIMUM_MESSAGE_SIZE` | 65536 | Bytes of one frame, also the maximum message size of every socket |
| `MAXIMUM_FRAME_COUNT` | 8 | Frames of one multipart message |
| `MAXIMUM_ARRAY_SIZE` | 4096 | Elements of one MessagePack array |
| `MAXIMUM_MAP_SIZE` | 64 | Pairs of one MessagePack map |
| `MAXIMUM_STRING_SIZE` | 4096 | Bytes of one string |
| `MAXIMUM_BINARY_SIZE` | 61440 | Bytes of one binary, below the message size so the envelope has room |
| `MAXIMUM_EXTENSION_SIZE` | 16 | Bytes of one extension |
| `MAXIMUM_NESTING_DEPTH` | 8 | Levels of nested objects |
| `MAXIMUM_PENDING_REQUESTS` | 64 | Requests in flight of one client |
| `LET_USE_DRAFT_API` | OFF | Builds libzmq with its draft API, the environment value `NETCOM_TEST_DRAFT_API=ON` does it for one run |

`Settings` turns them into constants and `static_assert`s tie them together, for example the binary limit is below the
message size.

## Library use

A project of your own links `netcom::settings` and every module whose headers it includes. Linking is private
everywhere, so the target names every module that it includes. `netcom::settings` brings the thread library and the
wrapper targets `netcom::zeromq`, `netcom::messagepack` and `netcom::sodium` with the headers of the dependencies. The
three ways to get netcom are a submodule with `add_subdirectory`, `FetchContent` and an installed package with
`find_package(netcom CONFIG)`, each one has a consumer project in `examples/` that `tools/run_consumers.sh` builds. The
numbered steps are in README.md, section "As a dependency".

| Consumer project | Way of use | Targets it links |
|---|---|---|
| `examples/37_consume_with_add_subdirectory/` | `add_subdirectory` of a checkout with `EXCLUDE_FROM_ALL` | settings, core, message, transport, zeromq |
| `examples/38_consume_with_fetch_content/` | `FetchContent` at `v1.0.0`, the one `FetchContent` outside `dep/` | settings, core, message, transport, security, zeromq |
| `examples/39_consume_installed_package/` | `find_package(netcom 1.0 CONFIG REQUIRED)` of an installed prefix | settings, core, message, transport, zeromq |

A consumer builds with its own flags: no compile command of its own holds `-Werror` or a warning flag of netcom, and
its build prints no warning outside `dep/`. `tools/run_consumers.sh` checks both, and it sets
`FETCHCONTENT_SOURCE_DIR_NETCOM` to the checkout, so example 38 builds the tested sources and not a download.

## Platform parity

Linux and Windows use the same sources, and the CI builds and tests them on both. The facts behind the table and the
toolchains are in [PLATFORMS.md](PLATFORMS.md), which marks facts as measured or expected.

| Feature | Linux (GCC 7.5, GCC, Clang 18) | Windows (MinGW 7.3.0) |
|---|---|---|
| Library modules, `netcom_test`, examples, consumer projects | yes | yes |
| `inproc://` and `tcp://127.0.0.1:*` | yes | yes |
| `tcp://[::1]:*` | where the host has `::1` | where the host has `::1` |
| CURVE with libsodium 1.0.20 | yes | yes |
| `ipc://` | yes | exception: `zmq_has("ipc")` is 0, a program falls back to TCP or inproc |
| Stop by signal | `SIGINT` and `SIGTERM` | exception: `SIGINT` (Ctrl-C) only, or the control endpoint |
| TIPC | the build host decides, netcom uses none | 0, netcom uses none |
| Program linking | the system libraries | exception: `-static` (R-262), no MinGW on the `PATH` |
| Runners | `tools/run_examples.sh`, `tools/run_consumers.sh` | `tools/run_examples.ps1`, `tools/run_consumers.ps1` |
| Sanitizers, fuzzers, coverage, static analysis | yes | exception: Linux only, the code is the same on both platforms |

## Quality gates

| Gate | Command | What it proves |
|---|---|---|
| Unit and integration tests | `build/netcom_test` | The classes, on inproc and on `tcp://127.0.0.1:*` |
| Examples | `tools/run_examples.sh build` | Every example ends with exit code 0, answers `--help` with its usage and exit code 0 and an unknown option with its usage on the standard error and exit code 64 |
| netcom_cli | `tests/e2e/netcom_cli_test.sh build` | Real processes: help, misuse, capabilities, dump, keygen, ping, control, send and listen |
| Case studies | `tests/e2e/<study>_<name>_test.sh build` | Real processes of the four studies: every case and every invariant line of a script passes, and every `.sh` has a `.ps1` twin that prints the same lines |
| Hostile peers | `tests/e2e/hostile_peer_test.sh build` | Garbage, broken handshakes and malformed bodies on every server port of the studies: every server serves the next valid peer and counts what it refused |
| Chaos | `tests/e2e/<script>_test.sh build --relay wan` | The scripts `ledger_faults`, `ledger_day`, `jobq_once`, `fleet_fanout` and `arena_load` keep their invariants behind `tools/hostile_relay.py` |
| Load | `tools/run_load_test.sh <study> --size smoke` | The invariant lines of the load driver of a study hold; its numbers are printed, they never gate |
| Consumers | `tools/run_consumers.sh` | The three consumer projects build without warnings and run |
| Style | `python3 tools/analysis/check_style.py` | Comments, countable idioms, the include graph and the boundaries |
| Format | `tools/analysis/check_format.sh` | Every file equals the output of clang-format 18 |
| Sanitizers | `tools/run_sanitizer_test.sh` | AddressSanitizer and UndefinedBehaviorSanitizer find nothing |
| Thread sanitizer | `tools/run_thread_sanitizer_test.sh --repeat 10` | Ten runs in a row without a data race |
| Small limits | `tools/run_small_limit_test.sh` | The same suite with the small message limits |
| Draft API | `tools/run_draft_api_test.sh` | The same suite with the draft API of libzmq |
| Static analysis | `tools/run_static_analysis.sh` | clang-tidy and cppcheck |
| Coverage | `tools/run_coverage.sh` | Every module reaches its floor below |

## Coverage floors

`tools/run_coverage.sh` builds the project with Clang source-based coverage, runs the tests, every example and every
end to end script, and prints the line coverage of every library directory. The directory fails the gate when it is
below its floor in the table. A floor is only ever raised, by a commit with the subject
"OVERVIEW: Raise the coverage floor". The core and transport rows come together with the lecture on testing (L028).
Each later module gets its first row in the lecture of its first class, by the commit
"OVERVIEW: Add the coverage floor of `<module>`".

| Module | Floor | First row | What reaches it |
|---|---|---|---|
| core | 85 % | L028 | the `test_<Class>` file of each class and the tests of the modules above |
| message | 93 % | L038 | the `test_<Class>` file of each class, `test_MessageCompatibility` with its golden files and example 29 |
| transport | 90 % | L028 | the `test_<Class>` file of each class, `test_Delivery`, `test_FlowControl`, `test_SleepFree` and examples 18 and 19 |
| security | 89 % | L046 | the `test_<Class>` file of each class and examples 34 and 35 |
| patterns | 93 % | L043 | the `test_<Class>` file of each class, `test_PublishSubscribe` and examples 30 to 33 |

The floors are a little below the numbers that the script printed on the day of the row, so a small refactoring does not
fail the gate. A new class comes with its test by a rule of the project, a floor catches only a larger loss. The `apps/`
directories are printed too, but they have no floor: their programs are measured by the end to end scripts of their
studies, and the gate holds the library only. The lines of a platform that a job cannot run (a Windows-only branch
measured on Linux) are not a reason to lower a floor: such a branch does not exist in the library.

## Port table

Every number below is a default. The rules for the tests and the programs:

1. **No fixed TCP port in a test.** The tests bind the addresses of thread rule 9, and the scripts under
   `tests/e2e/` bind wildcard ports such as `tcp://127.0.0.1:*` and read the bound endpoint back. Where a script must
   know a port number before the bind, the system picks it for a bind that is closed again and the number is bound a
   second time, so another process can take the port in between. A case that needs an endpoint where nobody listens
   connects to `tcp://127.0.0.1:1` or to a port that was given back.
2. **The wildcard is always possible.** Every program of the table "Programs" that listens also accepts
   `tcp://127.0.0.1:*` for its endpoints and prints the endpoint that it bound in the line
   `Started <Class> on <endpoint>`, which the scripts parse.
3. **A default port is unique** in the tables below, so the demos of the lectures run side by side on one computer.
4. **An offset moves a whole program.** `--node N`, `--shard N` and `--backup` add the offset of the last column to
   every port of that program, and each study keeps the defaults in its `<Study>Settings` file.
5. **Every server and service has a control endpoint** (`STATUS`, `STATISTICS`, `STOP`). Scripts stop programs
   through it, because on Windows no other process can send `SIGTERM`. Clients, tools and the fleet dashboard have none,
   `netcom_arena_bots` takes one with `--control`.

### Examples

The examples run in one process and end by themselves. Most use `inproc` or a wildcard TCP port, so they have no
number to remember.

| Example | Endpoints |
|---|---|
| 01_hello_c_api | `tcp://127.0.0.1:*` |
| 02_hello_cppzmq | `tcp://127.0.0.1:*` |
| 03_context_lifecycle | `inproc`, and a connect to `tcp://127.0.0.1:1` where nobody listens |
| 04_messages_buffers | `inproc` |
| 05_transports | `inproc`, `ipc` where the platform has it, `tcp://127.0.0.1:*`, `tcp://localhost:*` and, with the option ipv6, `tcp://[::1]:*` |
| 06_multipart_envelopes | `inproc` |
| 07_req_rep | `inproc` |
| 08_dealer_router | `inproc` |
| 09_pub_sub | `inproc` |
| 10_xpub_sync_start | `inproc` |
| 11_pipeline | `tcp://127.0.0.1:*` |
| 12_pair_threads | `inproc` |
| 13_threaded_server | `tcp://127.0.0.1:*` front, `inproc` back |
| 14_stream_http | `tcp://127.0.0.1:*`, port 8080 in the mode `serve` for a web client such as curl |
| 15_backpressure | `inproc` |
| 16_heartbeats | `tcp://127.0.0.1:*`, the mode `server` takes `--port` |
| 17_poll_and_timers | `inproc` |
| 18_reactor | `inproc` |
| 19_monitor | `tcp://127.0.0.1:*`, and a connect to the endpoint of the command line, for example `tcp://127.0.0.1:1` |
| 20_msgpack_scalars | none |
| 21_msgpack_containers | none |
| 22_msgpack_pack | `inproc` |
| 23_msgpack_unpack | none |
| 24_msgpack_stream_visitor | none |
| 25_msgpack_define | none |
| 26_msgpack_std_adaptors | none |
| 27_msgpack_custom_adaptor | none |
| 28_msgpack_dynamic | none |
| 29_message_journal | none, a file |
| 30_request_client | `inproc` |
| 31_router_server | `inproc` |
| 32_pub_sub_proxy | `inproc` |
| 33_heartbeat_control | control endpoint `tcp://127.0.0.1:5590`, `--endpoint` changes it |
| 34_curve | `tcp://127.0.0.1:*` |
| 35_zap | `tcp://127.0.0.1:*`, the ZAP handler on `inproc://zeromq.zap.01` |
| 36_benchmarks | `inproc`, `ipc` where the platform has it, `tcp://127.0.0.1:*` |
| 42_draft_radio_dish | `udp://127.0.0.1:5596`, only in the draft API build, `--port` changes it |

### Programs

The rows of the study programs are the allocation of the plan. Each program confirms its row in the lecture that
adds it, and a changed number changes this table in the same commit.

All endpoints are on `127.0.0.1`. A client connects to the endpoint of its server and listens on nothing, so it has no
control endpoint. The column "Data" lists what the program binds, a program that only connects names the endpoint it
connects to in the column "Connects to".

| Program | Data | Control | Connects to | Offset |
|---|---|---|---|---|
| netcom_cli | none | none | the endpoint of its argument, the demos of the lectures use 5556 | none |
| netcom_ledger_server | 5570 `ROUTER`, 5572 audit `PUB` | 5600 | none | `--shard N` (0 or 1) adds N to every port, so shard 1 is 5571, 5573 and 5601 |
| netcom_ledger_clearing | 5575 `ROUTER` | 5605 | 5570 and 5571 | none |
| netcom_ledger_audit | none | 5606 | 5572 and 5573 | none |
| netcom_ledger_forwarder | none | 5654 | 5572 and 5573, Fluentd at 24224 | none |
| netcom_ledger_client | none | none | 5570, with `--shards` also 5571, cross-shard transfers 5575 | none |
| netcom_ledger_admin | none | none | the database file, no network | none |
| netcom_ledger_load | none | none | the servers that it starts on `tcp://127.0.0.1:*` | none |
| netcom_arena_lobby | 5580 `ROUTER` of players and room nodes, 5585 spectator `XPUB` | 5610 | the spectator `XPUB` of every room node | none |
| netcom_arena_room | 5581 `ROUTER`, 5586 spectator `XPUB`, 5592 snapshot `PUB` | 5611 | 5580 | `--node N` (1 to 4) adds N - 1 to every port, so node 2 is 5582, 5587, 5593 and 5612 |
| netcom_arena_player | none | none | 5580, or a room node with `--room` and its snapshot `PUB` | none |
| netcom_arena_bots | none | none, `--control` adds one | 5580, or a room node with `--room` and its snapshot `PUB` | none |
| netcom_arena_replay | none | none | a replay file, or 5585 or 5586 with `--watch` | none |
| netcom_jobq_broker | 5520 clients `ROUTER`, 5521 workers `ROUTER`, 5522 statistics `PUB`, 5523 peer state `PUB` of a pair, the capture `PUB` at the endpoint that `--tap` names (5524 in the examples) | 5620 | 5533 or 5523, the peer state of the other broker of a pair | `--backup` adds 10 to every default port (5530, 5531, 5532, 5533, 5630), a port that is given stays as it is |
| netcom_jobq_worker | none | 5621 | 5521 and 5531 | none, a second worker on the same computer takes `--control tcp://127.0.0.1:*` |
| netcom_jobq_client | none | none | 5520 and 5530 | none |
| netcom_jobq_monitor | none | none | 5522, or with `--tap` the capture endpoint that `--tap` of the broker names | none |
| netcom_fleet_devices | 5560 live `PUB`, 5641 command `ROUTER` | 5640 | 5561, 5563, 5559, 5566 and 5562 | none, a second process takes `--first-site`, `--bind ""`, `--command ""` and `--control ""` |
| netcom_fleet_proxy | 5561 ingest `XSUB`, 5562 public `XPUB`, 5567 alerter `XPUB`, 5563 durable `PULL`, 5568 durable `PUSH`, 5557 capture, 5900 legacy gateway with `--legacy` | 5591 | the ingest `XSUB` of a central proxy with `--upstream` | `--node N` (1 to 3) adds 100 x N to every port, so node 1 is 5661, 5662, 5667, 5663, 5668, 5657, 6000 and 5691 |
| netcom_fleet_cache | 5564 last values `XPUB` (lvc), 5565 snapshot `ROUTER`, 5569 updates `XPUB` and 5559 presence `PULL` (registry) | 5642 | 5562 (lvc), 5565 and 5569 (mirror) | none, the mirror takes `--control ""` beside the registry |
| netcom_fleet_recorder | none | 5643 | 5568 | none |
| netcom_fleet_dashboard | none | none | 5564, 5565 and 5569 | none |
| netcom_fleet_alerter | none | 5644 | 5567 | none |
| netcom_fleet_admin | 5566 rollout `ROUTER` | 5645 | 5561 for the manifests | none |
| netcom_fleet_load | none | none | its own devices, proxy and consumers in one process on `tcp://127.0.0.1:*` | none |
| netcom_fleet_cdevice | none | none | 5561 | none, a second C device takes another `--name` |

Every default port above lies in one of these ranges, so a new program picks a free number inside its range:

| Range | Use |
|---|---|
| 5520 to 5539 | jobq data |
| 5556 and 5557 | demos of `netcom_cli` and of the proxy capture |
| 5559 to 5569 | fleetscope data |
| 5570 to 5579 | ledger data |
| 5580 to 5589 | arena data |
| 5590 and 5591 | control endpoints of example 33 and of the fleetscope proxy |
| 5592 to 5596 | arena snapshot `PUB` of room nodes 1 to 4 and the UDP `DISH` of example 42 |
| 5600 to 5649 | control endpoints of the other programs and the command channel of the fleetscope devices |
| 5654 | control endpoint of the ledger audit forwarder |
| 5657 to 5891, 6000, 6100 and 6200 | fleetscope proxy nodes 1 to 3 (offsets of 100) |
| 5900 | legacy gateway of the fleetscope proxy |
| 8080 | web client demo of example 14 |
| 24224 | Fluentd and Fluent Bit, the default port of their Forward input |
