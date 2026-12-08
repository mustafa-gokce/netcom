# MessagePack API

One row per MessagePack format family and per msgpack-c item that netcom uses. The version is msgpack-c cpp-9.0.0 (the header-only `msgpack-cxx`) with `MSGPACK_DEFAULT_API_VERSION=3` and `MSGPACK_NO_BOOST`. `tools/check_api_coverage.py` reads the tables and checks that every stable row names a test tag that exists on a `TEST_CASE` (or a self-checking example) and that the test files use the item.

Status: stable (tested), deprecated (named by its lecture and not used by netcom, the lecture says why; a test tag on a deprecated row names the test that pins the old name, such as `msgpack::unpacked` being the same type as `msgpack::object_handle`). Test tag: the Catch2 tag of the test file, or the words "example NN" for an example that checks its own round trips and exits with 1 on a mismatch.

## Format families

Every family of the MessagePack specification, with the expected bytes inline and the golden files of `tests/test_data/format/` (written by `tools/msgpack_reference.py`). The scalar families are shown byte by byte by example 20, the containers by example 21.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| nil (0xC0) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| false (0xC2) and true (0xC3) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| positive fixint (0x00 to 0x7F) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| negative fixint (0xE0 to 0xFF) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| uint 8 (0xCC) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| uint 16 (0xCD) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| uint 32 (0xCE) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| uint 64 (0xCF) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| int 8 (0xD0) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| int 16 (0xD1) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| int 32 (0xD2) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| int 64 (0xD3) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| integers in the shortest form at every boundary | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| integers in a wider form than needed, accepted by the decoder | stable | `[ApiMessagePackFormat]` | L030 | - |
| float 32 (0xCA) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| float 64 (0xCB) | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| NaN, infinity and negative zero compared by their bits | stable | `[ApiMessagePackFormat]` | L030 | 20 |
| first byte map of all 256 values | stable | `[ApiMessagePackFormat]` | L030 | - |
| fixstr (0xA0 to 0xBF) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| str 8 (0xD9) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| str 16 (0xDA) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| str 32 (0xDB) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| str with its UTF-8 rule and the bytes of invalid text | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| bin 8 (0xC4) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| bin 16 (0xC5) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| bin 32 (0xC6) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| fixext 1, 2, 4, 8 and 16 (0xD4 to 0xD8) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| ext 8 (0xC7) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| ext 16 (0xC8) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| ext 32 (0xC9) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| ext types from -128 to 127 and the reserved negative types | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| timestamp 32 (fixext 4, type -1) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| timestamp 64 (fixext 8, type -1) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| timestamp 96 (ext 8, type -1) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| timestamp before 1970 and the invalid lengths and nanoseconds | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| fixarray (0x90 to 0x9F) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| array 16 (0xDC) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| array 32 (0xDD) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| fixmap (0x80 to 0x8F) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| map 16 (0xDE) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| map 32 (0xDF) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| map key types, key order and duplicate keys | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| never used byte (0xC1) | stable | `[ApiMessagePackFormat]` | L031 | 21 |
| truncated input and trailing bytes | stable | `[ApiMessagePackFormat]` | L031 | - |
| golden files written by the Python reference | stable | `[ApiMessagePackFormat]` | L032 | - |
