# 22 MessagePack Pack

This example calls every `pack_*` function of the `msgpack::packer`, shows the buffers that a packer can write to (sbuffer, vrefbuffer, fbuffer and a class of your own) and sends a vrefbuffer as a multipart message without joining its chunks. Binary bytes go to a named file and the screen gets hex text. The program checks every line and ends with the exit code `1` when one differs.

## What you will learn

- The packer calls for every native and fixed width type, and the header-then-body calls for str, bin and ext.
- What happens when an array header says 3 and only 2 values follow.
- How to choose between sbuffer, vrefbuffer, fbuffer and a custom stream.
- How a vrefbuffer becomes the frames of a multipart ZeroMQ message.

## Before you start

1. Watch lecture L033 "Packing: pack(), packer, every pack_* call and the buffer family" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_22_msgpack_pack`.

To build only this example, run `cmake --build build --target netcom_example_22_msgpack_pack`.

## Step 1: Read the packer calls

Open `examples/22_msgpack_pack.cpp`. Find `// pack with the packer into an sbuffer`. A `msgpack::packer<msgpack::sbuffer>` writes into the buffer. Every `pack_*` call writes one value and the helper `printPacked()` prints its bytes and clears the buffer, so one buffer serves every line. Find `// the native signed types`: `pack_char`, `pack_short`, `pack_int`, `pack_long` and `pack_long_long` take the C++ types, `pack_int8` to `pack_uint64` the fixed width types. `pack_int8(100)` is one byte and `pack_uint16(65535)` is `CD FF FF`: the name states the type, the packer still takes the shortest form. `long` has 32 bits on Windows and 64 bits on Linux, so netcom writes only the fixed width types.

Find `// the pack_fix calls`. `pack_fix_uint32(5)` and the type `msgpack::type::fix_uint32` keep their width on the wire (`CE 00 00 00 05`), for a field that a reader expects at a fixed offset.

## Step 2: Read header then body

Find `// a header announces a string`. `pack_str(3)` writes only the header, `pack_str_body("abc", 3)` the bytes. The same holds for `pack_bin` and `pack_ext`. This is how you pack a large payload without copying it into a `std::string` first. `pack_v4raw` writes the raw type of the old specification before 2013, which had no str 8 and no bin; use it only for a peer that still speaks that version. Find `// an array header announces the number of elements`: `pack_array(2)` is a promise, and you must write exactly two values.

## Step 3: Read the wrong count

Find `// a count that is too high swallows the next message`. The example declares an array of 3, writes 2 values and then the next message. The reader takes the first byte of the next message as the third element and prints `[1,2,9]`. Nothing reports the error. The reference decoder finds it when the stream ends early: `python3 tools/msgpack_reference.py --dump` of a file with the bytes `93 01 02` prints `ERROR TRUNCATED at offset 0: fixarray declares 3 objects, 2 bytes left`.

## Step 4: Read the buffer family

Find `// pack a record with a large payload into the sbuffer`. `getRecord()` gives the tuple of the title and a `msgpack::type::raw_ref`, a bin that points at the 200 payload bytes without a copy, and `msgpack::pack()` writes it into every stream. The `sbuffer` is one block of memory that grows, so pointers into it die when it grows. The `vrefbuffer` copies small writes and keeps a *reference* to a large payload, so the payload is not copied: the buffer ends in two chunks. The `fbuffer` writes into a `FILE`. `writeFile()` opens `pack.msgpack` in the directory of the program in binary mode (`"wb"`) and packs the record into it; `getFilePath()` takes the directory from the program path, so `build/netcom_example_22_msgpack_pack` writes `build/pack.msgpack`. The screen gets only hex text, because standard output is a text stream on Windows and would change the byte `0A`. A `zbuffer` would compress the bytes with zlib, which netcom does not link, so it is not used.

The class `CountingStream` is the smallest custom stream: any class with a `write(const char *, size_t)` member works. It is a class in a program source, so `tools/analysis/style_exceptions.txt` lists it as a teaching exception.

## Step 5: Read the multipart send

Find `// send every chunk of the vrefbuffer as one frame`. `vectorBuffer.vector()` and `vector_size()` give the chunks. The example sends each chunk as a frame with `zmq::send_flags::sndmore` on all but the last, over an `inproc` PAIR pair whose endpoint comes from `Endpoint::getInprocEndpoint()`. `zmq::recv_multipart()` receives the frames, with a receive timeout so that a lost message cannot hang the program, and the program joins them to compare with the sbuffer bytes. The chunks were never joined on the sending side. The test `[ApiMessagePackPack]` also packs straight into a `zmq::message_t`.

