# netcom

Packet Based Networking Library in Plain C++17 with ZeroMQ and MessagePack for Linux and Windows

## Building the project
1. Clone the project with: `git clone https://github.com/mustafa-gokce/netcom.git`
2. Go to the source directory.
3. Populate dependencies: `git submodule update --init --recursive`
4. Every dependency builds from its submodule under `dep/`, [THIRD-PARTY.md](THIRD-PARTY.md) lists them with their pins and licences: libzmq 4.3.5 with CURVE through libsodium 1.0.20, cppzmq 4.11.0, msgpack-c cpp-9.0.0 without Boost, SQLite 3.54.1 and Catch2 v3.7.1.

### Linux
1. Open a terminal.
2. Install the tools, GCC 7 or newer or Clang: `sudo apt install build-essential cmake ninja-build python3 gdb git`
3. Go to the source directory.
4. `mkdir build && cd build`
5. `cmake -S .. -B . -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON`
6. `cmake --build .`
7. Build with Clang in place of the default compiler: `cmake -S .. -B ../build-clang -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_FLAGS=-Wno-unknown-warning-option` and `cmake --build ../build-clang`
8. Build with GCC 7, the oldest compiler of the project: `sudo apt install gcc-7 g++-7` (Ubuntu 20.04 has them), then `cmake -S .. -B ../build-gcc7 -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=gcc-7 -DCMAKE_CXX_COMPILER=g++-7` and `cmake --build ../build-gcc7`

### Windows
1. Install Git, CMake, Python 3 and PowerShell 7 (`winget install Git.Git Kitware.CMake Python.Python.3.12 Microsoft.PowerShell`).
2. Open PowerShell 7 (`pwsh`).
3. Install aqtinstall: `python -m pip install aqtinstall`
4. Install MinGW 7.3.0 64-bit, the only Windows compiler of the project: `python -m aqt install-tool windows desktop tools_mingw qt.tools.win64_mingw730 -O C:\Qt`
5. Install Ninja: `python -m aqt install-tool windows desktop tools_ninja qt.tools.ninja -O C:\Qt`
6. Put MinGW and Ninja on the path of the prompt: `$env:PATH = "C:\Qt\Tools\mingw730_64\bin;C:\Qt\Tools\Ninja;$env:PATH"`
7. Go to the source directory.
8. `mkdir build; cd build`
9. `cmake -S .. -B . -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++`
10. `cmake --build .`
11. Every program links statically, so it starts from any prompt without MinGW on the path.

### Build values
1. The values above the `DO NOT EDIT BELOW` banner of `CMakeLists.txt` are the limits of every message: `MAXIMUM_MESSAGE_SIZE`, `MAXIMUM_FRAME_COUNT`, `MAXIMUM_ARRAY_SIZE`, `MAXIMUM_MAP_SIZE`, `MAXIMUM_STRING_SIZE`, `MAXIMUM_BINARY_SIZE`, `MAXIMUM_EXTENSION_SIZE`, `MAXIMUM_NESTING_DEPTH` and `MAXIMUM_PENDING_REQUESTS`.
2. Both ends of a link build with the same values, they are the contract with the peer.
3. `LET_USE_DRAFT_API` builds libzmq with its draft API, the environment variable `NETCOM_TEST_DRAFT_API=ON` does the same for one configure run.
4. `NETCOM_BUILD_BINARIES` and `NETCOM_BUILD_TESTS` are on in the main project and off when netcom is a subproject.

