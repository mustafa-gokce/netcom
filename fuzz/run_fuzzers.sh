#!/bin/bash

#
# run_fuzzers.sh
#
# Build the libFuzzer executables of the project and run each of them for a while.
#
# The fuzzer flags reach CMake from outside through CMAKE_C_FLAGS and CMAKE_CXX_FLAGS, CC and CXX select the Clang
# compilers; CMakeLists.txt creates the netcom_fuzz_<target> executables only with these flags.
# Each fuzzer starts from its own copy of fuzz/corpus/<target> in the build directory, or from nothing when the
# target has no corpus; the inputs of its findings land in the findings directory of the build directory.
# Fuzz sources named on the command line, such as fuzz_LedgerMessages, run alone; without a name every one runs.
#
# usage: fuzz/run_fuzzers.sh [--build-dir DIR] [--seconds N] [fuzz_<Name> ...]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-fuzz}"
FUZZ_SECONDS="${FUZZ_SECONDS:-60}"
readonly C_COMPILER="${CC:-clang}"
readonly COMPILER="${CXX:-clang++}"
readonly FUZZER_FLAGS="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"

# print the usage text
print_usage() {
    echo "usage: fuzz/run_fuzzers.sh [--build-dir DIR] [--seconds N] [fuzz_<Name> ...]"
    echo "  --build-dir DIR  build directory (default ${BUILD_DIRECTORY})"
    echo "  --seconds N      run time of each fuzzer in seconds (default ${FUZZ_SECONDS})"
    echo "  fuzz_<Name>      fuzz source to run without its .cpp, such as fuzz_LedgerMessages (default every source)"
    echo "  CC and CXX select the Clang compilers (default ${C_COMPILER} and ${COMPILER})"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
SELECTED_SOURCES=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir) BUILD_DIRECTORY="$2"; shift 2 ;;
        --seconds) FUZZ_SECONDS="$2"; shift 2 ;;
        --help) print_usage; exit 0 ;;
        -*) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
        *) SELECTED_SOURCES+=("$1"); shift ;;
    esac
done
readonly BUILD_DIRECTORY
readonly FUZZ_SECONDS
readonly SELECTED_SOURCES

# every named fuzz source must exist
for selected_source in "${SELECTED_SOURCES[@]}"; do
    if [[ ! -e "${SOURCE_DIRECTORY}/fuzz/${selected_source}.cpp" ]]; then
        echo "unknown fuzz source: ${selected_source}, fuzz/${selected_source}.cpp does not exist" >&2
        print_usage >&2
        exit 64
    fi
done

# configure the fuzz executables only, with the fuzzer flags on C and C++
cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_COMPILER="${C_COMPILER}" -DCMAKE_CXX_COMPILER="${COMPILER}" \
    -DNETCOM_BUILD_BINARIES=OFF -DNETCOM_BUILD_TESTS=OFF \
    -DCMAKE_C_FLAGS="${FUZZER_FLAGS}" -DCMAKE_CXX_FLAGS="${FUZZER_FLAGS} -Wno-unknown-warning-option"

# build the fuzz executables
cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run each fuzzer of a fuzz source for its time
mkdir -p "${BUILD_DIRECTORY}/findings"
fuzzer_count=0
for source_file in "${SOURCE_DIRECTORY}"/fuzz/fuzz_*.cpp; do
    # skip the pattern itself when there is no fuzz target yet
    if [[ ! -e "${source_file}" ]]; then
        continue
    fi

    # skip a source that the command line did not name
    if [[ ${#SELECTED_SOURCES[@]} -gt 0 && " ${SELECTED_SOURCES[*]} " != *" $(basename "${source_file}" .cpp) "* ]]; then
        continue
    fi

    # name the target in snake case after its source
    target="$(basename "${source_file}" .cpp)"
    target="$(sed -E -e 's/^fuzz_//' -e 's/([a-z0-9])([A-Z])/\1_\2/g' <<< "${target}" | tr '[:upper:]' '[:lower:]')"
    fuzzer="${BUILD_DIRECTORY}/netcom_fuzz_${target}"
    if [[ ! -x "${fuzzer}" ]]; then
        echo "${fuzzer} is not built from ${source_file}" >&2
        exit 1
    fi

    # copy the seed corpus of the target, the fuzzer adds its own inputs to the copy
    corpus_directory="${BUILD_DIRECTORY}/corpus-${target}"
    mkdir -p "${corpus_directory}"
    if [[ -d "${SOURCE_DIRECTORY}/fuzz/corpus/${target}" ]]; then
        cp -r "${SOURCE_DIRECTORY}/fuzz/corpus/${target}/." "${corpus_directory}/"
    fi

    # run the fuzzer
    echo "== ${target} for ${FUZZ_SECONDS} seconds"
    "${fuzzer}" -max_total_time="${FUZZ_SECONDS}" -artifact_prefix="${BUILD_DIRECTORY}/findings/${target}-" \
        "${corpus_directory}"
    fuzzer_count=$((fuzzer_count + 1))
done
echo "fuzzers passed: ${fuzzer_count}"
