# 56 MessagePack Versions

This example is for code written against an older msgpack-c. It shows what the API versions v1, v2 and v3 of
msgpack-c cpp-9.0.0 hold, where the offset of an incomplete message ends up, how a whole double is packed since 7.0.0,
and a page of old tutorial code run beside its v3 port. Nothing in it throws: the calls that throw (`unpack` of v1, v2
and v3 on an incomplete message) are cases of `tests/test_ApiMessagePackVersions.cpp`. The program checks itself:
every `PASS` line is a step that behaved as expected, a `FAIL` line is one that did not, and the exit code is `1` when
there is at least one `FAIL`.

## What you will learn

- What lives in the namespaces `msgpack::v1`, `v2` and `v3`, and which one `MSGPACK_DEFAULT_API_VERSION` selects.
- Why the offset after an incomplete message is `0` in v1 and v2 but `2` in v3.
- That `msgpack::parse` answers a `bool`, and that the `parse_return` values behind it are for internal use.
- How to port `msgpack::unpacked`, `operator>>`, the implicit `convert()`, the pointer forms of `pack` and `packer`,
  `operator<<` of the packer and the old `FLOAT` name.
- Why a reader of floats must expect the integer `2` from a peer on msgpack-c 4.1.2 up to 6.1.1.

## Before you start

1. Watch lecture L132 "msgpack-c API versions v1, v2 and v3, and ten years of breaking changes" (section S026).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Build once: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug` and `cmake --build build`.
6. The program of this example is `build/netcom_example_56_msgpack_versions`.

## Step 1: Run the example

Run `build/netcom_example_56_msgpack_versions`:

```
PASS msgpack-c 9.0.0 with API version 3
PASS v2 parse of 92 01: false, offset 2
PASS v3 parse of 92 01: false, offset 2
PASS pack(2.0)  = CB 40 00 00 00 00 00 00 00
PASS pack(2.0f) = CA 40 00 00 00
PASS 02 from a 4.1.2 to 6.1.1 peer: as<double>() gives 2, MessageReader::readDouble refuses it
PASS pack(&buffer) and packer(&buffer) give the bytes of the reference forms: 01 A1 61 80
PASS operator>> gives 1, convert() gives 1, as<int32_t>() gives 1
PASS packer << object gives 93 01 A1 61 80
PASS type::FLOAT is type::FLOAT64 (4), FLOAT32 is 10
the offsets that unpack of versions 1, 2 and 3 leave when it throws are checked by netcom_test [ApiMessagePackVersions]
every step behaved as expected
```

## Step 2: The three namespaces

msgpack-c puts nearly every name into a namespace of its API version, and the selected one is inline. `v1` holds the
object, the zone, the buffers, the packer, the adaptors and its own unpacker. `v2` adds `parse()`, the visitors and
an `unpack` built on `create_object_visitor`, and derives its `object` from the one of `v1`. `v3` takes `v2` over
and changes one rule: the offset (step 3). netcom compiles with `MSGPACK_DEFAULT_API_VERSION=3`, so
`msgpack::object` is `msgpack::v3::object`. This is also why example 27 opens its adaptors with
`MSGPACK_API_VERSION_NAMESPACE(v1)`: the adaptor templates live in `v1`, and the other versions find them there.

## Step 3: The offset rule

Find `// the array 92 01 announces two elements and holds one`. `92 01` is an array of two elements with only the
first one. `parse` of v2 and of v3 answers `false` and leaves the offset at `2`, where the bytes ran out: in a v3
build both names call the same internal step. `unpack` is different, because it throws: v1 and v2 leave the offset at
`0`, v3 sets it to `2` (the breaking change of 3.0.0). After a parse error, such as `92 01 C1`, the offset stays. A
loop that reads several messages from one buffer and catches the exception must know which version it was written for.
The test `[ApiMessagePackVersions][testOffsetRule]` proves the three offsets.

## Step 4: Whole doubles

Find `// a whole double is a float 64`. `pack(2.0)` gives `CB` and eight bytes, `pack(2.0f)` gives `CA` and four
bytes. Releases 4.1.2 up to 6.1.1 packed a double without a fraction as an integer, 7.0.0 reverted it. Find `// a peer
on 4.1.2 up to 6.1.1`: such a peer sends `02` for `2.0`. `as<double>()` converts it, but `MessageReader::readDouble`
of netcom wants the float family and refuses it, as every strict reader does.

## Step 5: Old tutorial code

Find `// the old tutorial packs through pointers`. `msgpack::pack(&buffer, value)` and `packer(&buffer)` still compile
and write the same bytes as the reference forms. Find `// the old tutorial reads`. `msgpack::unpacked` is a typedef of
`msgpack::object_handle`; `object >> value` and `int32_t value = object.convert();` give what `as<int32_t>()` gives.
`packer << object` packs an object tree again, like `msgpack::pack(buffer, object)`. The old name `type::FLOAT` is the
64-bit float (`4`), not the 32-bit one (`10`); a port names `FLOAT32` or `FLOAT64`.

## Step 6: Ask for the usage

Run `build/netcom_example_56_msgpack_versions --help`. It prints the usage on the standard output and ends with the
exit code `0`:

```
usage: netcom_example_56_msgpack_versions [options]
  --help  print this usage text and exit
```

An unknown option or argument prints its reason and the same usage on the standard error and ends with the exit code
`64`.

## Try it yourself

1. Parse `92 01 C1` with `msgpack::parse` and a `null_visitor`: where is the offset afterwards?
2. In a copy of the example, call `msgpack::v1::unpack` on `92 01` inside a try block: which offset does the catch
   block see, and which with `msgpack::v3::unpack`?
3. Port a loop that uses `msgpack::unpacked` and `operator>>` to `object_handle` and `as<T>()`.

## Where this is used

- `tests/test_ApiMessagePackVersions.cpp`: the namespaces, the offsets of the throwing `unpack` of each version,
  four of the five `parse_return` values through `detail::parse_imp`, the legacy calls and the whole doubles.
- Lecture: L132 (the msgpack-c API versions).
