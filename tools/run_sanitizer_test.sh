#!/bin/bash

#
# run_sanitizer_test.sh
#
# Build the project with AddressSanitizer and UndefinedBehaviorSanitizer and run every test and every example on it.
#
# The sanitizer flags reach CMake from outside through CMAKE_C_FLAGS and CMAKE_CXX_FLAGS, so libzmq, libsodium and
# SQLite are instrumented with netcom. CC and CXX select the compilers.
# The first sanitizer report stops the program with a failure, LeakSanitizer reports every leak at exit.
#
# usage: tools/run_sanitizer_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-sanitizers}"
readonly C_COMPILER="${CC:-clang}"
readonly COMPILER="${CXX:-clang++}"
readonly SANITIZER_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: tools/run_sanitizer_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  CC and CXX select the compilers (default ${C_COMPILER} and ${COMPILER})"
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

# configure the project with the sanitizer flags on C and C++
cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="${C_COMPILER}" -DCMAKE_CXX_COMPILER="${COMPILER}" \
    -DCMAKE_C_FLAGS="${SANITIZER_FLAGS}" -DCMAKE_CXX_FLAGS="${SANITIZER_FLAGS} -Wno-unknown-warning-option"

# build the project
cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run every test in declaration order, a leak fails the run
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}" \
    UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}" \
    "${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console

# run every example on the sanitized build
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}" \
    UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}" \
    "${SOURCE_DIRECTORY}/tools/run_examples.sh" "${BUILD_DIRECTORY}"
