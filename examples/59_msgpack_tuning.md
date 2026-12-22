# 59 MessagePack Tuning

This example counts how often msgpack-c cpp-9.0.0 allocates per message while the sizes of its zone, its sbuffer and
its unpacker change at run time. msgpack-c takes that memory from `malloc` and `realloc`, not from `operator new`, so
a counting `operator new` like the one of example 36 would see almost nothing; on Linux the example is linked with the
`--wrap` option of the GNU linker, which sends every call of `malloc` and `realloc` in the example and in the
header-only msgpack-c through a counter. On other platforms it prints a skip line. The program checks itself: the
last line is `PASS` when the counts follow the sizes and the exit code is `1` when they do not.

## What you will learn

- What `MSGPACK_ZONE_CHUNK_SIZE`, `MSGPACK_SBUFFER_INIT_SIZE` and `MSGPACK_UNPACKER_INIT_BUFFER_SIZE` really are:
  defaults that the constructors take at run time.
- How many chunks a zone allocates for one message, and how `zone.clear()` reuses its chunk.
- Why a small sbuffer allocates several times per message.
- How `aligned_zone_size` tells the zone bytes of an object tree before it is copied.

## Before you start

1. Watch lecture L135 "Portability and tuning: char sign on ARM, byte order, zone and buffer sizes" (section S026).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_59_msgpack_tuning`.

## Step 1: Run the example

Run `build/netcom_example_59_msgpack_tuning` (1000 messages per case by default, `--messages 10000` for more):

```
MSGPACK_ZONE_CHUNK_SIZE 8192, MSGPACK_SBUFFER_INIT_SIZE 8192, MSGPACK_UNPACKER_INIT_BUFFER_SIZE 65536, the batch 1088 bytes, its object tree 5411 bytes of zone
fresh zone of 256 bytes: 22.00 allocations per message
fresh zone of 1024 bytes: 6.00 allocations per message
fresh zone of 8192 bytes: 1.00 allocations per message
fresh zone of 65536 bytes: 1.00 allocations per message
cleared zone of 8192 bytes: 0.00 allocations per message
sbuffer of 64 bytes: 6.00 allocations per message
sbuffer of 8192 bytes: 1.00 allocations per message
unpacker of 64 bytes: 2.00 allocations per message
unpacker of 65536 bytes: 2.00 allocations per message
PASS the counts follow the sizes: smaller chunks and buffers allocate more often
```

The batch is a device name and 40 samples; its object tree needs 5411 bytes of zone with 64-bit pointers. The counts
are the same on every run of the same build: they count calls, not time.

## Step 2: Zones

Open `examples/59_msgpack_tuning.cpp` and find `countFreshZones`. Every message is unpacked into a new
`msgpack::zone zone(chunkSize)`. With chunks of 8192 bytes the tree fits into one chunk; with 256 bytes it needs 22
chunks, with 1024 bytes 6. Find `countClearedZone`: one zone that is cleared after every message keeps its chunk and
needs no call at all after the first message. That is what the netcom readers do with the zones they reuse (L079).

## Step 3: Buffers and the unpacker

Find `countBuffers`. An `sbuffer` of 64 bytes grows by `realloc` until the batch fits: 6 calls per message; one of
8192 bytes needs a single `malloc`. Find `countUnpacker`: one unpacker fed message after message needs two calls per
message with either initial size: the zone object that the unpacker makes for the next message, and the first chunk of
that zone.

## Step 4: The sign of char and the byte order

The tuning test `tests/test_ApiMessagePackTuning.cpp` packs `static_cast<char>(0xFF)`: `FF` where char is signed,
`CC FF` where it is not, as on ARM Linux. `tools/run_char_sign_test.sh` builds the tests a second time with
`-funsigned-char` and runs them there. A fleet device and its server agree only when the field is an `int8_t` or a
`uint8_t`. `MSGPACK_ENDIAN_LITTLE_BYTE` and `MSGPACK_ENDIAN_BIG_BYTE` name the order of the host; the wire is
big-endian on every host.

## Step 5: Ask for the usage

Run `build/netcom_example_59_msgpack_tuning --help`. It prints the usage on the standard output and ends with the exit
code `0`. An unknown option or argument prints its reason and the same usage on the standard error and ends with the
exit code `64`. `--csv` prints `case,size,allocations_per_message` lines for the chart of the lecture.

## Try it yourself

1. Add a chunk size of 4096 at the end of the list: how many chunks does the batch need?
2. Make the samples twice as many: which chunk sizes still need one chunk per message?
3. Pack into a `msgpack::sbuffer` of 2048 bytes: how many calls per message?

## Where this is used

- `tests/test_ApiMessagePackTuning.cpp`: the char sign, the byte order, the default sizes, the run-time sizes, the
  minimum reference size of a vrefbuffer, `aligned_zone_size`, the handle operators and `MSGPACK_ASSERT`.
- `tools/run_char_sign_test.sh`: the same tests with an unsigned plain char.
- Lecture: L135 (portability and tuning).
