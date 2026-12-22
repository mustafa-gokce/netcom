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
| `std::wstring` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `std::span` | deprecated | - | L036 | - |
| `msgpack::type::array_ref` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::tuple` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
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
| `msgpack::type::define_map` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |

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

## The adaptor catalogue

Every adaptor header of `include/msgpack/v1/adaptor` of msgpack-c cpp-9.0.0 with the lecture that shows it, and the adaptors that L036 did not run (L133). `tests/test_ApiMessagePackCatalogue.cpp` compares the bytes of each with the golden files of `tests/test_data/catalogue/`, which `tools/msgpack_reference.py --catalogue` writes from a table of the C++ value and the MessagePack value; example 57 prints one line per adaptor with its bytes. The wire of netcom uses none of the L133 adaptors: the bytes of a `std::wstring` depend on the platform, the define classes and the base macros tie the bytes to a struct, and the codecs of netcom are written by hand with `MessageWriter` and `MessageReader`.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack/v1/adaptor/adaptor_base.hpp,` the templates convert, as, pack, object and object_with_zone | stable | example 27 | L037 | 27 |
| `msgpack/v1/adaptor/array_ref.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/bool.hpp` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack/v1/adaptor/carray.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/char_ptr.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/complex.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/define.hpp` | stable | `[ApiMessagePackCatalogue]`, example 25 | L133 | 25 |
| `msgpack/v1/adaptor/deque.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/ext.hpp` | stable | `[ApiMessagePackCatalogue]`, example 26 | L133 | 57 |
| `msgpack/v1/adaptor/fixint.hpp` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack/v1/adaptor/float.hpp` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack/v1/adaptor/int.hpp` | stable | `[ApiMessagePackPack]` | L033 | 22 |
| `msgpack/v1/adaptor/list.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/map.hpp` | stable | `[ApiMessagePackCatalogue]`, example 26 | L133 | 57 |
| `msgpack/v1/adaptor/msgpack_tuple.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/nil.hpp` | stable | `[ApiMessagePackUnpack]` | L034 | 23 |
| `msgpack/v1/adaptor/pair.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/raw.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/set.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/string.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/v4raw.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/vector.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/vector_bool.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/vector_char.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/vector_unsigned_char.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/wstring.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp11/array.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/array_char.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp11/array_unsigned_char.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp11/chrono.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/forward_list.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/reference_wrapper.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/shared_ptr.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/timespec.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp11/tuple.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/unique_ptr.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/unordered_map.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp11/unordered_set.hpp` | stable | `[ApiMessagePackCatalogue]`, example 26 | L133 | 57 |
| `msgpack/v1/adaptor/cpp17/array_byte.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp17/byte.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp17/carray_byte.hpp` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack/v1/adaptor/cpp17/optional.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp17/string_view.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp17/variant.hpp` | stable | `[ApiMessagePackCatalogue]`, example 26 | L133 | 57 |
| `msgpack/v1/adaptor/cpp17/vector_byte.hpp` | stable | example 26 | L036 | 26 |
| `msgpack/v1/adaptor/cpp20/span.hpp` (C++20, outside the C++17 floor of the course) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/tr1/unordered_map.hpp` (the TR1 containers of C++03) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/tr1/unordered_set.hpp` (the TR1 containers of C++03) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/boost/fusion.hpp` (MSGPACK_USE_BOOST) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/boost/msgpack_variant.hpp` (MSGPACK_USE_BOOST) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/boost/optional.hpp` (MSGPACK_USE_BOOST) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/boost/string_ref.hpp` (MSGPACK_USE_BOOST) | deprecated | - | L133 | - |
| `msgpack/v1/adaptor/boost/string_view.hpp` (MSGPACK_USE_BOOST) | deprecated | - | L133 | - |
| `msgpack::type::assoc_vector` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::make_array_ref` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::ext_ref` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::v4raw_ref` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::make_tuple` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::define_array` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::make_define_array` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::type::make_define_map` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `MSGPACK_BASE_ARRAY` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `MSGPACK_BASE_MAP` | stable | `[ApiMessagePackCatalogue]` | L133 | - |
| `MSGPACK_USE_DEFINE_MAP` | stable | `[ApiMessagePackCatalogue]` | L133 | - |
| `msgpack::adaptor::object` | stable | `[ApiMessagePackCatalogue]` | L133 | - |
| `msgpack::begin` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `msgpack::end` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| C arrays: int32_t[N] an array, char[N] a str up to the first NUL, uint8_t[N] and std::byte[N] a bin | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| std::array<char, N>, std::array<uint8_t, N> and std::array<std::byte, N> as bin | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| one std::byte as an integer, std::vector<int8_t> as an array, std::vector<bool> one byte per bool | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `std::unordered_multiset` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| `timespec` | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| the width of wchar_t in a std::wstring: 4 bytes on Linux, 2 on Windows | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| a std::variant with msgpack::type::nil_t as its empty alternative, std::monostate without an adaptor | stable | `[ApiMessagePackCatalogue]` | L133 | 57 |
| containers with an allocator of their own | stable | `[ApiMessagePackCatalogue]` | L133 | - |

## Strict decoding

The conversions of msgpack-c that succeed on the wrong size, the strict wrapper and the size limit of the pack side, tested in `tests/test_ApiMessagePackStrict.cpp` and shown by example 58 (L134). netcom never converts a message through `as<std::tuple>` or a fixed array: `MessageReader::readArray` asks for the field count, refuses a shorter array and leaves the fields of a newer protocol unread (L061).

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack/v1/adaptor/size_equal_only.hpp` | stable | `[ApiMessagePackStrict]` | L134 | - |
| `msgpack::type::size_equal_only` | stable | `[ApiMessagePackStrict]` | L134 | - |
| `msgpack::type::make_size_equal_only` | stable | `[ApiMessagePackStrict]` | L134 | - |
| `msgpack/v1/adaptor/check_container_size.hpp` | stable | `[ApiMessagePackStrict]` | L134 | - |
| `msgpack::checked_get_container_size` | stable | `[ApiMessagePackStrict]` | L134 | - |
| `msgpack::container_size_overflow` | stable | `[ApiMessagePackStrict]` | L134 | - |
| the 32-bit size parameters of pack_str, pack_bin, pack_array and pack_map: a size_t cast down at the call writes a wrong header | stable | `[ApiMessagePackStrict]` | L134 | - |
| tuple arity: a short array fills a new std::tuple or msgpack::type::tuple with defaults and keeps the old values of an existing one, a long array loses its tail | stable | `[ApiMessagePackStrict]` | L134 | 58 |
| a short str or bin into std::array<char, N> or std::array<uint8_t, N> keeps the old tail, a long one is a type_error | stable | `[ApiMessagePackStrict]` | L134 | 58 |
| an empty or short array into a C array changes only the front, a long one is a type_error | stable | `[ApiMessagePackStrict]` | L134 | 58 |
| an own adaptor that marks a wrong size instead of throwing | stable | example 58 | L134 | 58 |

