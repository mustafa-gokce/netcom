# 05 Transports

This example uses the three transports that a single computer can try: inproc between threads, ipc between processes and tcp between hosts. It shows the rules that surprise people: connect before bind works on inproc and on tcp, a second context has its own inproc names, ipc does not exist on every platform, a path can be too long, a tcp wildcard port is read back from the socket, and the IPv6 loopback address exists only on some hosts.

## What you will learn

- Which transport to choose and what each one needs: a shared context for inproc, a socket path for ipc, an I/O thread and a port for tcp.
- That connect before bind works on inproc and on tcp, and why the tcp message arrives after a reconnect.
- How to ask `zmq_has("ipc")` before you use ipc, and what `ENAMETOOLONG` says about a path.
- How `tcp://127.0.0.1:*` makes the system pick a free port and how `ZMQ_LAST_ENDPOINT` tells it.
- What `EADDRINUSE` means and why a port is free again a moment after an unbind, not at once.
- How an example prints a line and goes on where the host has no IPv6 loopback address.

## Before you start

1. Watch lecture L013 "Transports: inproc, ipc, tcp, wildcard ports and IPv6 on Linux and Windows" (section S004).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_05_transports`.

To build only this example, run `cmake --build build --target netcom_example_05_transports`.

## Step 1: Read the helpers

Open `examples/05_transports.cpp`. This example does not let cppzmq throw where a host may say no: `bindEndpoint()` and `connectEndpoint()` call `zmq_bind()` and `zmq_connect()` on the handle of a `zmq::socket_t` and return `false` with a warning. `bindEndpointAgain()` repeats a bind that failed with `EADDRINUSE` every millisecond, until the request timeout is over: the I/O thread of libzmq frees a port a moment after an unbind or a close, not in the call.

## Step 2: Read inproc

Find `checkInproc()`. A PAIR socket connects to `inproc://transports-inproc` and sends a message before any socket has bound the endpoint. That works since libzmq 4.0.0: the message waits in the pipe. The second socket binds afterwards and receives it.

Then a fresh PAIR socket of the same context binds `inproc://transports-separate`, and a socket of a *second context* connects to that name and sends. The connect works, because an inproc connect may come before its bind. But an inproc name belongs to the context, so the second context waits for a bind of its own, and the bound socket never sees the message: its receive ends empty after `Settings::POLL_PERIOD_MSEC`. The check uses a fresh socket for this, because a PAIR socket that already has a peer would refuse a second one in any case and so prove nothing.

Then a PAIR socket of the second context binds the same name, and the waiting message arrives there. The same name in two contexts is two endpoints. The bind also matters for the end of the program: a connect that still waits for its bind when the context terminates makes libzmq bind a socket of its own inside `zmq_ctx_term()`. A program that never leaves an inproc connect without its bind avoids that path. The socket of the second context has linger 0 as well, so no message of it can delay the end of the program.

## Step 3: Read ipc

Find `checkIpc()`. `zmq_has("ipc")` tells whether this build of libzmq has the transport: a MinGW build without `afunix.h` has not. Then the program prints that ipc is not available and goes on, the example is still a success. Where ipc exists, `Endpoint::getIpcEndpoint("*")` makes the endpoint `ipc://*`, libzmq picks a socket file in the temporary directory and `last_endpoint` tells its path. libzmq removes the file when the socket closes. The program sends a message through the file and then binds an endpoint with a path of 300 characters. That is longer than the `sun_path` of a Unix socket address, so the bind returns `-1` with `ENAMETOOLONG` ("File name too long").

## Step 4: Read tcp

Find `checkTcp()`. The bind of `tcp://127.0.0.1:*` makes the system pick the port. The program reads `last_endpoint`, takes the text after the last colon, parses it with `Utils::parseUint16()` and checks that it is a real port. A second bind of the same endpoint fails with `EADDRINUSE`. A bind of `tcp://localhost:*` works in libzmq 4.3.5, because it resolves names on bind too. netcom never needs that: every endpoint of the library is built from `Settings::LOOPBACK_ADDRESS`, so it is always a number.

## Step 5: Read connect before bind on tcp

