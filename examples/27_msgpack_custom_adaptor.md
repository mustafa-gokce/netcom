# 27 MessagePack Custom Adaptor

This example writes adaptors for your own types: a strong id, a text that cannot be empty, decimal money as an extension, a UUID as a fixext 16, an enum with a range check and a tagged union. It packs each type, checks the bytes, reads it back and shows that a bad input is refused. The program checks itself: every `PASS` line is a round trip that matched, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- What an adaptor is: the specialisations `convert`, `as`, `pack` and `object_with_zone` of `msgpack::adaptor`.
- Why a type without a default constructor needs `as<>` and not `convert`.
- How to register application extension types (money as extension 1, a UUID as extension 2).
- How to refuse an unknown enum value and an unknown tag.

## Before you start

1. Watch lecture L037 "Writing adaptors and dynamic objects: strong ids, money, enums and unions" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_27_msgpack_custom_adaptor`.

To build only this example, run `cmake --build build --target netcom_example_27_msgpack_custom_adaptor`.

## Step 1: Read the adaptor anatomy

Open `examples/27_msgpack_custom_adaptor.cpp` and find `namespace msgpack`. An adaptor is a specialisation of a template in the namespace `msgpack::adaptor` (inside `MSGPACK_API_VERSION_NAMESPACE(v1)`). `convert<T>` reads an object into an existing `T`. `pack<T>` writes a `T` to any packer. `as<T>` reads an object and returns a `T`, for a type that cannot be created empty. `object_with_zone<T>` builds an object from a `T` in a zone.

## Step 2: Read the strong id and the token

`UserId` wraps a `uint32_t` and travels as an integer: `pack` calls `pack_uint32`, `convert` checks that the object is a positive integer that fits. `Token` is a class without a default constructor, so only `as<Token>` can build it, and it refuses an empty string with `throw msgpack::type_error()`.

## Step 3: Read the money

`Money` is the extension type 1 with 11 bytes: the three letters of the currency and the minor units as a big endian 64-bit number. `pack_ext(11, 1)` writes the header `C7 0B 01` and `pack_ext_body()` the payload in two calls. `convert` refuses any other extension type or size and reads the units with `std::accumulate`, the highest byte first. EUR 12.34 is the units 1234, which is `00 00 00 00 00 00 04 D2`.

`Uuid` is the extension type 2 with exactly 16 bytes, so the packer picks the header `D8 02` of a fixext 16: no length byte at all.

## Step 4: Read the enum and the union

`convert<ModeType>` accepts only the known modes 1, 2 and 3, `UNKNOWN` (0) and 4 are refused. This is the difference to `MSGPACK_ADD_ENUM` of example 25, which accepts any number of the underlying type. `Command` is the array `[tag, payload]`: the tag 0 has a number, the tag 1 a text and any other tag is refused.

## Step 5: Read the refusals

`getRejection()` converts bytes to the type that a `TargetType` names and catches the `type_error`. The adaptors throw because the interface of msgpack-c wants it, and the example catches to show the refusal; the templates, the throws, the types and the catch are listed with their reasons in `tools/analysis/style_exceptions.txt`. The library does neither: its reader checks the bytes itself and returns a status, which the program prints before its last line.

## Step 6: Run the program

Run `build/netcom_example_27_msgpack_custom_adaptor`. You get:

```
PASS UserId 300                      CD 01 2C
PASS Token abc                       A3 61 62 63
PASS Token empty is refused          A0
PASS Money EUR 1234 as ext 1         C7 0B 01 45 55 52 00 00 00 00 00 00 04 D2
PASS Money USD -5                    C7 0B 01 55 53 44 FF FF FF FF FF FF FF FB
PASS Money of 2 bytes is refused     D5 01 45 55
PASS Uuid as fixext 16 type 2        D8 02 00 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E 0F
PASS ModeType RUNNING                02
PASS ModeType 4 is refused           04
PASS Command tag 0 number -7         92 00 F9
PASS Command tag 1 text go           92 01 A2 67 6F
PASS Command tag 2 is refused        92 02 01
PASS object_with_zone UserId 7       positive integer 7
netcom reads its messages with MessageReader, which returns a status instead of throwing
every round trip matched
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 7: Understand the output

- `UserId 300  CD 01 2C`: a plain integer on the wire.
- `Token empty is refused  A0`: the empty str is a valid MessagePack value, but not a valid token.
- `Money EUR 1234 as ext 1  C7 0B 01 45 55 52 ...`: `45 55 52` are the letters EUR.
- `Money USD -5` ends in `FF FB`: minus 5 as a two's complement number.
- `Uuid as fixext 16 type 2  D8 02 00 01 ...`: the header and the sixteen bytes.
- `Money of 2 bytes is refused`, `ModeType 4 is refused  04` and `Command tag 2 is refused  92 02 01` show the refusals.
- `object_with_zone UserId 7` builds the object of a strong id in a zone.

## Step 8: Ask for the usage

Run `build/netcom_example_27_msgpack_custom_adaptor --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_27_msgpack_custom_adaptor [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_27_msgpack_custom_adaptor --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Allow the mode 4: change `static_cast<uint64_t>(ModeType::FAILED)` in the range check of `convert<ModeType>` to `4`. The line `ModeType 4 is refused` becomes `FAIL` and the exit code is `1`.
2. Add a tag 2 with a `bool` payload to `Command`: extend `convert` and `pack` and check the bytes `92 02 C3`.
3. Change the minor units from 1234 to 1235 in `euros.minorUnits = 1234;`. The bytes end in `04 D3` and the check fails, because the expected text still says `04 D2`.

## Where this is used

- `docs/MESSAGEPACK-API.md`: the rows of the adaptors name this example instead of a test tag.
- `examples/28_msgpack_dynamic.cpp`: reading a document of unknown layout.
- Lectures: L037 (this example) and L061.