## Portability and tuning

The sign of char, the byte order and the sizes of the zone, the buffers and the unpacker, tested in `tests/test_ApiMessagePackTuning.cpp` and shown by example 59 (L135). A plain `char` packs as the integer it holds: `FF` where char is signed (x86 Linux, MinGW) and `CC FF` where it is not (ARM Linux); `tools/run_char_sign_test.sh` runs the tuning tests in a second build with `-funsigned-char`. The macros only hold the defaults: the constructors take the sizes at run time. msgpack-c takes its zones and buffers from `malloc` and `realloc`, not from `operator new`, so example 59 counts the calls through the `--wrap` option of the GNU linker on Linux.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| a plain char packed as a signed or unsigned integer by the char sign of the platform; int8_t and uint8_t fixed | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_ENDIAN_LITTLE_BYTE` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_ENDIAN_BIG_BYTE` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_ZONE_CHUNK_SIZE` | stable | `[ApiMessagePackTuning]` | L135 | 59 |
| `MSGPACK_ZONE_ALIGN` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_SBUFFER_INIT_SIZE` | stable | `[ApiMessagePackTuning]` | L135 | 59 |
| `MSGPACK_VREFBUFFER_REF_SIZE` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_VREFBUFFER_CHUNK_SIZE` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_UNPACKER_RESERVE_SIZE` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_EMBED_STACK_SIZE` (the first reserve of the parse stack only) | stable | `[ApiMessagePackTuning]` | L135 | - |
| `COUNTER_SIZE` (the reference counter at the front of the unpacker buffer) | stable | `[ApiMessagePackTuning]` | L135 | - |
| the run-time sizes: the chunk size of a zone, the initial size of an sbuffer, the reference size (at least 10) and chunk size of a vrefbuffer, the initial size of an unpacker | stable | `[ApiMessagePackTuning]` | L135 | 59 |
| `msgpack::aligned_zone_size` | stable | `[ApiMessagePackTuning]` | L135 | 59 |
| the operators * and -> of msgpack::object_handle | stable | `[ApiMessagePackTuning]`, `[ApiMessagePackUnpack]` | L135 | - |
| `MSGPACK_ASSERT` | stable | `[ApiMessagePackTuning]` | L135 | - |
| `MSGPACK_CHAR_SIGN` (an option of the msgpack-c CMake file that netcom includes; netcom does not set it) | deprecated | - | L135 | - |
| `MSGPACK_32BIT` (an option of the msgpack-c CMake file that netcom includes; netcom does not set it) | deprecated | - | L135 | - |

## The streaming parser and the upstream fuzz harness

The streaming parser with an own visitor, tested in `tests/test_ApiMessagePackParser.cpp` and shown by example 60 (L136). `msgpack::parser<VisitorHolder, ReferencedBufferHook>` is the base of `msgpack::unpacker`: a class that derives from it supplies `visitor()`, `referenced()` and `set_referenced()`, and is fed through `reserve_buffer`, `buffer` and `buffer_consumed`. The parser keeps its state between chunks, so a value is visited once however the bytes arrive; it calls `parse_error` with offsets in its own buffer (4 bytes of reference counter first) and waits for the rest of a short message without a callback. A visitor that keeps pointers into the buffer sets `referenced()`; the parser then hands its old buffer to the hook instead of reusing it and clears the flag. Example 60 converts a recording to JSON lines with a peak of at most 32784 bytes held through `malloc` for records from 450 bytes to 1 MB, where the unpacker with object trees needs 41160 to 5738072 bytes. msgpack-c's own OSS-Fuzz harness runs unchanged in the fuzz job.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack::parser` | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::parser::next` (false on a parse error, a short message and a stopping visitor) | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::parser::reserve_buffer`, `buffer` and `buffer_consumed` of the parser | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::parser::parsed_size` | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::parser::nonparsed_size` | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::null_visitor::referenced` | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::null_visitor::set_referenced` | stable | `[ApiMessagePackParser]` | L136 | 60 |
| the referenced buffer hook of a parser (called with the old buffer while the visitor is referenced) | stable | `[ApiMessagePackParser]` | L136 | - |
| `msgpack::detail::decr_count` (the hook drops its reference, the last one frees the buffer) | stable | `[ApiMessagePackParser]` | L136 | 60 |
| `msgpack::basic_unpacker` (declared in cpp-9.0.0 but never defined) | deprecated | - | L136 | - |

