#!/bin/bash

#
# run_thread_sanitizer_test.sh
#
# Build the project with ThreadSanitizer and run every test and every example on it, several times in a row.
#
# The sanitizer flags reach CMake from outside through CMAKE_C_FLAGS and CMAKE_CXX_FLAGS, so libzmq and libsodium run
# instrumented with netcom. CC and CXX select the compilers.
# The suppressions of tools/analysis/tsan-suppressions.txt name third-party frames only, each group with its reason.
# The first report stops the run with a failure, a threading change passes ten runs in a row before it is merged.
#
# usage: tools/run_thread_sanitizer_test.sh [--build-dir DIR] [--repeat N]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-thread-sanitizer}"
REPEAT_COUNT="${REPEAT_COUNT:-1}"
readonly C_COMPILER="${CC:-clang}"
readonly COMPILER="${CXX:-clang++}"
readonly SANITIZER_FLAGS="-fsanitize=thread -fno-omit-frame-pointer"
readonly SUPPRESSIONS_FILE="${SOURCE_DIRECTORY}/tools/analysis/tsan-suppressions.txt"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_thread_sanitizer_test.sh [--build-dir DIR] [--repeat N]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  --repeat N       runs of the tests and the examples in a row (default ${REPEAT_COUNT})"
    echo "  CC and CXX select the compilers (default ${C_COMPILER} and ${COMPILER})"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --repeat) REPEAT_COUNT="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done
readonly BUILD_DIRECTORY
readonly REPEAT_COUNT

# repeat count must be a positive number
if [[ ! "${REPEAT_COUNT}" =~ ^[1-9][0-9]*$ ]]; then
    echo "--repeat needs a positive number, got: ${REPEAT_COUNT}" >&2
    exit 64
fi

# configure the project with the sanitizer flags on C and C++
cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="${C_COMPILER}" -DCMAKE_CXX_COMPILER="${COMPILER}" \
    -DCMAKE_C_FLAGS="${SANITIZER_FLAGS}" -DCMAKE_CXX_FLAGS="${SANITIZER_FLAGS} -Wno-unknown-warning-option"

# build the project
cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run the tests and the examples the given number of times, the first report fails the run
export TSAN_OPTIONS="${TSAN_OPTIONS:-halt_on_error=1:second_deadlock_stack=1:suppressions=${SUPPRESSIONS_FILE}}"
for run in $(seq 1 "${REPEAT_COUNT}"); do
    echo "== run ${run} of ${REPEAT_COUNT}"
    "${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console
    "${SOURCE_DIRECTORY}/tools/run_examples.sh" "${BUILD_DIRECTORY}"
done
echo "thread sanitizer passed: ${REPEAT_COUNT} runs"
