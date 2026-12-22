# 38 Consume with FetchContent

This example is a CMake project of its own that fetches netcom with `FetchContent`, pinned to the release tag `v1.0.0`, together with the submodules of the libraries that netcom builds on. It links the security library as well and sends one heartbeat in an envelope over a CURVE connection on the loopback interface: a client that pins the public key of its server. In the repository the build takes this checkout of netcom; in a project of your own CMake downloads the tag from GitHub.

## What you will learn

- How `FetchContent` fetches netcom at a tag, and why with only four of its submodules.
- How `FETCHCONTENT_SOURCE_DIR_NETCOM` builds a local checkout in place of the download.
- How a project includes `"core/include/Settings.h"` through the include directory of `netcom::settings`.
- Which target a CURVE program needs on top of example 37: `netcom::security` for `CurveKeys`.

## Before you start

1. Watch lecture L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0" (section S014) and run example 34 first, CURVE inside the main project.
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build git`. On Windows install CMake, MinGW 7.3.0 and Ninja as README.md shows in the section "Building the project", steps 1 to 5, and put MinGW and Ninja on the path of the prompt as in its step 6.
3. If you cloned the repository just now, fetch its submodules once in the source directory of netcom: `git submodule update --init --recursive`
4. Open a terminal and go to the directory of this project: `cd examples/38_consume_with_fetch_content` in the source directory of netcom. On Windows open PowerShell 7.
5. Configure the build with this checkout of netcom: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DFETCHCONTENT_SOURCE_DIR_NETCOM=../..`, on Windows add `-DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`
6. Build the program: `cmake --build build`
7. The program of this example is `build/consume_with_fetch_content`, `build/consume_with_fetch_content.exe` on Windows.

`FETCHCONTENT_SOURCE_DIR_NETCOM` makes `FetchContent` take a local checkout in place of the download, here the netcom directory two levels up; CMake keeps it in the cache as an absolute path. Without it, the configure step clones the tag of Step 2 into `build/_deps/netcom-src`. `tools/run_consumers.sh` and the consumers job of the CI always set it, so they build the sources under test, and the tag needs to exist on GitHub only for a project of your own.

The program writes its result lines to standard output and the log lines of the sockets to standard error. Add `2>/dev/null` to a command to see the result lines only.

## Step 1: Lay out a project of your own

A project that fetches netcom needs no submodule and no copy of netcom:

```
my_tool/
    CMakeLists.txt
    main.cpp
```

Copy `CMakeLists.txt` and `main.cpp` of this directory into `my_tool/`. The includes stay as they are, and you configure without `FETCHCONTENT_SOURCE_DIR_NETCOM`, so that CMake downloads the tag. Use the variable again when you change netcom itself and want your tool to build against your checkout.

## Step 2: Read the project file

Open `examples/38_consume_with_fetch_content/CMakeLists.txt`.

- `set(NETCOM_GIT_REPOSITORY ...)` and `set(NETCOM_GIT_TAG v1.0.0)` stand above the banner: the tag is the pin of this project, the release 1.0 of netcom.
- `FetchContent_Declare(netcom ...)` names the repository and the tag. `GIT_SHALLOW ON` clones only the commit of the tag. `GIT_SUBMODULES "dep/libsodium-cmake;dep/libzmq;dep/cppzmq;dep/msgpack-c"` clones the four submodules that the libraries build from, recursively, so libsodium inside `dep/libsodium-cmake` comes too. `dep/Catch2` and `dep/sqlite-amalgamation` are left out: they are for the tests and the case studies of netcom, which a subproject does not build.
- `FetchContent_MakeAvailable(netcom)` clones the tag, or takes the checkout of `FETCHCONTENT_SOURCE_DIR_NETCOM`, and adds it with `add_subdirectory`. netcom then builds as a subproject, without its tests, its programs and its warning flags, as in example 37.
- `target_link_libraries` links six targets, all `PRIVATE`: the five of example 37 and `netcom::security`, the library of `CurveKeys`. libsodium and its header `<sodium.h>` reach the program through `netcom::settings`, so the program links no `netcom::sodium`.

This is the one `FetchContent` outside `dep/`. netcom itself keeps every library it compiles from source as a git submodule under `dep/` (R-207), so `tools/analysis/style_exceptions.txt` lists this file as a teaching exception with its reason.

## Step 3: Read the includes

Open `examples/38_consume_with_fetch_content/main.cpp`. The netcom headers are included as `"core/include/Settings.h"` and `"security/include/CurveKeys.h"`. The fetched sources lie in the build directory, so a path relative to this file would depend on where you build. `netcom::settings` therefore carries the top directory of netcom as its include directory, and every target that links it can include from there. netcom's own files keep including each other by relative path. The same includes work for the installed package of example 39.

