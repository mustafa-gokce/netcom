# 26 MessagePack Standard Adaptors

This example packs one sample of every group of standard types that msgpack-c knows: strings, sequences, maps, sets, pair, tuple and complex, optional, smart pointers and reference wrappers, string_view, byte vectors, time points, extensions, variant and unordered containers. It prints one `PASS` line per group with the bytes of the sample. The program checks itself: every `PASS` line is a round trip that matched, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- Which wire family every standard type uses (array, map, str, bin, nil or an extension).
- The five types that surprise: `std::optional`, `std::variant`, `std::chrono` time points, unordered containers and `std::string_view`.
- Why unordered containers, `wchar_t` and `long` never reach the wire of netcom.
- How to switch on the opt-in `std::variant` adaptor.

## Before you start

1. Watch lecture L036 "Declaring types and the standard adaptors: MSGPACK_DEFINE to std::variant" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_26_msgpack_std_adaptors`.

To build only this example, run `cmake --build build --target netcom_example_26_msgpack_std_adaptors`.

## Step 1: Read the opt-in

Open `examples/26_msgpack_std_adaptors.cpp`. The line above `#include <msgpack.hpp>` is `#define MSGPACK_USE_STD_VARIANT_ADAPTOR`. msgpack-c has the adaptor for `std::variant`, but it is only included when this macro is defined before the first include of `msgpack.hpp`.

## Step 2: Read the sequences, maps and sets

Find `// a string is a str`: `std::string` is the str family. Find `// sequences are arrays`. `std::vector`, `std::array`, `std::list`, `std::forward_list` and `std::deque` all become arrays; reading back needs the same size for `std::array`. Find `// maps and sets keep the order`. A `std::map` becomes a map in the order of its keys, a `std::set` an array in the order of its elements, and `std::multimap` and `std::multiset` keep a repeated key. `std::pair`, `std::tuple` and `std::complex` are arrays of their members.

## Step 3: Read the optional and the pointers

Find `// an optional is nil or its value`. An empty `std::optional` is `C0` and a full one is just its value. This also means that `std::optional<std::optional<int>>` cannot tell the two empty cases apart. A smart pointer works the same way: a null pointer is nil, otherwise the pointee. A `std::reference_wrapper` from `std::cref()` is packed as the value it refers to.

## Step 4: Read the bytes and times

Find `// byte vectors are bin`. `std::vector<char>`, `std::vector<uint8_t>` and `std::vector<std::byte>` are `bin`, unlike `std::vector<int32_t>`, which is an array. A `system_clock::time_point` is the timestamp extension `D6 FF ...`. A `msgpack::type::ext` is an application extension with a type and bytes. A `std::string_view` is read as a view into the zone of the handle, so the handle must live as long as the view.

## Step 5: Read the variant and the unordered map

Find `// a variant is the array [index, value]`. `std::variant<int, std::string>` holding the string is `92 01 A1 61`: the index 1 and the value. Find `// unordered containers of one entry`. With one entry `std::unordered_set` and `std::unordered_multimap` have stable bytes. Find `// an unordered map round trips`. The bytes of an `std::unordered_map` with two entries depend on the standard library, so the example checks only the size and the round trip. This is why netcom never puts an unordered container on the wire. Types such as `wchar_t` and `long` have different sizes on Linux and Windows, so netcom uses the fixed width types; the program prints this reason before its last line. A `std::wstring` is not used at all, because its characters have the width of `wchar_t`.

## Step 6: Run the program

Run `build/netcom_example_26_msgpack_std_adaptors`. You get:

```
PASS std::string                       A3 61 62 63
PASS std::vector<int32_t>              93 01 02 03
PASS std::array<int32_t, 2>            92 04 05
PASS std::list<std::string>            92 A1 61 A1 62
PASS std::forward_list<int32_t>        92 06 07
PASS std::deque<int32_t>               92 07 08
PASS std::map<string, int32_t>         82 A1 61 01 A1 62 02
PASS std::multimap<int32_t, int32_t>   82 01 01 01 02
PASS std::set<int32_t>                 92 01 03
PASS std::multiset<int32_t>            93 01 01 02
PASS std::pair<int32_t, string>        92 01 A1 61
PASS std::tuple<int32_t, double, bool> 93 01 CB 40 04 00 00 00 00 00 00 C3
PASS std::complex<float>               92 CA 3F C0 00 00 CA C0 00 00 00
PASS std::optional empty               C0
PASS std::optional<int32_t> 5          05
PASS std::unique_ptr<int32_t> 9        09
PASS std::shared_ptr null              C0
PASS std::reference_wrapper 9          09
PASS std::string_view                  A3 61 62 63
PASS std::vector<char>                 C4 02 01 02
PASS std::vector<uint8_t>              C4 02 03 04
PASS std::vector<std::byte>            C4 02 05 06
PASS system_clock::time_point          D6 FF 00 00 00 01
PASS msgpack::type::ext                D5 03 78 79
PASS std::variant<int32_t, string>     92 01 A1 61
PASS std::unordered_set one entry      91 07
PASS std::unordered_multimap one       81 01 02
PASS std::unordered_map                bytes depend on the library
netcom sends no unordered container, no wchar_t and no long: their bytes or sizes differ between libraries and platforms
every adaptor group matched
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 7: Understand the output

- Every `PASS` line names a group and shows the bytes of one sample.
- `std::vector<char>` is `C4 02 01 02` (a bin) and `std::vector<int32_t>` is `93 01 02 03` (an array).
- `std::optional empty` is `C0` and `std::optional<int32_t> 5` is `05`.
- `system_clock::time_point` is `D6 FF 00 00 00 01`, one second after the epoch.
- `std::variant<int32_t, string>` is `92 01 A1 61`.
- The last line says that every adaptor group matched.

## Step 8: Ask for the usage

Run `build/netcom_example_26_msgpack_std_adaptors --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_26_msgpack_std_adaptors [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_26_msgpack_std_adaptors --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Break one group on purpose: change the expected bytes of `std::set<int32_t>` from `"92 01 03"` to `"92 03 01"`. The line shows `FAIL` and the exit code is `1`. A set is sorted, so the bytes are `92 01 03`.
2. Remove the line `#define MSGPACK_USE_STD_VARIANT_ADAPTOR` and compile again. The variant lines no longer compile, because the adaptor is not included.
3. Remove the entry `"b"` from the `std::unordered_map` and change the expected size `7` to `4`. With one entry its bytes are stable: `81 A1 61 01` for `{"a": 1}`, so you could compare them like the other groups.

## Where this is used

- `docs/MESSAGEPACK-API.md`: the rows of the standard groups name this example instead of a test tag.
- `examples/25_msgpack_define.cpp`: the macros for your own types.
- Lectures: L036 (this example) and L040.
