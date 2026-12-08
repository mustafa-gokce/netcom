#!/bin/bash

#
# run_small_limit_test.sh
#
# Build the test executable with the small set of message limits and run every test against it.
#
# The set reaches CMake through the NETCOM_TEST_SMALL_LIMITS environment variable, which selects every small limit at
# once, because the limits depend on each other. Tests that need larger messages skip with a reason.
# CC and CXX select the compilers as CMake reads them.
#
# usage: tools/run_small_limit_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-small-limit}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_small_limit_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  CC and CXX select the compilers as CMake reads them"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
readonly BUILD_DIRECTORY

# configure the tests only, with the small message limits
NETCOM_TEST_SMALL_LIMITS=ON cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug \
    -DNETCOM_BUILD_BINARIES=OFF -DNETCOM_BUILD_TESTS=ON

# build the test executable
cmake --build "${BUILD_DIRECTORY}" --target netcom_test --parallel "${JOBS}"

# run every test in declaration order
"${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console
