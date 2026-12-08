# Third-party sources

netcom builds every dependency from source, each one a git submodule under `dep/` at a pinned commit.
The submodules are never modified: netcom configures them from its own `CMakeLists.txt` and keeps every tracked file
as upstream published it at the commit below. A change of a dependency is a new pin, never a patch inside `dep/`.

| Path | Repository | Pin | Commit | Licence | Built as | Modified |
|------|------------|-----|--------|---------|----------|----------|
| `dep/libzmq` | [zeromq/libzmq](https://github.com/zeromq/libzmq) | v4.3.5 | 622fc6dde99ee172ebaa9c8628d85a7a1995a21d | MPL-2.0 | `libzmq-static` | never |
| `dep/cppzmq` | [zeromq/cppzmq](https://github.com/zeromq/cppzmq) | v4.11.0 | 3bcbd9dad2f57180aacd4b4aea292a74f0de7ef4 | MIT | `cppzmq-static` (headers) | never |
| `dep/msgpack-c` | [msgpack/msgpack-c](https://github.com/msgpack/msgpack-c) | cpp-9.0.0 | e1b8bc889d0c16714fc9236af4b954cbfa182be4 | BSL-1.0 | `msgpack-cxx` (headers) | never |
| `dep/libsodium-cmake` | [robinlinden/libsodium-cmake](https://github.com/robinlinden/libsodium-cmake) | commit | 9b2848dfc1b917a9410f0de9d81059b26cbfaa8d | ISC | `sodium` (C99, static) | never |
| `dep/libsodium-cmake/libsodium` | [jedisct1/libsodium](https://github.com/jedisct1/libsodium) | 1.0.20 | 93a7d0d41fe2e32409b5d00386946f491750b7de | ISC | by the wrapper | never |
| `dep/Catch2` | [catchorg/Catch2](https://github.com/catchorg/Catch2) | v3.7.1 | fa43b77429ba76c462b1898d6cd2f2d7a9416b14 | BSL-1.0 | `Catch2` (tests only) | never |

## Notes
1. Clone with the submodules of the submodules: `git clone --recurse-submodules https://github.com/mustafa-gokce/netcom.git`, or `git submodule update --init --recursive` in a clone; libsodium is a submodule of its CMake wrapper.
2. libzmq 4.3.5 is under the Mozilla Public License 2.0: its sources stay unmodified and are available at the pinned commit of the upstream repository, and a program that contains libzmq tells its users where that source is (MPL-2.0 section 3.2(a)).
3. libzmq builds with CURVE through libsodium 1.0.20 and without its draft API, unless `LET_USE_DRAFT_API` of `CMakeLists.txt` turns it on.
4. libsodium-cmake has no tags, so it is pinned by its commit; that commit pins libsodium 1.0.20, whose `configure.ac` states the version.
5. msgpack-c cpp-9.0.0 is used without Boost (`MSGPACK_USE_BOOST` off), so no Boost header or library is in a build.
6. Catch2 v3.7.1 builds only with the tests of netcom and is never installed.
7. `python3 tools/check_submodules.py` checks that every gitlink sits at the commit of this table, `python3 tools/check_versions.py` that the versions named here, in `README.md` and in the headers of the submodules agree.
