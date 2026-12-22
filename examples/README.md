# netcom examples

Small Standalone Programs with Step-by-Step Guides

Every example is one short program in the `examples/` directory with a guide of the same name next to it. The
guide says which lecture to watch first, builds and runs the program, walks through the source step by step,
explains the output and ends with changes to try. Examples 01 to 19 use ZeroMQ through the libzmq C API,
cppzmq and the transport library of netcom, examples 20 to 28 use msgpack-c, and examples 29 to 36, 40 and 41
use the message, transport, security and patterns libraries of netcom. Every example runs in one process on the
loopback interface or on inproc, builds and runs on Linux and on Windows, and ends by itself. Examples 37 to 39
are consumer projects of their own, listed in the section "Consumer projects".
Example 42 belongs to the arena case study and to the optional lecture L107: it sends room snapshots over `udp://` from
a `RADIO` to a `DISH`, uses the draft API of libzmq, and is therefore built and run only in the draft API build
(`tools/run_draft_api_test.sh`); every other build and the examples runner skip it with a line.
Example 43 belongs to the multicast lecture L111 and runs in the draft API build like example 42; its modes `lab` and
`loop-off` run inside the multicast lab of `tools/multicast_lab.sh` (Linux only).
Example 44 belongs to the DGRAM lecture L112 and runs in the draft API build too; `tools/udp_sender.py` plays its
external GPS receiver.
Examples 45 and 46 belong to the reliable multicast lectures L114 and L116 and are built only in the PGM and the NORM
test builds (`tools/run_pgm_test.sh`, `tools/run_norm_test.sh`).
Example 47 belongs to the WebSocket lecture L118 and is built only in the WebSocket and the TLS test builds
(`tools/run_websocket_test.sh`); `tools/zws_client.py` plays its client from outside libzmq.
Example 48 belongs to the wss lecture L120 and is built only in the TLS test build (`tools/run_websocket_test.sh
--tls`), which writes its certificates with `tools/make_test_certs.sh` into the build directory.
Example 49 belongs to the lecture L121 on the transports for clusters and virtual machines and is built only in the
VMCI test build (`tools/run_vmci_test.sh`); its tipc steps print a skip line on a host without the tipc module.
Example 53 belongs to the presence lecture L125 and runs in the draft API build like example 42. Example 54 belongs to the draft poller lecture L127 and runs there too.

An example exits with 0 when its result is as expected, with 1 when it is not, and with 64 for a wrong command
line. The examples runner `tools/run_examples.sh` (`tools/run_examples.ps1` on Windows) runs every built example
with the arguments of the column "Runner arguments", where SECONDS stands for its run time.

Every example, the consumer projects 37 to 39 included, answers `--help` with its usage on the standard output and the
exit code 0. The usage starts with the line `usage: netcom_example_NN_name [options]` and has one line for each option;
a consumer project names its own program, such as `usage: consume_with_add_subdirectory [options]`. A wrong command
line, an unknown option or argument, prints its reason and the same usage on the standard error and ends with the exit
code 64. The runners check both answers of every example.

## Examples