## Step 6: Run the program

Run `build/netcom_example_22_msgpack_pack` from the source directory. You get:

```
== packer calls
pack_nil                     C0
pack_true                    C3
pack_false                   C2
pack_char 'a'                61
pack_signed_char -5          FB
pack_short -129              D1 FF 7F
pack_int -5                  FB
pack_long -33                D0 DF
pack_long_long -2147483649   D3 FF FF FF FF 7F FF FF FF
pack_unsigned_char 200       CC C8
pack_unsigned_short 300      CD 01 2C
pack_unsigned_int 300        CD 01 2C
pack_unsigned_long 65536     CE 00 01 00 00
pack_unsigned_long_long max  CF FF FF FF FF FF FF FF FF
pack_wchar 'A'               41
pack_int8 100                64
pack_int16 -200              D1 FF 38
pack_int32 -40000            D2 FF FF 63 C0
pack_int64 -1                FF
pack_uint8 200               CC C8
pack_uint16 65535            CD FF FF
pack_uint32 65536            CE 00 01 00 00
pack_uint64 4294967296       CF 00 00 00 01 00 00 00 00
pack_float 1.5               CA 3F C0 00 00
pack_double 1.5              CB 3F F8 00 00 00 00 00 00
== fixed width on the wire
pack_fix_uint8 5             CC 05
pack_fix_uint16 5            CD 00 05
pack_fix_uint32 5            CE 00 00 00 05
pack_fix_uint64 5            CF 00 00 00 00 00 00 00 05
pack_fix_int8 -1             D0 FF
pack_fix_int16 -1            D1 FF FF
pack_fix_int32 -1            D2 FF FF FF FF
pack_fix_int64 -1            D3 FF FF FF FF FF FF FF FF
fix_uint32 5                 CE 00 00 00 05
fix_int16 -1                 D1 FF FF
== header then body
pack_str 3, body             A3 61 62 63
pack_bin 2, body             C4 02 01 02
pack_ext 2 type 7, body      D5 07 0A 0B
pack_v4raw 3, body           A3 61 62 63
pack_array 2, two values     92 01 A1 78
pack_map 1, a pair           81 A1 6B C3
== wrong array count
array of 3 with 2 values, then 9: [1,2,9]
== the buffer family
sbuffer size 209, one contiguous block
vrefbuffer chunks 2
wrote build/pack.msgpack
custom stream calls 5, bytes 209
== multipart send
multipart frames 2, bytes 209
record 92 A5 74 69 74 6C 65 C4 C8 71 71 71 ...
netcom packs with MessageWriter into an sbuffer, the library has no stream class of its own
every pack call wrote the expected bytes
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 7: Understand the output

- Every line of the first three blocks is a call and the bytes it wrote. `pack_int -5` is `FB`, the one byte of the number -5, and `pack_fix_int8 -1` is `D0 FF` although `FF` alone would do.
- `array of 3 with 2 values, then 9: [1,2,9]` is the swallowed message.
- `sbuffer size 209` is the record: 1 byte of array header, 6 of the str `title`, 2 of the bin header and 200 of payload. The custom stream saw the same 209 bytes in 5 calls.
- `vrefbuffer chunks 2` and `multipart frames 2, bytes 209`: the first chunk holds the small headers, the second is the payload by reference.
- `wrote build/pack.msgpack` is the file name. Run `python3 tools/msgpack_reference.py --dump build/pack.msgpack` to see a labelled dump of it: `OK 1 object, 209 bytes`.
- The line before the last says that the stream class belongs to this example: the netcom library has none, its `MessageWriter` packs into an sbuffer.

## Step 8: Ask for the usage

Run `build/netcom_example_22_msgpack_pack --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_22_msgpack_pack [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_22_msgpack_pack --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Change `pack_int8(100)` to `pack_int8(-100)`. The line shows `D0 9C`, standard error shows the warning `Bytes of pack_int8 100 differ, expected 64` and the exit code is `1`.
2. Start the program as `./netcom_example_22_msgpack_pack` from inside the `build` directory. The directory part of the program path is `./` then, so the line says `wrote ./pack.msgpack` and the file is in the working directory.
3. Change the count `pack_array(3)` to `pack_array(2)` in the wrong count step. The text becomes `[1,2]` and the 9 stays in the buffer as the next message.

## Where this is used

- `tests/test_ApiMessagePackPack.cpp`: every `pack_*` call, the buffer family, the multipart send and packing into a `zmq::message_t`.
- `docs/MESSAGEPACK-API.md`: the rows of the packer and the buffers.
- Lectures: L033 (this example), L042 (the message journal) and L077.
