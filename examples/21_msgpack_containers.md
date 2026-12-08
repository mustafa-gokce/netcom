# 21 MessagePack Containers

This example packs strings, binaries, extensions, timestamps, arrays and maps and prints the first bytes of each value. You see how every length is written in the header, where the headers change size and how a timestamp chooses its layout. The program checks every line against the specification and ends with the exit code `1` when one differs.

## What you will learn

- The headers of str, bin, ext, array and map and the sizes at which they grow.
- What an extension is: a type byte and a payload, with the type -1 reserved for the timestamp.
- Why `std::map` gives stable bytes, and why the byte `C1` and a truncated value are refused.

## Before you start

1. Watch lecture L031 "Strings, binary, extensions, timestamps, arrays and maps byte by byte" (section S008).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_21_msgpack_containers`.

To build only this example, run `cmake --build build --target netcom_example_21_msgpack_containers`.

## Step 1: Read the helper

Open `examples/21_msgpack_containers.cpp`. `printPacked()` prints the label, the first 12 bytes of the value and its size. A value of 259 bytes would fill the screen, so a long value ends in `...`. The program checks the shown bytes and the size against the specification and writes a warning to standard error when they differ.

## Step 2: Read the strings and binaries

Find `// a string has its length in the first byte`. A string of up to 31 bytes needs one header byte: `A0` plus the length, so `a` is `A1 61` and 31 letters start with `BF`. From 32 to 255 bytes the header is `D9` and one length byte (str 8), from 256 to 65535 bytes `DA` and two length bytes (str 16), and from 65536 bytes on `DB` and four (str 32). A UTF-8 text is a str whose bytes are the UTF-8 bytes: the letter a-umlaut is `A2 C3 A4`. The specification asks for valid UTF-8, but msgpack-c does not check it, the reader of the application must.

Find `// a binary has no fix form`. A bin always has a header of at least two bytes: `C4` and one length byte up to 255 bytes, `C5` and two up to 65535 bytes, `C6` and four above.

## Step 3: Read the extensions and timestamps

Find `// an extension is a type byte and a payload`. `packer.pack_ext(size, type)` writes the header and `packer.pack_ext_body()` the payload. The sizes 1, 2, 4, 8 and 16 have their own header bytes `D4` to `D8`, other sizes use `C7`. The types 0 to 127 belong to the application, the negative types are reserved for the specification, which uses only -1 so far.

Find `// a timestamp is the extension -1`. The packer takes the shortest layout: 4 bytes when the nanoseconds are 0 and the seconds fit 32 bits, 8 bytes when the nanoseconds fit 30 bits and the seconds 34, and 12 bytes (`C7 0C FF`) otherwise, a time before 1970 among them.

## Step 4: Read the arrays and maps

Find `// an array has its count`. `90` is the empty array, `93` an array of three, 15 elements are still `9F`, and 16 elements need `DC 00 10`. Find `// a map is the count of pairs`. `82` is a map of two pairs; the keys and values follow one after the other. `std::map` writes its keys in sorted order, so the bytes are the same on every run. An `std::unordered_map` would not do that.

## Step 5: Read the refused bytes

Find `// never used byte 0xC1`. `printRefused()` parses the bytes with `msgpack::parse()` and a `null_visitor`, which builds nothing. It returns `false` for the byte `C1` and for the truncated array `92 01`, which announces two elements and has one. The example prints `refused` for both. A decoder must refuse both, and it must also check every length against the bytes that are left before it reads them.

## Step 6: Run the program

Run `build/netcom_example_21_msgpack_containers`. You get:

```
str ""                A0  size 1
str "a"               A1 61  size 2
str of 31 bytes       BF 78 78 78 78 78 78 78 78 78 78 78 ...  size 32
str of 32 bytes       D9 20 78 78 78 78 78 78 78 78 78 78 ...  size 34
str of 255 bytes      D9 FF 78 78 78 78 78 78 78 78 78 78 ...  size 257
str of 256 bytes      DA 01 00 78 78 78 78 78 78 78 78 78 ...  size 259
str of 65536 bytes    DB 00 01 00 00 78 78 78 78 78 78 78 ...  size 65541
str a-umlaut (UTF-8)  A2 C3 A4  size 3
bin empty             C4 00  size 2
bin of 3 bytes        C4 03 01 01 01  size 5
bin of 255 bytes      C4 FF 01 01 01 01 01 01 01 01 01 01 ...  size 257
bin of 256 bytes      C5 01 00 01 01 01 01 01 01 01 01 01 ...  size 259
bin of 65536 bytes    C6 00 01 00 00 01 01 01 01 01 01 01 ...  size 65541
ext 5, 1 byte         D4 05 41  size 3
ext 5, 3 bytes        C7 03 05 41 42 43  size 6
ext -1, 16 bytes      D8 FF 30 31 32 33 34 35 36 37 38 39 ...  size 18
timestamp 1 s         D6 FF 00 00 00 01  size 6
timestamp 1 s 1 ns    D7 FF 00 00 00 04 00 00 00 01  size 10
timestamp -1 s        C7 0C FF 00 00 00 00 FF FF FF FF FF ...  size 15
array empty           90  size 1
array [1, 2.5, "x"]   93 01 CB 40 04 00 00 00 00 00 00 A1 ...  size 13
array of 15           9F 07 07 07 07 07 07 07 07 07 07 07 ...  size 16
array of 16           DC 00 10 07 07 07 07 07 07 07 07 07 ...  size 19
map {a:1, b:2}        82 A1 61 01 A1 62 02  size 7
map of 16 pairs       DE 00 10 00 00 01 01 02 02 03 03 04 ...  size 35
byte C1               refused
truncated 92 01       refused
every value has the bytes of the specification
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 7: Understand the output

- The label, the first bytes and the size of the value on one line.
- `str of 31 bytes` starts with `BF` and has 32 bytes in all, one more than the text. `str of 32 bytes` starts with `D9 20` and has 34 bytes. `str of 65536 bytes` needs the five header bytes `DB 00 01 00 00`.
- `ext -1, 16 bytes` is `D8 FF ...`: the header `D8` of a 16-byte fixext, the type byte `FF` (which is -1 as a signed byte) and then the payload.
- `timestamp 1 s` is `D6 FF 00 00 00 01`, a fixext of 4 bytes. `timestamp 1 s 1 ns` is `D7 FF` and 8 bytes, with the nanoseconds in the high 30 bits of the first 4 payload bytes.
- `byte C1  refused` and `truncated 92 01  refused`: the parser did not accept either.
- The last line says that every value matched the specification.

## Step 8: Ask for the usage

Run `build/netcom_example_21_msgpack_containers --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_21_msgpack_containers [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_21_msgpack_containers --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Pack a string of 65535 bytes. `std::string(65535, 'x')` has the header `DA FF FF`, the last length of str 16; one byte more needs `DB 00 01 00 00`.
2. Pack a map of 15 pairs. `8F` is the last fixmap, 16 pairs need `DE 00 10`, like the array.
3. Pack a `std::unordered_map` with two entries instead of a `std::map`. The bytes of the entries may be in another order with another standard library. That is why netcom packs only ordered maps.

## Where this is used

- `tests/test_ApiMessagePackFormat.cpp`: every header at its boundaries, the UTF-8 rule, truncated input and the golden files.
- `docs/MESSAGEPACK-API.md`: the rows of str, bin, ext, timestamp, array and map.
- Lectures: L031 (this example) and L032 (the Python reference codec that wrote the golden files).