### As a dependency
1. A CMake project of your own uses netcom as a library with CMake 3.16 or newer and a C++17 compiler; `netcom::settings` requires C++17 of every target that links it, also without `set(CMAKE_CXX_STANDARD 17)` in your project.
2. Add netcom as a git submodule and pin it to a release tag such as `v1.0.0`: `git submodule add https://github.com/mustafa-gokce/netcom.git dep/netcom`, `git -C dep/netcom checkout v1.0.0`, `git add dep/netcom` and `git submodule update --init --recursive`
3. Add the submodule in the `CMakeLists.txt` of your project, so that only the libraries you link are built: `add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/dep/netcom EXCLUDE_FROM_ALL)`
4. Or fetch netcom at a tag without a submodule: `include(FetchContent)`, `FetchContent_Declare(netcom GIT_REPOSITORY https://github.com/mustafa-gokce/netcom.git GIT_TAG <tag> GIT_SHALLOW ON GIT_SUBMODULES "dep/libsodium-cmake;dep/libzmq;dep/cppzmq;dep/msgpack-c")` and `FetchContent_MakeAvailable(netcom)`
5. Build a fetched netcom from a local checkout in place of the download: `-DFETCHCONTENT_SOURCE_DIR_NETCOM=<checkout>`
6. Or install netcom and find it as a package: `cmake --build build`, `cmake --install build --prefix <prefix>`, then `find_package(netcom 1.0 CONFIG REQUIRED)` in your project with `-DCMAKE_PREFIX_PATH=<prefix>`
7. Link `netcom::settings` and every netcom library whose headers the target includes, linking is private everywhere: `target_link_libraries(my_tool PRIVATE netcom::settings netcom::core)`; the other libraries are `netcom::message`, `netcom::transport`, `netcom::security` and `netcom::patterns`. `netcom::settings` brings the thread library and the wrapper targets `netcom::zeromq`, `netcom::messagepack` and `netcom::sodium` with the headers of libzmq, cppzmq, msgpack-c and libsodium.
8. Include the headers through the include directory of `netcom::settings`: `"core/include/Endpoint.h"`, the same line for a submodule, a fetched netcom and an installed package.
9. As a subproject netcom builds no tests and no programs; its libraries build with the flags of your project, without the warning flags of netcom.
10. Build and run the consumer projects of the examples and two generated probes against this checkout: `tools/run_consumers.sh`, on Windows `tools/run_consumers.ps1`

## Run tests
### Linux
1. Open a terminal.
2. Go to the build directory.
3. `./netcom_test --order decl --reporter JUnit::out=test_results_junit.xml --reporter xml::out=test_results.xml --reporter console`
4. Print the capabilities of the linked libzmq and libsodium: `./netcom_test "Capabilities of the build are reported"`
5. Go to the source directory.
6. Run the tests with the small message limits: `tools/run_small_limit_test.sh`
7. Run the tests with the draft API of libzmq: `tools/run_draft_api_test.sh`
8. Run every example of the build directory: `tools/run_examples.sh build`
9. Compare the version numbers of the build files and the submodules: `python3 tools/check_versions.py`
10. Check that every submodule sits at its pin: `python3 tools/check_submodules.py`
11. Install Clang, clang-format 18 and clang-tidy 18 (the versions of Ubuntu 24.04): `sudo apt install clang clang-format clang-tidy`
12. Build and install cppcheck 2.22 into `~/.local/cppcheck-2.22.0`: `tools/analysis/install_cppcheck.sh`
13. Run the layout, comment, idiom, cppcheck and clang-tidy gates: `CPPCHECK=~/.local/cppcheck-2.22.0/bin/cppcheck tools/run_static_analysis.sh build`
14. Run the tests with AddressSanitizer and UndefinedBehaviorSanitizer in `build-sanitizers`: `tools/run_sanitizer_test.sh`
15. Run the tests three times with ThreadSanitizer in `build-thread-sanitizer`: `tools/run_thread_sanitizer_test.sh --repeat 3`
16. Measure the line coverage of every library directory in `build-coverage`: `tools/run_coverage.sh`
17. Fuzz every fuzz target for one minute each in `build-fuzz`: `fuzz/run_fuzzers.sh`, or one target alone: `fuzz/run_fuzzers.sh --seconds 30 fuzz_LedgerMessages`
18. Build and run the consumer projects against this checkout, without the warning flags of netcom: `tools/run_consumers.sh`
19. Run every end-to-end test of the case studies against the build directory: `for script in tests/e2e/*_test.sh; do "${script}" build; done`
20. Run the chaos smokes of the case studies behind the hostile relay: `tests/e2e/ledger_faults_test.sh build --relay wan`, and the same for `ledger_day`, `jobq_once`, `fleet_fanout` and `arena_load`

