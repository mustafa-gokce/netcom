# 57 MessagePack Adaptor Catalogue

This example packs one sample of every adaptor of msgpack-c cpp-9.0.0 that example 26 did not run: C arrays, the
char pointer, the std::array of the byte types, a single `std::byte`, the vectors of `int8_t` and `bool`, the helper
types of `msgpack::type` (`assoc_vector`, `array_ref`, `ext_ref`, `raw_ref`, `v4raw_ref`, `tuple`, `define_array`,
`define_map`), `MSGPACK_BASE_ARRAY`, `std::wstring`, `std::unordered_multiset`, `timespec` and the nil alternative of a
`std::variant`. It prints one line per adaptor with its bytes, like example 26, and walks an array object with
range-for. The program checks itself: every `PASS` line is an adaptor that gave the expected bytes, a `FAIL` line one
that did not, and the exit code is `1` when there is at least one `FAIL`.

## What you will learn

- How to read a legacy device's POD struct off the wire: `char name[16]` is a str up to the first NUL, a key of
  `uint8_t[32]` a bin of all its bytes, an `int32_t[3]` an array.
- Why `std::array<char, N>` is a bin while `char[N]` is a str, and why one `std::byte` is an integer.
- What the helper types of `msgpack::type` pack, and that `assoc_vector` packs in insertion order but sorts on convert.
- Which adaptors depend on the platform: `std::wstring` with the width of `wchar_t`.
- Why none of them reaches the wire of netcom.

## Before you start

1. Watch lecture L133 "The whole adaptor catalogue: C arrays, char and byte arrays, refs, tuples" (section S026).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_57_msgpack_adaptor_catalogue`.

## Step 1: Run the example

Run `build/netcom_example_57_msgpack_adaptor_catalogue`:

```
PASS int32_t[3] {1, 2, 3}                    93 01 02 03
PASS char[4] "abc"                           A3 61 62 63
PASS char[8] "ab"                            A2 61 62
PASS uint8_t[2] {1, 2}                       C4 02 01 02
PASS std::byte[3] {1, 2, 255}                C4 03 01 02 FF
PASS const char * "hi"                       A2 68 69
PASS std::array<char, 2> {a, b}              C4 02 61 62
PASS std::array<uint8_t, 2> {5, 6}           C4 02 05 06
PASS std::array<std::byte, 2> {7, 8}         C4 02 07 08
PASS std::byte 200                           CC C8
PASS std::vector<int8_t> {1, -1}             92 01 FF
PASS std::vector<bool> {true, false}         92 C3 C2
PASS assoc_vector b 2, a 1                   82 A1 62 02 A1 61 01
PASS array_ref of {1, 2}                     92 01 02
PASS ext_ref type 5 "ab"                     D5 05 61 62
PASS raw_ref "ab"                            C4 02 61 62
PASS v4raw_ref "ab"                          A2 61 62
PASS type::make_tuple(1, "a")                92 01 A1 61
PASS make_define_array(1, "a")               92 01 A1 61
PASS make_define_map("x", 1, "y", 2)         82 A1 78 01 A1 79 02
PASS MSGPACK_BASE_ARRAY header {1}, b 2      92 91 01 02
PASS std::wstring L"ab"                      92 61 62
PASS std::wstring U+1F600, wchar_t of 4      91 CE 00 01 F6 00
PASS std::unordered_multiset {7}             91 07
PASS timespec {1577836800, 0}                D6 FF 5E 0B E1 00
PASS std::variant<nil_t, int32_t> nil        92 00 C0
PASS range-for over [1, 2, 3], sum others    6 0
netcom's wire uses none of them: the bytes of a wstring depend on the platform, the define classes and the base macros tie the bytes to a struct, and its codecs are written by hand
every adaptor gave its bytes
```

On Windows the line of U+1F600 reads `wchar_t of 2` and the bytes `92 CD D8 3D CD DE 00`: two UTF-16 halves.

## Step 2: C arrays and the byte types

Open `examples/57_msgpack_adaptor_catalogue.cpp` and find `// an int array is an array`. `int32_t[3]` packs as an
array of three integers. `char[4] "abc"` packs as a str of three bytes and `char[8] "ab"` as a str of two: the adaptor
stops at the first NUL, so the size of the array never reaches the wire. `uint8_t[2]` and `std::byte[3]` are bin of all
their bytes. Find `// a char pointer is a str`: a `const char *` is a str of its length, and the `std::array` of
`char`, `uint8_t` or `std::byte` is a bin, unlike `std::array<int32_t, N>`, which is an array (example 26).

## Step 3: Scalars and vectors

Find `// one std::byte is an integer`. One `std::byte` of 200 is `CC C8`, the integer it holds. A
`std::vector<int8_t>` is an array (`92 01 FF`), unlike a `std::vector<char>`, which is a bin. A `std::vector<bool>`
packs a whole byte per bool: a bitset of a device belongs in a bin.

## Step 4: The helper types

Find `// an assoc_vector packs in insertion order`. `msgpack::type::assoc_vector` is a vector of pairs that packs as a
map in the order of insertion; converting it back sorts the pairs by key. Find `// the reference types pack what they
point to`: `make_array_ref` packs the vector it refers to (and converts into it), `ext_ref` views the type byte and the
data of an ext, `raw_ref` is a bin and `v4raw_ref` the raw of the old format, which a reader sees as a str. Find
`// the tuple of msgpack`: `msgpack::type::make_tuple` builds the tuple of msgpack-c; `make_define_array` and
`make_define_map` build the classes behind `MSGPACK_DEFINE`. Find `// a record packs its header`:
`MSGPACK_BASE_ARRAY` packs the base as the first element, an array of its own (`92 91 01 02`).

## Step 5: Platform-shaped adaptors and range-for

Find `// a wstring is an array of integers`. `std::wstring` is no str: it is an array of the integers of its
`wchar_t`, with no UTF-8 conversion, and `wchar_t` is 4 bytes on Linux and 2 on Windows. Find `// an
unordered_multiset, a timespec`: a `timespec` is the timestamp extension `D6 FF`, and `msgpack::type::nil_t` is the
empty alternative of a `std::variant` (`92 00 C0`); `std::monostate` has no adaptor and does not compile. Find
`// range-for walks the elements`: `msgpack::begin` and `msgpack::end` let range-for walk the elements of
`via.array` and the pairs of `via.map`; the loop adds the positive integers and counts any other element, 6 and 0
for `[1, 2, 3]`. netcom itself walks with the std algorithms, which is why
`tools/analysis/style_exceptions.txt` names this loop.

## Step 6: Ask for the usage

Run `build/netcom_example_57_msgpack_adaptor_catalogue --help`. It prints the usage on the standard output and ends
with the exit code `0`:

```
usage: netcom_example_57_msgpack_adaptor_catalogue [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Pack a `char name[16]` that holds 16 letters and no NUL: what does the adaptor read?
2. Convert `A2 61 62` into a `std::array<char, 4>` that holds "wxyz" (lecture L134 explains the result).
3. Run `python3 tools/msgpack_reference.py --dump tests/test_data/catalogue/base_map.msgpack`: which key holds the base?

## Where this is used

- `tests/test_ApiMessagePackCatalogue.cpp`: the bytes of every adaptor against `tests/test_data/catalogue/`, the
  `wchar_t` width of the platform, `MSGPACK_BASE_MAP`, `MSGPACK_USE_DEFINE_MAP`, `adaptor::object` and an allocator of
  its own.
- `tools/msgpack_reference.py --catalogue`: the independent writer of the golden files.
- Lecture: L133 (the adaptor catalogue).
