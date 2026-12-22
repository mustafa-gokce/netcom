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

## Packing

The pack function, the packer and the buffer family, tested in `tests/test_ApiMessagePackPack.cpp` and shown by example 22.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack::pack` | stable | `[ApiMessagePackPack]`, `[ApiMessagePackVersions]` | L033 | 22 |
| `msgpack::packer` | stable | `[ApiMessagePackPack]`, `[ApiMessagePackVersions]` | L033 | 22 |
| `msgpack::packer::pack` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_nil` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_true` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_false` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_char` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_signed_char` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_unsigned_char` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_short` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_unsigned_short` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_int` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_unsigned_int` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_long` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_unsigned_long` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_long_long` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_unsigned_long_long` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_wchar` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_int8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_int16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_int32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_int64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_uint8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_uint16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_uint32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_uint64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_int8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_int16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_int32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_int64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_uint8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_uint16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_uint32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_fix_uint64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_int8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_int16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_int32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_int64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_uint8` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_uint16` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_uint32` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::type::fix_uint64` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_float` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_double` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_str` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_str_body` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_bin` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_bin_body` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_ext` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_ext_body` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_array` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_map` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_v4raw` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::packer::pack_v4raw_body` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer::write` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer::data` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer::size` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer::clear` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::sbuffer::release` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::vector` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::vector_size` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::append_ref` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::append_copy` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::migrate` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::vrefbuffer::clear` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::iovec` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::fbuffer` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack::fbuffer::file` | stable | `[ApiMessagePackPack]` | L033 | - |
| `msgpack::type::raw_ref` | stable | example 22 | L033 | 22 |
| `msgpack::zbuffer` | deprecated | - | L033 | - |

## Unpacking

Unpacking, the object tree, the zone, the limits and the exceptions, tested in `tests/test_ApiMessagePackUnpack.cpp` and shown by example 23. `msgpack::unpack` copies str, bin and ext into the zone by default. The ext limit of `msgpack::unpack_limit` counts the type byte, so `MessageReader` passes the extension size plus one. Without limits a declared count such as `DD FF FF FF FF` makes the zone allocate for every element, which ends in `std::bad_alloc` on a usual machine and stops a sanitizer build.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack::unpack` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object_handle` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object_handle::get` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object_handle::zone` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object::via` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object::type` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object::as` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object::convert` | stable | `[ApiMessagePackUnpack]`, `[ApiMessagePackVersions]` | L034 | 23 |
| `msgpack::object::convert_if_not_nil` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::object::is_nil` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::type::object_type` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::type::nil_t` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::clone` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::zone` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::zone::allocate_align` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::zone::allocate_no_align` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::zone::push_finalizer` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::zone::clear` | stable | `[ApiMessagePackUnpack]` | L034 | - |
| `msgpack::zone::swap` | stable | `[ApiMessagePackUnpack]` | L034 | - |
| `msgpack::unpack_reference_func` | stable | `[ApiMessagePackUnpack]` | L034 | - |
| an object printed with operator<< as JSON-like text | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| two objects compared with operator== by value | stable | `[ApiMessagePackUnpack]` | L034 | 28 |
| `msgpack_version` | stable | `[ApiMessagePackUnpack]` | L034 | - |
| `msgpack::unpack_limit` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::parse_error` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::insufficient_bytes` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::unpack_error` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::array_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::map_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::str_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::bin_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::ext_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::depth_size_overflow` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::type_error` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `MSGPACK_NO_BOOST` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `MSGPACK_DEFAULT_API_VERSION` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack::unpacked` | deprecated | `[ApiMessagePackUnpack]` | L034 | - |

## Streams and visitors

The streaming unpacker and the parse visitor, tested in `tests/test_ApiMessagePackStream.cpp` and shown by example 24. Unlike `msgpack::unpack`, the streaming unpacker references str, bin and ext of any size in its own buffer by default; `next()` hands the zone to the handle, which keeps the referenced buffer alive. A reference function that answers false makes it copy.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack::unpacker` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::unpacker::reserve_buffer` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::unpacker::buffer` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::unpacker::buffer_capacity` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::buffer_consumed` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::unpacker::next` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::unpacker::nonparsed_size` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::nonparsed_buffer` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::parsed_size` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::message_size` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::skip_nonparsed_buffer` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::remove_nonparsed_buffer` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::reset` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::reset_zone` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::release_zone` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::unpacker::flush_zone` | stable | `[ApiMessagePackStream]` | L035 | - |
| `MSGPACK_UNPACKER_INIT_BUFFER_SIZE` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::parse` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::null_visitor` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::null_visitor::visit_ext` | stable | `[ApiMessagePackStream]` | L035 | 24 |
| `msgpack::detail::create_object_visitor` | stable | `[ApiMessagePackStream]` | L035 | - |
| `msgpack::parser` | deprecated | - | L035 | - |