Find `checkTcpConnectBeforeBind()`. A PULL socket binds the wildcard port, reads the port from `last_endpoint` and unbinds it with `zmq_unbind()`, so nobody listens on it. A PUSH socket connects to that port and sends. The send works, because the pipe of the connection exists at once, and the message waits in it. libzmq retries the connection after a wait of 100 to 199 ms by default: `reconnect_ivl` (100 ms) and a random part below it. The PULL socket binds the port again with `bindEndpointAgain()`, the connection then reaches it and the message arrives. When the first attempt to connect came before this bind, connect before bind on tcp costs one such wait.

## Step 6: Read IPv6

Find `checkIpv6()`. A socket needs the option `ipv6` before it binds or connects an IPv6 address. The program binds `tcp://[::1]:*`. A host without the IPv6 loopback address refuses the bind. The program prints that the address is not available and goes on. Where the address exists, a message goes through it.

## Step 7: Run the program

Run `build/netcom_example_05_transports`. You get:

```
connected and sent before the bind of inproc://transports-inproc
message of a connect before bind arrived: yes
socket of another context never reaches the endpoint: yes
message arrived at the bind of the same name in its own context: yes
ipc is available on this platform
message went through the ipc socket file: yes
bind of a path of 300 characters failed with "File name too long"
too long path is refused with ENAMETOOLONG: yes
system picked a port that last_endpoint tells: yes
second bind failed with "Address already in use"
second bind of the same port is refused with EADDRINUSE: yes
bind of a host name works in libzmq 4.3.5: yes
message went through the tcp port: yes
connect before bind on tcp delivered: yes
message went through the IPv6 loopback address: yes
```

Then run `echo $?` to see the exit code. It prints `0`. A wrong command line ends with the exit code `64`, a result that is not as expected with `1`.

## Step 8: Understand the output

- `message of a connect before bind arrived: yes` is the inproc rule. `socket of another context never reaches the endpoint: yes` and `message arrived at the bind of the same name in its own context: yes` are the context rule.
- The ipc lines are replaced by `ipc is not available on this platform, skipped` where `zmq_has("ipc")` is 0.
- `bind of a path of 300 characters failed with "File name too long"` is `ENAMETOOLONG`, and the number 300 is larger than the 108 bytes of `sun_path` on Linux.
- `system picked a port that last_endpoint tells: yes` does not print the port, because it is different in every run.
- `bind of a host name works in libzmq 4.3.5` is a fact of this libzmq version, not a promise of the library.
- `connect before bind on tcp delivered: yes` takes 100 to 199 ms of the run time of the example when the first attempt to connect came before the bind.
- The last line is `IPv6 loopback is not available on this host (...), skipped` on a host without `::1`.

## Step 9: Ask for the usage

Run `build/netcom_example_05_transports --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_05_transports [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_05_transports --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Use a short ipc path. Change `longPathSize` to `20`. The bind of a path of 20 characters works, so `too long path is refused with ENAMETOOLONG` says `no` and the exit code is `1`. The limit of `sun_path` is 108 bytes on Linux, and a path of 107 characters still works.
2. Bind a name that is not an address. Change `hostName` to `"no-such-host"`. `zmq_bind()` returns `-1` with `No such device` (`ENODEV`: the name is neither an interface nor resolvable, and libzmq reports a failed resolution on bind as `ENODEV`) and the program ends with the exit code `1`.
3. Skip ipc by hand. Replace `zmq_has("ipc") == 0` by `true` in `checkIpc()`. You see the line that a Windows build without ipc prints.
4. Compare the endpoints. Add `Utils::printLine(endpoint);` after `last_endpoint` in `checkTcp()`. You see `tcp://127.0.0.1:` and a different port in every run.
5. Use one context. In `checkInproc()` create `otherSocket` in `context` instead of `otherContext`. Now both sockets share the inproc names, and the message `lost` reaches the fresh socket, so the line `socket of another context never reaches the endpoint` says `no`. The bind in `otherContext` then waits in vain until the receive timeout, its line says `no` as well, and the exit code is `1`.

## Where this is used

- `tests/test_ApiTransport.cpp`: the same rules with more cases, among them the platform table for ipc and IPv6.
- `core/src/Endpoint.cpp`: `Endpoint::getTcpWildcardEndpoint()`, `getInprocEndpoint()` and `getIpcEndpoint()`, the one place that builds endpoints.
- `docs/PLATFORMS.md`: the transport rows for Linux and Windows.
- Lectures: L013 (this example), L011 (bind, connect and the context) and L027 (the events of a monitor show the retry of a connect).
