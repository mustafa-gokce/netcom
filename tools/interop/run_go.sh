#!/bin/bash

#
# run_go.sh
#
# Check the MessagePack of netcom against the Go peer: vmihailenco/msgpack v5.
#
# The module of go/go.sum is downloaded and the peer built inside the build directory, the module and build caches
# included, so the downloads and the caches stay out of the source tree and the home directory; go.sum refuses a module
# whose hash differs.
# peer_test.py writes the cases, runs the peer and checks what it read and wrote, netcom_cli dump of the build
# directory reads every written message that differs from the bytes of netcom.
# Exit code 0 means that every check passed or failed for a known reason, 1 that one failed, 64 a wrong command line.
#
# usage: tools/interop/run_go.sh BUILD_DIRECTORY
#

set -euo pipefail

# settings
SCRIPT_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIRECTORY

# print the usage text
print_usage() {
    echo "usage: tools/interop/run_go.sh BUILD_DIRECTORY"
    echo "  BUILD_DIRECTORY  CMake build directory of netcom, the module and the peer go into its interop/go"
}

# check the arguments
if [[ $# -eq 1 && "$1" == "--help" ]]; then
    print_usage
    exit 0
fi
if [[ $# -ne 1 ]]; then
    print_usage >&2
    exit 64
fi

# go must be on the path
if ! command -v go > /dev/null; then
    echo "run_go.sh: go is not found, install Go 1.27" >&2
    exit 1
fi

# build the peer with its module and caches inside the build directory
BUILD_DIRECTORY="$(cd "$1" && pwd)"
readonly BUILD_DIRECTORY
readonly WORK_DIRECTORY="${BUILD_DIRECTORY}/interop/go"
mkdir -p "${WORK_DIRECTORY}"
export GOPATH="${WORK_DIRECTORY}/gopath"
export GOMODCACHE="${WORK_DIRECTORY}/gopath/mod"
export GOCACHE="${WORK_DIRECTORY}/cache"
export GOFLAGS="-modcacherw -mod=readonly"
export GOTOOLCHAIN=local
(cd "${SCRIPT_DIRECTORY}/go" && go build -o "${WORK_DIRECTORY}/peer" .)

# run the peer and check its results
python3 "${SCRIPT_DIRECTORY}/peer_test.py" "${BUILD_DIRECTORY}" "${WORK_DIRECTORY}" "${WORK_DIRECTORY}/peer"
