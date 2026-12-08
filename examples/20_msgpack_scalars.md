# 20 MessagePack Scalars

This example packs nil, booleans, integers and floats with `msgpack::pack` and prints the bytes of every value in hex, one line each. It also decodes the number 5 in three widths. The program compares each line with the bytes of the MessagePack specification, so you read the format and check it in one run, and it ends with the exit code `1` when a line differs.

## What you will learn

- What the first byte of a MessagePack value tells: its family and often its whole value.
- Why an integer takes the *shortest form* that holds it, and where the forms change (127 and 128, 255 and 256, 65535 and 65536, 2^32, -32 and -33).
- Why a decoder accepts every width: 5 may arrive as `05`, `CC 05` or `D3 00 .. 05`.
- How a float and a double differ on the wire, why `0.1` is not exact and how NaN and infinity look.

## Before you start

1. Watch lecture L030 "The first-byte map: integers, floats, nil and booleans byte by byte" (section S008).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_20_msgpack_scalars`.

To build only this example, run `cmake --build build --target netcom_example_20_msgpack_scalars`.

## Step 1: Read the helper

Open `examples/20_msgpack_scalars.cpp`. `printPacked()` takes a label, the `msgpack::sbuffer` that holds the packed bytes and the bytes that the specification expects. It turns the bytes into upper case hex text with `Utils::getHexText()`, prints one line with `Utils::printLine()`, writes a warning with `Utils::logWarning()` to standard error when the bytes differ and empties the buffer for the next value. `getPaddedLabel()` fills the label column with spaces, so the bytes start in the same column on every line.

## Step 2: Read the integers

Find `// small integers are their own byte`. `msgpack::pack(buffer, 5)` writes the single byte `05`, because the numbers 0 to 127 are *positive fixints*: the byte is the value. The numbers -1 to -32 are *negative fixints* and also one byte (`FF` is -1, `E0` is -32).

Find `// positive integers take the shortest unsigned form`. From 128 on the value needs a header byte: `CC` for one byte, `CD` for two, `CE` for four and `CF` for eight. The packer picks the smallest one, so 255 is `CC FF` and 256 is `CD 01 00`. Numbers are written big endian, the high byte first.

Find `// negative integers below -32`. They use `D0` to `D3`, the signed twins of `CC` to `CF`.

Find `// a decoder accepts every width`. Another encoder may write 5 as `CC 05` or even as the 9 bytes `D3 00 00 00 00 00 00 00 05`. `printDecoded()` unpacks each form with `msgpack::unpack()` (lecture L034 explains it) and reads the value with `as<int64_t>()`: every form gives 5. The shortest form is a rule for the writer, the reader must take every width.

## Step 3: Read the floats

Find `// a float is four bytes and a double is eight bytes`. `2.5F` is `CA 40 20 00 00` and `1.5` is `CB 3F F8 00 00 00 00 00 00`. The bytes are the IEEE 754 bits, big endian. A `double` is never shortened to a `float` by the packer, because that could change the value. Infinity, NaN and `-0.0` are ordinary bit patterns: compare floats by their bits in a test, because NaN is not equal to itself.

## Step 4: Run the program

Run `build/netcom_example_20_msgpack_scalars`. You get one line per value:

```
nil                   C0
false                 C2
true                  C3
0                     00
5                     05
127                   7F
-1                    FF
-32                   E0
128                   CC 80
255                   CC FF
256                   CD 01 00
65535                 CD FF FF
65536                 CE 00 01 00 00
4294967295            CE FF FF FF FF
4294967296            CF 00 00 00 01 00 00 00 00
2^64-1                CF FF FF FF FF FF FF FF FF
-33                   D0 DF
-128                  D0 80
-129                  D1 FF 7F
-32769                D2 FF FF 7F FF
-2^63                 D3 80 00 00 00 00 00 00 00
5 as fixint           05 -> 5
5 as uint 8           CC 05 -> 5
5 as int 64           D3 00 00 00 00 00 00 00 05 -> 5
2.5F                  CA 40 20 00 00
1.5                   CB 3F F8 00 00 00 00 00 00
0.1                   CB 3F B9 99 99 99 99 99 9A
infinity              CB 7F F0 00 00 00 00 00 00
NaN                   CB 7F F8 00 00 00 00 00 00
-0.0                  CB 80 00 00 00 00 00 00 00
every value has the bytes of the specification
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 5: Understand the output

- The first column is the value, the second is the bytes that `msgpack::pack` wrote.
- `nil`, `false` and `true` are `C0`, `C2` and `C3`: one byte each, and no value starts with `C1` because that byte is never used.
- `5` and `127` are the same one byte as their value, `128` needs `CC 80`.
- `5 as uint 8  CC 05 -> 5`: the wider form decodes to the same value.
- `0.1` shows `CB 3F B9 99 99 99 99 99 9A`: the last digit `A` is rounding, `0.1` has no exact binary form.
- `NaN` is `CB 7F F8 00 00 00 00 00 00`, the quiet NaN of the compilers of the course.
- The last line says that no value differed from the specification. The exit code `0` means the same.

## Step 6: Ask for the usage

Run `build/netcom_example_20_msgpack_scalars --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_20_msgpack_scalars [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_20_msgpack_scalars --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Pack the number 200. Add `msgpack::pack(buffer, 200);` and `printPacked("200", buffer, "CC C8", mismatchCount);` before `// every value must have the bytes of the specification`. The line shows `CC C8`.
2. Break a comparison on purpose. Change the expected bytes of `5` from `"05"` to `"CC 05"`. Standard error shows the warning `Bytes of 5 differ, expected CC 05`, the program ends with the warning `Some values differ from the specification` and the exit code is `1`.
3. Pack the number 5 as a double and as a float: `msgpack::pack(buffer, 5.0);` gives `CB 40 14 00 00 00 00 00 00` and `msgpack::pack(buffer, 5.0F);` gives `CA 40 A0 00 00`. The type decides the width, not the value.

## Where this is used

- `tests/test_ApiMessagePackFormat.cpp`: the same families with many more boundaries, and the golden files of `tests/test_data/format/`.
- `docs/MESSAGEPACK-API.md`: one row per format family.
- Lectures: L030 (this example), L031 (strings, containers and timestamps) and L032 (a reference codec in Python).
