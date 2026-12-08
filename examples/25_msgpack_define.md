# 25 MessagePack Define

This example declares small types with `MSGPACK_DEFINE`, `MSGPACK_DEFINE_ARRAY`, `MSGPACK_DEFINE_MAP`, `MSGPACK_NVP`, `MSGPACK_BASE` and `MSGPACK_ADD_ENUM`, packs them and unpacks them again. It prints the bytes of each form and checks every round trip. The program checks itself: every `PASS` line is a round trip that matched, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- How `MSGPACK_DEFINE` and `MSGPACK_DEFINE_ARRAY` write an array and `MSGPACK_DEFINE_MAP` a map, and what the bytes are.
- The evolution rules: the array form only grows at the end, the map form is a contract of keys.
- How `MSGPACK_NVP` names a key, `MSGPACK_BASE` writes a base class and `MSGPACK_ADD_ENUM` writes an enum, and why the enum accepts a number that no enumerator has.
- Why the library does not use these macros.

## Before you start

1. Watch lecture L036 "Declaring types and the standard adaptors: MSGPACK_DEFINE to std::variant" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_25_msgpack_define`.

To build only this example, run `cmake --build build --target netcom_example_25_msgpack_define`.

## Step 1: Read the types

Open `examples/25_msgpack_define.cpp`. `ArrayPoint` lists `MSGPACK_DEFINE(x, y)`: the type is written as the array `[x, y]` in the order of the list. `ArrayPoint3` uses `MSGPACK_DEFINE_ARRAY`, the same macro under its explicit name. `MapPoint` lists `MSGPACK_DEFINE_MAP(x, y)`: the map `{"x": x, "y": y}`. `NamedPoint` uses `MSGPACK_NVP("px", x)` to choose the key. `DerivedRecord` puts `MSGPACK_BASE(BaseRecord)` first, so its base class is the first element. `ColorType` gets `MSGPACK_ADD_ENUM` and travels as the integer of its underlying type `uint8_t`. Every member has a default value, so a member that a message does not carry keeps a known value.

## Step 2: Read the round trips

In `main()` every block packs a value with `msgpack::pack()`, unpacks it with `msgpack::unpack()`, reads it back with `as<T>()` and gives `printCheck()` the condition: the expected bytes and the equal values. `printCheck()` prints `PASS` or `FAIL`, so the program is its own test.

## Step 3: Read the evolution rules

Find `// an old message with fewer elements`. `ArrayPoint3` adds the member `z` at the end. A message of the old type has two elements. `convert()` fills `x` and `y` and leaves `z` as it was (99): **no error and no warning**. Find `// a new message with more elements`: the old type reads the first two elements and ignores the third. So the array form can only grow at the end, and a reordered or removed member breaks every old reader without a message.

Find `// a map without the new key`. The map form works the same way for a missing key: the member keeps its value. Here the keys are the contract, so you can reorder the members, but you must not rename a key.

Find `// MSGPACK_ADD_ENUM checks only the underlying type`. The byte `63` is the number 99, which no `ColorType` has. The conversion accepts it and gives a `ColorType` with the value 99, so a reader must check the range itself. Example 27 writes an enum adaptor that refuses such a number.

## Step 4: Read why the library does not do this

These macros are short, but they hide the wire format in the member list, they add templates to every type and they cost compile time in every file that includes the type. netcom writes its messages with the writer and reader of `message/`, with limits and no exceptions, and the program prints that reason in its last line but one. This file has an exception by path in `tools/analysis/style_exceptions.txt` for its structs, with its reason.

## Step 5: Run the program

Run `build/netcom_example_25_msgpack_define`. You get:

```
PASS MSGPACK_DEFINE x=1 y=2  92 01 02
PASS array form, old message into the new type z stays 99  z=99
PASS array form, new message into the old type drops z  93 03 04 05
PASS MSGPACK_DEFINE_MAP x=1 y=2  82 A1 78 01 A1 79 02
PASS map form, old message into the new type z stays 99  z=99
PASS MSGPACK_NVP px=7 py=8  82 A2 70 78 07 A2 70 79 08
PASS MSGPACK_BASE and MSGPACK_ADD_ENUM  93 91 05 A2 61 62 02
PASS MSGPACK_ADD_ENUM accepts 99  63
PASS nested vector of points  92 A1 4C 92 92 01 02 92 03 04
netcom writes its messages with MessageWriter and checks them with MessageReader, not with these macros
every round trip matched
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 6: Understand the output

- `MSGPACK_DEFINE x=1 y=2  92 01 02`: an array of two, the numbers as fixints.
- `array form, old message into the new type z stays 99`: the missing element changes nothing.
- `MSGPACK_DEFINE_MAP x=1 y=2  82 A1 78 01 A1 79 02`: a map of two pairs, the keys are the one-letter strings `x` (`A1 78`) and `y`.
- `MSGPACK_NVP px=7 py=8`: the keys are `px` and `py` (`A2 70 78`).
- `MSGPACK_BASE and MSGPACK_ADD_ENUM  93 91 05 A2 61 62 02`: the array of three holds the base class as the array `91 05`, the name `ab` and the enum `GREEN` as `02`.
- `MSGPACK_ADD_ENUM accepts 99  63`: no error for a value outside the enum.
- The last line says that every round trip matched.

## Step 7: Ask for the usage

Run `build/netcom_example_25_msgpack_define --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_25_msgpack_define [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_25_msgpack_define --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Reorder the members of `ArrayPoint` to `MSGPACK_DEFINE(y, x)`. The checks of the array form fail: the bytes are `92 02 01` and `FAIL` appears with the exit code `1`. The array form has no names, so only the order tells which is which.
2. Reorder the keys. Change `MSGPACK_DEFINE_MAP(x, y)` of `MapPoint` to `MSGPACK_DEFINE_MAP(y, x)`. The bytes are `82 A1 79 02 A1 78 01`, so the check of the bytes fails, but the values read back are still right: a map is read by its keys, not by their position.
3. Change the enum. Set `derived.color = ColorType::RED;`. The last byte becomes `01` and the check fails until you change the expected text to `93 91 05 A2 61 62 01` and the expected color to `ColorType::RED`.

## Where this is used

- `docs/MESSAGEPACK-API.md`: the rows of the macros name this example instead of a test tag.
- `examples/26_msgpack_std_adaptors.cpp`: the same round trips for the standard types.
- Lectures: L036 (this example), L040 and L061 (evolution of messages).
