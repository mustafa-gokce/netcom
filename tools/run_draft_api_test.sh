#!/bin/bash

#
# run_draft_api_test.sh
#
# Build the project with the draft API of libzmq and run every test and every example against it.
#
# The switch reaches CMake through the NETCOM_TEST_DRAFT_API environment variable, never through
# -DLET_USE_DRAFT_API=ON, which the normal variable of CMakeLists.txt shadows.
# The capability test then expects draft=1, the draft tests and the draft example are built only in this build.
# CC and CXX select the compilers as CMake reads them.
#
# usage: tools/run_draft_api_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-draft-api}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_draft_api_test.sh [--build-dir DIR]"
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

# configure the project with the draft API
NETCOM_TEST_DRAFT_API=ON cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug

# build the project
cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run every test in declaration order
"${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console

# run every example of the draft build
"${SOURCE_DIRECTORY}/tools/run_examples.sh" "${BUILD_DIRECTORY}"
