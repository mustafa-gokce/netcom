#!/bin/bash

#
# fetch_vmci_headers.sh
#
# Fetch the VMware header that the VMCI transport of libzmq includes into the build directory of the VMCI test build.
#
# libzmq includes vmci_sockets.h of VMware's open-vm-tools (LGPL-2.1), which no system package of Linux ships. The
# script downloads it from the pinned commit of open-vm-tools into BUILD/vmci, where the NETCOM_TEST_VMCI block of
# CMakeLists.txt finds it, and checks its SHA-256 hash; a file with another hash is deleted and the script fails.
# The header is never committed. A header with the right hash is left as it is.
#
# usage: tools/fetch_vmci_headers.sh [--build-dir DIR]
#

set -euo pipefail

# settings with overridable defaults
SOURCE_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly SOURCE_DIRECTORY
BUILD_DIRECTORY="${BUILD_DIRECTORY:-${SOURCE_DIRECTORY}/build-vmci}"
readonly OPEN_VM_TOOLS_COMMIT="f2ab6bc022918fd952b5de86c3aa9dfd6c0efa19"
readonly HEADER_URL="https://raw.githubusercontent.com/vmware/open-vm-tools/${OPEN_VM_TOOLS_COMMIT}/open-vm-tools"
readonly HEADER_NAME="vmci_sockets.h"
readonly HEADER_HASH="522ac3a88443be593f48dd30175fc4c9ddaf699e0b5195a11f32b488a59a34ae"

# print the usage text
print_usage() {
    echo "usage: tools/fetch_vmci_headers.sh [--build-dir DIR]"
    echo "  --build-dir DIR  build directory of the VMCI test build (default ${BUILD_DIRECTORY})"
    echo "  the header comes from open-vm-tools at ${OPEN_VM_TOOLS_COMMIT:0:12} (stable-13.1.10)"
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
readonly BUILD_DIRECTORY
readonly HEADER_DIRECTORY="${BUILD_DIRECTORY}/vmci"
readonly HEADER_FILE="${HEADER_DIRECTORY}/${HEADER_NAME}"

# get the SHA-256 hash of a file
get_hash() {
    sha256sum "$1" | cut -d ' ' -f 1
}

# leave a header with the pinned hash as it is
if [[ -f "${HEADER_FILE}" && "$(get_hash "${HEADER_FILE}")" == "${HEADER_HASH}" ]]; then
    echo "${HEADER_NAME} of open-vm-tools ${OPEN_VM_TOOLS_COMMIT:0:12} is in ${HEADER_DIRECTORY}"
    exit 0
fi

# download the header and check its hash
mkdir -p "${HEADER_DIRECTORY}"
echo "fetch ${HEADER_NAME} of open-vm-tools ${OPEN_VM_TOOLS_COMMIT:0:12}"
curl --fail --silent --show-error --location --retry 3 --max-time 120 \
    --output "${HEADER_FILE}" "${HEADER_URL}/lib/include/${HEADER_NAME}"
HASH="$(get_hash "${HEADER_FILE}")"
readonly HASH
if [[ "${HASH}" != "${HEADER_HASH}" ]]; then
    rm -f "${HEADER_FILE}"
    echo "${HEADER_NAME} has the hash ${HASH}, not ${HEADER_HASH}" >&2
    exit 1
fi
echo "${HEADER_NAME} of open-vm-tools ${OPEN_VM_TOOLS_COMMIT:0:12} is in ${HEADER_DIRECTORY}"
