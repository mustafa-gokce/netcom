#!/bin/bash

#
# run_js.sh
#
# Check the MessagePack of netcom against the JavaScript peer: @msgpack/msgpack and msgpackr with records off.
#
# The packages of js/package-lock.json are installed with npm ci inside the build directory, never into the source
# tree, with their install scripts off, so msgpackr runs without its optional native extractor.
# peer_test.py writes the cases, runs js/peer.mjs on Node and checks what it read and wrote, netcom_cli dump of the
# build directory reads every written message that differs from the bytes of netcom.
# Exit code 0 means that every check passed or failed for a known reason, 1 that one failed, 64 a wrong command line.
#
# usage: tools/interop/run_js.sh BUILD_DIRECTORY
#

set -euo pipefail

# settings
SCRIPT_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIRECTORY

# print the usage text
print_usage() {
    echo "usage: tools/interop/run_js.sh BUILD_DIRECTORY"
    echo "  BUILD_DIRECTORY  CMake build directory of netcom, the packages go into its interop/js"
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

# node and npm must be on the path
if ! command -v node > /dev/null || ! command -v npm > /dev/null; then
    echo "run_js.sh: node and npm are not found, install Node.js 26" >&2
    exit 1
fi

# install the pinned packages next to the peer inside the build directory
BUILD_DIRECTORY="$(cd "$1" && pwd)"
readonly BUILD_DIRECTORY
readonly WORK_DIRECTORY="${BUILD_DIRECTORY}/interop/js"
mkdir -p "${WORK_DIRECTORY}"
cp "${SCRIPT_DIRECTORY}/js/package.json" "${SCRIPT_DIRECTORY}/js/package-lock.json" "${SCRIPT_DIRECTORY}/js/peer.mjs" \
    "${WORK_DIRECTORY}/"
(cd "${WORK_DIRECTORY}" && npm ci --ignore-scripts --omit=optional --no-audit --no-fund --cache "${WORK_DIRECTORY}/.npm")

# run the peer and check its results
python3 "${SCRIPT_DIRECTORY}/peer_test.py" "${BUILD_DIRECTORY}" "${WORK_DIRECTORY}" node peer.mjs
