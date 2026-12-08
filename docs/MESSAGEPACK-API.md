# MessagePack API

One row per MessagePack format family and per msgpack-c item that netcom uses. The version is msgpack-c cpp-9.0.0 (the header-only `msgpack-cxx`) with `MSGPACK_DEFAULT_API_VERSION=3` and `MSGPACK_NO_BOOST`. `tools/check_api_coverage.py` reads the tables and checks that every stable row names a test tag that exists on a `TEST_CASE` (or a self-checking example) and that the test files use the item.

Status: stable (tested), deprecated (named by its lecture and not used by netcom, the lecture says why; a test tag on a deprecated row names the test that pins the old name, such as `msgpack::unpacked` being the same type as `msgpack::object_handle`). Test tag: the Catch2 tag of the test file, or the words "example NN" for an example that checks its own round trips and exits with 1 on a mismatch.

## Format families

Every family of the MessagePack specification, with the expected bytes inline and the golden files of `tests/test_data/format/`. The scalar families are shown byte by byte by example 20.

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