| Example | Watch first | Runner arguments | Title | What it shows | Guide and source |
|---|---|---|---|---|---|
| 01_hello_c_api | L010 |  | Hello C API | A REQ and a REP in one process through the libzmq C API, every return value checked | [guide](01_hello_c_api.md), [source](01_hello_c_api.cpp) |
| 02_hello_cppzmq | L010 |  | Hello cppzmq | The same round trip through cppzmq, with the exception that a failed call throws | [guide](02_hello_cppzmq.md), [source](02_hello_cppzmq.cpp) |
| 03_context_lifecycle | L011 |  | Context Lifecycle | Bind, connect, close and terminate in the right order, linger and the ETERM of a blocked call | [guide](03_context_lifecycle.md), [source](03_context_lifecycle.cpp) |
| 04_messages_buffers | L012 |  | Messages and Buffers | message_t, send and receive results, zero-copy with a free function and the netcom Socket boundary | [guide](04_messages_buffers.md), [source](04_messages_buffers.cpp) |
| 05_transports | L013 |  | Transports | inproc, ipc where the platform has it and tcp with a wildcard port that the system picks | [guide](05_transports.md), [source](05_transports.cpp) |
| 06_multipart_envelopes | L014 |  | Multipart Envelopes | Frames of one message, routing id frames and the empty delimiter of a REQ envelope | [guide](06_multipart_envelopes.md), [source](06_multipart_envelopes.cpp) |
| 07_req_rep | L015 |  | REQ and REP | The lock-step state machine, the EFSM of a second send and the timeout recovery | [guide](07_req_rep.md), [source](07_req_rep.cpp) |
| 08_dealer_router | L016 |  | DEALER and ROUTER | Requests in flight, routing by identity and the EHOSTUNREACH of router mandatory | [guide](08_dealer_router.md), [source](08_dealer_router.cpp) |
| 09_pub_sub | L017 |  | Publish and Subscribe | Topics as byte prefixes, the empty subscription and the messages a late joiner misses | [guide](09_pub_sub.md), [source](09_pub_sub.cpp) |
| 10_xpub_sync_start | L017 |  | XPUB Synchronized Start | A default XPUB that reports a shared prefix once, and a publisher that waits with `xpub_verboser` for the subscription of every subscriber before it sends | [guide](10_xpub_sync_start.md), [source](10_xpub_sync_start.cpp) |
| 11_pipeline | L018 |  | Pipeline | A ventilator, workers and a sink on PUSH and PULL with a kill signal at the end | [guide](11_pipeline.md), [source](11_pipeline.cpp) |
| 12_pair_threads | L018 |  | PAIR Threads | A relay race of three threads over inproc PAIR sockets, and the netcom ThreadPipe with STOP and STATUS | [guide](12_pair_threads.md), [source](12_pair_threads.cpp) |
| 13_threaded_server | L018 |  | Threaded Server | A ROUTER front, an inproc DEALER back and worker threads with a socket each | [guide](13_threaded_server.md), [source](13_threaded_server.cpp) |
| 14_stream_http | L019 |  | STREAM HTTP | A STREAM socket that answers a raw TCP client with an HTTP reply | [guide](14_stream_http.md), [source](14_stream_http.cpp) |
| 15_backpressure | L023 |  | Backpressure | High-water marks, a non-blocking send that returns WOULD_BLOCK and the conflate option | [guide](15_backpressure.md), [source](15_backpressure.cpp) |
| 16_heartbeats | L024 |  | Heartbeats | ZMTP heartbeats, the handshake timeout and a dead peer found without application traffic | [guide](16_heartbeats.md), [source](16_heartbeats.cpp) |
| 17_poll_and_timers | L025 |  | Poll and Timers | zmq_poll over two sockets, zmq::timers and a clean stop on Ctrl-C | [guide](17_poll_and_timers.md), [source](17_poll_and_timers.cpp) |
| 18_reactor | L026 | `--seconds SECONDS` | Reactor | The netcom Reactor and two GenericWorker threads, each with its own sockets and its own Reactor, and a timer on the Clock | [guide](18_reactor.md), [source](18_reactor.cpp) |
| 19_monitor | L027 |  | Monitor | The monitor events of a server and a client that meet and part; with an ENDPOINT where nothing listens, reconnect intervals that double up to a maximum | [guide](19_monitor.md), [source](19_monitor.cpp) |
| 20_msgpack_scalars | L030 |  | MessagePack Scalars | The bytes of nil, booleans, integers and floats in hex, one line each | [guide](20_msgpack_scalars.md), [source](20_msgpack_scalars.cpp) |
| 21_msgpack_containers | L031 |  | MessagePack Containers | Strings, binaries, extensions, timestamps, arrays and maps byte by byte | [guide](21_msgpack_containers.md), [source](21_msgpack_containers.cpp) |
| 22_msgpack_pack | L033 |  | MessagePack Pack | Every pack call of the packer, the buffer family and a vrefbuffer sent as a multipart message | [guide](22_msgpack_pack.md), [source](22_msgpack_pack.cpp) |
| 23_msgpack_unpack | L034 |  | MessagePack Unpack | object_handle, object and zone, the lifetimes, the exceptions and the unpack limits | [guide](23_msgpack_unpack.md), [source](23_msgpack_unpack.cpp) |
| 24_msgpack_stream_visitor | L035 |  | MessagePack Stream and Visitor | The streaming unpacker fed in chunks and a parse visitor that stops early | [guide](24_msgpack_stream_visitor.md), [source](24_msgpack_stream_visitor.cpp) |
| 25_msgpack_define | L036 |  | MessagePack Define | MSGPACK_DEFINE as an array and as a map, each round trip checked by the program | [guide](25_msgpack_define.md), [source](25_msgpack_define.cpp) |
| 26_msgpack_std_adaptors | L036 |  | MessagePack Standard Adaptors | The adaptors of the standard containers, std::optional and std::variant, checked round trips | [guide](26_msgpack_std_adaptors.md), [source](26_msgpack_std_adaptors.cpp) |
| 27_msgpack_custom_adaptor | L037 |  | MessagePack Custom Adaptor | Adaptors for a strong id, money as extension 1 and an enum, checked round trips | [guide](27_msgpack_custom_adaptor.md), [source](27_msgpack_custom_adaptor.cpp) |
| 28_msgpack_dynamic | L037 |  | MessagePack Dynamic | Dynamic objects of unknown layout walked by their type, checked round trips | [guide](28_msgpack_dynamic.md), [source](28_msgpack_dynamic.cpp) |
| 29_message_journal | L042 |  | Message Journal | Records appended with their CRC32, a torn tail and the stream reader that skips it | [guide](29_message_journal.md), [source](29_message_journal.cpp) |
| 30_request_client | L043 |  | Request Client | Timeouts, retries with the delays of a fixed seed, failover and the retry report | [guide](30_request_client.md), [source](30_request_client.cpp) |
| 31_router_server | L044 |  | Router Server | A RouterServer with peer limits and a WorkerPool that balances requests over threads | [guide](31_router_server.md), [source](31_router_server.cpp) |
| 32_pub_sub_proxy | L045 |  | Publish-Subscribe Proxy | Publisher and Subscriber through a steerable Proxy, sequence gaps and the proxy counters | [guide](32_pub_sub_proxy.md), [source](32_pub_sub_proxy.cpp) |
| 33_heartbeat_control | L046 | `--seconds SECONDS` | Heartbeat and Control | A HeartbeatTracker that expires a silent peer and a ControlServer stopped by a ControlClient | [guide](33_heartbeat_control.md), [source](33_heartbeat_control.cpp) |
| 34_curve | L053 |  | CURVE | Key pairs, Z85 text, key files and a client that pins the public key of its server | [guide](34_curve.md), [source](34_curve.cpp) |
| 35_zap | L054 |  | ZAP | A ZapHandler with an AccessPolicy that allows one key, denies another and names the peer | [guide](35_zap.md), [source](35_zap.cpp) |
| 36_benchmarks | L055 |  | Benchmarks | Latency, throughput and codec cost with small default sizes, allocations counted | [guide](36_benchmarks.md), [source](36_benchmarks.cpp) |
| 40_job_pipeline | L072 |  | Job Pipeline | A PUSH and PULL job farm with a streamer and a kill signal, the makespan of round robin with skewed jobs and a slow worker | [guide](40_job_pipeline.md), [source](40_job_pipeline.cpp) |
| 41_zero_copy_decode | L079 |  | Zero-Copy Decode | Chunks of a large result under a credit window, bodies sent without a copy and decoded by reference from their message | [guide](41_zero_copy_decode.md), [source](41_zero_copy_decode.cpp) |
| 42_draft_radio_dish | L107 |  | Draft RADIO and DISH | Room snapshots over udp:// in RADIO and DISH groups, a datagram over the cap refused; built only with the draft API | [guide](42_draft_radio_dish.md), [source](42_draft_radio_dish.cpp) |
| 43_multicast_radio_dish | L111 |  | Multicast RADIO and DISH | Game snapshots from one RADIO to two DISHes of a multicast group, the silent loss without a route, the loop option, netem loss and the first datagram after a bind; built only with the draft API | [guide](43_multicast_radio_dish.md), [source](43_multicast_radio_dish.cpp) |
| 44_dgram_gateway | L112 |  | DGRAM gateway | NMEA sentences of a GPS receiver as plain UDP datagrams bridged into envelopes on a PUB, the reply through the address frame, EINVAL without it, the cap of a datagram body and the first datagram after a bind; built only with the draft API | [guide](44_dgram_gateway.md), [source](44_dgram_gateway.cpp) |
| 45_pgm_feed | L114 |  | PGM feed | Market data quotes from a PUB to a SUB over epgm, the refused interface name, raw pgm that aborts without CAP_NET_RAW, the loop that pgm turns off and the NAK repair under netem; built only in the PGM test build | [guide](45_pgm_feed.md), [source](45_pgm_feed.cpp) |
| 46_norm_feed | L116 |  | NORM feed | Ship telemetry samples from a PUB to a SUB over norm with a node id, the congestion control mode and parity through the C API, the loop that NORM keeps on, the unicast and the routeless aborts and the counts under netem; built only in the NORM test build | [guide](46_norm_feed.md), [source](46_norm_feed.cpp) |
| 47_websocket | L118 |  | WebSocket | Requests, replies and a topic filter over ws:// with a path, the path that the server does not read, the / of a bind without a path and the monitor of a plain GET; built only in the WebSocket and TLS test builds | [guide](47_websocket.md), [source](47_websocket.cpp) |
| 48_secure_websocket | L120 |  | Secure WebSocket | Requests over wss:// with the WSS draft options, a client of another authority, a wrong host name, no host name and the trust of the system, the write-only options; built only in the TLS test build | [guide](48_secure_websocket.md), [source](48_secure_websocket.cpp) |
| 49_vm_transports | L121 |  | VM Transports | Requests over vmci:// to the context id of the local host with the four VMCI options, and over tipc:// to a service name, the default domain that finds nothing and the skip line without the module; built only in the VMCI test build | [guide](49_vm_transports.md), [source](49_vm_transports.cpp) |
| 50_multi_homed | L122 |  | Multi-Homed Host | A data and a management network on one port, a client that connects from a source address, a client pinned to a device and one pinned to a missing device, a PUSH that marks its packets with ZMQ_TOS and the priority that netcom guards | [guide](50_multi_homed.md), [source](50_multi_homed.cpp) |
| 51_inherited_sockets | L123 |  | Inherited Sockets | A listening socket adopted with ZMQ_USE_FD from the example or from tools/inherit_socket.py, an abstract ipc name and the Peer-Address of a local peer, the credential and address filters, and a REQ through tools/socks5_server.py with and without the login of RFC 1929 | [guide](51_inherited_sockets.md), [source](51_inherited_sockets.cpp) |
| 52_io_tuning | L124 |  | I/O Tuning | The CPU set, the names and the priority of the I/O threads, ZMQ_AFFINITY with two I/O threads, the numbers of the draft options in a stable build, and in a draft build the batches, the busy poll that the kernel refuses, zero-copy receive and a text prefix of the thread names; the priority mode aborts without CAP_SYS_NICE | [guide](52_io_tuning.md), [source](52_io_tuning.cpp) |
| 53_draft_presence | L125 | `--window 5000` | Draft Presence | A lobby ROUTER that reads the connect and the disconnect of three players through ZMQ_ROUTER_NOTIFY, the properties of a message, the hello, hiccup and disconnect messages of a connection that breaks and comes back, and the reconnect stop of a refused connect; built only with the draft API | [guide](53_draft_presence.md), [source](53_draft_presence.cpp) |
| 54_draft_poller | L127 |  | Draft Poller | The draft poller of the C API with a SERVER and a listening TCP socket as a raw descriptor, the descriptor of a poller in an outer loop with the drain after every wake-up, zmq_ppoll with a pending signal (ENOTSUP on Windows) and zmq_msg_init_buffer; built only with the draft API | [guide](54_draft_poller.md), [source](54_draft_poller.cpp) |
| 55_legacy_api | L131 |  | Legacy API | Every deprecated call of the libzmq C API run once beside its port: zmq_init, zmq_term and zmq_ctx_destroy, zmq_device with ZMQ_QUEUE, ZMQ_FORWARDER and ZMQ_STREAMER, zmq_sendmsg, zmq_recvmsg, zmq_sendiov and zmq_recviov, ZMQ_SRCFD | [guide](55_legacy_api.md), [source](55_legacy_api.cpp) |
| 56_msgpack_versions | L132 |  | MessagePack Versions | The API versions v1, v2 and v3 of msgpack-c: the offset after an incomplete array, parse answering a bool, whole doubles as float 64 and the integer of an older peer, a page of old tutorial code beside its port | [guide](56_msgpack_versions.md), [source](56_msgpack_versions.cpp) |
| 57_msgpack_adaptor_catalogue | L133 |  | MessagePack Adaptor Catalogue | One line with its bytes for every adaptor that example 26 did not run: C arrays, the char pointer, the std::array of the byte types, one std::byte, vectors of int8_t and bool, the helper types of msgpack::type, MSGPACK_BASE_ARRAY, std::wstring with the width of wchar_t, timespec, the nil alternative of a variant and range-for over an object | [guide](57_msgpack_adaptor_catalogue.md), [source](57_msgpack_adaptor_catalogue.cpp) |
| 58_msgpack_strict | L134 |  | MessagePack Strict | The relaxed conversions of msgpack-c: a short array into a tuple, a long array losing its tail, a stale tail in a std::array of char and an empty array into a C array; an own adaptor that marks a wrong size, and a ledger amount of an older client through a tuple and through MessageReader | [guide](58_msgpack_strict.md), [source](58_msgpack_strict.cpp) |
| 59_msgpack_tuning | L135 |  | MessagePack Tuning | The calls of malloc and realloc per message for fresh zones of four chunk sizes, a cleared zone, sbuffers of two initial sizes and one unpacker, counted through the --wrap option of the GNU linker on Linux; --csv for a chart | [guide](59_msgpack_tuning.md), [source](59_msgpack_tuning.cpp) |
| 60_msgpack_stream_parser | L136 |  | MessagePack Stream Parser | A recording converted to JSON lines by msgpack::parser with an own visitor in constant memory, compared with the unpacker and its object trees by the bytes that malloc holds (Linux); a file argument converts that file, --csv for a chart | [guide](60_msgpack_stream_parser.md), [source](60_msgpack_stream_parser.cpp) |
| 61_msgpack_zbuffer | L137 |  | MessagePack Zbuffer | One sample, a batch of 100 and a journal of 1000 strings compressed by msgpack::zbuffer, inflated by Compression, the gzip form and an inflate bomb refused at its cap; --csv for a chart | [guide](61_msgpack_zbuffer.md), [source](61_msgpack_zbuffer.cpp) |
| 62_msgpack_rpc | L140 |  | MessagePack RPC | Three msgpack-rpc calls to an own server, answered out of order over DEALER and ROUTER and matched by message id, then over STREAM with the messages found in the byte stream by RpcStreamReader; --nvim ADDRESS:PORT calls a real Neovim | [guide](62_msgpack_rpc.md), [source](62_msgpack_rpc.cpp) |