## Declaring types and the standard adaptors

The idioms of the lectures L036 and L037. The library writes its codecs by hand, these macros and adaptors are taught in examples that check their own round trips, so a row names an example instead of a test tag (`tools/run_examples.sh` is their test).

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `MSGPACK_DEFINE` | stable | example 25 | L036 | 25 |
| `MSGPACK_DEFINE_ARRAY` | stable | example 25 | L036 | 25 |
| `MSGPACK_DEFINE_MAP` | stable | example 25 | L036 | 25 |
| `MSGPACK_NVP` | stable | example 25 | L036 | 25 |
| `MSGPACK_BASE` | stable | example 25 | L036 | 25 |
| `MSGPACK_ADD_ENUM` | stable | example 25 | L036 | 25 |
| `std::string` | stable | example 26 | L036 | 26 |
| `std::vector` | stable | example 26 | L036 | 26 |
| `std::array` | stable | example 26 | L036 | 26 |
| `std::list` | stable | example 26 | L036 | 26 |
| `std::forward_list` | stable | example 26 | L036 | 26 |
| `std::deque` | stable | example 26 | L036 | 26 |
| `std::map` | stable | example 26 | L036 | 26 |
| `std::multimap` | stable | example 26 | L036 | 26 |
| `std::set` | stable | example 26 | L036 | 26 |
| `std::multiset` | stable | example 26 | L036 | 26 |
| `std::pair` | stable | example 26 | L036 | 26 |
| `std::tuple` | stable | example 26 | L036 | 26 |
| `std::complex` | stable | example 26 | L036 | 26 |
| `std::optional` | stable | example 26 | L036 | 26 |
| `std::unique_ptr` | stable | example 26 | L036 | 26 |
| `std::shared_ptr` | stable | example 26 | L036 | 26 |
| `std::reference_wrapper` | stable | example 26 | L036 | 26 |
| `std::string_view` | stable | example 26 | L036 | 26 |
| byte vectors std::vector<char>, std::vector<uint8_t> and std::vector<std::byte> as bin | stable | example 26 | L036 | 26 |
| `msgpack::type::ext` | stable | example 26 | L036 | 26 |
| `std::chrono::system_clock::time_point` | stable | example 26 | L036 | 26 |
| `MSGPACK_USE_STD_VARIANT_ADAPTOR` | stable | example 26 | L036 | 26 |
| `std::variant` | stable | example 26 | L036 | 26 |
| `std::unordered_map` | stable | example 26 | L036 | 26 |
| `std::unordered_set` | stable | example 26 | L036 | 26 |
| `std::unordered_multimap` | stable | example 26 | L036 | 26 |
| `std::wstring` | deprecated | - | L036 | - |
| `std::span` | deprecated | - | L036 | - |
| `msgpack::type::array_ref` | deprecated | - | L036 | - |
| `msgpack::type::tuple` | deprecated | - | L036 | - |
| `msgpack::type::variant` | deprecated | - | L036 | - |
| `msgpack::adaptor::convert` | stable | example 27 | L037 | 27 |
| `msgpack::adaptor::as` | stable | example 27 | L037 | 27 |
| `msgpack::adaptor::pack` | stable | example 27 | L037 | 27 |
| `msgpack::adaptor::object_with_zone` | stable | example 27 | L037 | 27 |
| `msgpack::object::with_zone` | stable | example 27 | L037 | 27 |
| `msgpack::object_kv` | stable | example 28 | L037 | 28 |
| the Boost adaptors of msgpack-c (boost::optional, boost::string_ref, boost::string_view, fusion and the Boost variant) | deprecated | - | L037 | - |
| `msgpack::x3_parse` | deprecated | - | L037 | - |
| `MSGPACK_USE_BOOST` | deprecated | - | L037 | - |
| `msgpack::type::define_map` | deprecated | - | L037 | - |