### Windows
1. Open PowerShell 7 with the path of the build steps.
2. Go to the build directory.
3. `./netcom_test.exe --order decl --reporter JUnit::out=test_results_junit.xml --reporter xml::out=test_results.xml --reporter console`
4. Print the capabilities of the linked libzmq and libsodium: `./netcom_test.exe "Capabilities of the build are reported"`
5. Go to the source directory.
6. Run every example of the build directory: `tools/run_examples.ps1 build`
7. Build and run the consumer projects with MinGW 7.3.0: `tools/run_consumers.ps1`
8. Run every end-to-end test of the case studies against the build directory: `Get-ChildItem tests/e2e -Filter *_test.ps1 | ForEach-Object { & $_.FullName build }`

## Run application
### Linux
1. Open a terminal.
2. Go to the source directory.
3. Pick an example from the index of the examples with their step-by-step guides: [examples/README.md](examples/README.md)
4. Run every example of the build directory: `tools/run_examples.sh build`
5. Run the load driver of a case study at its smoke size: `tools/run_load_test.sh ledger --size smoke --build-dir build`
6. Run a case study by its run book with its start order, metrics, alerts and procedures: [docs/LEDGER.md](docs/LEDGER.md) section 6, [docs/JOBQ.md](docs/JOBQ.md) section 8, [docs/FLEETSCOPE.md](docs/FLEETSCOPE.md) section 15 and [docs/ARENA.md](docs/ARENA.md) section 6
7. Install the key files of a service with owner-only permissions: `tools/deploy_keys.sh STAGING_DIRECTORY KEY_DIRECTORY`
8. Show the multicast lab, a user and network namespace with a dummy NIC, and what its devices send: `tools/multicast_lab.sh show`, `tools/multicast_lab.sh sniff lo -- COMMAND` ([docs/MULTICAST.md](docs/MULTICAST.md))

### Windows
1. Open PowerShell 7 with the path of the build steps.
2. Go to the source directory.
3. Run every example of the build directory: `tools/run_examples.ps1 build`
4. Run the load driver of a case study at its smoke size: `tools/run_load_test.ps1 ledger --size smoke --build-dir build`
5. Install the key files of a service with an access list for the user only: `tools/deploy_keys.ps1 STAGING_DIRECTORY KEY_DIRECTORY`

## Contribution guidelines
Contributions follow the rules below, the layout of the repository and the tools are described in [docs/OVERVIEW.md](docs/OVERVIEW.md).
1. Fork the project.
2. Clone the fork.
3. Create a branch named `username-YYYY.MM.DD-NN`, never commit on the main branch.
4. Group the commits by file and name them as: `FileName: A small comment for the commit` (a header and its source share the name).
5. Codes must not contain any warnings or errors.
6. Every contribution comes with its tests.
7. A contribution must not break the auto tests.
8. Codes must be formatted with: `clang-format --style=file:tools/analysis/clang-format.yaml -i <file>`
9. Codes are plain C++17 without platform branches, platform code lives only in `apps/common/src/posix` and `apps/common/src/windows`.
10. Every library includes only the layers below it: `core` the standard library, `message` MessagePack, `transport` ZeroMQ, `security` libsodium, `patterns` all of them.
11. Codes must be checked with `cppcheck` and `clang-tidy` through `tools/run_static_analysis.sh` and must not contain any warnings.
12. Codes must follow the coding and commenting style of [docs/STYLE.md](docs/STYLE.md), `python3 tools/analysis/check_style.py` checks its countable rules.
13. Push the branch to the fork.
14. Open a pull request.
15. Wait for the tests to pass on Linux and Windows (changes of timing or threads need at least 10 consecutive passing runs).
16. Wait for the approval.

## Contributors
### [mustafa-gokce](https://github.com/mustafa-gokce) - Maintainer, Developer

## License
netcom is free to use for any purpose under the BSD Zero Clause License, without any warranty: see [LICENSE](LICENSE). The libraries under `dep/` keep their own licences, listed in [THIRD-PARTY.md](THIRD-PARTY.md).
