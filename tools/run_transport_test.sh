#!/bin/bash

#
# run_transport_test.sh
#
# Build the project with one more transport of libzmq and run every test and every example against it.
#
# Each transport is a test build of its own with its own build directory, switched by an environment variable of
# CMakeLists.txt and never by a -D option, which CMakeLists.txt does not read:
#   ws    NETCOM_TEST_WEBSOCKET  WebSocket with the builtin SHA1 of libzmq, no other dependency   (build-ws)
#   wss   NETCOM_TEST_TLS        ws and wss with GnuTLS and the draft API, wss is left out
#                                without the GnuTLS headers and its tests print a skip line          (build-wss)
#   pgm   NETCOM_TEST_PGM        pgm and epgm with OpenPGM, built first by tools/build_openpgm.sh   (build-pgm)
#   norm  NETCOM_TEST_NORM       norm with NORM and the draft API                                   (build-norm)
#   vmci  NETCOM_TEST_VMCI       vmci with the VMware header of tools/fetch_vmci_headers.sh         (build-vmci)
# The test run leaves out the six cases that prove in the default build that these transports are absent.
# tools/run_websocket_test.sh, run_pgm_test.sh, run_norm_test.sh and run_vmci_test.sh call this script.
# CC and CXX select the compilers as CMake reads them.
#
# usage: tools/run_transport_test.sh ws|wss|pgm|norm|vmci [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-}"
readonly JOBS="${JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}}"
ABSENCE_CASES='~[testUnsupportedTransports]~[testUnusedCapabilities]~[testReportAgainstTable]'
ABSENCE_CASES+='~[testTextOfBuild]~[testMissingOptions]~[testHas]'
readonly ABSENCE_CASES

# print the usage text
print_usage() {
    echo "usage: tools/run_transport_test.sh ws|wss|pgm|norm|vmci [--build-dir DIR]"
    echo "  ws|wss|pgm|norm|vmci  transport of the test build"
    echo "  --build-dir DIR       build directory (default build-TRANSPORT in the source directory)"
    echo "  CC and CXX select the compilers as CMake reads them"
    echo "  JOBS sets the build jobs (default ${JOBS}: CMAKE_BUILD_PARALLEL_LEVEL, else the processor count)"
}

# parse the arguments
TRANSPORT=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        ws | wss | pgm | norm | vmci)
            if [[ -n "${TRANSPORT}" ]]; then
                echo "second transport: $1" >&2
                print_usage >&2
                exit 64
            fi
            TRANSPORT="$1"
            shift
            ;;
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
if [[ -z "${TRANSPORT}" ]]; then
    echo "missing transport" >&2
    print_usage >&2
    exit 64
fi
readonly TRANSPORT
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-${TRANSPORT}}"
mkdir -p "${BUILD_DIRECTORY}"
BUILD_DIRECTORY="$(cd "${BUILD_DIRECTORY}" && pwd)"
readonly BUILD_DIRECTORY

# select the switch of the transport and prepare what its build needs in the build directory
case "${TRANSPORT}" in
    ws) SWITCH="NETCOM_TEST_WEBSOCKET" ;;
    wss) SWITCH="NETCOM_TEST_TLS" ;;
    pgm)
        SWITCH="NETCOM_TEST_PGM"
        env JOBS="${JOBS}" "${SOURCE_DIRECTORY}/tools/build_openpgm.sh" --build-dir "${BUILD_DIRECTORY}"
        ;;
    norm) SWITCH="NETCOM_TEST_NORM" ;;
    vmci)
        SWITCH="NETCOM_TEST_VMCI"
        "${SOURCE_DIRECTORY}/tools/fetch_vmci_headers.sh" --build-dir "${BUILD_DIRECTORY}"
        ;;
esac
readonly SWITCH

# configure the project with the transport
echo "configure ${TRANSPORT} test build with ${SWITCH}=ON in ${BUILD_DIRECTORY}"
env "${SWITCH}=ON" cmake -S "${SOURCE_DIRECTORY}" -B "${BUILD_DIRECTORY}" -DCMAKE_BUILD_TYPE=Debug

# build the project, with the switch also for a configure run that the build starts itself
env "${SWITCH}=ON" cmake --build "${BUILD_DIRECTORY}" --parallel "${JOBS}"

# run every test in declaration order but the cases that expect the default build
"${BUILD_DIRECTORY}/netcom_test" --order decl --reporter console "${ABSENCE_CASES}"

# run every example of the test build
"${SOURCE_DIRECTORY}/tools/run_examples.sh" "${BUILD_DIRECTORY}"
