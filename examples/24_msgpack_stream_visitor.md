# 24 MessagePack Stream and Visitor

This example feeds the streaming unpacker with a byte stream in chunks of any size and prints each message when it completes. Then it parses messages with a *visitor*, a class that sees every node without building an object tree and that can stop the parse. The program checks every line and ends with the exit code `1` when one differs.

## What you will learn

- How `reserve_buffer()`, `buffer()`, `buffer_consumed()` and `next()` work together.
- Why the messages come out once each and in order whatever the chunk size is.
- Why an unpacker that threw is thrown away.
- How to write a visitor from `null_visitor` and stop it by answering `false`.

## Before you start

1. Watch lecture L035 "Streams and visitors: the streaming unpacker and the parse() visitor API" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_24_msgpack_stream_visitor`.

To build only this example, run `cmake --build build --target netcom_example_24_msgpack_stream_visitor`.

## Step 1: Read the command line

Open `examples/24_msgpack_stream_visitor.cpp`. Find `// command line must be empty or "split BYTES"`. `parseArguments()` gives the chunk size: 7 bytes without arguments, N bytes for `split N`. A wrong command line, `split 0` included, prints its reason and the usage on the standard error and ends with the exit code 64.

## Step 2: Read the feeding

Find `feedChunks()`. For every chunk the function asks the unpacker for room with `reserve_buffer(size)`, copies the bytes to `buffer()` with `std::copy` and tells how many it wrote with `buffer_consumed(size)`. Then `next(handle)` returns `true` for every message that is complete now and `false` when it needs more bytes. Messages that span two chunks wait inside the unpacker.

## Step 3: Read the bad byte

Find `// the reserved byte ends the stream`. `getStreamResult()` feeds `01 C1`: the unpacker delivers the message `1`, then finds the byte `C1` and throws `parse_error`. After an exception the unpacker has no defined state, so you drop it and start a new one on the next connection. The example catches the exception, which `tools/analysis/style_exceptions.txt` lists as a teaching exception, and says on screen that the library catches it only in `MessageReader` and `MessageStreamReader`. The streaming unpacker *references* str, bin and ext in its own buffer by default, unlike `msgpack::unpack()`: a handle keeps that buffer alive, and the test `[ApiMessagePackStream]` shows it.

## Step 4: Read the visitor

Find `class DepthVisitor`. It derives from `msgpack::null_visitor`, whose callbacks do nothing and return `true`. `DepthVisitor` hides the callbacks it needs: every `visit_*` callback counts a node, `start_array()` and `start_map()` count a node and one level deeper, `end_array()` and `end_map()` go up again. A callback that returns `false` ends the parse. Since msgpack-c 9.0.0 the signature of `visit_ext()` is `visit_ext(const char *, size_t)`. The data starts with the type byte, and the size counts it.

Find `// a visitor sees the nodes without building an object`. `msgpack::parse(data, size, visitor)` walks the bytes and calls the visitor. The first call counts 5 nodes in `[1, {"a": true}]` and 2 levels. The second counts the 8 nodes of an array with seven scalar values. The third visitor allows only 1 level, so `parse()` returns `false` at the map.

## Step 5: Run the program

Run `build/netcom_example_24_msgpack_stream_visitor`. You get:

```
== stream of 56 bytes in chunks of 7
  after 7 bytes: message 1 {"a":1,"b":2}
  after 14 bytes: message 2 [1,"two",true]
  after 56 bytes: message 3 "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"
messages 3
== a bad byte
unpacker throws parse_error after 1 message
== visitor
nodes 5, deepest level 2
seven scalars: nodes 8
allowed depth 1 stops the parse at level 2
netcom catches the exception only in MessageReader and MessageStreamReader and returns a status
every message arrived once
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 6: Understand the output

- The first line says how long the stream is and the chunk size.
- The lines `after N bytes: message M` show when each message completed. The first message has 7 bytes and is ready after the first chunk; the third message has 42 bytes and is ready only at the end.
- `unpacker throws parse_error after 1 message`: the stream `01 C1` has one good message and then the reserved byte.
- `nodes 5, deepest level 2`: the array, the integer, the map, the key and the value.
- `seven scalars: nodes 8`: the array and its nil, -1, float 32, float 64, bin, ext and str.
- The last line says that every message arrived once.

Now run `build/netcom_example_24_msgpack_stream_visitor split 1`. The output is the same apart from the chunk size in the first line: all 56 bytes arrive one by one, and every message completes after the same byte as before.

## Step 7: Ask for the usage

Run `build/netcom_example_24_msgpack_stream_visitor --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_24_msgpack_stream_visitor [options] [split BYTES]
  --help  print this usage text and exit
  split BYTES feeds the stream to the unpacker in chunks of that size.
```

An unknown option or argument, such as `build/netcom_example_24_msgpack_stream_visitor --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Run `build/netcom_example_24_msgpack_stream_visitor split 5` and `split 100`. A message completes with the chunk that holds its last byte, so the lines `after N bytes` change, the messages do not.
2. Run `build/netcom_example_24_msgpack_stream_visitor split 0`. It prints the reason `the BYTES of split must be a positive number, got 0` and the usage, and the exit code is `64`, the code for a wrong command line.
3. Allow a deeper nesting. Change `static constexpr size_t strictDepth = 1;` to `static constexpr size_t strictDepth = 2;`. The parse is then complete, `refused` is `false`, two warnings follow on standard error and the exit code is `1`.

## Where this is used

- `tests/test_ApiMessagePackStream.cpp`: chunked and random feeds, the reference behaviour, a validator, a type peeker and a JSON dumper as visitors.
- `message/src/MessageStreamReader.cpp`: the boundary of the library that reads a byte stream with the unpacker.
- `docs/MESSAGEPACK-API.md`: the stream and visitor rows.
- Lectures: L035 (this example), L042 and L068.
