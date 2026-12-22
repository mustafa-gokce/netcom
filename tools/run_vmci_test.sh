#!/bin/bash

#
# run_vmci_test.sh
#
# Build the project with the VMCI transport of libzmq and run every test and every example against it.
#
# tools/fetch_vmci_headers.sh first writes the VMware header into the build directory, by a pinned commit and
# its hash and never into the repository. On Linux vmci:// runs over AF_VSOCK, the context id 1 is the host.
# tools/run_transport_test.sh does the work.
# CC and CXX select the compilers as CMake reads them.
#
# usage: tools/run_vmci_test.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY

# print the usage text
print_usage() {
    echo "usage: tools/run_vmci_test.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory (default build-vmci in the source directory)"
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

# build and test the VMCI test build
exec "${SOURCE_DIRECTORY}/tools/run_transport_test.sh" vmci ${ARGUMENTS[@]+"${ARGUMENTS[@]}"}
