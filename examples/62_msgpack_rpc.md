# 62 MessagePack RPC

This example speaks msgpack-rpc, the protocol of Neovim and its plugins, with netcom's `RpcMessage`. A request is the
array `[0, message id, method, params]`, a response `[1, message id, error, result]` and a notification
`[2, method, params]`. Three calls go to the example's own server, first over DEALER and ROUTER, where every message
is one frame, then over STREAM, where the messages share one TCP byte stream. With `--nvim` the same client code talks
to a real Neovim. The program checks itself: every check prints `PASS` or `FAIL` and the exit code is `1` when one
fails.

## What you will learn

- How the three forms of msgpack-rpc look as bytes, and why the message id and not the order matches a response.
- How a status of netcom fills the error slot as `[status, text]`, the form `[type, message]` of Neovim's errors.
- How `RpcStreamReader` finds whole messages in a TCP stream, and why a broken message ends the stream.
- Why netcom keeps its own envelope for its programs: a version, message types in ranges and limits checked first.

## Before you start

1. Watch lecture L140 "msgpack-rpc over DEALER and ROUTER, and a real peer: Neovim over STREAM" (section S027).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_62_msgpack_rpc`.

## Step 1: Run the example

Run `build/netcom_example_62_msgpack_rpc 2>/dev/null`:

```
== DEALER and ROUTER, one message per frame
client: sent the calls 1 sum [1, 2, 3], 2 upper ["netcom"], 3 missing [] and the notification log
server: notification log, nothing to answer
server: response 3 error [9, UNSUPPORTED_MESSAGE_TYPE]
server: response 2 result A6 4E 45 54 43 4F 4D
server: response 1 result 06
client: response 3 matched its call
client: response 2 matched its call
client: response 1 matched its call
PASS three calls answered out of order 3, 2, 1 over DEALER and ROUTER, matched by message id
== STREAM, one TCP byte stream, the messages found by RpcStreamReader
client: response 1 result 06
client: response 2 result A6 4E 45 54 43 4F 4D
client: response 3 error [9, UNSUPPORTED_MESSAGE_TYPE]
PASS the same three calls over STREAM, each response sent in two chunks and found whole
every check passed
```

## Step 2: The three forms

Open `message/include/RpcMessage.h`. `RpcRequest`, `RpcResponse` and `RpcNotification` hold their bytes like the
generic messages of netcom: a constructor from the fields writes them with `MessageWriter`, a constructor from received
bytes reads them with `MessageReader` and its limits. The params and the result are MessagePack bytes of their own;
`MessageWriter::writeObject` puts them into the message whole. The request `1 sum [1, 2, 3]` is the 11 bytes
`94 00 01 A3 73 75 6D 93 01 02 03`. msgpack-rpc has no optional fields, so an array of another length is refused with
`MALFORMED_PAYLOAD`, and a message id must fit into 32 bits.

## Step 3: Out of order over DEALER and ROUTER

Find `runDealerRouter`. The DEALER client sends the three calls and a notification without waiting. The ROUTER server
reads them, handles the notification without an answer and answers the last call first, as a server does when a slow
call ends last. The client keeps every response under its message id, so the order does not matter. The unknown method
gets `[9, "UNSUPPORTED_MESSAGE_TYPE"]`: the status of netcom as integer and its text.

## Step 4: One byte stream over STREAM

Find `runStreamServer` and `callOverStream`. A STREAM socket is a raw TCP peer: no ZeroMQ greeting and no frames, only
bytes. The client sends a notification first; the server answers requests only, and `callOverStream` ends with a failure
when a response to no call arrives. The server sends every response in two chunks; TCP may join or split them again. `RpcStreamReader::feed` takes
the chunks as they come and `next` hands out a message only when `MessageInspector` has found its end within the
limits. A byte stream has nothing to find the next message after a broken one, so a malformed message ends the stream
until `clear`, and the reader drops every byte that still comes. The response is decoded with the limits of the reader:
`runEditor` gives both 1 MiB, more than the 64 KiB of the default limits.

## Step 5: Neovim

Start Neovim with a TCP listener and run the example against it:

```
nvim --headless --clean --listen 127.0.0.1:5655 &
build/netcom_example_62_msgpack_rpc --nvim 127.0.0.1:5655 2>/dev/null
```

Measured with Neovim 0.10.4:

```
connected to Neovim at tcp://127.0.0.1:5655
PASS nvim_get_api_info answered in 32101 bytes: channel 3, 259 API functions
PASS nvim_command call rpcnotify(3, 'netcom', 'hello from Neovim'): the notification netcom ["hello from Neovim"] came first, then the response
PASS nvim_command netcom failed with error [0, Vim:E492: Not an editor command: netcom]
every check passed
```

The channel number depends on the clients that connected before. `rpcnotify` makes Neovim send a notification to this
channel before the response of the command, so `callOverStream` keeps the notifications it reads on its way to the
response. Without a Neovim at the address the example prints `skipped: nvim not found at tcp://127.0.0.1:5655, start
nvim --headless --listen first` and ends with the exit code `0`.

## Step 6: Ask for the usage

Run `build/netcom_example_62_msgpack_rpc --help`. It prints the usage on the standard output and ends with the exit
code `0`. An unknown option or argument prints its reason and the same usage on the standard error and ends with the
exit code `64`; so does `--nvim` without a port.

## Try it yourself

1. Let the server answer in the order of arrival: what does the client print, and what does it check?
2. Send `sum` the params `["a"]`: which error comes back?
3. Call `nvim_eval` with the params `["1 + 2"]` on Neovim: what are the bytes of the result?

## Where this is used

- `message/include/RpcMessage.h`: the three forms, the error model and the stream reader.
- `tests/test_RpcMessage.cpp` and the case `[MessageWriter][writeObject]` of `tests/test_MessageWriter.cpp`.
- Lecture: L140; the envelope of netcom against msgpack-rpc in `docs/PROTOCOL.md` section 9.
