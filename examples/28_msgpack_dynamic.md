# 28 MessagePack Dynamic

This example reads a document whose layout the program does not know. It walks the objects by their type, looks up a key, prints the tree for a log, builds objects in a zone and compares and clones them. The program checks itself: every `PASS` line is a round trip that matched, a `FAIL` line is one that did not, and the exit code is `1` when there is at least one `FAIL`. `tools/run_examples.sh` runs it in every CI build, so it is also the test of this topic.

## What you will learn

- How to walk a `msgpack::object` by its `type` and its `via` union.
- How to look up a key in a map object and route by the type of a value.
- How to build an object in a zone and how to print an object for a log.
- Why netcom uses neither the x3 parser nor the Boost adaptors.

## Before you start

1. Watch lecture L037 "Writing adaptors and dynamic objects: strong ids, money, enums and unions" (section S009).
2. Install the build tools once: `sudo apt install build-essential cmake ninja-build python3 git`. The steps of README.md, section "Building the project", also cover Windows with MinGW.
3. Open a terminal and go to the source directory of netcom, the directory that holds `CMakeLists.txt`.
4. If you cloned the repository just now, fetch its submodules once: `git submodule update --init --recursive`
5. Configure the build: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug`
6. Build every program: `cmake --build build`
7. The program of this example is `build/netcom_example_28_msgpack_dynamic`.

To build only this example, run `cmake --build build --target netcom_example_28_msgpack_dynamic`.

## Step 1: Read the document

Open `examples/28_msgpack_dynamic.cpp`. The first block packs a map of four mixed values with the packer: an id, an array of tags, a float and a nested map with a boolean and a nil. The program keeps the bytes in `original` and unpacks them: from here on it knows nothing about the layout.

## Step 2: Read the walker

`getObjectText()` is a `switch` over `object.type`. Scalars give their value, an array walks `via.array.ptr` for `via.array.size` elements and a map walks `via.map.ptr`, whose entries `msgpack::object_kv` have a `key` and a `val`. A recursive call handles the nesting. The `default` case answers `unknown`, so a new type does not crash the walker.

## Step 3: Read the lookup

`getMapValue()` finds the pair with `std::find_if` over the `msgpack::object_kv` entries and returns a pointer to the value of a str key, or `nullptr` when the object is no map or the key is missing. A pointer is the right answer here, because "no value" is part of the contract. The check `route by key` uses the type of the value to decide what to do.

## Step 4: Read the building

Find `// an object can be built in a zone`. `msgpack::object(value, zone)` copies a C++ value into the zone and gives an object. Packing that object gives the same bytes as packing the value, `93 01 02 03`. `msgpack::clone(root)` copies a whole tree into a new handle, and `==` compares two objects by their content.

msgpack-c also has `msgpack::type::variant` and the x3 parser, which read a document into Boost types. Both need Boost, which netcom does not use (`MSGPACK_NO_BOOST`), and the library reads its messages with `MessageReader`; the program prints this before its last line.

## Step 5: Run the program

Run `build/netcom_example_28_msgpack_dynamic`. You get:

```
PASS walk by type                  {id:7,tags:[a,b],ratio:2.50,nested:{ok:true,none:nil}}
PASS print for a log               {"id":7,"tags":["a","b"],"ratio":2.5,"nested":{"ok":true,"none":null}}
PASS route by key                  id 7, missing key found nothing, tags is an array of 2
PASS pack the object again         84 A2 69 64 07 A4 74 61 ...
PASS object built in a zone        93 01 02 03
PASS map built in a zone           {x:1,y:2}
PASS compare and clone             the clone equals the original
netcom reads its messages with MessageReader, and uses neither the x3 parser nor the Boost adaptors, both need Boost
every round trip matched
```

Then run `echo $?` to see the exit code. It prints `0`.

## Step 6: Understand the output

- `walk by type` is the text that the walker built.
- `print for a log` is the stream operator of msgpack: JSON text, with `null` for nil.
- `pack the object again` shows that packing the object gives the original bytes.
- `object built in a zone` shows `93 01 02 03` for the vector of 1, 2 and 3.
- The last line says that every round trip matched.

## Step 7: Ask for the usage

Run `build/netcom_example_28_msgpack_dynamic --help`. It prints the usage on the standard output and ends with the exit code `0`:

```
usage: netcom_example_28_msgpack_dynamic [options]
  --help  print this usage text and exit
```

An unknown option or argument, such as `build/netcom_example_28_msgpack_dynamic --unknown-option`, prints its reason and the same usage on the standard error and ends with the exit code `64`.

## Try it yourself

1. Add a binary to the nested map: change its `packer.pack_map(2)` to `packer.pack_map(3)` and append `packer.pack(std::string("raw"));`, `packer.pack_bin(2);` and `packer.pack_bin_body("ab", 2);`. The walker prints `raw:bin(2)` and the `walk by type` line shows `FAIL`, because its expected text has no such pair.
2. Remove the `default` case of the `switch`. The build stops with `-Wswitch-default`, because every `switch` of the project needs a `default` case.
3. Look up the key `"nested"` and walk only its value with `getObjectText()`. The output is `{ok:true,none:nil}`.

## Where this is used

- `docs/MESSAGEPACK-API.md`: the row of `msgpack::object_kv` names this example.
- `tests/test_ApiMessagePackUnpack.cpp`: the object types, comparing and printing.
- Lectures: L037 (this example) and L074 (logs).