## API versions and legacy names

What the API versions of msgpack-c hold and the names of older releases, tested in `tests/test_ApiMessagePackVersions.cpp` and shown by example 56 (L132). `v1` holds the zone, the buffers, the packer, the handle, the adaptors and its own unpacker; `v2` adds `parse`, the visitors and an `unpack` built on them; `v3` takes `v2` over and moves the offset of an `unpack` that runs out of bytes to where they ended (`92 01`: `0` in v1 and v2, `2` in v3; a parse error leaves it unchanged). A whole double is a float 64 since 7.0.0; 4.1.2 up to 6.1.1 packed it as an integer. The pointer forms `pack(&buffer, value)` and `packer(&buffer)` and the implicit `convert()` without an argument (`int32_t value = object.convert();`) are tested on the rows of `msgpack::pack`, `msgpack::packer` and `msgpack::object::convert`.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `MSGPACK_API_VERSION_NAMESPACE` | stable | example 27 | L132 | 27 |
| `msgpack::v1::unpack` | stable | `[ApiMessagePackVersions]` | L132 | - |
| `msgpack::v2::unpack` | stable | `[ApiMessagePackVersions]` | L132 | - |
| `msgpack::v3::unpack` | stable | `[ApiMessagePackVersions]` | L132 | - |
| `msgpack::v2::parse` | stable | `[ApiMessagePackVersions]` | L132 | 56 |
| `msgpack::v3::parse` | stable | `[ApiMessagePackVersions]` | L132 | 56 |
| `msgpack::parse_return` (internal, read through `msgpack::detail::parse_imp`) | stable | `[ApiMessagePackVersions]` | L132 | - |
| `msgpack::PARSE_STOP_VISITOR` | stable | `[ApiMessagePackVersions]` | L132 | - |
| `operator<<(msgpack::packer &, const msgpack::object &)` | deprecated | `[ApiMessagePackVersions]` | L132 | 56 |
| `operator>>(const msgpack::object &, T &)` | deprecated | `[ApiMessagePackVersions]` | L132 | 56 |
| `msgpack::type::FLOAT` | deprecated | `[ApiMessagePackVersions]` | L132 | 56 |
| `msgpack::type::nil` | deprecated | `[ApiMessagePackVersions]` | L132 | - |
| `MSGPACK_USE_LEGACY_NAME_AS_FLOAT` (does not compile in C++14 or later with cpp-9.0.0) | deprecated | - | L132 | - |
| `MSGPACK_USE_LEGACY_NIL` | deprecated | - | L132 | - |
| `MSGPACK_DISABLE_LEGACY_NIL` | deprecated | - | L132 | - |
| `MSGPACK_DISABLE_LEGACY_CONVERT` | deprecated | - | L132 | - |
| a whole double packed as float 64 (7.0.0), as an integer by 4.1.2 up to 6.1.1 | stable | `[ApiMessagePackVersions]` | L132 | 56 |
