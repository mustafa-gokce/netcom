# 60 MessagePack Stream Parser

This example converts a recording, a file of MessagePack records, to JSON lines with `msgpack::parser`, the streaming
parser that `msgpack::unpacker` is built on, and an own visitor that writes every value as JSON the moment the parser
reaches it. No object tree is built: in the self-check the parser holds at most 32784 bytes for records of 450 bytes up
to 1 MB. The same conversion with `msgpack::unpacker` holds the whole record as an object tree in its zone. On Linux the
example is linked with the `--wrap` option of the GNU linker and follows every byte that `malloc`, `realloc` and `free`
hold for the example and for the header-only msgpack-c; on other platforms the self-check prints a skip line. The
program checks itself: every check prints `PASS` or `FAIL` and the exit code is `1` when one fails.

## What you will learn

- How a class derives from `msgpack::parser<VisitorHolder, ReferencedBufferHook>` and supplies `visitor()`,
  `referenced()` and `set_referenced()`.
- How the parser is fed in chunks through `reserve_buffer`, `buffer` and `buffer_consumed`.
- Why a visitor that copies every value lets the parser reuse its buffer, and what `set_referenced(true)` changes.
- How much memory the parser and the unpacker hold for growing records.

## Before you start

1. Watch lecture L136 "The streaming visitor parser, x3 and the Boost adaptors in constant memory" (section S026).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_60_msgpack_stream_parser`.

## Step 1: Run the self-check

Run `build/netcom_example_60_msgpack_stream_parser`. It generates four recordings of 8 records each, a record being a
batch `[sequence, wall time, device, samples]` of 16 to 32768 samples, and converts each one twice, fed in chunks of
4096 bytes:

```
records of 16 samples (450 bytes each, 4208 bytes of JSON): parser peak 16392 bytes, unpacker peak 41160 bytes
records of 512 samples (14894 bytes each, 140464 bytes of JSON): parser peak 32784 bytes, unpacker peak 139504 bytes
records of 4096 samples (125510 bytes each, 1208624 bytes of JSON): parser peak 32784 bytes, unpacker peak 729680 bytes
records of 32768 samples (1037110 bytes each, 10403888 bytes of JSON): parser peak 32784 bytes, unpacker peak 5738072 bytes
PASS the parser and the unpacker write the same JSON text
PASS every record of every recording is converted
PASS the parser stays below 36864 bytes, nine chunks, for every record size
PASS the unpacker grows with the record: it holds the whole record as an object tree
```

Both converters write the same text, compared by its CRC32 and its size. The parser holds two buffers of 16384 bytes
for a moment while it moves the unparsed tail of a chunk into a new one, so its peak is 32784 bytes for every record
that is larger than a chunk. The unpacker holds about five and a half times the bytes of the record.
`--csv` prints the same numbers as `samples_per_record,record_bytes,parser_peak,unpacker_peak` lines for the chart of
the lecture.

## Step 2: Convert a recording

Write a journal with example 29 and convert it:

```
build/netcom_example_29_message_journal write journal.bin 1000
build/netcom_example_60_msgpack_stream_parser journal.bin > journal.jsonl
```

The JSON lines go to the standard output, one line per record, and the report to the standard error:

```
converted 1000 records of 30234 bytes to 54906 bytes of JSON lines, peak 32784 bytes held through malloc
```

The first line of `journal.jsonl` is `[1,1700000000000,1,"9200A56576656E74",2688256418]`: the payload of a journal
record is a bin, which the example writes as a string of hex digits. A fleet recording converts the same way.
A file that ends inside a record ends with the exit code `1`, with an incomplete last line when a part of that record
was written. A byte that is no MessagePack gives the exit code `1` too, and the report names its offset.

## Step 3: The parser and its visitor

Open `examples/60_msgpack_stream_parser.cpp` and find `MockJsonParser`. It derives from
`msgpack::parser<MockJsonParser, MockBufferHook>`; the parser calls `visitor()` for every value and asks `referenced()`
before it reuses or replaces its buffer. `MockJsonVisitor` copies every str, bin and ext into the JSON text, so
`referenced()` stays false and the parser rewinds or replaces its buffer freely. Find `MockJsonWriter::append`: the text
is handed to the output when it reaches 65536 bytes, so only a large str, bin or ext takes it far past that size. A
visitor that keeps a pointer into the buffer must call `set_referenced(true)`: the parser then hands the old buffer to
the hook instead of freeing it, and the hook drops it later with `msgpack::detail::decr_count`. The test
`tests/test_ApiMessagePackParser.cpp` shows that hand-over.

## Step 4: The unpacker for comparison

Find `convertWithUnpacker`. `msgpack::unpacker::next` gives a handle with the object tree of a whole record, which
`writeObject` walks. Its zone grows with the record: it holds the tree and a copy of every str, bin and ext, because the
example gives the unpacker no reference function.

## Step 5: Ask for the usage

Run `build/netcom_example_60_msgpack_stream_parser --help`. It prints the usage on the standard output and ends with
the exit code `0`. An unknown option or argument prints its reason and the same usage on the standard error and ends
with the exit code `64`.

## Try it yourself

1. Run the self-check with `--chunk 65536` and with `--chunk 64`: how does the parser peak follow the chunk?
2. Write a journal of 100000 records with example 29 and convert it: does the peak change?
3. Make `MockJsonVisitor::visit_str` keep a `std::string_view` and set `referenced`: what does the hook receive?

## Where this is used

- `tests/test_ApiMessagePackParser.cpp`: a message fed byte by byte, the referenced hand-over, a bad byte, a short
  message and a stopping visitor.
- `fuzz/fuzz_MsgpackUpstream.cpp`: the fuzz harness of msgpack-c itself, run unchanged by the fuzz job.
- Lecture: L136 (the streaming visitor parser).
