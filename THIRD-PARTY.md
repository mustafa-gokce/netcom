# Third-party sources

netcom builds every dependency from source, each one a git submodule under `dep/` at a pinned commit.
The submodules are never modified: netcom configures them from its own `CMakeLists.txt` and keeps every tracked file
as upstream published it at the commit below. A change of a dependency is a new pin, never a patch inside `dep/`.
Git fetches them from forks under `github.com/mustafa-gokce`, so that netcom still builds when an upstream repository
moves; a fork holds the same commits, and the table names the upstream repository.

| Path | Repository | Pin | Commit | Licence | Built as | Modified |
|------|------------|-----|--------|---------|----------|----------|
| `dep/libzmq` | [zeromq/libzmq](https://github.com/zeromq/libzmq) | v4.3.5 | 622fc6dde99ee172ebaa9c8628d85a7a1995a21d | MPL-2.0 | `libzmq-static` | never |
| `dep/cppzmq` | [zeromq/cppzmq](https://github.com/zeromq/cppzmq) | v4.11.0 | 3bcbd9dad2f57180aacd4b4aea292a74f0de7ef4 | MIT | `cppzmq-static` (headers) | never |
| `dep/msgpack-c` | [msgpack/msgpack-c](https://github.com/msgpack/msgpack-c) | cpp-9.0.0 | e1b8bc889d0c16714fc9236af4b954cbfa182be4 | BSL-1.0 | `msgpack-cxx` (headers) | never |
| `dep/libsodium-cmake` | [robinlinden/libsodium-cmake](https://github.com/robinlinden/libsodium-cmake) | commit | 9b2848dfc1b917a9410f0de9d81059b26cbfaa8d | ISC | `sodium` (C99, static) | never |
| `dep/libsodium-cmake/libsodium` | [jedisct1/libsodium](https://github.com/jedisct1/libsodium) | 1.0.20 | 93a7d0d41fe2e32409b5d00386946f491750b7de | ISC | by the wrapper | never |
| `dep/sqlite-amalgamation` | [rhuijben/sqlite-amalgamation](https://github.com/rhuijben/sqlite-amalgamation) | 3.54.1 | 9332f79cff941b50a01167c74779da90d2226607 | public domain (SQLite), BSD-3-Clause (repository files) | `netcom_sqlite_lib` | never |
| `dep/Catch2` | [catchorg/Catch2](https://github.com/catchorg/Catch2) | v3.7.1 | fa43b77429ba76c462b1898d6cd2f2d7a9416b14 | BSL-1.0 | `Catch2` (tests only) | never |
| `dep/zlib` | [madler/zlib](https://github.com/madler/zlib) | v1.4 | 99623ef7097352da7993ba614161fd6a311e046e | Zlib | `netcom_zlib_lib` (C, static) | never |
| `dep/msgpack-c-c` | [msgpack/msgpack-c](https://github.com/msgpack/msgpack-c) | c-7.0.2 | e17beb371b59459a13b48e166a11e123bda5bf93 | BSL-1.0 | `netcom_msgpack_c_lib` (C99, static), linked by `netcom_fleet_cdevice` and `netcom_test` | never |
| `dep/openpgm` | [steve-o/openpgm](https://github.com/steve-o/openpgm) | release-5-3-128 | cd3456a5c437bb542d9af2a37778ec7941dc05a5 | LGPL-2.1 | `libpgm` by `tools/build_openpgm.sh` (PGM test build only) | never |
| `dep/norm` | [USNavalResearchLaboratory/norm](https://github.com/USNavalResearchLaboratory/norm) | v1.5.9 | a9388f4258802d4e0d9ce8e01ef72a2d4130917d | NRL licence (BSD-style) | `norm` (NORM test build only) | never |
| `dep/norm/protolib` | [USNavalResearchLaboratory/protolib](https://github.com/USNavalResearchLaboratory/protolib) | commit | 702e909945446275f0313846e988612883fca94a | NRL licence (BSD-style) | `protokit` by NORM | never |

## Notes
1. Clone with the submodules of the submodules: `git clone --recurse-submodules https://github.com/mustafa-gokce/netcom.git`, or `git submodule update --init --recursive` in a clone; libsodium is a submodule of its CMake wrapper.
2. libzmq 4.3.5 is under the Mozilla Public License 2.0: its sources stay unmodified and are available at the pinned commit of the upstream repository, and a program that contains libzmq tells its users where that source is (MPL-2.0 section 3.2(a)).
3. libzmq builds with CURVE through libsodium 1.0.20 and without its draft API, unless `LET_USE_DRAFT_API` of `CMakeLists.txt` or the environment variable `NETCOM_TEST_DRAFT_API` turns it on.
4. libsodium-cmake has no tags, so it is pinned by its commit; that commit pins libsodium 1.0.20, whose `configure.ac` states the version.
5. msgpack-c cpp-9.0.0 is used without Boost (`MSGPACK_USE_BOOST` off), so no Boost header or library is in a build.
6. SQLite 3.54.1 is the amalgamation of the SQLite project, compiled by `CMakeLists.txt` of netcom and not through the build file of the repository; only the programs of the case studies link it.
7. Catch2 v3.7.1 builds only with the tests of netcom and is never installed.
8. `python3 tools/check_submodules.py` checks that every gitlink sits at the commit of this table, `python3 tools/check_versions.py` that the versions named here, in `README.md` and in the headers of the submodules agree.
9. zlib 1.4 is under the zlib licence; netcom compiles its sources with `CMakeLists.txt` of netcom, not through the build file of the repository, for the compression of the MessagePack lectures. A consumer that fetches only the submodules of the libraries does not need it.
10. `dep/msgpack-c-c` is the msgpack-c repository at the tag of its C library, c-7.0.2, on the c_master branch beside the C++ library of `dep/msgpack-c`; netcom compiles its five sources with `CMakeLists.txt` of netcom and configures its two generated headers into the build directory, for the fleet device written in C.
11. OpenPGM release-5-3-128 is under the GNU Lesser General Public License 2.1. Only the PGM test build (`NETCOM_TEST_PGM`) links it into libzmq: `tools/build_openpgm.sh` builds it with autotools from a copy of `openpgm/pgm` in the build directory, so the submodule stays unmodified. No default build and no release links it.
12. NORM v1.5.9 and its submodule protolib are under the licence of the U.S. Naval Research Laboratory, a BSD-style licence whose paragraph a source or binary distribution keeps. Only the NORM test build (`NETCOM_TEST_NORM`) builds them, through their own build files; protolib is pinned by the commit that the NORM tag pins.
13. The WebSocket, TLS and VMCI test builds need no submodule: GnuTLS is a system package (`libgnutls28-dev`), the VMCI header comes from open-vm-tools by `tools/fetch_vmci_headers.sh` at a pinned commit and hash into the build directory, and neither is ever committed.
