# 37 Consume with add_subdirectory

This example is a CMake project of its own that uses netcom as a library. It adds a checkout of netcom with `add_subdirectory`, links the core, message and transport libraries and sends one heartbeat in an envelope from one PAIR socket to another over inproc. In the repository the checkout is the netcom directory two levels up; in a project of your own it is the git submodule `dep/netcom`.

## What you will learn

- How a project adds netcom with `add_subdirectory` and which targets it links.
- What netcom builds as a subproject: no tests, no programs and none of its own warning flags.
- Why every netcom library that a source includes is linked `PRIVATE` by its own name, and what `netcom::settings` brings along.
- How the headers are included by a path relative to the source, as in netcom itself.

## Before you start

1. Watch lecture L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0" (section S014) and run example 12 first, the PAIR sockets inside the main project.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build git`. On Windows install CMake, MinGW 7.3.0 and Ninja as README.md shows in the section "Building the project", steps 1 to 5, and put MinGW and Ninja on the path of the prompt as in its step 6.
3. If you cloned the repository just now, fetch its submodules once in the source directory of netcom: `git submodule update --init --recursive`
4. Open a terminal and go to the directory of this project: `cd examples/37_consume_with_add_subdirectory` in the source directory of netcom. On Windows open PowerShell 7.
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`, on Windows add `-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`
6. Build the program: `cmake --build build`
7. The program of this example is `build/consume_with_add_subdirectory`, `build/consume_with_add_subdirectory.exe` on Windows.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Lay out a project of your own

In a project of your own, netcom is a git submodule in `dep/`, the way netcom keeps its own dependencies:

```
my_project/
    CMakeLists.txt
    main.cpp
    dep/
        netcom/        the git submodule
```

1. Add the submodule: `git submodule add https://github.com/mustafa-gokce/netcom.git dep/netcom`
2. Pin it to the release tag: `git -C dep/netcom checkout v1.0.0`, then commit `dep/netcom` together with `.gitmodules`.
3. Fetch the submodules of netcom: `git submodule update --init --recursive`. libzmq, cppzmq, msgpack-c and libsodium are needed; Catch2 and SQLite are for the tests and the case studies of netcom only, which a subproject does not build.

Copy `CMakeLists.txt` and `main.cpp` of this directory into `my_project/` and change two things: the netcom directory of Step 2 and the include paths of Step 3.

## Step 2: Read the project file

Open `examples/37_consume_with_add_subdirectory/CMakeLists.txt`.

- `set(NETCOM_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../..)` stands above the banner, because it is the value you change: `${CMAKE_CURRENT_SOURCE_DIR}/dep/netcom` in your own project.
- `project(${PROJECT_NAME} LANGUAGES C CXX)` names C as well, because libsodium inside netcom is written in C. netcom enables C itself, but a project that builds C sources names the language at its top.
- `# use C++ 2017` sets the language level of this project. `CMAKE_CXX_STANDARD` is a variable of a directory, so netcom's own C++17 does not reach your targets. The netcom headers need C++17, so `netcom::settings` requires `cxx_std_17` of every target that links it, and a project without its own C++17 still builds them; `tools/run_consumers.sh` proves it with a generated probe.
- `# add netcom without its tests and binaries` adds the checkout. The second argument names the build directory of netcom; it is needed because `../..` lies outside this project, and it does no harm for `dep/netcom`. `EXCLUDE_FROM_ALL` builds only the libraries that a target of this project links.
- `target_link_libraries` links five targets by their namespaced names, one per line, all `PRIVATE`. `netcom::settings` carries the message limits, such as `MAXIMUM_MESSAGE_SIZE=65536`, that every netcom header reads, the include directory of Step 3, the wrapper targets of the dependencies and the thread library. `netcom::core`, `netcom::message` and `netcom::transport` are the three libraries this program uses. `netcom::zeromq` is the wrapper target of libzmq and cppzmq: `netcom::settings` brings it already, and the project names it as well because `main.cpp` includes `<zmq.hpp>` itself.

netcom links nothing `PUBLIC`, so a project lists every netcom library whose headers it includes. The headers of the dependencies come with `netcom::settings`. The other libraries are `netcom::security` and `netcom::patterns`, the other wrapper targets `netcom::messagepack` for `<msgpack.hpp>` and `netcom::sodium` for `<sodium.h>`.

## Step 3: Read the includes

Open `examples/37_consume_with_add_subdirectory/main.cpp`. The netcom headers are included by a path relative to this file, `"../../transport/include/Socket.h"`, the way netcom includes its own headers. In `my_project/main.cpp` the same header is `"dep/netcom/transport/include/Socket.h"`. `<zmq.hpp>` comes through the wrapper target `netcom::zeromq` as a system include, so the strict warnings of your project do not report the code of cppzmq.

## Step 4: Read the program

