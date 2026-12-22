#!/bin/bash

#
# run_pgm_test.sh
#
# Build the project with the PGM transports of libzmq and run every test and every example against it.
#
# tools/build_openpgm.sh first builds OpenPGM from a copy of dep/openpgm in the build directory, then libzmq
# links it for pgm:// and epgm://. Raw pgm needs CAP_NET_RAW, the tests use epgm on 127.0.0.1.
# tools/run_transport_test.sh does the work.
# CC and CXX select the compilers as CMake reads them.
# The headers of OpenPGM 5.3.128 leave restrict undefined for clang++, so the PGM build needs GCC.
#
# usage: tools/run_pgm_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY

# print the usage text
print_usage() {
    echo "usage: tools/run_pgm_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default build-pgm in the source directory)"
    echo "  CC and CXX select the compilers as CMake reads them, JOBS sets the build jobs"
}

# parse the arguments
ARGUMENTS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build-dir)
            if [[ $# -lt 2 ]]; then
                echo "missing value of --build-dir" >&2
                print_usage >&2
                exit 64
            fi
            ARGUMENTS+=("$1" "$2")
            shift 2
            ;;
        --help) print_usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; print_usage >&2; exit 64 ;;
    esac
done

# build and test the PGM test build
exec "${SOURCE_DIRECTORY}/tools/run_transport_test.sh" pgm ${ARGUMENTS[@]+"${ARGUMENTS[@]}"}
