#!/bin/bash

#
# run_char_sign_test.sh
#
# Build the test executable with an unsigned plain char and run the MessagePack tuning tests against it.
#
# x86 compilers give plain char a sign, ARM compilers do not, and msgpack-c packs a char as the integer it holds, so
# the bytes of a char above 127 differ between the two. The script builds the default test executable a second time
# with -funsigned-char in the C and C++ flags of the whole build, the dependencies included, and runs the test cases of
# TEST_FILTER, by default [ApiMessagePackTuning]; it prints a skip line while no test case has the tag.
# CC and CXX select the compilers as CMake reads them, both must know -funsigned-char (GCC and Clang do).
#
# usage: tools/run_char_sign_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-char-sign}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
readonly TEST_FILTER="${TEST_FILTER:-[ApiMessagePackTuning]}"

# print the usage text
print_usage() {
    echo "usage: tools/run_char_sign_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  TEST_FILTER selects the test cases (default ${TEST_FILTER})"
    echo "  CC and CXX select the compilers as CMake reads them"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            if [[ $# -lt 2 ]]; then
                echo "missing value of --build-dir" >&2
                print_usage >&2
                exit 64
            fi
            BUILD_DIRECTORY="$2"
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
readonly BUILD_DIRECTORY

# configure the tests only, with an unsigned plain char everywhere
cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug -DNETCOM_BUILD_BINARIES=OFF \
    -DNETCOM_BUILD_TESTS=ON -DCMAKE_C_FLAGS=-funsigned-char -DCMAKE_CXX_FLAGS=-funsigned-char

# build the test executable
cmake --build "${BUILD_DIRECTORY}" --target netcom_test --parallel "${JOBS}"

# run the selected test cases, a skip line while they do not exist
LISTING="$("${BUILD_DIRECTORY}/netcom_test" --list-tests "${TEST_FILTER}")"
readonly LISTING
if grep -q '^0 matching test cases$' <<< "${LISTING}"; then
    echo "skipped: no test case matches ${TEST_FILTER} yet"
    exit 0
fi
"${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console "${TEST_FILTER}"
