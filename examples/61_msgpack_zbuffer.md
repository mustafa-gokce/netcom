# 61 MessagePack Zbuffer

This example compresses MessagePack with `msgpack::zbuffer` of msgpack-c cpp-9.0.0 and inflates it again with netcom's
`Compression`, built on zlib 1.4 from `dep/zlib`. It measures what a metered link gains for one sample, a batch of 100
samples and a journal of 1000 strings, writes the gzip format that a Fluentd peer reads, and refuses an inflate bomb at
a maximum size. The program checks itself: every check prints `PASS` or `FAIL` and the exit code is `1` when one
fails.

## What you will learn

- How a zbuffer takes the bytes of the packer like any stream, and why `flush()` ends its zlib stream.
- Why a single sample grows and a batch shrinks.
- How the zlib format (RFC 1950, `78 DA`) differs from the gzip format (RFC 1952, `1F 8B 08`).
- How `Compression::inflate` refuses a stream before its output passes the maximum size.

## Before you start

1. Watch lecture L137 "Compression with zbuffer and zlib: batches, gzip and inflate bombs" (section S027).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_61_msgpack_zbuffer`.

## Step 1: Run the example

Run `build/netcom_example_61_msgpack_zbuffer`:

```
PASS one sample grows from 26 to 29 bytes
PASS a batch of 100 shrinks from 2603 to 513 bytes
PASS the journal of 1000 strings shrinks from 12003 to 66 bytes, a zlib stream 78 DA
PASS inflating the zlib stream gives the 12003 plain bytes back
PASS after reset the zbuffer writes the same stream again
PASS the gzip member of the journal has 78 bytes and starts 1F 8B 08
PASS an inflate bomb of 65250 bytes that grows to 64 MiB is refused with TOO_LARGE at the cap of 1 MiB
every check passed
```

`--csv` prints `case,plain_bytes,compressed_bytes` lines for the chart of the lecture.

## Step 2: The zbuffer

Open `examples/61_msgpack_zbuffer.cpp` and find `getCompressedBytes`. `msgpack::zbuffer` is not part of
`msgpack.hpp`: it needs `msgpack/zbuffer.hpp` and zlib. It deflates every write and `flush()` finishes the stream with
`Z_FINISH`; the bytes are then in `data()` and `size()`. A write after `flush()` throws `std::bad_alloc`, because the
stream has ended; `reset()` starts a new one in the same memory, and `release_buffer()` hands the memory to the caller,
who frees it with `free`.

## Step 3: What compression gains

A zlib stream costs a two-byte header and a four-byte checksum, so a sample of 26 bytes becomes 29. A batch of 100
samples repeats its sensor names and shrinks to a fifth. The journal repeats one string 1000 times and shrinks to 66
bytes. Batch before you compress.

## Step 4: zlib, gzip and the inflate bomb

Find the calls of `Compression::deflate` and `Compression::inflate`. The same deflate data goes into a zlib stream or a
gzip member; only the header and the trailer differ, and each format is read only as itself. Deflate shrinks a run of
zeros about a thousand times at most, so 64 MiB of zeros take 65250 bytes and a stream of 1 GiB needs about 1 MB.
`inflate` takes a maximum size and stops with `TOO_LARGE` before its output passes it, as `unpack_limit` stops a
MessagePack bomb. netcom's own wire stays uncompressed: compressed before it is encrypted, a message tells its content
through its length.

## Step 5: Ask for the usage

Run `build/netcom_example_61_msgpack_zbuffer --help`. It prints the usage on the standard output and ends with the exit
code `0`. An unknown option or argument prints its reason and the same usage on the standard error and ends with the
exit code `64`.

## Try it yourself

1. Compress at `Z_BEST_SPEED` instead: how large is the journal now?
2. Give the batch a different sensor name per sample: what happens to the ratio?
3. Inflate the bomb with a cap of 128 MiB: what is the status, and how much memory does it take?

## Where this is used

- `message/include/Compression.h`: deflate and inflate in the zlib and the gzip format, with a maximum size.
- `tests/test_Compression.cpp` and `tests/test_ApiMessagePackCompression.cpp`.
- Lecture: L137 (compression); the gzip entries of the Fluentd forwarder of L138.