## Step 4: Read the program

- `// key pairs of the server and the client come from the libzmq that netcom fetched with libsodium` generates two key pairs with `CurveKeys::generate()`, which ends with exit code 1 when libzmq was built without CURVE.
- `getServerOptions()` makes the server a CURVE server with its own key pair. `getClientOptions()` gives the client its own key pair and pins the public key of the server in `curveServerKey`. No secret key is ever printed.
- `// the server binds a wildcard port of the loopback interface, the system picks the port` binds a PULL socket to `tcp://127.0.0.1:*`, and the client, a PUSH socket, connects to the endpoint that `getLastEndpoint()` reads back.
- `// the heartbeat waits in the queue of the client until the handshake is done` sends the heartbeat at once. The connection exists from the `connect()` on, so the message waits in the queue of the client until the CURVE handshake has proved the key of the server, and only then leaves encrypted.
- `receiveEnvelope()` waits for at most `Settings::REQUEST_TIMEOUT_MSEC` (2500 ms), as in example 37, and `// envelope must carry the heartbeat with its request id` checks what arrived.

## Step 5: Run it

Run `build/consume_with_fetch_content`. You get:

```
Consumer generated the CURVE key pairs of a server and a client
[     0.000] Starting the socket curve server on tcp://127.0.0.1:*
[     0.000] Started the socket curve server on tcp://127.0.0.1:36235
[     0.000] Starting the socket curve client on tcp://127.0.0.1:36235
[     0.000] Started the socket curve client on tcp://127.0.0.1:36235
Consumer sends a heartbeat over CURVE to the server on 127.0.0.1
Received HEARTBEAT request 1 in 26 bytes: heartbeat 1 of consumer
[     0.002] Closing the socket curve client on tcp://127.0.0.1:36235
[     0.002] Closed the socket curve client on tcp://127.0.0.1:36235
[     0.002] Closing the socket curve server on tcp://127.0.0.1:36235
[     0.002] Closed the socket curve server on tcp://127.0.0.1:36235
```

Then run `echo $?` to see the exit code, in PowerShell `$LASTEXITCODE`. It prints `0`. The port is the one that the system picked and changes from run to run; the lines on standard output stay the same.

## Step 6: Understand the output

- `Consumer generated the CURVE key pairs`: libzmq was built with libsodium, so CURVE is there.
- `Started the socket curve server on tcp://127.0.0.1:36235`: the bound endpoint with the real port, read back from the socket.
- `Received HEARTBEAT request 1 in 26 bytes`: the same 26 bytes as in example 37. CURVE encrypts on the wire, and the application gets the plain envelope back.
- `[     0.002]`: the handshake and the delivery took about 2 ms on the loopback interface.

The configure step printed netcom's status block with `PROJECT_NAME : netcom (sub)`, as in example 37, and `LIBZMQ_CURVE : 1`.

## Step 7: Ask for the usage

Run the program of the project with `--help`, for example `build/consume_with_fetch_content --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: consume_with_fetch_content [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code `64`. A project of your own is free to choose its options, the examples only keep this contract so that the runner can check it.

## Try it yourself

1. Pin the wrong key. Pass `clientKeys.publicKey` in place of `serverKeys.publicKey` to `getClientOptions()` and build again. The handshake fails, nothing arrives, and after the request timeout the program prints `WARNING No envelope arrived within the request timeout` and ends with exit code 1. The run takes about 3.5 s: 2.5 s of waiting and up to 1 s of linger for the heartbeat that never left the client.
2. Forget a target. Remove the line `netcom::security` and build again. The compiler finds the header through `netcom::settings`, but the linker stops with `undefined reference to 'netcom::CurveKeys::generate(netcom::CurveKeyPair::CurveKeyPair&)'`.
3. Fetch the tag for real. Configure a new build directory without `-DFETCHCONTENT_SOURCE_DIR_NETCOM`. CMake clones `v1.0.0` with the four submodules into `build-download/_deps/netcom-src` once the tag is on GitHub, and the program prints the same lines.

## Where this is used

- `CMakeLists.txt` of netcom: the include directory of `netcom::settings` for the consumers, the main project check and the namespaced aliases.
- `examples/34_curve.cpp`: key pairs, key files and pinning inside the main build.
- `tools/run_consumers.sh` and `tools/run_consumers.ps1`: build this project with `FETCHCONTENT_SOURCE_DIR_NETCOM` set to the checkout.
- `README.md`, section "Building the project", "As a dependency", step 4: the `FetchContent_Declare` of a project of your own.
- Lectures: L053 "CURVE in practice: key pairs, Z85, key files and server key pinning" and L057 "netcom as a library: three consumer projects, the examples runner, v1.0.0".