## Building the examples
1. Open a terminal, on Windows PowerShell 7 with MinGW and Ninja on the path as README.md shows in the section "Building the project".
2. Install the build tools once, as README.md shows in the section "Building the project" for Linux and Windows.
3. Go to the source directory, the directory that holds `CMakeLists.txt`.
4. Populate dependencies once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`, on Windows add `-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`
6. Build every program: `cmake --build build`
7. The program of example NN is `build/netcom_example_NN_name`, for example `build/netcom_example_01_hello_c_api`, with `.exe` on Windows.
8. Build one example only with its target: `cmake --build build --target netcom_example_01_hello_c_api`

## Run one example
1. Go to the source directory.
2. Run the program of the example: `build/netcom_example_01_hello_c_api`
3. Print its exit code: `echo $?`, in PowerShell `$LASTEXITCODE`
4. Compare the output with the guide of the example, `examples/01_hello_c_api.md`.
5. The log lines of the sockets go to standard error, add `2>/dev/null` to see the result lines only.

## Run all examples
1. Go to the source directory.
2. Run every example of the build directory: `tools/run_examples.sh build`
3. The script builds nothing, it runs each program with the arguments of the column "Runner arguments" and prints `passed` or `failed` with its name.
4. Besides its normal run, the runner starts every example with `--help` and with an unknown option and checks the exit codes 0 and 64 and the streams of the usage.
5. `RUN_SECONDS` sets the run time of the examples that take `--seconds` (default 2), `TIMEOUT_SECONDS` stops an example that runs too long (default 60).
6. The exit code is 0 when every example exited with 0 and answered both usage checks, otherwise 1.
7. On Windows run the PowerShell twin instead: `tools/run_examples.ps1 build`

## Consumer projects

A consumer project is a project of its own that uses netcom as a library, the way your project would. Each one is a
directory with its own `CMakeLists.txt` and `main.cpp` and is built on its own, not by the main build. In the
repository it takes the checkout around it; its guide shows the layout of a project of your own.

| No. | Watch first | Title | What it shows | Guide and project |
|---|---|---|---|---|
| 37 | L057 | Consume with add_subdirectory | Adds a checkout with `add_subdirectory` and `EXCLUDE_FROM_ALL`, links `netcom::settings`, core, message, transport and `netcom::zeromq` privately, includes by relative path and sends a heartbeat envelope over inproc | [guide](37_consume_with_add_subdirectory.md), [project](37_consume_with_add_subdirectory/CMakeLists.txt) |
| 38 | L057 | Consume with FetchContent | Fetches netcom at `v1.0.0` with four of its submodules, links the five targets of example 37 and `netcom::security` privately, includes `"core/include/..."` and sends a heartbeat envelope over CURVE with a pinned server key | [guide](38_consume_with_fetch_content.md), [project](38_consume_with_fetch_content/CMakeLists.txt) |
| 39 | L057 | Consume an installed package | Finds an installed netcom with `find_package(netcom 1.0 CONFIG REQUIRED)` in a C++ only project, prints the capabilities of libzmq and sends a heartbeat envelope over TCP | [guide](39_consume_installed_package.md), [project](39_consume_installed_package/CMakeLists.txt) |

## Building a consumer project
1. Open a terminal, on Windows PowerShell 7 with MinGW and Ninja on the path as README.md shows in the section "Building the project".
2. Install the build tools once, as README.md shows in the section "Building the project".
3. Configure example 37 from its directory: `cd examples/37_consume_with_add_subdirectory` and `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
4. Configure example 38 from its directory with this checkout of netcom: `cd examples/38_consume_with_fetch_content` and `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DFETCHCONTENT_SOURCE_DIR_NETCOM=../..`
5. Configure example 39 from the source directory against an installed netcom: `cmake --install build --prefix build/prefix` and `cmake -S examples/39_consume_installed_package -B build/c3 -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=$PWD/build/prefix`
6. On Windows add `-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++` to each configure line.
7. Build the program: `cmake --build build`, for example 39 `cmake --build build/c3`
8. The program is `build/consume_with_add_subdirectory`, `build/consume_with_fetch_content` or `build/c3/consume_installed_package`, with `.exe` on Windows.
9. Build and run the three projects and two generated probes against this checkout in one go from the source directory: `tools/run_consumers.sh`, on Windows `tools/run_consumers.ps1`
10. The script builds them with the flags of a consumer, checks that no compile command of a consumer holds `-Werror` or `-Wold-style-cast` and that no build printed a warning outside `dep/`, and runs every program.
