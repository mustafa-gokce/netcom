# 39 Consume an installed package

This example is a CMake project of its own that finds an installed netcom with `find_package(netcom 1.0 CONFIG REQUIRED)`. It needs neither a checkout nor a download of netcom, only the prefix where `cmake --install` put the libraries, the headers and the package files. The program prints the capabilities of the installed libzmq and sends one heartbeat in an envelope from a PUSH to a PULL socket over `tcp://127.0.0.1:*`.

## What you will learn

- How `cmake --install` lays out netcom in a prefix and what `netcomConfig.cmake` finds for you.
- How `find_package(netcom 1.0 CONFIG REQUIRED)` picks a compatible version and what it says when none is there.
- Why this project is a C++ project only, while examples 37 and 38 name C as well.
- How a program asks the installed libzmq for its capabilities before it uses one.

## Before you start

1. Watch lecture L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0" (section S014) and run example 37 first.
2. Build netcom in the source directory of netcom as README.md shows in the section "Building the project", into `build`.
3. Install it into a prefix inside the build directory: `cmake --install build --prefix build/prefix`
4. Configure this project against the prefix: `cmake -S examples/39_consume_installed_package -B build/c3 -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_PREFIX_PATH=$PWD/build/prefix`, in PowerShell with `-DCMAKE_PREFIX_PATH=$PWD/build/prefix` as well and on Windows with `-DCMAKE_CXX_COMPILER=g++`
5. Build the program: `cmake --build build/c3`
6. The program of this example is `build/c3/consume_installed_package`, `build/c3/consume_installed_package.exe` on Windows.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Read the installed prefix

List `build/prefix` after step 3. You find:

```
build/prefix/
    include/netcom/core/include/...       the netcom headers, one directory per module
    include/zmq.h, zmq.hpp, msgpack.hpp, sodium.h, ...
    lib/libnetcom_core_lib.a, ... libnetcom_patterns_lib.a, libzmq.a, libsodium.a
    lib/cmake/netcom/netcomConfig.cmake, netcomConfigVersion.cmake, netcom-targets.cmake, ...
    lib/cmake/ZeroMQ/, lib/cmake/msgpack-cxx/, share/cmake/cppzmq/
```

netcom installs its five libraries and the libraries it is built from, all static, so a program that links them needs nothing else at run time. The include directory of `netcom::settings` is `include/netcom` in the prefix, so `"core/include/Settings.h"` is the same include line as in example 38.

`lib/cmake/netcom/netcomConfig.cmake` is written by `file(WRITE)` in the `CMakeLists.txt` of netcom. It includes the target file of libsodium, finds `Threads`, `ZeroMQ`, `cppzmq` and `msgpack-cxx` in the same prefix with `find_dependency`, and includes the targets of netcom. `netcomConfigVersion.cmake` says `1.0.0` with the compatibility `SameMajorVersion`.

## Step 2: Read the project file

Open `examples/39_consume_installed_package/CMakeLists.txt`.

- `project(${PROJECT_NAME} LANGUAGES CXX)` names C++ only. The libraries are built already, libsodium among them, so this project compiles no C source.
- `find_package(netcom 1.0 CONFIG REQUIRED)` looks for `netcomConfig.cmake` in the prefixes of `CMAKE_PREFIX_PATH`. `1.0` with `SameMajorVersion` accepts every 1.x from 1.0 on and refuses 2.0, which may change the interface. `CONFIG` skips the search for a find module, which netcom does not have.
- `target_link_libraries` links the same five targets as example 37, all `PRIVATE`. The names are the same for a submodule, a fetched netcom and an installed package, so a project moves from one way to another by changing the lines above `add_executable` only.

## Step 3: Read the program

- `// the installed libzmq must have CURVE, the other capabilities follow the platform` prints the line of `Capability::getCapabilityText()` and ends with exit code 1 when the installed libzmq lacks CURVE. A program asks first and falls back, never guesses: `ipc` is 0 on Windows, `tipc` follows the build host.
- `// the server binds a wildcard port of the loopback interface and the client connects to it` opens a PULL socket on `tcp://127.0.0.1:*` and a PUSH socket that connects to the endpoint read back with `getLastEndpoint()`.
- `sendHeartbeat()` and `receiveEnvelope()` are the ones of example 37: one envelope with one heartbeat, a bounded wait of `Settings::REQUEST_TIMEOUT_MSEC` and a check of what arrived.