- `// the context is declared first, so it is destroyed after both sockets` creates the `Context` and a `HostClock`. A socket must be closed before its context ends, and C++ destroys the locals in reverse order.
- `// bind one PAIR socket and connect the other, both belong to this thread` opens two PAIR sockets on `inproc://consumer`, the name that `Endpoint::getInprocEndpoint()` makes. The bound socket binds before the other connects, the plain order; example 05 shows that connect before bind works too.
- `sendHeartbeat()` builds a `HeartbeatMessage` with the name `consumer` and the counter 1, puts it into an `Envelope` with the message type `HEARTBEAT`, the request id and the wall time of the clock, and sends the envelope as one frame without waiting. A heartbeat or an envelope that does not fit its limits is not valid and is never sent.
- `receiveEnvelope()` waits with a `Poller` for at most `Settings::REQUEST_TIMEOUT_MSEC` (2500 ms), receives without waiting, takes exactly one frame and reads it as an `Envelope`. The program never blocks forever: no message is a timeout, not a hang.
- `// envelope must carry the heartbeat with its request id` checks the message type, the request id and the heartbeat in the body, and ends with exit code 1 when one of them is wrong.

## Step 5: Run it

Run `build/consume_with_add_subdirectory`. You get:

```
[     0.000] Starting the socket bound pair on inproc://consumer
[     0.000] Started the socket bound pair on inproc://consumer
[     0.000] Starting the socket connected pair on inproc://consumer
[     0.000] Started the socket connected pair on inproc://consumer
Consumer sends a heartbeat in an envelope over inproc://consumer
Received HEARTBEAT request 1 in 26 bytes: heartbeat 1 of consumer
[     0.000] Closing the socket connected pair on inproc://consumer
[     0.000] Closed the socket connected pair on inproc://consumer
[     0.000] Closing the socket bound pair on inproc://consumer
[     0.000] Closed the socket bound pair on inproc://consumer
```

Then run `echo $?` to see the exit code, in PowerShell `$LASTEXITCODE`. It prints `0`.

## Step 6: Understand the output

- The lines with a time in brackets are the log lines of `Socket` on standard error: every socket says when it starts and when it closes, and the connected pair closes first because it was declared last.
- `Received HEARTBEAT request 1`: the envelope arrived with the message type and the request id of the sender.
- `in 26 bytes`: the whole envelope on the wire, the MessagePack array of version, message type, request id, sent time and the body with the heartbeat.
- `heartbeat 1 of consumer`: the body was read again as a `HeartbeatMessage` with its counter and its name.

The configure step of Before you start also printed netcom's status block:

```
-- >>> PROJECT_NAME        : netcom (sub)
-- >>> APP_VERSION_STRING  : 1.0.0
-- >>> LIBZMQ_VERSION      : 4.3.5
-- >>> LIBZMQ_CURVE        : 1
```

`(sub)` says that netcom found another project around it: `NETCOM_IS_MAIN_PROJECT` is off, and with it the default of `NETCOM_BUILD_TESTS` and `NETCOM_BUILD_BINARIES`. As a subproject netcom adds none of its warning flags and no `-Werror`: its libraries build with the flags of this project. The block also names the compiler, the git hash of the checkout and the draft API setting.

## Step 7: Ask for the usage

Run the program of the project with `--help`, for example `build/consume_with_add_subdirectory --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: consume_with_add_subdirectory [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code `64`. A project of your own is free to choose its options, the examples only keep this contract so that the runner can check it.

## Try it yourself

1. Look for netcom's warning flags. Configure with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` and run `grep -c -- -Werror build/compile_commands.json`. It prints `0`: neither your file nor the netcom sources get `-Werror`.
2. Build everything. Remove `EXCLUDE_FROM_ALL` from the `add_subdirectory` line and build again. The build now also compiles `libnetcom_security_lib.a` and `libnetcom_patterns_lib.a`, which no target of this project links.
3. Forget a library. Remove the line `netcom::transport` and build again. The compiler finds every header, but the linker stops with undefined references such as `netcom::Poller::Poller::Poller()`: the netcom libraries link each other privately, so a project links every library whose headers it includes. Removing the line `netcom::zeromq` instead still builds, because `netcom::settings` brings that wrapper target.
4. Talk over TCP. Replace `Endpoint::getInprocEndpoint("consumer")` by `Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS)` for the bound pair and connect the other pair to `boundSocket.getLastEndpoint()`, as example 39 does. The log lines now show the port that the system picked.

## Where this is used

- `CMakeLists.txt` of netcom: the main project check, the options `NETCOM_BUILD_TESTS` and `NETCOM_BUILD_BINARIES`, the C++17 of the consumers, the namespaced aliases and the warnings of the main project only.
- `examples/12_pair_threads.cpp`: PAIR sockets inside the main build.
- `README.md`, section "Building the project", "As a dependency": the steps of a project that uses netcom.
- `docs/OVERVIEW.md`, section "Library use": the three ways to get netcom and the targets they link.
- Lectures: L010 "What ZeroMQ is, and hello world in the C API and in cppzmq", L039 "The netcom envelope: version, type, request id, time, body and error replies" and L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0".