The harness of msgpack-c is no API and has no row: `fuzz/fuzz_MsgpackUpstream.cpp` includes `dep/msgpack-c/fuzz/unpack_pack_fuzzer.cpp` unchanged, `fuzz/make_corpus.py` copies its seed corpus and its two regression inputs to `fuzz/corpus/msgpack_upstream`, and the fuzz job runs it for a minute like every other target.

## Compression

The zbuffer of msgpack-c and netcom's own `Compression` (target `netcom_compression_lib`, alias `netcom::compression`, on zlib 1.4 from `dep/zlib`), tested in `tests/test_ApiMessagePackCompression.cpp` and `tests/test_Compression.cpp` and shown by example 61 (L137). A zbuffer writes a zlib stream of RFC 1950 (`78 DA` at `Z_BEST_COMPRESSION`, `78 9C` at the default); `flush()` ends the stream with `Z_FINISH`, so a write after it throws `std::bad_alloc` until `reset()`. msgpack-c has no inflating counterpart: `Compression::inflate` reads the zlib or the gzip format (RFC 1952, `1F 8B 08`) and refuses with `TOO_LARGE` before the output passes its maximum size. Measured with GCC 9.4: one sample 26 -> 29 bytes, a batch of 100 samples 2603 -> 513, a journal of 1000 strings 12003 -> 66; 64 MiB of zeros deflate to a gzip member of 65250 bytes, refused at 1 MiB. netcom's wire stays uncompressed: compression before encryption leaks the content through the length.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `msgpack::zbuffer` (include `msgpack/zbuffer.hpp`, needs zlib) | stable | `[ApiMessagePackCompression]` | L137 | 61 |
| `msgpack::zbuffer::write` | stable | `[ApiMessagePackCompression]` | L137 | 61 |
| `msgpack::zbuffer::flush` | stable | `[ApiMessagePackCompression]` | L137 | 61 |
| `msgpack::zbuffer::data` | stable | `[ApiMessagePackCompression]` | L137 | 61 |
| `msgpack::zbuffer::size` | stable | `[ApiMessagePackCompression]` | L137 | 61 |
| `msgpack::zbuffer::reset` | stable | example 61 | L137 | 61 |
| `msgpack::zbuffer::release_buffer` | stable | `[ApiMessagePackCompression]` | L137 | - |
| `MSGPACK_ZBUFFER_INIT_SIZE` | stable | `[ApiMessagePackCompression]` | L137 | - |
| `MSGPACK_ZBUFFER_RESERVE_SIZE` | stable | `[ApiMessagePackCompression]` | L137 | - |
| `Compression::CompressionFormatType` (ZLIB, GZIP) | stable | `[Compression]` | L137 | 61 |
| `Compression::deflate` | stable | `[Compression]` | L137 | 61 |
| `Compression::inflate` (TOO_LARGE at the maximum size, TRUNCATED, TRAILING_BYTES, MALFORMED_PAYLOAD) | stable | `[Compression]`, `[ApiMessagePackCompression]` | L137 | 61 |

