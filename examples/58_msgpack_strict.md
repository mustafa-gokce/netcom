# 58 MessagePack Strict

This example shows the conversions of msgpack-c cpp-9.0.0 that succeed on the wrong size: a short array into a tuple
gives a default, a long array loses its tail, a short str into a `std::array<char, 4>` keeps the old bytes, and an
empty array converts into a C array without touching it. It then reads the same arrays with an own adaptor that marks a
reading of the wrong size incomplete instead of throwing, and reads a ledger amount of an older client through a tuple
and through `MessageReader`. Nothing in it throws: `size_equal_only`, the `type_error` of a long array or str and
`container_size_overflow` are cases of `tests/test_ApiMessagePackStrict.cpp`. The program checks itself: every `PASS`
line is a conversion that behaved as expected, a `FAIL` line one that did not, and the exit code is `1` when there is
at least one `FAIL`.

## What you will learn

- The four relaxed conversions of msgpack-c and why each is a silent data error in production.
- How `msgpack::type::size_equal_only` and an own adaptor make them strict.
- Why the pack side cannot write a container above 0xFFFFFFFF elements or bytes, and where a size is narrowed.
- Why money in the ledger never goes through `as<std::tuple>`.

## Before you start

1. Watch lecture L134 "Strict decoding: tuple arity, short arrays, stale tails, size_equal_only" (section S026).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_58_msgpack_strict`.

## Step 1: Run the example

Run `build/netcom_example_58_msgpack_strict`:

```
PASS [1, 2] as std::tuple<int32_t, int32_t, int32_t> gives (1, 2, 0)
PASS [1, 2, 3] as std::tuple<int32_t, int32_t> gives (1, 2)
PASS "ab" into std::array<char, 4> "wxyz" gives "abyz"
PASS [] into int32_t[2] {7, 8} leaves {7, 8}
PASS [1, 2, 3] into the strict reading: complete 1, 2, 3
PASS [1, 2] into the strict reading: incomplete
PASS [1, 2, 3, 4] into the strict reading: incomplete
PASS [1500] as the tuple (amount, currency) gives currency 0: a wrong currency, silently
PASS MessageReader::readArray with 2 fields refuses [1500]
size_equal_only, the type_error of a long array or str and container_size_overflow are checked by netcom_test [ApiMessagePackStrict]
every conversion behaved as expected
```

## Step 2: The relaxed conversions

Open `examples/58_msgpack_strict.cpp` and find `// [1, 2] into a tuple of three`. `as<std::tuple<int32_t, int32_t,
int32_t>>()` of `[1, 2]` gives `(1, 2, 0)`: msgpack-c relaxed the tuple conversion in 2.0.0. Converting into an
existing tuple keeps the old third value instead (the test proves `(1, 2, 7)` for a tuple that held `(7, 7, 7)`). Find
`// [1, 2, 3] into a tuple of two`: the third element is dropped without a word. Find `// "ab" into a std::array<char,
4>`: the str overwrites the first two bytes and the stale `yz` stays. Find `// an empty array converts into a C array`:
nothing is written and nothing fails. A longer array or str than the target throws `type_error`.

## Step 3: Strict with an own adaptor

Find `struct convert<MockStrictReading>`. The adaptor checks the type and the size of the array and the range of every
field before it writes anything, and marks the reading incomplete otherwise. It reports by a flag rather than by
throwing, the way netcom reports a status. msgpack-c's own strict wrapper is `msgpack::type::make_size_equal_only(value)`:
it throws `type_error` when the size of the array or map differs from the size of the target, which for a
`std::vector` is its current size, and it refuses every str, even one of the right length.

## Step 4: The ledger amount

Find `// an older client sends [1500]`. A client that predates the currency field sends `[1500]`. Through a tuple the
currency becomes `0`, a value that the client never sent, and the conversion reports nothing.
`MessageReader::readArray` asks for both fields and refuses the short array, which is the rule of every netcom reader
(L061): fewer fields than the protocol version needs is an error, more fields come from a newer version and stay unread.

## Step 5: Ask for the usage

Run `build/netcom_example_58_msgpack_strict --help`. It prints the usage on the standard output and ends with the exit
code `0`:

```
usage: netcom_example_58_msgpack_strict [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Convert `[1, 2]` into a `std::tuple<int32_t, int32_t, int32_t>` that holds `(7, 7, 7)`: which value has the third?
2. Feed the strict reading `[1, -2, 3]`: why is it incomplete?
3. Read `[1500, 978, true]` with `MessageReader::readArray` and a field count of 2: how many elements come back?

## Where this is used

- `tests/test_ApiMessagePackStrict.cpp`: the arity cases, the stale tail, the C arrays, `size_equal_only`,
  `checked_get_container_size` with `container_size_overflow`, the 32-bit size of `pack_str` and the missing field.
- Lecture: L134 (strict decoding).
