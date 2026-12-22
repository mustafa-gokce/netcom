#!/bin/bash

#
# run_websocket_test.sh
#
# Build the project with the WebSocket transport of libzmq and run every test and every example against it.
#
# Without options the test build has ws:// with the builtin SHA1 of libzmq and no other dependency, with --tls it also
# has wss:// with GnuTLS and the draft API, whose names the options of wss are; without the GnuTLS headers libzmq leaves
# wss out and its tests print a skip line. tools/run_transport_test.sh does the work.
# CC and CXX select the compilers as CMake reads them.
#
# usage: tools/run_websocket_test.sh [--tls] [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY

# print the usage text
print_usage() {
    echo "usage: tools/run_websocket_test.sh [--tls] [--build-dir DIR]"
    echo "  --tls            also build wss with GnuTLS and the draft API (default build directory build-wss)"
    echo "  --build-dir DIR  build directory (default build-ws in the source directory)"
    echo "  CC and CXX select the compilers as CMake reads them, JOBS sets the build jobs"
}

# parse the arguments
TRANSPORT="ws"
ARGUMENTS=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        --tls) TRANSPORT="wss"; shift ;;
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

# build and test the WebSocket test build
exec "${SOURCE_DIRECTORY}/tools/run_transport_test.sh" "${TRANSPORT}" ${ARGUMENTS[@]+"${ARGUMENTS[@]}"}