## msgpack-rpc

netcom's own `RpcMessage` speaks msgpack-rpc (github.com/msgpack-rpc/msgpack-rpc, spec.md), the protocol of Neovim, tested in `tests/test_RpcMessage.cpp` and shown by example 62 (L140). A request is `[0, msgid, method, params]`, a response `[1, msgid, error, result]` with one of error and result nil, a notification `[2, method, params]`; the message id is an unsigned 32-bit integer and the params are an array. netcom's own error in the error slot is `[status, text]`, the form `[type, message]` of Neovim's errors. Measured with Neovim 0.10.4 over STREAM: `nvim_get_api_info` answers in 32101 bytes (259 functions), within the default limits. netcom's programs keep the envelope of `docs/PROTOCOL.md`: it carries a version, message types in ranges per case study and a body that a broker forwards without decoding.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `RpcMessage::RpcRequest`, `RpcMessage::RpcResponse`, `RpcMessage::RpcNotification` (exactly 4, 4 and 3 fields) | stable | `[RpcMessage]` | L140 | 62 |
| `RpcMessage::getRpcMessageType` (from the array header and the first element) | stable | `[RpcMessage]` | L140 | 62 |
| `RpcMessage::getErrorBytes` (a status of netcom as `[status, text]`) | stable | `[RpcMessage]` | L140 | 62 |
| `RpcMessage::RpcStreamReader` (whole messages from a TCP byte stream, a refusal ends the stream) | stable | `[RpcStreamReader]` | L140 | 62 |
| `MessageWriter::writeObject` (a decoded object written whole within the limits) | stable | `[writeObject]` | L140 | - |

## MessagePack in production

Constructed samples of the shapes that production systems put into MessagePack, written by `tools/msgpack_reference.py --production` into `tests/test_data/production/` from the documented layouts and never captured from a running system (L142): a Fluentd Forward message with EventTime (extension 0), a SignalR invocation, Tarantool tuples with a decimal (extension 1) and a UUID (extension 2) and a Salt job. `tests/test_ProductionSamples.cpp` puts netcom on the three choices of the specification for an unknown extension type, see `docs/PROTOCOL.md` section 2.3.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| unknown extension type rejected by a typed reader (the fleet decoder, the money of the ledger) | stable | `[ProductionSamples]` | L142 | - |
| unknown extension type kept as opaque type and bytes (`MessageReader`, `MessageInspector`) | stable | `[ProductionSamples]` | L142 | - |
| unknown extension type forwarded untouched in the body of an envelope | stable | `[ProductionSamples]` | L142 | - |
