#!/bin/bash

#
# run_libzmq_tests.sh
#
# Build the own tests of libzmq with its draft API and run them, the counts of passed and failed tests end the output.
#
# The script configures dep/libzmq alone in BUILD/libzmq-tests with BUILD_TESTS ON and ENABLE_DRAFTS ON, CURVE comes
# from the builtin TweetNaCl without libsodium; nothing is written into the submodule. The tests run with ctest, each
# up to TEST_TIMEOUT seconds; EXCLUDE_TESTS is a ctest pattern of tests to leave out, empty by default.
#
# usage: tools/run_libzmq_tests.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-libzmq-tests}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
readonly TEST_TIMEOUT="${TEST_TIMEOUT:-120}"
readonly EXCLUDE_TESTS="${EXCLUDE_TESTS:-}"

# print the usage text
print_usage() {
    echo "usage: tools/run_libzmq_tests.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  TEST_TIMEOUT stops a test after that many seconds (default ${TEST_TIMEOUT})"
    echo "  EXCLUDE_TESTS is a ctest pattern of the tests to leave out (default none)"
    echo "  JOBS sets the build and test jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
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
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY
readonly LIBZMQ_DIRECTORY="${BUILD_DIRECTORY}/libzmq-tests"

# configure and build libzmq alone with its tests and its draft API
cmake -S "${SOURCE_DIRECTORY}/dep/libzmq" -B "${LIBZMQ_DIRECTORY}" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_TESTS=ON -DENABLE_DRAFTS=ON -DWITH_LIBSODIUM=OFF -DENABLE_CURVE=ON \
    -DWITH_DOCS=OFF -DENABLE_CPACK=OFF
cmake --build "${LIBZMQ_DIRECTORY}" --parallel "${JOBS}"

# run the tests of libzmq, the summary of ctest names the counts
EXCLUDE_ARGUMENTS=()
if [[ -n "${EXCLUDE_TESTS}" ]]; then
    EXCLUDE_ARGUMENTS=(--exclude-regex "${EXCLUDE_TESTS}")
fi
ctest --test-dir "${LIBZMQ_DIRECTORY}" --parallel "${JOBS}" --timeout "${TEST_TIMEOUT}" --output-on-failure \
    ${EXCLUDE_ARGUMENTS[@]+"${EXCLUDE_ARGUMENTS[@]}"}
