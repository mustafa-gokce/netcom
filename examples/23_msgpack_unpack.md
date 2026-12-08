# 23 MessagePack Unpack

This example unpacks bytes into an `object_handle`, walks the object tree by type, converts values to C++ types and provokes every kind of failure. It shows who owns the memory of an unpacked object, what trailing bytes do and how the six unpack limits stop a hostile size. The program checks every line and ends with the exit code `1` when one differs.

## What you will learn

- What `object_handle`, `object` and `zone` are, and why the object stays valid after the input bytes are gone.
- The difference between `as<T>()` (returns a copy) and `convert()` (fills a value) and the `type_error` of a wrong type.
- Which input throws which exception, and what `unpack_limit` bounds.
- Why the header `DD FF FF FF FF` is dangerous without limits.

## Before you start

1. Watch lecture L034 "Unpacking: object_handle, object, zone, lifetimes, exceptions and limits" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_23_msgpack_unpack`.

To build only this example, run `cmake --build build --target netcom_example_23_msgpack_unpack`.

## Step 1: Read the handle and the object

Open `examples/23_msgpack_unpack.cpp`. Find `// an object_handle owns the zone`. `msgpack::unpack()` returns an `object_handle`. It owns a *zone*, a block of memory that holds the arrays, maps and copies of strings, and its `get()` returns the root `msgpack::object`. The input string lives only in the inner block, but the printed object is still intact after the block ended: msgpack-c *copies* strings and binaries into the zone by default.

Find `// walk the elements by their type`. An object has a `type` and a `via` union. For a str, `via.str.ptr` and `via.str.size` give a pointer and a length. The text is not terminated by a zero byte, so build a `std::string` with the size.

## Step 2: Read as, convert and the zone

Find `// as<T> copies a value into a C++ type`. `as<std::string>()` returns a copy. `as<int32_t>()` of a str throws `msgpack::type_error`, which `getConversionName()` catches and names. `convert()` fills a variable that already exists.

Find `// a zone that the caller owns`. `msgpack::unpack(zone, data, size)` puts the objects into a zone of your own. The string payload is at another address than in the input, which proves the copy.

## Step 3: Read the trailing bytes

Find `// trailing bytes are ignored unless an offset is asked for`. `msgpack::unpack(data, size)` reads the first message and silently ignores what follows. With a `size_t offset` argument it tells where the message ended, so you can read the next one or refuse trailing bytes: `MessageReader` refuses a message whose offset is not its size.

## Step 4: Read the exceptions

Find `// every kind of bad input has its own exception`. `getExceptionName()` unpacks with an `unpack_limit` and catches the most specific type first, each `catch` under its own comment. The reserved byte `C1` gives `parse_error`, a truncated array gives `insufficient_bytes`, and each limit has its own `*_size_overflow`. The six limits are, in the order of the constructor, the sizes of array, map, str, bin and ext and the depth of nesting. The ext limit counts the type byte: the fixext 4 `D6 01 AA BB CC DD` has 4 data bytes and is refused by an ext limit of 4, which is why `MessageReader` passes the extension size plus one. Because the example teaches this, it uses `try` and `catch`; the library catches the exceptions of unpacking only in `MessageReader` and `MessageStreamReader`, the program says so on screen, and the first entry of `tools/analysis/style_exceptions.txt`, below its comment header, lists this exception with its reason.

## Step 5: Read the declared sizes

Find `// a header can announce four billion elements`. `DD FF FF FF FF` says: an array of 4 294 967 295 elements. With the limits the answer is `array_size_overflow` before the memory for the elements is reserved. Without limits msgpack-c tries to allocate about 103 GB of zone memory for the elements and the machine answers `std::bad_alloc`. The result depends on the memory that your machine can give, but the allocation of that size fails on usual machines. Under the address or the thread sanitizer the sanitizer ends the program instead, so the example skips that line there.

## Step 6: Run the program

Run `build/netcom_example_23_msgpack_unpack`. You get:

```
== object_handle and object
object after the input died [1,"abc","BIN(size:2)"]
type ARRAY, size 3
[0] positive integer 1
[1] str of 3 bytes abc
[2] bin of 2 bytes
== as<T> and the type_error
[1].as<std::string>() abc
[1].as<int32_t>() gives type_error
[0].as<int32_t>() gives 1
[1].convert() abc
== zone
object in the own zone ["x","y"]
copy by default, the str points not into the input
== trailing bytes
without an offset the first message is 1 and the second is ignored
with an offset it stops at 1 of 2, a reader refuses the rest
== exceptions
C1 reserved byte: parse_error
92 01 truncated array: insufficient_bytes
93 01 02 03 with array limit 2: array_size_overflow
83 .. with map limit 2: map_size_overflow
A5 .. with str limit 4: str_size_overflow
C4 05 .. with bin limit 4: bin_size_overflow
D6 01 .. 4 bytes with ext limit 4: ext_size_overflow
91 91 91 91 with depth limit 3: depth_size_overflow
== declared sizes
DD FF FF FF FF with limits: array_size_overflow
DD FF FF FF FF without limits: bad_alloc
netcom catches these exceptions only in MessageReader and MessageStreamReader and returns a status
every input ended as described
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 7: Understand the output

- `object after the input died [1,"abc","BIN(size:2)"]` is the stream operator of msgpack: strings are quoted, a binary is printed as its size.
- `[1].as<int32_t>() gives type_error`: a str is no integer. `[0].as<int32_t>() gives 1`.
- `copy by default, the str points not into the input`: the zone holds its own copy.
- `with an offset it stops at 1 of 2`: the first message used one byte, the second byte is still there.
- The exception lines show the input, the limit and the exception that the call threw, one line for each of the six limits.
- `netcom catches these exceptions only in MessageReader and MessageStreamReader and returns a status` is the reason for the exception of this example.
- The last line says that every input ended as described.

## Step 8: Ask for the usage

Run `build/netcom_example_23_msgpack_unpack --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_23_msgpack_unpack [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_23_msgpack_unpack --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Make the limit bigger. Change the array limit in `smallLimit` from `2` to `3` in the construction `msgpack::unpack_limit smallLimit(2, 2, 4, 4, 4, 3)`. The line of `93 01 02 03` then reports `none`, a warning follows on standard error and the exit code is `1`.
2. Read the second message. Call `msgpack::unpack(twoMessages.data(), twoMessages.size(), offset)` once more: with `offset` at 1 it returns the message `02`.
3. Look at a dangling view. Keep `text.via.str.ptr` after the handle goes out of scope and read it: with AddressSanitizer (`-fsanitize=address`) the report shows a use after free. Copy to a `std::string` before the handle ends.

## Where this is used

- `tests/test_ApiMessagePackUnpack.cpp`: every exception, all limit boundaries, the zone and the reference function.
- `message/src/MessageReader.cpp`: the one place of the library that catches the exceptions of unpacking.
- `docs/MESSAGEPACK-API.md`: the unpack rows.
- Lectures: L034 (this example) and L038 (the message boundary).