## Step 4: Run it

Run `build/c3/consume_installed_package`. You get:

```
Installed netcom links libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 pgm=0 norm=0 gssapi=0
[     0.000] Starting the socket server on tcp://127.0.0.1:*
[     0.000] Started the socket server on tcp://127.0.0.1:33463
[     0.000] Starting the socket client on tcp://127.0.0.1:33463
[     0.000] Started the socket client on tcp://127.0.0.1:33463
Consumer sends a heartbeat in an envelope to the server on 127.0.0.1
Received HEARTBEAT request 1 in 26 bytes: heartbeat 1 of consumer
[     0.000] Closing the socket client on tcp://127.0.0.1:33463
[     0.000] Closed the socket client on tcp://127.0.0.1:33463
[     0.000] Closing the socket server on tcp://127.0.0.1:33463
[     0.000] Closed the socket server on tcp://127.0.0.1:33463
```

Then run `echo $?` to see the exit code, in PowerShell `$LASTEXITCODE`. It prints `0`. The port changes from run to run.

## Step 5: Understand the output

- `libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=1 ...`: the capabilities of the installed libzmq, in the order of `docs/PLATFORMS.md`. On Windows the line says `ipc=0` and `tipc=0`; on a Linux host without the TIPC header `tipc=0`.
- `Received HEARTBEAT request 1 in 26 bytes`: the same envelope as in examples 37 and 38, this time over TCP without encryption.

## Step 6: Ask for the wrong version or forget the prefix

1. Ask for a release that is not installed: change the line to `find_package(netcom 2.0 CONFIG REQUIRED)` and configure again. CMake stops:

```
CMake Error at CMakeLists.txt:20 (find_package):
  Could not find a configuration file for package "netcom" that is compatible
  with requested version "2.0".

  The following configuration files were considered but not accepted:

    <prefix>/lib/cmake/netcom/netcomConfig.cmake, version: 1.0.0
      The version found is not compatible with the version requested.
```

2. Change the line back and configure a new build directory without `-DCMAKE_PREFIX_PATH`. CMake stops with `Could not find a package configuration file provided by "netcom" (requested version 1.0)` and asks you to add the installation prefix of netcom to `CMAKE_PREFIX_PATH` or to set `netcom_DIR`.

`<prefix>` stands for the full path of `build/prefix`.

## Step 7: Ask for the usage

Run the program of the project with `--help`, for example `build/consume_installed_package --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: consume_installed_package [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code `64`. A project of your own is free to choose its options, the examples only keep this contract so that the runner can check it.

## Try it yourself

1. Install netcom once for all your projects: `cmake --install build --prefix $HOME/netcom-1.0` and point `CMAKE_PREFIX_PATH` of every project there. A project that pins a release keeps building against it while you work on the next one in your checkout.
2. Remove the line `netcom::transport` and build again. The linker stops with undefined references as in example 37, here such as `netcom::Capability::getCapabilityReport()`: the installed targets keep the private linking of the build tree.
3. Look for netcom's warning flags: configure with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` and run `grep -c -- -Werror build/c3/compile_commands.json`. It prints `0`. An installed package hands you its include directories, its definitions, `cxx_std_17` and on Windows `-static`, but no warning flag.

## Where this is used

- `CMakeLists.txt` of netcom: the install and export rules, the `file(WRITE)` of `netcomConfig.cmake` and the version file.
- `tools/run_consumers.sh` and `tools/run_consumers.ps1`: install the checkout without its tests and programs into a prefix of their build directory and build this project against it.
- `README.md`, section "Building the project", "As a dependency", step 6: the install and `find_package` of a project of your own.
- `docs/PLATFORMS.md`, section "Capability table": what every capability means on Linux and on Windows.
- Lectures: L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0".
