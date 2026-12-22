# Interop tests and the Python fleet subscriber

`interop_test.py` checks the bytes of netcom against the two Python packages that other programs use to talk to it:
[msgpack](https://pypi.org/project/msgpack/) for MessagePack and [pyzmq](https://pypi.org/project/pyzmq/) for ZeroMQ.
`run_js.sh` and `run_go.sh` check them against the MessagePack of JavaScript and Go (L141), see
[JavaScript and Go](#javascript-and-go).
This directory is the only place of netcom with pip, npm and Go packages. Every other script of `tools/` and `fuzz/`
uses the Python standard library only, and `tools/msgpack_reference.py` is the reference codec of the C++ tests.

## Install the packages

The packages are pinned with the SHA-256 of their files on PyPI, so pip refuses a file that is not one of the pinned
files. Install them in a virtual environment inside the build directory, never into the system Python. The pinned
wheels exist for CPython 3.10 to 3.13 on Linux (x86_64) and Windows (x64).

On Linux:

```
python3 -m venv build/venv
build/venv/bin/pip install --require-hashes -r tools/interop/requirements.txt
```

On Windows with MinGW, in PowerShell:

```
py -3.12 -m venv build\venv
build\venv\Scripts\pip install --require-hashes -r tools\interop\requirements.txt
```

## Run the test

Build netcom first, then give the script the build directory:

```
build/venv/bin/python tools/interop/interop_test.py build
```

It prints the versions under test, one line per case and the counts. Every case is `ok`, `FAILED` with the reason or
`skipped` with the reason. The exit code is `0` when no case failed and `1` when one did or the packages are missing.

## The cases

| Cases | What they check |
|-------|-----------------|
| golden format | Every file of `tests/test_data/format`: pip msgpack decodes the value that the reference names, writes the same bytes where the file is in its shortest form, and refuses every rejected input |
| golden protocol | Every released envelope of `tests/test_data/protocol`: its five fields, its body and its bytes |
| value matrix | The boundary values of integers, lengths, floats, NaN, empty containers, nesting, timestamps in the three layouts and before 1970, an unknown extension type and non-ASCII text, written by one codec and read by the other in both directions |
| python surprises | The behaviour of pip msgpack that a C++ peer must know, see below |
| python features | The options that a Python peer of netcom needs, see below |
| journal | Files of `netcom_example_29_message_journal` read by pip msgpack and `binascii.crc32`; files written by Python read and continued by the example, a torn tail included |
| zeromq REQ/REP | A pyzmq `REQ` socket asks the `ControlServer` of `netcom_example_33_heartbeat_control` for its statistics and sends it a message type that it does not implement |
| zeromq others | `DEALER`/`ROUTER` envelopes, `PUB`/`SUB` topics and CURVE against `netcom_cli` are not written yet, they report `skipped` with the reason |

The golden files tie the three codecs together: the C++ tests prove that msgpack-c reads and writes them, this test
proves that pip msgpack does.

## Python surprises

- A tuple comes back as a list.
- A float 32 of C++ comes back as a Python float, which is a float 64: `0.1f` is read as `0.10000000149011612`.
- `strict_map_key` is on by default and refuses map keys other than `str` and `bytes`, such as integer keys.
- The limits `max_str_len`, `max_bin_len`, `max_array_len`, `max_map_len` and `max_ext_len` refuse a larger object
  with a `ValueError`, like the limits of netcom. `max_buffer_size` of an `Unpacker` raises `BufferFull` instead.
- `ExtType` holds only the types 0 to 127. A reserved type other than the timestamp `-1` needs an `ext_hook`.
- A map with a duplicate key is not an error, the last value wins.
- An integer above 64 bits can not be written, `packb` raises `OverflowError`.

## Python features

- `timestamp=2` reads a timestamp as nanoseconds in an `int`, exact; `timestamp=3` reads a `datetime` in UTC, which
  holds microseconds and drops the last three digits of the nanoseconds; `timestamp=1` reads a `float` of seconds.
- `datetime=True` writes an aware `datetime` as the timestamp extension and refuses a naive one.
- `use_single_float=True` writes every `float` as float 32, the width of a C++ `float`.
- `object_pairs_hook=list` hands over every pair of a map, so a reader sees the duplicate key that a `dict` hides.
- `default=` writes a class of the program: the test writes its `Money` as netcom's money, the extension 1.
- `Unpacker.read_array_header`, `read_map_header` and `skip` route on the header: the test reads the version and the
  message type of every released envelope and skips the request id and the sent time without decoding them.

## JavaScript and Go

`run_js.sh` checks [@msgpack/msgpack](https://www.npmjs.com/package/@msgpack/msgpack) 3.1.3 and
[msgpackr](https://www.npmjs.com/package/msgpackr) 2.1.4 with records off on Node.js 26, `run_go.sh` checks
[vmihailenco/msgpack](https://github.com/vmihailenco/msgpack) v5.4.1 on Go 1.27:

```
tools/interop/run_js.sh build
tools/interop/run_go.sh build
```

The packages are pinned by `js/package-lock.json` and `go/go.sum` with the hash of every file, and installed inside the
build directory: `npm ci` with its install scripts off into `build/interop/js`, the Go module cache, the build cache
and the peer into `build/interop/go`. The downloads and the caches stay out of the source tree and the home directory;
the `go` command keeps its telemetry counters in the configuration directory of the user all the same.

Both scripts call `peer_test.py`, which writes the cases as tagged JSON, runs the peer and checks what it read and
wrote. The cases are the golden files of `tests/test_data/format` and `tests/test_data/fleet` and the value matrix of
`interop_test.py`; the peer reads all of them, refuses every rejected golden file and writes every value of the matrix
again. The reference reads each written message back, and `netcom_cli dump` reads every one whose bytes differ from the
bytes of netcom. Each library runs twice: with its defaults, as a program writes it first, and fixed with the options
that a netcom peer needs. A check that fails for a known reason prints `surprise` with the fix and passes; a check that
fails for another reason prints `FAILED`, and so does a known surprise that no longer happens, so a new version of a
library shows up.

| Value | @msgpack/msgpack | msgpackr | vmihailenco/msgpack |
|-------|------------------|----------|---------------------|
| int 64 above 2^53 | a nearby `Number`; fix `useBigInt64: true` | a `BigInt` | `int64` or `uint64` |
| `Number` above 32 bits written | float 64 with `useBigInt64`; fix: write a `BigInt` | float 64; fix: write a `BigInt` | - |
| `int64` written | - | - | int 64 in 9 bytes; fix `UseCompactInts(true)` |
| timestamp | a `Date` of milliseconds; fix: an extension for `-1` with seconds and nanoseconds | the same, `addExtension` | `time.Time`, exact |
| map keys | an `Object`, an integer key comes back as a string; no option | fix `mapsAsObjects: false` reads a `Map` | `map[string]interface{}` refuses an integer key; fix `SetMapDecoder` with `DecodeUntypedMap`, which panics on an array, a map or a bin as a key |
| map order written | the order of the `Object` | map 16 always; fix `variableMapSize: true` | random; `SetSortMapKeys(true)` sorts, a struct keeps its order |
| bin | `Uint8Array` | `Uint8Array` | `[]byte` |
| unknown extension | `ExtData` | refused; fix `addExtension` per type | refused, `-128` is taken by interned strings; fix `RegisterExtDecoder` per type |
| `21.0` written | the integer `21`; fix `forceIntegerToFloat: true`, integers as `BigInt` | the integer `21`; no option | float 64 |
| `21.0` read | the same `Number` as the integer | the same `Number` as the integer | `float64` |
| `-0.0` written | the integer `0`; fix `forceIntegerToFloat: true`, integers as `BigInt` | the integer `0`; no option | float 64 |
| invalid UTF-8 | other characters without a check, replacement characters in a str above 200 bytes | replacement characters | kept in the `string` |

The whole float is the break that a fleet notices last: netcom reads an integer in the value field of a sample as a
scaled value, so a temperature of `21.0` that a JavaScript program publishes arrives as `0.21` and 21.5 as 21.5.

The shapes add two cases. `vmihailenco/msgpack` reads the fleet sample of netcom into a struct tagged
`msgpack:",as_array"` and writes it back byte for byte with `UseCompactInts(true)`, the array that
`MSGPACK_DEFINE_ARRAY` reads; without `as_array` a struct goes out as a map of its field names. msgpackr with
`useRecords: true` writes a record extension `0x72` followed by the record definition, bytes that only msgpackr reads
and that netcom refuses; with records off it writes maps.

Other languages have their MessagePack libraries as well: Rust [rmp-serde](https://crates.io/crates/rmp-serde), C#
[MessagePack-CSharp](https://github.com/MessagePack-CSharp/MessagePack-CSharp), Java
[msgpack-java](https://github.com/msgpack/msgpack-java) and Ruby [msgpack](https://rubygems.org/gems/msgpack). The
[msgpack-tools](https://github.com/ludocode/msgpack-tools) `json2msgpack` and `msgpack2json` convert on the command line.
The same questions apply to each: integers beyond the native range, the timestamp type, map keys and the struct shape.

## The fleet subscriber

`fleet_subscriber.py` is a client of another language for the fleet case study: it subscribes to the public XPUB of
`netcom_fleet_proxy` or to the last value cache of `netcom_fleet_cache` with pyzmq and reads every message with pip
msgpack alone, no netcom code involved:

```
build/venv/bin/python tools/interop/fleet_subscriber.py tcp://127.0.0.1:5562 site1.
build/venv/bin/python tools/interop/fleet_subscriber.py tcp://127.0.0.1:5564 site1.dev0001. --count 20
build/venv/bin/python tools/interop/fleet_subscriber.py tcp://127.0.0.1:5562 --seconds 10
```

The first argument is the endpoint, the second the topic prefix (empty for every topic). The script decodes the topic
frame, the envelope array `[version, type, request id, sent time, body]` and the body of a `SAMPLE` as
`[sensor kind, sample time as timestamp extension -1, value, quality flags]`, where an integer value is divided by the
factor of its sensor kind. It prints one line per sample with the topic, the UTC time, the sensor, the value and the
flags.

The request id of a publication is the sequence of its topic, so the script counts the gaps of every topic like
netcom's `SequenceTracker`: a jump forward is a gap, sequence 1 after a later one is a restarted publisher, an older one
is a duplicate and is dropped. An envelope of another message type, an unknown sensor kind or a body that does not read
is counted as skipped and never stops the script.

The decoder has the default message limits of netcom (`max_str_len`, `max_bin_len`, `max_array_len`, `max_map_len`,
`max_ext_len` and `MAXMSGSIZE` on the socket), so a hostile peer can not make it allocate more than a netcom program.

It stops after `--count` samples, after `--seconds`, or on Ctrl-C, and then prints the counts: `samples`, `skipped`,
`gaps`, `duplicates`, `restarts` and one `gaps <topic>` line per topic that missed messages. The exit code is `0` when at
least one sample arrived and `1` when none did, the endpoint can not be used or the packages are missing.

## Update a pin

Take the new version and the SHA-256 of its files from `https://pypi.org/pypi/<package>/<version>/json`, replace the
version and the hashes in `requirements.txt`, install them in a new venv and run the test.

For JavaScript, change the version in `js/package.json` and run `npm install --package-lock-only --ignore-scripts` in
a copy of `js/` to write `package-lock.json`. For Go, run `go get github.com/vmihailenco/msgpack/v5@<version>` and
`go mod tidy` in `go/`. Then run the script; a surprise that no longer happens fails until its row in `peer_test.py`
changes.
